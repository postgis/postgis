#!/usr/bin/env python3
"""OSGeo SAC #3666: self-contained DNS diagnosis, with repair recommendations.

Run: python3 sac_dns_debug.py
Ordinary Woodpecker CI: python3 sac_dns_debug.py --observe-ci
Standalone CI experiment: --emit-woodpecker .woodpecker/dns-diagnostic.yml
Only Python 3.9+ and its standard library are required; Git is optional locally.
Ordinary CI reads the actual clone logs, then probes captured network incidents.
The standalone experimental workflow also tests the original Git-plugin runtime.
Documentation: https://trac.osgeo.org/osgeo/ticket/3666
"""
import argparse
import base64
import collections
import concurrent.futures
import datetime
import errno
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import platform
import re
import secrets
import shlex
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time
import traceback
import urllib.parse
import urllib.request
import urllib.error
import zlib

class _DNSMessageError(ValueError):
    pass


def _dns_wire_name(name):
    """Return an absolute ASCII name and its wire representation."""
    if not isinstance(name, str) or not name.rstrip('.'):
        raise ValueError('DNS name must be a nonempty hostname')
    labels = name.rstrip('.').split('.')
    encoded = []
    for label in labels:
        value = label.encode('idna')
        if not value or len(value) > 63:
            raise ValueError('DNS labels must be between 1 and 63 bytes')
        encoded.append(value)
    wire = b''.join(bytes([len(label)]) + label for label in encoded) + b'\x00'
    if len(wire) > 255:
        raise ValueError('DNS name exceeds 255 wire bytes')
    return '.'.join(label.decode('ascii').lower() for label in encoded) + '.', wire


def _dns_read_name(packet, offset):
    """Read a possibly compressed name, rejecting loops and out-of-bounds data."""
    labels, visited = [], set()
    position, next_offset, wire_size = offset, None, 1
    while True:
        if position in visited:
            raise _DNSMessageError('DNS name compression loop')
        if position < 0 or position >= len(packet):
            raise _DNSMessageError('DNS name extends past the packet')
        visited.add(position)
        if len(visited) > 256:
            raise _DNSMessageError('Excessive DNS name compression depth')
        size = packet[position]
        if size & 0xc0 == 0xc0:
            if position + 1 >= len(packet):
                raise _DNSMessageError('Incomplete DNS name pointer')
            pointer = ((size & 0x3f) << 8) | packet[position + 1]
            if next_offset is None:
                next_offset = position + 2
            position = pointer
            continue
        if size & 0xc0:
            raise _DNSMessageError('Unsupported DNS label encoding')
        position += 1
        if size == 0:
            if next_offset is None:
                next_offset = position
            return '.'.join(labels).lower() + '.', next_offset
        if position + size > len(packet):
            raise _DNSMessageError('Incomplete DNS label')
        wire_size += size + 1
        if wire_size > 255:
            raise _DNSMessageError('Expanded DNS name exceeds 255 bytes')
        try:
            labels.append(packet[position:position + size].decode('ascii'))
        except UnicodeDecodeError:
            # Requested names are IDNA ASCII; opaque labels cannot match them.
            labels.append(''.join('\\%03d' % value for value in packet[position:position + size]))
        position += size


def _dns_parse_response(packet, transaction_id, expected_name, expected_type):
    if len(packet) < 12:
        raise _DNSMessageError('DNS response is shorter than its header')
    ident, flags, qdcount, ancount, nscount, arcount = struct.unpack('!6H', packet[:12])
    if ident != transaction_id:
        raise _DNSMessageError('DNS response transaction ID does not match the query')
    if not flags & 0x8000 or flags & 0x7800:
        raise _DNSMessageError('DNS response has invalid QR or opcode bits')
    if qdcount != 1:
        raise _DNSMessageError('DNS response must echo exactly one question')
    question_name, offset = _dns_read_name(packet, 12)
    if offset + 4 > len(packet):
        raise _DNSMessageError('DNS response contains an incomplete question')
    question_type, question_class = struct.unpack('!HH', packet[offset:offset + 4])
    offset += 4
    if (question_name, question_type, question_class) != (expected_name, expected_type, 1):
        raise _DNSMessageError('DNS response question does not match the query')
    truncated = bool(flags & 0x0200)
    base_rcode, extended_rcode = flags & 0x000f, 0
    records, warnings, soa = [], [], []
    try:
        for section, count in (('answer', ancount), ('authority', nscount), ('additional', arcount)):
            for _ in range(count):
                owner, offset = _dns_read_name(packet, offset)
                if offset + 10 > len(packet):
                    raise _DNSMessageError('Incomplete DNS resource-record header')
                rtype, rclass, ttl, rdlength = struct.unpack('!HHIH', packet[offset:offset + 10])
                offset += 10
                end = offset + rdlength
                if end > len(packet):
                    raise _DNSMessageError('Incomplete DNS resource-record data')
                value = None
                if rtype == 41 and section == 'additional':
                    extended_rcode = (ttl >> 24) & 0xff
                elif rclass == 1 and rtype in (1, 28):
                    size = 4 if rtype == 1 else 16
                    if rdlength != size:
                        raise _DNSMessageError('DNS address record has the wrong length')
                    value = str(ipaddress.ip_address(packet[offset:end]))
                elif rclass == 1 and rtype == 5:
                    value, name_end = _dns_read_name(packet, offset)
                    if name_end != end:
                        raise _DNSMessageError('CNAME data length does not match its name')
                elif rclass == 1 and rtype == 6 and section == 'authority':
                    primary, after_primary = _dns_read_name(packet, offset)
                    mailbox, after_mailbox = _dns_read_name(packet, after_primary)
                    if after_mailbox + 20 != end:
                        raise _DNSMessageError('SOA data has the wrong length')
                    serial, refresh, retry, expire, minimum = struct.unpack('!5I', packet[after_mailbox:end])
                    soa.append({'name': owner, 'primary': primary, 'ttl': ttl, 'minimum': minimum})
                if section == 'answer' and rclass == 1:
                    records.append({'name': owner, 'type': rtype, 'ttl': ttl, 'value': value})
                offset = end
        if offset != len(packet):
            warnings.append('Trailing bytes follow the declared DNS sections')
    except _DNSMessageError as error:
        # TC denotes a truncated response even if the last RR was cut off.
        # A well-formed error header remains useful when its optional data is bad.
        if not truncated and base_rcode == 0:
            raise
        warnings.append(str(error))
    rcode_number = base_rcode | (extended_rcode << 4)
    rcodes = {0: 'NOERROR', 1: 'FORMERR', 2: 'SERVFAIL', 3: 'NXDOMAIN',
              4: 'NOTIMP', 5: 'REFUSED', 6: 'YXDOMAIN', 7: 'YXRRSET',
              8: 'NXRRSET', 9: 'NOTAUTH', 10: 'NOTZONE', 16: 'BADVERS',
              17: 'BADKEY', 18: 'BADTIME', 19: 'BADMODE', 20: 'BADNAME',
              21: 'BADALG', 22: 'BADTRUNC', 23: 'BADCOOKIE'}
    rcode = rcodes.get(rcode_number, 'RCODE_' + str(rcode_number))
    current, chain, chain_seen, chain_ttls = expected_name, [], set(), []
    accepted = []
    try:
        for _ in range(64):
            if current in chain_seen:
                raise _DNSMessageError('CNAME chain contains a loop')
            chain_seen.add(current)
            aliases = [item for item in records if item['name'] == current and item['type'] == 5]
            targets = {item['value'] for item in aliases}
            if len(targets) > 1:
                raise _DNSMessageError('CNAME owner has contradictory targets')
            if not aliases:
                break
            current = aliases[0]['value']
            chain.append(current)
            chain_ttls.extend(item['ttl'] for item in aliases)
        else:
            raise _DNSMessageError('CNAME chain is too long')
        # Only the final canonical owner may provide the requested addresses.
        accepted = [item for item in records if item['name'] == current and item['type'] == expected_type]
    except _DNSMessageError as error:
        if not truncated and rcode_number == 0:
            raise
        warnings.append(str(error))
    addresses = list(dict.fromkeys(item['value'] for item in accepted))
    ttls = chain_ttls + [item['ttl'] for item in accepted]
    if truncated:
        outcome = 'truncated'
    elif rcode_number:
        outcome = 'dns_error'
    elif addresses:
        outcome = 'address_answer'
    elif chain and not soa:
        outcome = 'cname_only'
    else:
        outcome = 'nodata'
    return {'outcome': outcome, 'rcode': rcode, 'rcode_number': rcode_number,
            'truncated': truncated, 'addresses': addresses, 'cnames': chain,
            'ttl': min(ttls) if ttls else None, 'authority_soa': soa,
            'answer_count': ancount, 'details': '; '.join(warnings),
            'flags': {'aa': bool(flags & 0x0400), 'ra': bool(flags & 0x0080),
                      'ad': bool(flags & 0x0020), 'cd': bool(flags & 0x0010)}}


def _dns_remaining(deadline):
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise socket.timeout('Total DNS query deadline exceeded')
    return remaining


def _dns_recv_exact(stream, length, deadline):
    blocks, remaining = [], length
    while remaining:
        stream.settimeout(_dns_remaining(deadline))
        block = stream.recv(remaining)
        if not block:
            raise _DNSMessageError('DNS TCP peer closed before the framed response was complete')
        blocks.append(block)
        remaining -= len(block)
    return b''.join(blocks)


def dns_probe(resolver, name, qtype, mode, timeout, port=53):
    """Probe a literal resolver directly, with no retries or implicit TCP fallback."""
    begun = time.monotonic()
    result = {'resolver': resolver, 'name': name.rstrip('.') + '.', 'qtype': qtype,
              'mode': mode, 'port': port,
              'started_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='milliseconds'),
              'outcome': 'tool_error', 'rcode': None, 'addresses': [], 'cnames': [],
              'ttl': None, 'truncated': False, 'details': '',
              'raw_query_b64': '', 'raw_response_b64': ''}
    try:
        if qtype not in ('A', 'AAAA') or mode not in ('udp', 'tcp', 'noedns', 'cd'):
            raise ValueError('Unsupported DNS query type or mode')
        if not 0 < float(timeout) <= 60 or not 0 < int(port) < 65536:
            raise ValueError('Invalid DNS timeout or port')
        address = ipaddress.ip_address(resolver)
        canonical, question = _dns_wire_name(name)
        result['name'] = canonical
        type_number = 1 if qtype == 'A' else 28
        ident = secrets.randbits(16)
        query_flags = 0x0100 | (0x0010 if mode == 'cd' else 0)
        edns = mode != 'noedns'
        query = (struct.pack('!6H', ident, query_flags, 1, 0, 0, int(edns)) + question +
                 struct.pack('!HH', type_number, 1))
        if edns:
            query += b'\x00' + struct.pack('!HHIH', 41, 1232, 0, 0)
        result['raw_query_b64'] = base64.b64encode(query).decode('ascii')
        deadline = begun + float(timeout)
        if address.version == 4:
            family, destination = socket.AF_INET, (str(address), int(port))
        else:
            host, separator, scope = str(address).partition('%')
            scope_id = (int(scope) if scope.isdecimal() else socket.if_nametoindex(scope)) if separator else 0
            family, destination = socket.AF_INET6, (host, int(port), 0, scope_id)
        sock_type = socket.SOCK_STREAM if mode == 'tcp' else socket.SOCK_DGRAM
        with socket.socket(family, sock_type) as stream:
            stream.settimeout(_dns_remaining(deadline))
            stream.connect(destination)
            stream.settimeout(_dns_remaining(deadline))
            if mode == 'tcp':
                stream.sendall(struct.pack('!H', len(query)) + query)
                length = struct.unpack('!H', _dns_recv_exact(stream, 2, deadline))[0]
                if length < 12:
                    raise _DNSMessageError('DNS TCP frame is shorter than a DNS header')
                packet = _dns_recv_exact(stream, length, deadline)
            else:
                stream.send(query)
                stream.settimeout(_dns_remaining(deadline))
                packet = stream.recv(65535)
        result['raw_response_b64'] = base64.b64encode(packet).decode('ascii')
        result.update(_dns_parse_response(packet, ident, canonical, type_number))
    except (socket.timeout, TimeoutError) as error:
        result.update(outcome='timeout', details=str(error) or 'DNS query timed out')
    except _DNSMessageError as error:
        result.update(outcome='malformed', details=str(error))
    except (ValueError, TypeError, OverflowError, UnicodeError) as error:
        result.update(outcome='tool_error', details=str(error))
    except OSError as error:
        if error.errno == errno.ECONNREFUSED:
            outcome = 'refused'
        elif error.errno in (errno.ENETUNREACH, errno.EHOSTUNREACH, errno.ENETDOWN, errno.EHOSTDOWN):
            outcome = 'unreachable'
        else:
            outcome = 'tool_error'
        result.update(outcome=outcome, details=str(error), errno=error.errno)
    result['duration_ms'] = round((time.monotonic() - begun) * 1000, 3)
    return result

def diagnose(meta, records):
    """Return ordered findings; never infer a configuration change from success."""
    import ipaddress
    from collections import Counter

    target = str(meta.get('target', 'gitea.osgeo.org')).lower().rstrip('.')
    alias = str(meta.get('alias', 'git.osgeo.org')).lower().rstrip('.')
    configured = set(meta.get('configured_resolvers') or [])
    upstreams = set(meta.get('upstream_resolvers') or [])
    candidates = set(meta.get('compare_resolvers') or []) - upstreams
    rows = [dict(item) for item in records]
    for index, row in enumerate(rows):
        row.setdefault('id', index + 1)
        row['name'] = str(row.get('name') or target).lower().rstrip('.')
        row['qtype'] = str(row.get('qtype', '')).upper()
        row['rcode'] = str(row.get('rcode', '')).upper()
        row.setdefault('phase', 'clone' if row.get('kind') == 'git' and meta.get('clone_resolver_difference') else 'python')
    dns = [r for r in rows if r.get('kind') == 'dns']
    all_target_dns = [r for r in dns if r['name'] == target]
    target_dns = [r for r in all_target_dns if r.get('resolver') in configured | upstreams]
    system = [r for r in rows if r.get('kind') == 'system' and r['name'] == target]
    https = [r for r in rows if r.get('kind') == 'https' and r['name'] == target]
    git = [r for r in rows if r.get('kind') == 'git' and r['name'] == target]
    results = []
    present = set()
    hard_dns = {'timeout', 'refused', 'unreachable', 'malformed'}
    bad_dns_outcomes = hard_dns | {'dns_error'}

    def add(identity, priority, confidence, title, evidence, fix, verify, limitations=()):
        if identity not in present:
            present.add(identity)
            results.append(dict(id=identity, priority=priority, confidence=confidence,
                                title=title, evidence=list(evidence), fix=list(fix),
                                verify=list(verify), limitations=list(limitations)))

    def refs(items):
        return ', '.join('#' + str(r['id']) for r in items[:4])

    def count(items):
        return ', '.join(key + '=' + str(value) for key, value in sorted(
            Counter(str(r.get('outcome', 'unknown')) for r in items).items()))

    def dns_good(row):
        return row.get('outcome') == 'address_answer'

    def dns_bad(row):
        return row.get('outcome') in bad_dns_outcomes

    def same_question(left, right):
        return (left['name'], left['qtype']) == (right['name'], right['qtype'])

    def pairs(bad, good, match):
        matched = []
        used = set()
        for left in bad:
            if left.get('round') is None:
                continue
            for right in good:
                key = (left['id'], right['id'])
                if (left.get('round') == right.get('round') and left.get('phase') == right.get('phase') and key not in used
                        and match(left, right)):
                    matched.append((left, right))
                    used.add(key)
                    break
        return matched

    def enough(matched):
        return len({left.get('round') for left, _ in matched}) >= 2

    def paired_evidence(matched, description):
        evidence = [str(len(matched)) + ' paired observations across ' +
                str(len({left['round'] for left, _ in matched})) + ' rounds: ' + description,
                'Failing/reference attempts: ' + ', '.join(
                    '#' + str(left['id']) + '/#' + str(right['id']) for left, right in matched[:4])]
        resolver_values = sorted({str(item['resolver']) for pair in matched for item in pair if item.get('resolver')})
        if resolver_values:
            evidence.append('Resolvers in these pairs: ' + ', '.join(resolver_values))
        return evidence

    def family(address):
        try:
            return ipaddress.ip_address(address).version
        except (ValueError, TypeError):
            return 0

    app_pairs = []
    normal_https_dns = [r for r in https if r.get('mode') == 'normal' and r.get('outcome') == 'dns_error']
    pinned_http = [r for r in https if r.get('mode') == 'pinned' and r.get('outcome') == 'http_response']
    app_pairs += pairs(normal_https_dns, pinned_http, lambda a, b: True)
    app_pairs += pairs([r for r in system if r.get('outcome') in ('dns_error', 'timeout', 'no_address')],
                       pinned_http, lambda a, b: True)
    if not meta.get('proxy_present'):
        app_pairs += pairs([r for r in git if r.get('mode') == 'normal' and r.get('outcome') == 'dns_error'],
                           [r for r in git if r.get('mode') == 'pinned' and r.get('outcome') == 'success'],
                           lambda a, b: True)
    if enough(app_pairs):
        add('dns_bypass_works', 'high', 'observed', 'Name resolution fails while the verified IP path works',
            paired_evidence(app_pairs, 'normal resolution failed; pinned HTTPS reached HTTP or pinned Git succeeded.'),
            ['Repair the resolver configuration or DNS forwarding path used by this job. Use the more specific resolver findings below to select the component.'],
            ['Repeat normal and pinned requests after the change, including newly created workflow containers.'],
            ['This isolates a resolution-dependent failure, not the exact failing forwarder. An HTTP error status still means the pinned request reached HTTP, not that Git succeeded.'])

    for resolver in sorted(configured):
        failed = [r for r in target_dns if r.get('resolver') == resolver and dns_bad(r)]
        good = [r for r in target_dns if r.get('resolver') in upstreams and dns_good(r)]
        matched = pairs(failed, good, lambda a, b: same_question(a, b) and a.get('mode') == b.get('mode'))
        if enough(matched):
            docker = resolver == '127.0.0.11'
            add('forwarder_' + resolver, 'high', 'suspected',
                ('Docker embedded DNS / forwarding path' if docker else 'Configured resolver / forwarding path') + ' fails at ' + resolver,
                paired_evidence(matched, resolver + ' failed while a configured upstream answered the same question in this namespace.'),
                [('Check effective Docker daemon/per-container DNS settings and the path from the Docker resolver to its upstream. Correct that configuration or the identified forwarding rule; then recreate only the diagnostic container/network.' if docker else
                  'Correct this resolver\'s listener, upstream or forwarding rules. If the resolver is obsolete, correct the DHCP/resolved/container configuration that advertises it.')],
                ['Retest the same question through ' + resolver + ' and directly to the upstream, then run normal Git in a fresh job.'],
                ['A successful direct query does not distinguish a forwarder defect from drops on its own outgoing path. Docker can originate forwarded DNS in a different namespace; check that path on the runner host.'])

    # Candidate/public resolvers establish disagreement, not a working actual upstream.
    candidate_pairs = pairs([r for r in target_dns if r.get('resolver') in configured and dns_bad(r)],
                            [r for r in all_target_dns if r.get('resolver') in candidates and dns_good(r)],
                            lambda a, b: same_question(a, b) and a.get('mode') == b.get('mode'))
    if enough(candidate_pairs) and not any(x.startswith('forwarder_') for x in present):
        add('candidate_resolver_difference', 'medium', 'suspected', 'Configured and comparison resolvers behave differently',
            paired_evidence(candidate_pairs, 'configured resolver failed; a comparison resolver answered.'),
            ['Identify the actual upstream behind the failing resolver. Correct its recursion/forwarding path or select a verified, intended working resolver.'],
            ['Repeat against the actual upstream from the namespace where forwarding originates.'],
            ['The comparison address is a candidate, not evidence of the configured forwarding path. Do not change DNS servers solely because this candidate answered.'])
    candidate_failures = [r for r in all_target_dns if r.get('resolver') in candidates and
                          (dns_bad(r) or (r['qtype'] == 'A' and r.get('outcome') in ('nodata', 'cname_only')))]
    if candidate_failures:
        add('comparison_path_failure', 'medium', 'observed', 'A comparison resolver path failed',
            [count(candidate_failures) + '; attempts ' + refs(candidate_failures),
             'Comparison resolvers: ' + ', '.join(sorted({r['resolver'] for r in candidate_failures}))],
            ['Check whether this comparison resolver is reachable and intended to accept queries from this namespace. Its failure alone does not justify changing production DNS.'],
            ['Use configured-resolver and normal application results to decide whether the original clone incident was reproduced.'],
            ['This address was supplied as a comparison, not identified as an actual configured upstream.'])

    # Keep EDNS and UDP/TCP conclusions separate: they are not equivalent tests.
    udp_bad = [r for r in target_dns if r.get('mode') == 'udp' and dns_bad(r)]
    tcp_good = [r for r in target_dns if r.get('mode') == 'tcp' and dns_good(r)]
    transport_pairs = pairs(udp_bad, tcp_good, lambda a, b: same_question(a, b) and a.get('resolver') == b.get('resolver'))
    if enough(transport_pairs):
        transport_loss = any(left.get('outcome') in hard_dns for left, _ in transport_pairs)
        add('udp_path', 'high', 'suspected', 'DNS fails over UDP while the same resolver answers over TCP',
            paired_evidence(transport_pairs, 'UDP failed; TCP answered the same question at the same resolver.'),
            [('Inspect and repair the UDP/53 forwarding path, including the responsible firewall/NAT rule, UDP receive drops or forwarder state.' if transport_loss else
              'Compare the resolver\'s UDP and TCP recursion/forwarding policy. Correct the source of the explicit UDP error response.')],
            ['Retest UDP and normal Git at ordinary workflow concurrency; compare time-correlated counters or captures on the runner.'],
            ['This is a transport-dependent symptom. It does not by itself prove MTU trouble, conntrack exhaustion or a particular firewall rule.'])
    edns_pairs = pairs(udp_bad, [r for r in target_dns if r.get('mode') == 'noedns' and dns_good(r)],
                       lambda a, b: same_question(a, b) and a.get('resolver') == b.get('resolver'))
    if enough(edns_pairs):
        add('edns_path', 'high', 'suspected', 'The DNS failure depends on EDNS',
            paired_evidence(edns_pairs, 'EDNS UDP failed; plain UDP answered the same question.'),
            ['Inspect and correct EDNS handling in the responsible resolver/forwarder. Check actual reply sizes and fragment/ICMP handling before changing MTU.'],
            ['Repeat EDNS and no-EDNS requests through the same resolver, then the original Git client.'],
            ['A small EDNS query can expose parser/forwarding problems without any fragmentation. This does not justify disabling EDNS globally.'])
    tcp_bad = [r for r in target_dns if r.get('mode') == 'tcp' and dns_bad(r)]
    udp_replies = [r for r in target_dns if r.get('mode') == 'udp' and (dns_good(r) or r.get('outcome') == 'truncated')]
    tcp_pairs = pairs(tcp_bad, udp_replies, lambda a, b: same_question(a, b) and a.get('resolver') == b.get('resolver'))
    if enough(tcp_pairs):
        truncated = any(right.get('outcome') == 'truncated' for _, right in tcp_pairs)
        add('tcp_fallback', 'high' if truncated else 'medium', 'suspected', 'The DNS TCP path fails' + (' after UDP truncation' if truncated else ''),
            paired_evidence(tcp_pairs, 'TCP failed while UDP returned a response' + (' marked truncated.' if truncated else '.')),
            ['Repair TCP/53 reachability and the recursive resolver\'s TCP listener on this path.'],
            ['Require successful TCP replies and retest a query that produced UDP truncation.'],
            ['Explicit TCP testing does not prove the original Git resolver attempted TCP fallback.'])
    truncated = [r for r in target_dns if r.get('mode') == 'udp' and r.get('outcome') == 'truncated']
    tc_working = pairs(truncated, tcp_good, lambda a, b: same_question(a, b) and a.get('resolver') == b.get('resolver'))
    if enough(tc_working) and 'tcp_fallback' not in present:
        add('truncation_tcp_available', 'info', 'observed', 'UDP truncation has a working explicit TCP path',
            paired_evidence(tc_working, 'UDP set TC; the same resolver answered over TCP.'),
            ['No DNS transport change is justified by truncation alone.'],
            ['If Git still fails, verify whether its resolver actually performs and accepts TCP fallback.'])

    alias_bad = [r for r in target_dns if dns_bad(r) or (r['qtype'] == 'A' and r.get('outcome') in ('nodata', 'cname_only'))]
    alias_good = [r for r in dns if r['name'] == alias and r['qtype'] == 'A' and dns_good(r)]
    alias_pairs = pairs([r for r in alias_bad if r['qtype'] == 'A'], alias_good,
                        lambda a, b: a.get('resolver') == b.get('resolver') and a.get('mode') == b.get('mode'))
    if enough(alias_pairs):
        add('alias_chain', 'medium', 'suspected', 'The Gitea alias fails while its canonical name resolves',
            paired_evidence(alias_pairs, target + ' A failed or was incomplete; ' + alias + ' A answered.'),
            ['Inspect the CNAME chain, local OSGeo overrides, conditional forwarding and negative cache at the failing resolver. Correct inconsistent alias data or forwarding before refreshing that cache.'],
            ['Require complete A answers for both names through the same resolver and normal Git success.'],
            ['This does not locate the error at the public authoritative servers; a local cache/override can produce the same difference.'])
    control_pairs = pairs([r for r in target_dns if r['qtype'] == 'A' and dns_bad(r)],
                          [r for r in dns if r['name'] == 'github.com' and r['qtype'] == 'A' and dns_good(r)],
                          lambda a, b: a.get('resolver') == b.get('resolver') and a.get('mode') == b.get('mode'))
    if enough(control_pairs) and 'alias_chain' not in present:
        add('domain_specific', 'medium', 'suspected', 'The resolver failure is selective for the OSGeo target',
            paired_evidence(control_pairs, 'Gitea failed while GitHub A answered through the same resolver.'),
            ['Check OSGeo-specific forwarding, cached CNAME/negative answers and recursive lookup logs on this resolver.'],
            ['Repeat Gitea, its canonical name and GitHub from the same job and resolver.'],
            ['GitHub can be cached. Its success does not prove fresh recursive lookup or the entire network is healthy.'])

    v6bad = [r for r in target_dns if r.get('resolver') in configured and family(r.get('resolver')) == 6 and dns_bad(r)]
    v4good = [r for r in target_dns if r.get('resolver') in configured and family(r.get('resolver')) == 4 and dns_good(r)]
    v6pairs = pairs(v6bad, v4good, lambda a, b: same_question(a, b) and a.get('mode') == b.get('mode'))
    if enough(v6pairs):
        add('ipv6_resolver_path', 'medium', 'suspected', 'A configured IPv6 resolver path fails while an IPv4 resolver answers',
            paired_evidence(v6pairs, 'same query type failed to the IPv6 resolver and succeeded to an IPv4 resolver.'),
            ['Repair the particular IPv6 DNS route, link-local scope, listener or filter, or stop advertising that unusable resolver at its configuration source.'],
            ['Repeat A and AAAA questions over both resolver transports in fresh jobs.'],
            ['These are different resolver endpoints, so the server itself may be at fault. Gitea having no AAAA record is unrelated; globally disabling IPv6 is not this diagnosis.'])

    refused = [r for r in target_dns if r.get('resolver') in configured and r.get('rcode') == 'REFUSED']
    if refused:
        add('recursion_refused', 'high', 'observed', 'A configured DNS server explicitly refuses the lookup',
            [str(len(refused)) + ' REFUSED replies; attempts ' + refs(refused)],
            ['Correct the recursive-service ACL/source-subnet policy, listener selection or advertised resolver. Ensure the guest is using an intended recursive service.'],
            ['Repeat the query from the failing job namespace and require a complete answer.'],
            ['A REFUSED response is not packet loss. Socket connection refusal is a different outcome.'])
    servfail = [r for r in target_dns if r.get('rcode') == 'SERVFAIL' and r.get('mode') == 'udp']
    cd_pairs = pairs(servfail, [r for r in target_dns if r.get('mode') == 'cd' and dns_good(r)],
                     lambda a, b: same_question(a, b) and a.get('resolver') == b.get('resolver'))
    if enough(cd_pairs):
        add('validation_path', 'medium', 'suspected', 'SERVFAIL changes when DNS validation checking is disabled for the query',
            paired_evidence(cd_pairs, 'ordinary UDP returned SERVFAIL; the CD-bit query answered.'),
            ['Inspect the validating resolver\'s time, trust/delegation state and validation logs. Correct the specific validation problem.'],
            ['Require the ordinary validating query to succeed after correction.'],
            ['The CD-bit test is diagnostic only. Do not disable DNSSEC globally from this result.'])
    elif servfail and not any(x in present for x in ('alias_chain', 'domain_specific', 'edns_path')):
        add('resolver_servfail', 'medium', 'observed', 'The recursive resolver returns SERVFAIL',
            [str(len(servfail)) + ' SERVFAIL replies; attempts ' + refs(servfail)],
            ['Inspect recursion/forwarding logs at the responding resolver. Correct a broken upstream, forwarding cycle or validation error shown there.'],
            ['Repeat ordinary queries and the application request from the same job.'],
            ['The resolver replied; this result is not a DNS transport timeout and does not by itself prove a DNSSEC problem.'])

    negative_positive = [r for r in dns if (r['name'] == 'invalid' or r['name'].endswith('.invalid')) and dns_good(r)]
    if negative_positive:
        add('negative_control_rewritten', 'medium', 'observed', 'The reserved invalid-name control received an address',
            [str(len(negative_positive)) + ' positive answers for .invalid; attempts ' + refs(negative_positive),
             'Answering resolvers: ' + ', '.join(sorted({r['resolver'] for r in negative_positive}))],
            ['Check for intentional DNS filtering, wildcard/synthetic answers or local overrides at the answering resolver. Correct unintended rewriting.'],
            ['Repeat the same invalid-name question and compare with an approved recursive resolver.'],
            ['NXDOMAIN is the expected result of this control and must never be counted as an outage. A comparison-only resolver does not identify a production DNS fault.'])

    client_pairs = pairs([r for r in git if r.get('mode') == 'normal' and r.get('outcome') == 'dns_error'],
                         [r for r in https if r.get('mode') == 'normal' and r.get('outcome') == 'http_response'], lambda a, b: True)
    separate_clone = meta.get('clone_resolver_difference') or meta.get('phase') == 'ci_final'
    if enough(client_pairs) and not separate_clone:
        add('git_client_path', 'high', 'suspected', 'Git resolution fails while the Python HTTPS path reaches the target',
            paired_evidence(client_pairs, 'normal Git reported DNS failure; normal Python HTTPS reached HTTP.'),
            ['Compare Git/libcurl/c-ares versions, effective URL rewriting and proxy settings with the working clone image. Reproduce with the same immutable clone image before selecting a client update.'],
            ['Run normal/pinned Git with that image in the same job network and check the actual resolver requests.'],
            ['The clients use different resolver implementations and can reach different caches/proxies. Python success does not clear Git\'s resolver path.'])
    elif separate_clone:
        clone_dns_failures = [r for r in git if r.get('mode') == 'normal' and r.get('outcome') == 'dns_error']
        python_http_success = [r for r in https if r.get('mode') == 'normal' and r.get('outcome') == 'http_response']
        if clone_dns_failures and python_http_success:
            add('clone_context_difference', 'high', 'suspected', 'Clone Git fails despite successful Python checks in another container/phase',
                [str(len(clone_dns_failures)) + ' clone Git DNS failures; attempts ' + refs(clone_dns_failures),
                 str(len(python_http_success)) + ' normal Python HTTPS responses; attempts ' + refs(python_http_success)],
                ['Inspect the failing clone container\'s own resolver file, hosts/proxy settings and Git/libcurl/c-ares build. Compare a fresh container from that exact image on affected and healthy runners.'],
                ['Require normal/pinned Git results in the actual clone image after the correction; compare its DNS requests at the failure time.'],
                ['Python and clone Git ran in different containers and phases. Their round numbers do not make them simultaneous paired tests; this does not prove a client-library bug.'])
    system_pairs = pairs([r for r in target_dns if dns_bad(r) and r.get('resolver') in configured],
                         [r for r in system if r.get('outcome') == 'success'], lambda a, b: True)
    if enough(system_pairs):
        add('system_dns_difference', 'medium', 'suspected', 'System lookup succeeds despite direct configured-DNS failures',
            paired_evidence(system_pairs, 'a configured DNS query failed; system getaddrinfo succeeded.'),
            ['Inspect /etc/hosts and NSS/resolver configuration inside the actual clone job. Correct the forwarding path or place any intentional temporary mapping at a layer that job really uses.'],
            ['Retest normal Git in newly created jobs and compare the returned addresses with direct DNS.'],
            ['Hosts entries, caches or another configured resolver may explain success. A hosts workaround can hide an unresolved DNS problem.'])

    proxy_errors = [r for r in git if r.get('outcome') == 'proxy_dns_error']
    if proxy_errors:
        add('proxy_dns', 'high', 'observed', 'Git cannot resolve its proxy',
            [count(proxy_errors) + '; attempts ' + refs(proxy_errors)],
            ['Correct the configured proxy hostname/resolution or remove an unintended proxy setting from this job.'],
            ['Require Git to reach its proxy and then the destination; pinning the Gitea address does not repair proxy DNS.'])
    if meta.get('proxy_present'):
        add('proxy_coverage', 'info', 'observed', 'Proxy configuration changes the meaning of Git/pinned comparisons',
            ['Proxy configuration was detected.'],
            ['Check whether Git actually uses the proxy for Gitea and whether destination DNS occurs at the proxy.'],
            ['Compare clients only after their effective proxy path is known.'],
            ['Direct Python HTTPS does not reproduce a proxied Git request. Git normal/pinned pairs were not used alone to diagnose local destination DNS.'])
    if meta.get('hosts_override'):
        add('hosts_override', 'info', 'observed', 'A local hosts entry can bypass the DNS path under investigation',
            ['Matching /etc/hosts entries: ' + '; '.join(str(line) for line in meta['hosts_override'][:4])],
            ['Confirm that any temporary mapping is present in the actual clone container and points to the intended endpoint. Continue checking the underlying configured DNS path.'],
            ['Verify normal Git and direct DNS separately in a fresh job.'],
            ['System/Python success can come from this mapping. A physical-host mapping is not proof that the clone container uses it.'])

    for stage, outcomes, title, fix in (
        ('connect', {'connect_timeout', 'connect_error'}, 'Connection to the resolved or pinned HTTPS address fails',
         'Check the selected IP, route, TCP/443 path and service listener. Correct the failing route/filter or endpoint.'),
        ('tls', {'tls_error'}, 'TLS validation or handshake fails after reaching the HTTPS path',
         'Inspect the certificate/hostname, trust store, system time and TLS interception or protocol mismatch. Correct the reported TLS cause; keep verification enabled.'),
        ('io', {'io_timeout', 'io_error', 'protocol_error'}, 'The HTTPS exchange fails after DNS resolution',
         'Inspect the exact I/O/protocol error and the server or proxy handling the request. Check for an interrupted connection or an incompatible HTTP response.'),
    ):
        failures = [r for r in https if r.get('outcome') in outcomes]
        failures += [r for r in git if r.get('outcome') in outcomes]
        if failures:
            add('https_' + stage, 'high', 'observed', title,
                [count(failures) + '; attempts ' + refs(failures)], [fix],
                ['Require successful normal and pinned application requests after the correction.'],
                ['This is an additional failure stage. It cannot be repaired merely by declaring DNS healthy.'])
    http_bad = [r for r in https if r.get('outcome') == 'http_response' and int(r.get('http_status') or 0) >= 400]
    git_http = [r for r in git if r.get('outcome') in ('auth_error', 'http_error')]
    if http_bad or git_http:
        failed = http_bad + git_http
        statuses = sorted({int(r['http_status']) for r in http_bad})
        add('http_application', 'high', 'observed', 'The application returned an HTTP/authentication error',
            ['HTTP statuses ' + str(statuses) + '; attempts ' + refs(failed)],
            ['Inspect repository URL/access, proxy policy and Gitea availability using the exact returned status. Correct the matching application/access problem.'],
            ['Require Git ls-remote to return HEAD successfully.'],
            ['Receiving HTTP proves that connection and TLS reached an HTTP service for that attempt; it is not a successful clone.'])

    tool_errors = [r for r in rows if r.get('outcome') == 'tool_error']
    if tool_errors or not configured or not dns:
        evidence = []
        if tool_errors:
            evidence.append(str(len(tool_errors)) + ' probe/tool errors; attempts ' + refs(tool_errors))
        if not configured:
            evidence.append('No configured resolver addresses were discovered.')
        if not dns:
            evidence.append('No native DNS attempts were recorded.')
        add('incomplete_probe', 'medium', 'observed', 'Probe coverage is incomplete', evidence,
            ['Correct the reported probe/runtime problem or supply the actual resolver address before diagnosing that path.'],
            ['Rerun and require completed DNS and application comparisons.'],
            ['Missing or failed tests are not successful DNS checks.'])
    if not meta.get('git_available', bool(git)) or not git:
        add('git_not_tested', 'info', 'observed', 'The original Git resolver was not tested',
            ['No Git attempts were completed.' if not git else 'Git was reported unavailable.'],
            ['Run the diagnostic in an image with Git, and compare the actual clone plugin build when narrowing a client-specific failure.'],
            ['Require normal and pinned Git attempts from the intended image.'],
            ['Python DNS/HTTPS tests isolate network behaviour but do not reproduce libcurl/c-ares in the clone plugin.'])

    partial = bool(meta.get('interrupted') or meta.get('collector_error') or meta.get('clone_git_missing') or meta.get('clone_git_partial'))
    if partial:
        reasons = []
        if meta.get('interrupted'):
            reasons.append('The run was interrupted.')
        if meta.get('collector_error'):
            reasons.append('Collector error: ' + str(meta['collector_error']))
        if meta.get('clone_git_missing') or meta.get('clone_git_partial'):
            reasons.append('The clone-image Git phase was missing or incomplete.')
        add('collection_partial', 'medium', 'observed', 'Collection is incomplete', reasons,
            ['Correct the reported startup/runtime interruption and complete the missing comparisons before assessing recovery.'],
            ['Repeat the bounded run and require the intended Python and Git phases to finish.'],
            ['Completed failures remain useful evidence; an incomplete successful sample cannot establish recovery.'])

    observed_target_failures = [r for r in target_dns if dns_bad(r) or (r['qtype'] == 'A' and r.get('outcome') in ('nodata', 'cname_only'))]
    observed_target_failures += [r for r in system if r.get('outcome') not in ('success', 'tool_error', 'skipped')]
    observed_target_failures += [r for r in https if r.get('outcome') not in ('tool_error', 'skipped') and
                                 (r.get('outcome') != 'http_response' or int(r.get('http_status') or 0) >= 400)]
    observed_target_failures += [r for r in git if r.get('outcome') not in ('success', 'tool_error', 'skipped')]
    reproduced = bool(observed_target_failures)
    substantive = [r for r in results if r['priority'] in ('high', 'medium') and r['id'] not in
                   ('incomplete_probe', 'comparison_path_failure', 'collection_partial', 'negative_control_rewritten')]
    if reproduced and not substantive:
        add('failure_unlocalized', 'high', 'observed', 'A failure was reproduced, but its cause is not isolated yet',
            [count(observed_target_failures) + '; attempts ' + refs(observed_target_failures)],
            ['Use the failed attempt and its paired controls to inspect the advertised resolver and its actual upstream. There is not enough evidence yet to select a configuration change.'],
            ['Repeat the same pairs over more rounds or on the affected runner with its actual upstream supplied.'],
            ['A single transient failure or absent comparison cannot identify the failing hop.'])
    completed = [r for r in target_dns + system + https + git if r.get('outcome') not in ('tool_error', 'skipped')]
    if not reproduced and completed and not partial:
        add('not_reproduced', 'info', 'observed', 'No Gitea failure was reproduced in these completed probes',
            [str(len(target_dns)) + ' target DNS attempts, ' + str(len(system)) + ' system lookups, ' +
             str(len(https)) + ' HTTPS attempts and ' + str(len(git)) + ' Git attempts.'],
            ['No infrastructure change is justified by this successful sample alone.'],
            ['Repeat on a known affected agent with fresh workflow starts and the same client image/concurrency as the failing jobs.'],
            ['Queries warm caches; repeated probes inside one container do not reproduce every fresh-container or scheduling condition.'])
    elif not reproduced and completed and partial:
        add('partial_no_failure', 'info', 'observed', 'No target failure appears in the partial sample',
            [str(len(completed)) + ' target probes completed before collection stopped or lost a required phase.'],
            ['Complete the missing comparisons before selecting an infrastructure change.'],
            ['Repeat in a fresh workflow on the intended runner.'])
    elif not reproduced and not completed:
        add('no_target_tests', 'high', 'observed', 'No target tests completed', ['No completed Gitea probes were available.'],
            ['Correct the startup/runtime problem reported by the collector.'], ['Rerun and require target DNS plus application results.'])
    order = {'high': 0, 'medium': 1, 'info': 2}
    return sorted(results, key=lambda item: order[item['priority']])

def emit_workflow(source_text, hosts, image='repo.osgeo.org/postgis/build-test:debian13',
                  clone_image='woodpeckerci/plugin-git:2.11.0', seconds=60,
                  guarded=False, runs=1):
    """Return a Woodpecker 3.19-compatible, clone-independent diagnostic workflow.

    ``hosts`` contains verified agent hostname LABELS, not display names. An
    empty list lets the scheduler choose eligible agents and does not promise
    coverage of every host. When ``guarded`` is true, every eligible agent must
    also match sac-dns=3666 through its labels or server filters. A paused agent
    cannot execute the workflow until an administrator enables scheduling.
    ``runs`` creates independent fresh workflows; scheduling may serialize
    them and unconstrained repeats may all land on the same agent.

    ``source_text`` is the complete standalone Python program. The prepare-ci
    mode must create sac-dns-results/sac_dns_debug.py and git-probe.sh and
    finish with exit zero when collection itself succeeded. The POSIX Git
    probe runs inside the actual clone image; its diagnostic failures must
    be recorded, not abort the final Python analysis.

    All imports live inside this function so it can be copied into one file.
    No shell bootstrap, download, package install or YAML library is needed.
    """
    import base64
    import hashlib
    import json
    import zlib

    if not isinstance(source_text, str) or not source_text.strip():
        raise ValueError('source_text must contain the complete Python program')
    if isinstance(seconds, bool) or not isinstance(seconds, int) or not 1 <= seconds <= 900:
        raise ValueError('seconds must be an integer from 1 to 900')
    if not isinstance(guarded, bool):
        raise ValueError('guarded must be a boolean')
    if isinstance(runs, bool) or not isinstance(runs, int) or not 1 <= runs <= 8:
        raise ValueError('runs must be an integer from 1 to 8')
    if isinstance(hosts, str):
        raise ValueError('hosts must be a sequence of verified hostname labels, not one string')
    selected_hosts = []
    for host in hosts or []:
        if not isinstance(host, str) or not host.strip() or any(char in host for char in '\x00\r\n$'):
            raise ValueError('hostname labels must be nonempty strings without control characters or dollar expansion')
        if host not in selected_hosts:
            selected_hosts.append(host)
    if len(selected_hosts) > 27:
        raise ValueError('limit this diagnostic matrix to at most 27 verified hosts for Woodpecker 3.19')
    for name, value in (('image', image), ('clone_image', clone_image)):
        if not isinstance(value, str) or not value or any(char.isspace() for char in value) or '$' in value or '\x00' in value:
            raise ValueError(name + ' must be a literal container image reference')

    source = source_text.encode('utf-8')
    source_sha256 = hashlib.sha256(source).hexdigest()
    payload = base64.b64encode(zlib.compress(source, 9)).decode('ascii')
    if len(payload) > 120000:
        raise ValueError('compressed source exceeds the conservative Linux per-environment-string limit')
    bootstrap = [
        'import base64, hashlib, os, sys, zlib',
        'from pathlib import Path',
        "source = zlib.decompress(base64.b64decode(os.environ.pop('SAC_DNS_SOURCE'), validate=True))",
        "if hashlib.sha256(source).hexdigest() != " + repr(source_sha256) + ':',
        "    raise SystemExit('Embedded diagnostic source checksum mismatch')",
        "path = Path('.sac-dns-debug.py')",
        'path.write_bytes(source)',
        "os.execv(sys.executable, [sys.executable, '-u', str(path), '--prepare-ci', '--seconds', " + repr(str(seconds)) + ", '--out', 'sac-dns-results'])",
    ]
    lines = [
        '# Generated from ci/sac_dns_debug.py; regenerate after changing the program.',
        '# Embedded source SHA256: ' + source_sha256,
        '# No default clone: diagnostic startup must survive a Gitea DNS failure.',
        '# Paused/no_schedule agents cannot run this workflow.',
        '# Without hostname targeting, results cover only agents that actually run it.',
        '# Runner values, when present, must be verified hostname labels.',
        '# pull:false reuses cached images, but still pulls missing images.',
        'skip_clone: true',
        'when:',
        '  - event: pull_request',
        '    path:',
        '      include:',
        '        - .woodpecker/dns-diagnostic.yml',
        '        - ci/sac_dns_debug.py',
        '      on_empty: false',
        '  - event: manual',
        'labels:',
        '  platform: linux/amd64',
        '  backend: docker',
    ]
    if guarded:
        lines += ['  # Affected and control agents must match this label or server filter.',
                  '  sac-dns: "3666"']
    if selected_hosts:
        lines += ['  hostname: ${SAC_RUNNER}']
    if selected_hosts or runs > 1:
        lines += ['matrix:']
    if selected_hosts:
        lines += ['  SAC_RUNNER:']
        lines += ['    - ' + json.dumps(host, ensure_ascii=True) for host in selected_hosts]
    if runs > 1:
        lines += ['  SAC_RUN:']
        lines += ['    - ' + json.dumps(str(index)) for index in range(1, runs + 1)]
    lines += [
        'steps:',
        '  - name: prepare-dns-diagnosis',
        '    image: ' + json.dumps(image),
        '    pull: false',
        '    environment:',
        '      SAC_DNS_SOURCE: ' + json.dumps(payload),
        '    entrypoint:',
        '      - python3',
        '      - -u',
        '      - -c',
        '      - |',
    ]
    lines += ['        ' + line for line in bootstrap]
    lines += [
        '  - name: clone-image-git',
        '    image: ' + json.dumps(clone_image),
        '    pull: false',
        '    depends_on: [prepare-dns-diagnosis]',
        '    environment:',
        '      SAC_DNS_CLONE_IMAGE: ' + json.dumps(clone_image),
        '    entrypoint: ["/bin/sh", "sac-dns-results/git-probe.sh"]',
        '  - name: diagnosis-and-fix',
        '    image: ' + json.dumps(image),
        '    pull: false',
        '    depends_on: [clone-image-git]',
        '    when:',
        '      - status: [success, failure]',
        '    entrypoint:',
        '      - python3',
        '      - -u',
        '      - sac-dns-results/sac_dns_debug.py',
        '      - --analyze',
        '      - sac-dns-results',
        '      - --ci',
        '',
    ]
    return '\n'.join(lines)

def _ci_default_fetch_json(url):
    request = urllib.request.Request(url, headers={'Accept': 'application/json',
                                                   'User-Agent': 'osgeo-sac-dns/incident-reader'})
    with urllib.request.urlopen(request, timeout=4) as response:
        payload = response.read(2 * 1024 * 1024 + 1)
    if len(payload) > 2 * 1024 * 1024:
        raise ValueError('API response exceeds the 2 MiB collection limit')
    return json.loads(payload)


def _ci_integer(value):
    if isinstance(value, bool):
        return None
    try:
        result = int(value)
    except (ValueError, TypeError, OverflowError):
        return None
    return result if str(result) == str(value) else None


def _ci_utc(epoch):
    try:
        if float(epoch) <= 0:
            return None
        return datetime.datetime.fromtimestamp(float(epoch), datetime.timezone.utc).isoformat(timespec='seconds')
    except (ValueError, TypeError, OverflowError, OSError):
        return None


def _ci_error_kind(line):
    lower = line.lower()
    if any(value in lower for value in ('could not resolve proxy', "couldn't resolve proxy")):
        return 'proxy_dns_error'
    if any(value in lower for value in ('could not resolve host', "couldn't resolve host",
                                        'timeout while contacting dns servers',
                                        'temporary failure in name resolution', 'name or service not known')):
        return 'dns_error'
    if any(value in lower for value in ('certificate verify failed', 'server certificate verification failed',
                                        'ssl certificate problem', 'tls handshake', 'ssl_connect')):
        return 'tls_error'
    if any(value in lower for value in ('authentication failed', 'could not read username',
                                        'returned error: 401', 'returned error: 403', 'permission denied (publickey)')):
        return 'auth_error'
    if any(value in lower for value in ('failed to connect', 'connection refused', 'network is unreachable',
                                        'no route to host', 'could not connect to server')):
        return 'connect_error'
    if any(value in lower for value in ('operation timed out', 'connection timed out', 'operation too slow')):
        return 'timeout'
    if any(value in lower for value in ("couldn't find remote ref", 'could not find remote ref',
                                        'not our ref', 'reference is not a tree', 'invalid refspec')):
        return 'ref_error'
    if any(value in lower for value in ('no space left on device', 'read-only file system',
                                        'unable to create', 'cannot create directory')):
        return 'disk_error'
    if 'requested url returned error' in lower:
        return 'http_error'
    return None


def _ci_decode_logs(entries, step_id):
    if not isinstance(entries, list):
        raise ValueError('Step log response is not a list')
    result = []
    for entry in entries:
        if not isinstance(entry, dict) or _ci_integer(entry.get('step_id')) != step_id:
            raise ValueError('Log entry does not belong to the selected clone step')
        data = entry.get('data')
        if isinstance(data, str):
            raw = base64.b64decode(data, validate=True)
        elif isinstance(data, list) and all(isinstance(value, int) and not isinstance(value, bool) and 0 <= value < 256 for value in data):
            raw = bytes(data)
        else:
            raise ValueError('Unsupported log data encoding')
        result.append({'line': entry.get('line'), 'relative_time': entry.get('time'),
                       'text': raw.decode('utf-8', errors='replace')})
    result.sort(key=lambda item: _ci_integer(item['line']) if _ci_integer(item['line']) is not None else 0)
    return result


def fetch_current_incident(environment=None, fetch_json=None, max_log_steps=4):
    """Return current-workflow evidence or explicit unknown/skip information.

    The injected fetch_json(url) returns already parsed JSON and may raise an
    HTTPError/OSError. The caller should impose a hard subprocess deadline.
    No credentials are requested or sent. Only this pipeline and workflow are
    considered; a similarly named matrix workflow is never substituted.
    """
    environment = os.environ if environment is None else environment
    fetch_json = _ci_default_fetch_json if fetch_json is None else fetch_json
    result = {'source': 'woodpecker_api', 'source_status': 'unavailable',
              'incident_found': None, 'kind': 'unknown', 'stage': None,
              'exit_code': None, 'original_exit_code': None, 'recovered': False,
              'log_excerpt': '', 'log_tail': '', 'timestamps': {}, 'context': {},
              'steps': [], 'errors': [], 'limitations': [
                  'The original clone container has finished. Later probes run in a different container and cannot establish its exact network namespace or resolver-library state.',
                  'The public pipeline API does not normally expose the clone image digest, Git/libcurl versions or its /etc/resolv.conf. These are unknown unless separately observed.']}
    # Woodpecker names this CI_PIPELINE_STATUS, but documents it as the current
    # workflow's state immediately before this step. Keep it on API failures too.
    observed_status = environment.get('CI_PIPELINE_STATUS')
    if observed_status in ('success', 'failure', 'error', 'killed'):
        result['context']['workflow_status'] = observed_status
        result['context']['workflow_status_source'] = 'CI_PIPELINE_STATUS before observer step'

    def error(where, exception):
        code = getattr(exception, 'code', None)
        item = {'operation': where, 'type': type(exception).__name__, 'message': str(exception)[:500]}
        if code is not None:
            item['http_status'] = code
        result['errors'].append(item)
        if code in (401, 403):
            result['limitations'].append('The current repository/log is not publicly readable (HTTP ' + str(code) + '); original incident details remain unknown. No credential is requested.')

    pipeline_url = environment.get('CI_PIPELINE_URL', '')
    if not pipeline_url:
        result.update(source_status='not_ci', reason='CI_PIPELINE_URL is absent; no current Woodpecker incident can be selected.')
        return result
    try:
        parsed = urllib.parse.urlsplit(pipeline_url)
    except (ValueError, TypeError) as exception:
        result['reason'] = 'CI_PIPELINE_URL is not a valid URL: ' + str(exception)
        return result
    route = re.fullmatch(r'(.*)/repos/([1-9][0-9]*)/pipeline/([1-9][0-9]*)/?', parsed.path)
    workflow_number = _ci_integer(environment.get('CI_WORKFLOW_NUMBER'))
    if (parsed.scheme != 'https' or not parsed.netloc or parsed.username or parsed.password or parsed.port or
            parsed.hostname not in WOODPECKER_HOSTS or not route or workflow_number is None or workflow_number < 1):
        result['reason'] = 'Expected an HTTPS CI_PIPELINE_URL on ' + ', '.join(WOODPECKER_HOSTS) + ' ending /repos/ID/pipeline/NUMBER and a positive CI_WORKFLOW_NUMBER.'
        return result
    prefix, repo_id, pipeline_number = route.groups()
    pipeline_number, repo_id = int(pipeline_number), int(repo_id)
    if environment.get('CI_PIPELINE_NUMBER') and _ci_integer(environment['CI_PIPELINE_NUMBER']) != pipeline_number:
        result['reason'] = 'CI_PIPELINE_NUMBER disagrees with CI_PIPELINE_URL; refusing a possibly unrelated pipeline.'
        return result
    base = urllib.parse.urlunsplit((parsed.scheme, parsed.netloc, prefix, '', '')).rstrip('/')
    pipeline_url = base + '/repos/' + str(repo_id) + '/pipeline/' + str(pipeline_number)
    api = base + '/api/repos/' + str(repo_id)
    result.update(pipeline_url=pipeline_url, workflow_url=pipeline_url,
                  pipeline_api_url=api + '/pipelines/' + str(pipeline_number))
    result['context'].update(repo_id=repo_id, pipeline_number=pipeline_number, workflow_number=workflow_number)
    try:
        pipeline = fetch_json(result['pipeline_api_url'])
        if not isinstance(pipeline, dict) or _ci_integer(pipeline.get('number')) != pipeline_number:
            raise ValueError('Pipeline API returned a different or invalid pipeline number')
        pipeline_id = _ci_integer(pipeline.get('id'))
        if pipeline_id is None or pipeline_id < 1:
            raise ValueError('Pipeline API omitted its persistent ID')
        expected_commit = environment.get('CI_COMMIT_SHA')
        if expected_commit and pipeline.get('commit') != expected_commit:
            raise ValueError('Pipeline API commit differs from this workflow commit')
        workflows = pipeline.get('workflows')
        if not isinstance(workflows, list):
            raise ValueError('Pipeline API omitted workflows')
        selected = [value for value in workflows if isinstance(value, dict) and _ci_integer(value.get('pid')) == workflow_number]
        if len(selected) != 1:
            raise ValueError('Current workflow number is missing or ambiguous; no other workflow was substituted')
        workflow = selected[0]
        if workflow.get('pipeline_id') is not None and _ci_integer(workflow['pipeline_id']) != pipeline_id:
            raise ValueError('Selected workflow belongs to a different pipeline')
    except Exception as exception:
        error('pipeline metadata', exception)
        return result

    result['context'].update(pipeline_id=pipeline_id, workflow_id=workflow.get('id'),
                             workflow_name=workflow.get('name'), workflow_state=workflow.get('state'),
                             agent_id=workflow.get('agent_id'), commit=pipeline.get('commit'))
    if 'workflow_status' not in result['context'] and workflow.get('state') in ('success', 'failure', 'error', 'killed'):
        result['context']['workflow_status'] = workflow['state']
        result['context']['workflow_status_source'] = 'workflow API snapshot'
    children = workflow.get('children')
    if not isinstance(children, list):
        result['reason'] = 'Current workflow has no step list yet; original clone state is unknown.'
        return result
    steps = []
    for step in children:
        if not isinstance(step, dict):
            continue
        if step.get('pipeline_id') is not None and _ci_integer(step['pipeline_id']) != pipeline_id:
            result['errors'].append({'operation': 'step selection', 'message': 'A step has a mismatched pipeline ID and was excluded.'})
            continue
        if step.get('ppid') is not None and _ci_integer(step['ppid']) != workflow_number:
            result['errors'].append({'operation': 'step selection', 'message': 'A step has a mismatched workflow parent and was excluded.'})
            continue
        steps.append(step)
    steps.sort(key=lambda step: _ci_integer(step.get('pid')) or 0)

    def failed(step):
        code = _ci_integer(step.get('exit_code'))
        return step.get('state') in ('failure', 'error', 'killed') or (code is not None and code != 0)

    clones = [step for step in steps if step.get('type') == 'clone' or
              (not step.get('type') and step.get('name') in ('git', 'seed-git'))]
    nonclone_failures = [step for step in steps if step not in clones and failed(step)]
    if nonclone_failures:
        result['context']['workflow_failure_stage'] = nonclone_failures[0].get('name')
        result['context']['workflow_failure_exit_code'] = nonclone_failures[0].get('exit_code')
    if not clones:
        result.update(reason='No original clone steps were found in this workflow snapshot; no other workflow was inspected.')
        return result

    # Prioritize real failures when a custom workflow has many clone steps.
    ordered = sorted(clones, key=lambda step: (not failed(step), step.get('name') != 'git', _ci_integer(step.get('pid')) or 0))
    selected_ids = {step.get('id') for step in ordered[:max(1, min(int(max_log_steps), 8))]}
    if len(selected_ids) < len(clones):
        result['limitations'].append('The clone-log request limit was reached; uninspected successful clone steps could contain recovered errors.')
    for step in clones:
        info = {key: step.get(key) for key in ('id', 'pid', 'name', 'type', 'state', 'exit_code', 'started', 'finished')}
        info.update(kind='none', log_status='not_fetched', events=[], log_excerpt='', log_tail='')
        result['steps'].append(info)
        step_id = _ci_integer(step.get('id'))
        if step_id is None or step_id < 1:
            info['log_status'] = 'unavailable'
            continue
        info['log_api_url'] = api + '/logs/' + str(pipeline_number) + '/' + str(step_id)
        if step.get('state') == 'skipped':
            info['log_status'] = 'skipped'
            continue
        if step_id not in selected_ids or step.get('state') in ('pending', 'running', 'blocked'):
            continue
        try:
            lines = _ci_decode_logs(fetch_json(info['log_api_url']), step_id)
            info['log_status'] = 'ok' if lines else 'empty'
        except Exception as exception:
            info['log_status'] = 'unavailable'
            error('clone log ' + str(step_id), exception)
            continue
        joined = '\n'.join(value['text'].rstrip('\n') for value in lines)
        info['log_tail'] = joined[-12000:]
        first_index = None
        for index, line in enumerate(lines):
            kind = _ci_error_kind(line['text'])
            if kind:
                if first_index is None:
                    first_index = index
                    info['kind'] = kind
                if len(info['events']) < 12:
                    info['events'].append({'kind': kind, 'line': line['line'], 'relative_time': line['relative_time'],
                                           'text': line['text'][:4000]})
        if first_index is None and failed(step):
            first_index = next((index for index, line in enumerate(lines) if re.search(r'(?i)\b(fatal|error|failed)\b', line['text'])), max(0, len(lines) - 5))
            info['kind'] = 'unknown'
        if first_index is not None:
            info['log_excerpt'] = '\n'.join(line['text'].rstrip('\n') for line in lines[max(0, first_index - 2):first_index + 4])[:16000]

    # A terminal exact-clone failure takes precedence over a failed ignored seed.
    primary = next((step for step in reversed(result['steps']) if failed(step) and step.get('name') == 'git'), None)
    if primary is None:
        primary = next((step for step in reversed(result['steps']) if failed(step)), None)
    if primary is None:
        primary = next((step for step in result['steps'] if step['events']), None)
    missing = [step for step in result['steps'] if step['log_status'] not in ('ok', 'skipped')]
    incomplete = bool(missing or result['errors'])
    result['source_status'] = 'partial' if incomplete else 'ok'
    if primary is None:
        result.update(incident_found=None if incomplete else False, kind='unknown' if incomplete else 'none',
                      exit_code=0 if all(step.get('state') in ('success', 'skipped') for step in result['steps']) else None,
                      reason='Original clone steps show no captured error.' if not incomplete else 'Original clone logs are incomplete; a recovered incident cannot be excluded.')
        result['original_exit_code'] = result['exit_code']
        return result

    code = _ci_integer(primary.get('exit_code'))
    following = [step for step in result['steps'] if (_ci_integer(step.get('pid')) or 0) > (_ci_integer(primary.get('pid')) or 0)
                 and step.get('name') == 'git' and step.get('state') == 'success' and _ci_integer(step.get('exit_code')) == 0]
    recovered = code == 0 and bool(primary['events'])
    continued = bool(following)
    result.update(incident_found=True, kind=primary['kind'] if primary['kind'] != 'none' else 'unknown',
                  stage=primary.get('name'), exit_code=code, original_exit_code=code,
                  recovered=recovered or continued, log_excerpt=primary['log_excerpt'], log_tail=primary['log_tail'],
                  log_api_url=primary.get('log_api_url'), events=primary['events'])
    result['timestamps'] = {'started_utc': _ci_utc(primary.get('started')), 'finished_utc': _ci_utc(primary.get('finished')),
                            'started_epoch': primary.get('started'), 'finished_epoch': primary.get('finished')}
    if primary['events']:
        result['timestamps']['first_error_relative_time'] = primary['events'][0]['relative_time']
    result['context'].update(step_id=primary.get('id'), step_number=primary.get('pid'),
                             following_clone_succeeded=continued, secondary_to_workflow_failure=continued and bool(nonclone_failures),
                             is_clone=True)
    original_step = next((step for step in clones if step.get('id') == primary.get('id')), {})
    if original_step.get('image'):
        result['context']['clone_image'] = original_step['image']
    elif environment.get('SAC_DNS_CLONE_IMAGE'):
        result['context']['clone_image_configured'] = environment['SAC_DNS_CLONE_IMAGE']
    if continued:
        result['limitations'].append('This seed-clone incident was followed by a successful exact checkout. It is not asserted to be the cause of a later build failure.')
    if recovered:
        result['limitations'].append('The original clone returned success after logging an error; that transient incident is retained even though its retry recovered.')
    return result

def incident_policy(meta):
    """Decide whether extended probes are relevant to the captured CI failure."""
    import re
    import urllib.parse

    incident = meta.get('incident') or {}
    if not isinstance(incident, dict):
        incident = {}
    context = incident.get('context') or {}
    stage = str(incident.get('stage') or '').lower().strip()
    log = incident.get('log_tail') or incident.get('log_excerpt') or ''
    log = '\n'.join(str(value) for value in log) if isinstance(log, list) else str(log)
    lower = log.lower()
    exit_code = incident.get('exit_code', incident.get('original_exit_code'))
    try:
        exit_code = int(exit_code) if exit_code is not None and not isinstance(exit_code, bool) else None
    except (ValueError, TypeError):
        exit_code = None
    supplied = str(incident.get('kind') or '').lower()
    aliases = {'dns': 'dns_error', 'dns_timeout': 'dns_error', 'network_timeout': 'timeout',
               'ref': 'ref_error', 'auth': 'auth_error', 'disk': 'disk_error',
               'unknown': 'unknown_error', 'none': 'none', 'success': 'none'}
    supplied = aliases.get(supplied, supplied)
    kind = 'unknown_error'
    patterns = [
        ('proxy_dns_error', ("could not resolve proxy", "couldn't resolve proxy")),
        ('dns_error', ('could not resolve host', "couldn't resolve host", 'timeout while contacting dns servers')),
        ('ref_error', ("couldn't find remote ref", 'could not find remote ref', 'not our ref', 'reference is not a tree')),
        ('disk_error', ('no space left on device', 'disk quota exceeded', 'read-only file system')),
        ('tls_error', ('certificate verification failed', 'ssl certificate problem', 'ssl peer certificate', 'tls handshake', 'ssl_connect')),
        ('auth_error', ('authentication failed', 'could not read username', 'error: 401', 'error: 403')),
        ('connect_error', ('failed to connect', 'connection refused', 'network is unreachable', 'no route to host')),
        ('http_error', ('requested url returned error', 'repository not found')),
        ('timeout', ('connection timed out', 'operation timed out', 'connection timeout')),
    ]
    for category, needles in patterns:
        if any(needle in lower for needle in needles):
            kind = category
            break
    known = {name for name, _ in patterns} | {'permission_error', 'io_error', 'terminated', 'unknown_error', 'none'}
    if kind == 'unknown_error' and supplied in known:
        kind = supplied
    if kind in ('unknown_error', 'none') and exit_code == 124:
        kind = 'timeout'
    elif kind in ('unknown_error', 'none') and exit_code in (137, 143, -9, -15):
        kind = 'terminated'

    source_status = str(incident.get('source_status') or ('ok' if incident else 'absent'))
    unknown_source = source_status in ('unavailable', 'error', 'unknown', 'partial')
    workflow_status = str(context.get('workflow_status') or incident.get('workflow_status') or
                          meta.get('workflow_status') or (meta.get('ci_environment') or {}).get('CI_PIPELINE_STATUS') or '').lower()
    clone_stage = stage in ('clone', 'git', 'seed-git', 'seed_git', 'checkout', 'clone-git', 'clone_git') or bool(context.get('is_clone'))
    explicit_failure = incident.get('incident_found') is True
    observed = bool(explicit_failure or exit_code not in (None, 0) or kind not in ('none', 'unknown_error'))
    if incident.get('incident_found') is False and exit_code == 0 and kind in ('none', 'unknown_error'):
        observed = False
    recovered = bool(incident.get('recovered') or context.get('following_clone_succeeded') or
                     (clone_stage and exit_code == 0 and observed))
    target = str(context.get('target_hostname') or meta.get('target') or 'gitea.osgeo.org').lower().rstrip('.')
    pattern = r"(?:could not resolve proxy|couldn't resolve proxy)\s*:?\s*['\"]?([a-z0-9_.-]+)" if kind == 'proxy_dns_error' else r"(?:could not resolve host|couldn't resolve host)\s*:?\s*['\"]?([a-z0-9_.-]+)"
    match = re.search(pattern, lower)
    if match:
        target = match.group(1).rstrip('.')
    elif context.get('effective_url'):
        try:
            target = urllib.parse.urlsplit(str(context['effective_url'])).hostname or target
        except ValueError:
            pass

    network_kinds = {'dns_error', 'proxy_dns_error', 'connect_error', 'tls_error', 'timeout', 'io_error'}
    if not observed and unknown_source:
        run_extended = workflow_status in ('failure', 'failed', 'error', 'timeout')
        reason = ('Original step/log metadata is unavailable for a failed workflow; collect only a bounded connectivity sample and keep the original cause unknown.' if run_extended else
                  'Original logs could not be inspected, but no workflow failure is known; preserve a coverage-gap note without active probes.')
    elif not observed:
        run_extended = False
        reason = 'No captured clone failure requires extended diagnostics.'
    elif not clone_stage:
        run_extended = False
        reason = 'The failed step is outside clone/checkout; skip clone DNS diagnostics and inspect that step\'s error.'
    elif recovered and not meta.get('probe_recovered_incidents', True):
        run_extended = False
        reason = 'A clone error recovered; retain the event without active probes unless recovered-event probing is explicitly enabled.'
    elif kind in network_kinds:
        run_extended = True
        reason = 'The actual clone log contains a DNS/network failure; collect bounded follow-up evidence.'
    elif kind == 'unknown_error' and exit_code not in (None, 0):
        run_extended = True
        reason = 'The clone failed but its cause is unclassified; collect a bounded follow-up sample without attributing the original failure to DNS.'
    else:
        run_extended = False
        reason = 'The clone failure is not identified as a DNS/network error; preserve its specific error instead of probing DNS.'
    return {'run_extended': run_extended, 'reason': reason, 'observed_incident': observed,
            'source_status': source_status, 'workflow_status': workflow_status, 'clone_stage': clone_stage, 'stage': stage,
            'kind': kind, 'target': target, 'recovered': recovered,
            'original_exit_code': exit_code,
            'probe_seconds': 20 if run_extended else 0,
            'probe_rounds': 2 if run_extended else 0,
            'probe_workers': 2 if run_extended else 0,
            'hard_deadline_seconds': 60 if run_extended else 0}


def incident_fingerprints(meta):
    """Stable grouping keys; never substitute a follow-up context for the clone."""
    import hashlib
    import json

    incident = meta.get('incident') or {}
    context = incident.get('context') or {}
    ci = meta.get('ci_environment') or {}
    policy = incident_policy(meta)
    def normalize_resolv(value):
        return '\n'.join(' '.join(line.split()) for line in str(value or '').splitlines()
                         if line.strip() and not line.lstrip().startswith('#'))
    environment = {
        'agent_id': context.get('agent_id', ci.get('CI_AGENT_ID')),
        'agent_labels': context.get('agent_labels', ci.get('CI_AGENT_LABELS')),
        'original_clone_image': context.get('clone_image'),
        'original_clone_image_digest': context.get('clone_image_digest'),
        'original_clone_resolv': normalize_resolv(context.get('resolv_conf')) or None,
        'original_clone_git_version': context.get('git_version'),
        'followup_resolvers': list(meta.get('configured_resolvers') or []),
        'followup_upstreams': list(meta.get('upstream_resolvers') or []),
        'followup_hosts_override': list(meta.get('hosts_override') or []),
        'followup_git_version': meta.get('git_version'),
        'followup_libc': meta.get('libc'),
        'followup_proxy_present': meta.get('proxy_present'),
    }
    def digest(value):
        return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':'),
                                         ensure_ascii=True, default=str).encode()).hexdigest()[:16]
    fingerprint = digest(environment)
    # The observer prints an incident marker before collecting its own runtime
    # inventory. Enriching that follow-up snapshot must not rename this event.
    signature = digest({'agent_id': environment['agent_id'],
                        'original_clone_image': context.get('clone_image'),
                        'original_clone_image_digest': context.get('clone_image_digest'),
                        'kind': policy['kind'], 'stage': policy['stage'],
                        'target': policy['target']})
    event = digest({'source': incident.get('source'),
                    'repo': context.get('repo_id', ci.get('CI_REPO')),
                    'pipeline': context.get('pipeline_number', ci.get('CI_PIPELINE_NUMBER')),
                    'workflow': context.get('workflow_id', context.get('workflow_number', ci.get('CI_WORKFLOW_NUMBER'))),
                    'step': context.get('step_id', policy['stage']),
                    'timestamps': incident.get('timestamps') or {}})
    return {'environment_fingerprint': fingerprint, 'incident_signature': signature,
            'event_id': event, 'environment': environment}


def apply_incident(meta, records, findings):
    """Preserve a recorded incident independently of later active probe results."""
    import copy

    original = meta.get('incident')
    result = copy.deepcopy(findings)
    if not isinstance(original, dict) or not original:
        return result
    policy = incident_policy(meta)
    context = original.get('context') or {}
    timestamp = original.get('timestamps') or {}
    fingerprints = incident_fingerprints(meta)
    followup_target = str(meta.get('target') or 'gitea.osgeo.org').lower().rstrip('.')
    def record_name(record):
        return str(record.get('name') or followup_target).lower().rstrip('.')
    original_host_rows = [record for record in records if record_name(record) == policy['target']]
    actual_resolvers = set(meta.get('configured_resolvers') or []) | set(meta.get('upstream_resolvers') or [])
    def dns_failed(record):
        outcome = record.get('outcome')
        if outcome in ('address_answer', 'truncated', 'tool_error', 'skipped'):
            return False
        if record.get('qtype') == 'AAAA' and outcome in ('nodata', 'cname_only') and record.get('rcode') == 'NOERROR':
            return False
        return True
    original_host_failures = [record for record in original_host_rows if record.get('kind') == 'dns' and
                              record.get('resolver') in actual_resolvers and dns_failed(record)]
    def finding(identity, priority, title, evidence, fix, verify, limitations=()):
        return dict(id=identity, priority=priority, confidence='observed', title=title,
                    evidence=list(evidence), fix=list(fix), verify=list(verify), limitations=list(limitations))
    no_test_ids = {'not_reproduced', 'partial_no_failure', 'no_target_tests', 'git_not_tested', 'incomplete_probe'}
    if not policy['run_extended'] and not records:
        result = [item for item in result if item.get('id') not in no_test_ids]
    if not policy['observed_incident'] and policy['source_status'] not in ('unavailable', 'error', 'unknown', 'partial'):
        return result
    original_git_observed = policy['observed_incident'] and policy['clone_stage'] and (
        policy['original_exit_code'] is not None or original.get('log_excerpt') or original.get('log_tail'))
    if original_git_observed:
        for index, item in enumerate(result):
            if item.get('id') == 'git_not_tested':
                result[index] = finding('incident_original_runtime_not_retested', 'info',
                    'Original clone evidence is retained; its Git runtime was not actively rerun',
                    ['The original clone outcome/log is primary evidence. Active follow-up probes use the diagnostic container.'],
                    ['Use the original error and scoped follow-up comparisons to select the component to investigate.'],
                    ['If a client-specific defect is implicated, reproduce with the same clone image and matching network context.'],
                    ['A later Python/build-image probe does not replay the original Git/libcurl/c-ares resolver behaviour.'])
    # Never let a later healthy sample erase the observed original error.
    had_no_failure = any(item.get('id') in ('not_reproduced', 'partial_no_failure') for item in result)
    result = [item for item in result if item.get('id') not in ('not_reproduced', 'partial_no_failure')]
    if not policy['observed_incident']:
        healthy = policy['workflow_status'] == 'success'
        errors = []
        for item in original.get('errors') or []:
            if isinstance(item, dict):
                errors.append(str(item.get('operation', 'CI evidence')) + ': ' + str(item.get('message') or item.get('type') or item))
            else:
                errors.append(str(item))
        note = finding('observer_coverage_gap' if healthy else 'incident_context_unavailable', 'info' if healthy else 'medium',
                       'Workflow passed, but clone-log inspection was incomplete' if healthy else 'Original failure metadata could not be retrieved',
                       errors or ['Current-workflow step/log evidence was unavailable.'],
                       ['Restore access to current-workflow logs so recovered clone errors can be observed. No active probes or infrastructure repair are indicated by the known successful status.' if healthy else
                        'Open the failing step in the current Woodpecker workflow and use its original error before selecting a repair.'],
                       ['Recover the original exit code, error timestamp and clone log, then correlate them with this follow-up sample.'],
                       ['These probes describe connectivity when diagnostics ran. They cannot establish that the original failure was DNS-related.'])
    else:
        recovered = policy['recovered']
        stage = original.get('stage') or 'unknown step'
        evidence = ['Stage: ' + str(stage) + '; original exit: ' + str(policy['original_exit_code']) +
                    '; classified error: ' + policy['kind'],
                    'Original agent: ' + str(context.get('agent_id', 'not captured')) +
                    '; workflow: ' + str(context.get('workflow_id', context.get('workflow_number', 'not captured'))),
                    'Original UTC interval: ' + str(timestamp.get('started_utc', 'not captured')) +
                    ' to ' + str(timestamp.get('finished_utc', 'not captured')),
                    'Event ' + fingerprints['event_id'] + '; grouping signature ' + fingerprints['incident_signature']]
        excerpt = original.get('log_excerpt') or original.get('log_tail') or ''
        if isinstance(excerpt, list):
            excerpt = '\n'.join(str(value) for value in excerpt)
        lines = [line.strip() for line in str(excerpt).splitlines() if line.strip()]
        selected = [line for line in lines if any(marker in line.lower() for marker in
                    ('fatal:', 'error:', 'could not resolve', "couldn't resolve", 'timeout', 'timed out', 'no space', 'failed'))]
        if selected or lines:
            evidence.append('Original log: ' + ' | '.join((selected or lines)[-3:])[:1600])
        if timestamp.get('first_error_utc'):
            evidence.append('First captured error UTC: ' + str(timestamp['first_error_utc']))
        limitations = ['Follow-up probes run later and may use a different container and resolver implementation. Their success does not erase this event.']
        if not context.get('resolv_conf'):
            limitations.append('The public CI log/API did not capture the original clone container\'s resolver file; the follow-up resolver snapshot is not a substitute.')
        if context.get('clone_image'):
            evidence.append('Configured clone image: ' + str(context['clone_image']))
        if not context.get('clone_image_digest'):
            limitations.append('The actual original clone image digest was not captured.')
        if policy['target'] != followup_target:
            limitations.append('The original failing hostname was ' + policy['target'] + '; primary follow-up application requests target ' + followup_target +
                               ('. Separate DNS/control observations for the original hostname are reported below; they do not rerun the original clone.' if original_host_rows else
                                ' and do not directly retest the same hostname.'))
        if not policy['clone_stage']:
            title = 'The recorded failure is outside clone/checkout'
            fix = ['Use the recorded ' + str(stage) + ' error to repair that build/test step. Clone DNS diagnostics are not indicated by workflow failure alone.']
            verify = ['Rerun the failing build/test case after its correction.']
        elif policy['kind'] in ('dns_error', 'proxy_dns_error'):
            title = ('A clone DNS error recovered before this diagnostic hook' if recovered else
                     ('The original clone could not resolve its proxy ' + policy['target'] if policy['kind'] == 'proxy_dns_error' else
                      'The original clone recorded a DNS failure for ' + policy['target']))
            fix = [('Correct the clone job\'s proxy hostname/resolver settings.' if policy['kind'] == 'proxy_dns_error' else
                    'Repair the resolver/forwarding component implicated by the follow-up findings. If follow-ups pass, correlate this original UTC window with resolver/drop logs and compare its agent/image context with successful clones.')]
            verify = ['Require fresh normal clone attempts on the same agent at normal workflow concurrency, with no matching DNS errors in their original logs.']
        else:
            mapping = {
                'ref_error': ('The original clone failed to obtain its requested Git reference',
                              'Correct the requested ref/SHA, availability or fetch-depth/refspec issue shown in the original error. DNS changes do not repair a missing ref.'),
                'auth_error': ('The original clone encountered an access/authentication error',
                               'Correct repository access, credentials or proxy access policy for the original clone request.'),
                'http_error': ('The original clone received an HTTP/server error',
                               'Use the original HTTP status to correct repository URL/access, proxy policy or Gitea service availability.'),
                'disk_error': ('The original clone hit a local storage error',
                               'Correct the runner/workspace capacity, quota or read-only filesystem reported by the clone.'),
                'tls_error': ('The original clone reported a TLS error',
                              'Correct the original certificate, trust store, system time or TLS interception issue shown in the error; retain verification.'),
                'connect_error': ('The original clone could not connect to its destination',
                                  'Inspect the original destination and runner route/TCP/proxy path, using later DNS and HTTPS probes only as follow-up evidence.'),
                'timeout': ('The original clone timed out',
                            'Use the captured error phase and follow-up observations to distinguish resolver, connection or transfer delay; a timeout alone does not identify DNS.'),
                'terminated': ('The original clone process was terminated',
                               'Check the agent/container termination reason, OOM or kernel messages, cancellation and enforced time limits. A signal-derived exit alone does not establish DNS failure.'),
            }
            title, repair = mapping.get(policy['kind'], ('The original clone failed; its cause remains unclassified',
                                                        'Inspect the original clone error and exit status before choosing an infrastructure change.'))
            fix = [repair]
            verify = ['Repeat the original clone operation after correcting the reported cause.']
        if recovered:
            limitations.append('The recorded clone event recovered or was followed by successful checkout; it is not automatically the cause of a later build/test failure.')
        note = finding('original_incident', 'medium' if recovered else 'high', title,
                       evidence, fix, verify, limitations)
    result.insert(0, note)
    if policy['observed_incident'] and policy['target'] != followup_target and original_host_failures:
        resolvers = ', '.join(sorted({str(record['resolver']) for record in original_host_failures}))
        result.insert(1, finding('incident_original_hostname_followup', 'high',
                              'DNS controls for the original hostname ' + policy['target'] + ' also failed later',
                              [str(len(original_host_failures)) + ' failed DNS controls via configured/upstream resolvers ' + resolvers,
                               'Attempts: ' + ', '.join('#' + str(record.get('id', '?')) for record in original_host_failures[:4])],
                              ['Inspect recursion, cached answers and forwarding for ' + policy['target'] + ' at these resolvers. Compare its UDP/TCP and upstream observations before selecting the exact correction.'],
                              ['Repeat the original clone/seed operation in a fresh workflow after correcting the implicated path.'],
                              ['These controls ran later in the observer container. They reproduce a hostname-resolution problem there, not the exact original Git resolver state.']))
    if had_no_failure:
        result.append(finding('incident_followups_passed', 'info',
                              'No ' + followup_target + ' failure appeared in the completed follow-up sample',
                              [str(len([record for record in records if record_name(record) == followup_target])) + ' primary-target follow-up records were available.',
                               ('The recorded original event remains valid.' if policy['observed_incident'] else 'The original failure cause is still unknown.')],
                              ['Use the original error timestamp and context for diagnosis; this statement covers only the primary target, not every control or the original clone runtime.'],
                              ['Validate with fresh ordinary workflows on the implicated agent, preserving every original failure marker.']))
    if policy['observed_incident'] and not records and policy['run_extended']:
        result.append(finding('incident_followups_missing', 'medium', 'The original incident is known but follow-up probes did not complete',
                              ['No follow-up records were available.'],
                              ['Inspect the diagnostic-step startup/runtime error. The original clone failure remains valid evidence.'],
                              ['Complete a bounded follow-up run or inspect the original failure window on the runner.']))
    return result


def incident_exit_code(meta, diagnostic_code=0):
    """Preserve the original outcome when wrapping a command; tail hooks may ignore it."""
    policy = incident_policy(meta)
    code = policy['original_exit_code']
    if code is None:
        if policy['workflow_status'] == 'success':
            return 0
        return diagnostic_code if diagnostic_code else 2
    return min(255, 128 - code) if code < 0 else min(255, code)

VERSION = '2.1'
# The only Woodpecker server whose API the CI observer is allowed to read.
WOODPECKER_HOSTS = ('woodie.osgeo.org',)
TARGET = 'gitea.osgeo.org'
ALIAS = 'git.osgeo.org'
CONTROL = 'github.com'
GIT_URL = 'https://gitea.osgeo.org/postgis/postgis.git'
HTTPS_URL = GIT_URL + '/info/refs?service=git-upload-pack'


def utc_now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='milliseconds')


def read_text(path, limit=131072):
    try:
        with open(path, encoding='utf-8', errors='replace') as stream:
            return stream.read(limit)
    except OSError:
        return ''


def run_command(command, timeout=5, cwd=None, env=None):
    """Kill this command's process group when its deadline expires."""
    process = None
    try:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   cwd=cwd, env=env, start_new_session=True)
        output, _ = process.communicate(timeout=timeout)
        return {'returncode': process.returncode, 'timeout': False,
                'output': output.decode('utf-8', errors='replace')}
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        output, _ = process.communicate()
        return {'returncode': 124, 'timeout': True, 'output': output.decode('utf-8', errors='replace')}
    except OSError as error:
        return {'returncode': 127, 'timeout': False, 'output': str(error)}
    except BaseException:
        if process is not None and process.poll() is None:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.communicate()
        raise


def worker_progress(phase):
    print(json.dumps({'worker_phase': phase}), flush=True)


def worker_system(request):
    worker_progress('resolve')
    addresses = socket.getaddrinfo(request['name'], 443, type=socket.SOCK_STREAM)
    ips = list(dict.fromkeys(item[4][0] for item in addresses))
    return {'outcome': 'success' if ips else 'no_address', 'addresses': ips}


def worker_https(request):
    """Direct HTTPS; a pin changes only the connection address, never TLS identity."""
    url = urllib.parse.urlsplit(request.get('url', HTTPS_URL))
    if url.scheme != 'https' or not url.hostname or url.username or url.password:
        raise ValueError('An HTTPS URL without credentials is required')
    hostname, port = url.hostname, url.port or 443
    worker_progress('resolve')
    pin = request.get('ip')
    if pin:
        ipaddress.ip_address(pin)
    addresses = socket.getaddrinfo(pin or hostname, port, type=socket.SOCK_STREAM,
                                  flags=socket.AI_NUMERICHOST if pin else 0)
    worker_progress('connect')
    connection, attempts = None, []
    connect_deadline = time.monotonic() + 5
    for family, sock_type, protocol, _, address in addresses:
        connection = socket.socket(family, sock_type, protocol)
        connection.settimeout(max(.1, min(2, connect_deadline - time.monotonic())))
        try:
            connection.connect(address)
            break
        except OSError as error:
            attempts.append({'ip': address[0], 'error': str(error)})
            connection.close()
            connection = None
            if time.monotonic() >= connect_deadline:
                break
    if connection is None:
        return {'outcome': 'connect_error', 'details': attempts, 'ip': pin}
    peer = connection.getpeername()[0]
    try:
        worker_progress('tls')
        connection.settimeout(5)
        context = ssl.create_default_context()
        with context.wrap_socket(connection, server_hostname=hostname) as secure:
            worker_progress('http')
            path = url.path or '/'
            if url.query:
                path += '?' + url.query
            authority = hostname if port == 443 else hostname + ':' + str(port)
            message = ('GET ' + path + ' HTTP/1.1\r\nHost: ' + authority + '\r\n'
                       'User-Agent: osgeo-sac-dns/' + VERSION + '\r\nConnection: close\r\n\r\n')
            secure.sendall(message.encode('ascii'))
            data = b''
            while b'\r\n\r\n' not in data and len(data) < 32768:
                block = secure.recv(4096)
                if not block:
                    break
                data += block
            first = data.split(b'\r\n', 1)[0].decode('ascii', errors='replace')
            match = re.match(r'HTTP/\d(?:\.\d)?\s+(\d{3})(?:\s|$)', first)
            if not match:
                return {'outcome': 'protocol_error', 'ip': peer, 'details': first[:200]}
            headers = {}
            for line in data.split(b'\r\n\r\n', 1)[0].decode('iso-8859-1').split('\r\n')[1:]:
                if ':' in line:
                    key, value = line.split(':', 1)
                    if key.lower() in ('content-type', 'server', 'location'):
                        headers[key.lower()] = value.strip()[:500]
            status = int(match.group(1))
            return {'outcome': 'http_response', 'ip': peer, 'http_status': status,
                    'cert_verified': True, 'tls_name': hostname, 'headers': headers,
                    'git_advertisement': status == 200 and 'application/x-git-upload-pack-advertisement' in headers.get('content-type', ''),
                    'connect_attempts': attempts, 'proxy_policy': 'direct; environment proxies are deliberately not used'}
    finally:
        connection.close()


def worker_main(encoded):
    request = json.loads(encoded)
    try:
        result = worker_system(request) if request['kind'] == 'system' else worker_https(request)
    except socket.gaierror as error:
        result = {'outcome': 'dns_error', 'details': str(error)}
    except ssl.SSLError as error:
        result = {'outcome': 'tls_error', 'details': str(error)}
    except (socket.timeout, TimeoutError) as error:
        result = {'outcome': 'io_timeout', 'details': str(error)}
    except OSError as error:
        result = {'outcome': 'io_error', 'details': str(error)}
    except (ValueError, UnicodeError) as error:
        result = {'outcome': 'tool_error', 'details': str(error)}
    print(json.dumps(result), flush=True)
    return 0


def application_probe(kind, name=TARGET, mode='normal', pin=None, timeout=12, script=None, url=None):
    started = time.monotonic()
    request = {'kind': kind, 'name': name, 'ip': pin if mode == 'pinned' else None}
    if url:
        request['url'] = url
    command = [sys.executable, str(script or Path(__file__).resolve()), '--worker', json.dumps(request)]
    raw = run_command(command, timeout=timeout)
    result, phase = {}, 'startup'
    for line in raw['output'].splitlines():
        try:
            value = json.loads(line)
            if 'worker_phase' in value:
                phase = value['worker_phase']
            elif 'outcome' in value:
                result = value
        except (ValueError, TypeError):
            continue
    if raw['timeout']:
        outcome = {'startup': 'tool_error', 'resolve': 'dns_error', 'connect': 'connect_timeout', 'tls': 'tls_error'}.get(phase, 'io_timeout')
        result = {'outcome': outcome, 'details': 'Hard deadline during ' + phase, 'deadline_expired': True}
    elif not result:
        result = {'outcome': 'tool_error', 'details': raw['output'][-500:]}
    elif result.get('outcome') == 'io_timeout' and phase == 'tls':
        result['outcome'] = 'tls_error'
    result.update(kind=kind, name=name, mode=mode, last_phase=phase,
                  duration_ms=round((time.monotonic() - started) * 1000, 3))
    return result


def classify_git(text, returncode, timed_out=False):
    lower = text.lower()
    if 'could not resolve proxy' in lower or "couldn't resolve proxy" in lower:
        return 'proxy_dns_error'
    if 'could not resolve host' in lower or "couldn't resolve host" in lower or 'timeout while contacting dns servers' in lower:
        return 'dns_error'
    if timed_out or returncode in (124, 137):
        return 'timeout'
    if returncode == 0 and re.search(r'^[0-9a-f]{40,64}\s+HEAD\s*$', text, re.M):
        return 'success'
    if any(value in lower for value in ('certificate', 'ssl peer', 'ssl_connect', 'tls handshake')):
        return 'tls_error'
    if any(value in lower for value in ('authentication failed', 'could not read username', 'error: 401', 'error: 403')):
        return 'auth_error'
    if any(value in lower for value in ('failed to connect', 'connection refused', 'network is unreachable', 'no route to host')):
        return 'connect_error'
    if 'requested url returned error' in lower:
        return 'http_error'
    return 'other_error'


def git_probe(mode, pin, out):
    command = ['git', '-c', 'credential.helper=', '-c', 'http.curloptResolve=',
               '-c', 'http.sslVerify=true']
    if mode == 'pinned':
        address = '[' + pin + ']' if ':' in pin else pin
        command += ['-c', 'http.curloptResolve=' + TARGET + ':443:' + address]
    command += ['ls-remote', GIT_URL, 'HEAD']
    environment = os.environ.copy()
    environment['GIT_TERMINAL_PROMPT'] = '0'
    started = time.monotonic()
    result = run_command(command, timeout=35, cwd=out, env=environment)
    return {'kind': 'git', 'name': TARGET, 'mode': mode, 'ip': pin if mode == 'pinned' else None,
            'outcome': classify_git(result['output'], result['returncode'], result['timeout']),
            'returncode': result['returncode'], 'details': result['output'][-4000:],
            'duration_ms': round((time.monotonic() - started) * 1000, 3), 'runtime': 'current Python environment'}


def nameservers(text):
    result = []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[0] == 'nameserver':
            try:
                value = str(ipaddress.ip_address(fields[1]))
                if value not in result:
                    result.append(value)
            except ValueError:
                pass
    return result


def inventory(args):
    resolv = read_text('/etc/resolv.conf')
    hosts = read_text('/etc/hosts')
    current = nameservers(resolv)
    upstream, candidates, inaccessible = list(args.upstream), list(args.compare_resolver), []
    for line in resolv.splitlines():
        match = re.match(r'#\s*ExtServers:\s*\[(.*?)\]', line)
        if match:
            for value in match.group(1).split():
                value = value.strip(',')
                from_host = value.startswith('host(') and value.endswith(')')
                value = value[5:-1] if from_host else value
                try:
                    ip = ipaddress.ip_address(value)
                except ValueError:
                    continue
                if from_host and ip.is_loopback:
                    inaccessible.append(str(ip))
                elif from_host:
                    candidates.append(str(ip))
                else:
                    upstream.append(str(ip))
    # Resolved's file is an upstream source for a local resolved stub. Else it is
    # only a comparison candidate; it need not be Docker's actual forwarding path.
    resolved = nameservers(read_text('/run/systemd/resolve/resolv.conf'))
    (upstream if any(x in ('127.0.0.53', '127.0.0.54') for x in current) else candidates).extend(resolved)
    ci_names = ('CI', 'CI_AGENT_ID', 'CI_AGENT_LABELS', 'CI_SYSTEM_VERSION', 'CI_PIPELINE_NUMBER',
                'CI_PIPELINE_URL', 'CI_PIPELINE_STATUS', 'CI_WORKFLOW_NAME', 'CI_WORKFLOW_NUMBER',
                'CI_STEP_NUMBER', 'CI_COMMIT_SHA', 'CI_REPO', 'CI_PIPELINE_EVENT', 'SAC_RUNNER', 'SAC_RUN')
    metadata = {'version': VERSION, 'started_utc': utc_now(), 'target': TARGET, 'alias': ALIAS,
                'hostname': socket.gethostname(), 'kernel': platform.release(),
                'python': sys.version.split()[0], 'libc': list(platform.libc_ver()),
                'os_release': read_text('/etc/os-release'), 'resolv_conf': resolv,
                'nsswitch_conf': read_text('/etc/nsswitch.conf'),
                'configured_resolvers': current, 'upstream_resolvers': list(dict.fromkeys(upstream)),
                'compare_resolvers': list(dict.fromkeys(candidates)),
                'host_namespace_loopback_upstreams_not_probed': inaccessible,
                'hosts_override': [line for line in hosts.splitlines() if not line.lstrip().startswith('#') and any(name in line.split()[1:] for name in (TARGET, ALIAS))],
                'ci': bool(args.ci or args.prepare_ci or os.environ.get('CI')),
                'ci_environment': {name: os.environ[name] for name in ci_names if name in os.environ},
                'phase': 'ci_prepare' if args.prepare_ci else 'direct',
                'proxy_names': [name for name in ('HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY', 'http_proxy', 'https_proxy', 'all_proxy') if os.environ.get(name)],
                'git_available': bool(shutil.which('git')), 'git_test_enabled': False,
                'notes': [], 'requested_seconds': args.seconds, 'requested_rounds': args.rounds}
    metadata['proxy_present'] = bool(metadata['proxy_names'])
    commands = [('git_version', ['git', '--version']), ('curl_version', ['curl', '-V']),
                          ('ip_routes', ['ip', 'route', 'show']), ('ip6_routes', ['ip', '-6', 'route', 'show']),
                          ('resolved_status', ['resolvectl', 'status']), ('clock_status', ['timedatectl', 'show', '-p', 'NTPSynchronized'])]
    if getattr(args, 'observer_mode', False):
        commands = commands[:2]
    for name, command in commands:
        if shutil.which(command[0]):
            metadata[name] = run_command(command, timeout=1 if getattr(args, 'observer_mode', False) else 3)['output'][:8000]
    if metadata['git_available'] and not getattr(args, 'observer_mode', False):
        effective = run_command(['git', 'ls-remote', '--get-url', GIT_URL], timeout=4)
        try:
            parsed = urllib.parse.urlsplit(effective['output'].strip())
            metadata['git_effective_hostname'] = parsed.hostname
            valid_url = parsed.scheme == 'https' and parsed.hostname == TARGET and parsed.port in (None, 443)
        except ValueError:
            metadata['git_effective_hostname'], valid_url = None, False
        if effective['returncode'] == 0 and valid_url:
            metadata['git_test_enabled'] = not args.skip_git and not args.prepare_ci
        else:
            metadata['notes'].append('Git URL is rewritten or could not be checked. Git comparisons are skipped to avoid measuring another server.')
        proxy = run_command(['git', 'config', '--get-urlmatch', 'http.proxy', GIT_URL], timeout=3)
        metadata['proxy_present'] = metadata['proxy_present'] or (proxy['returncode'] == 0 and bool(proxy['output'].strip()))
    if args.prepare_ci:
        metadata['notes'].append('Python DNS/HTTPS checks use the build image. A subsequent step tests Git in the original clone-plugin image.')
    elif not metadata['git_available']:
        metadata['notes'].append('Git is absent. Native DNS and HTTPS still run; the Git/libcurl path was not tested.')
    if getattr(args, 'observer_mode', False):
        metadata['incident'] = args.incident
        metadata['phase'] = 'incident_followup'
        metadata['observer_mode'] = True
        metadata['observer_image'] = os.environ.get('SAC_DNS_BUILD_IMAGE', 'not recorded')
        metadata['notes'].append('The original clone log is the Git evidence. Active follow-ups use native DNS and verified HTTPS in this observer container; they do not rerun or alter the original clone.')
    if inaccessible:
        metadata['notes'].append('Docker forwards to loopback in a different host namespace: ' + ', '.join(inaccessible) + '. This container cannot probe that loopback directly.')
    if not current:
        metadata['notes'].append('No literal nameservers were found in /etc/resolv.conf; DNS wire coverage is incomplete.')
    metadata['network_namespace'] = ''
    try:
        metadata['network_namespace'] = os.readlink('/proc/self/ns/net')
    except OSError:
        pass
    return metadata


def sample_counters():
    return {name: read_text(path) for name, path in {
        'udp_and_ip': '/proc/net/snmp', 'netstat': '/proc/net/netstat',
        'conntrack_count': '/proc/sys/net/netfilter/nf_conntrack_count',
        'conntrack_max': '/proc/sys/net/netfilter/nf_conntrack_max',
        'cpu_pressure': '/proc/pressure/cpu', 'memory_pressure': '/proc/pressure/memory'}.items()}


def git_script(pin, seconds=120, rounds=40):
    """Only Git runs through POSIX sh in the Alpine plugin, which has no Python."""
    address = '[' + pin + ']' if pin and ':' in pin else pin
    text = '''#!/bin/sh
set -u
out=sac-dns-results/git-runtime
mkdir -p "$out"
printf '%s\\n' "${SAC_DNS_CLONE_IMAGE:-unknown clone-plugin image}" > "$out/image.txt"
cat /etc/os-release > "$out/os-release.txt" 2>/dev/null || :
cat /etc/resolv.conf > "$out/resolv.conf" 2>/dev/null || :
cat /etc/hosts > "$out/hosts.txt" 2>/dev/null || :
git --version > "$out/git-version.txt" 2>&1 || :
curl -V > "$out/curl-version.txt" 2>&1 || :
ldd "$(git --exec-path)/git-remote-https" > "$out/git-libraries.txt" 2>&1 || :
for n in HTTP_PROXY HTTPS_PROXY ALL_PROXY http_proxy https_proxy all_proxy; do
  if printenv "$n" >/dev/null 2>&1; then printf '%s\\n' "$n" >> "$out/proxy-names.txt"; fi
done
if git config --get-urlmatch http.proxy __GIT_URL__ >/dev/null 2>&1; then printf 'Git proxy setting exists\\n' >> "$out/proxy-names.txt"; fi
if ! command -v timeout >/dev/null 2>&1 || ! command -v git >/dev/null 2>&1; then
  printf 'Git or timeout missing in clone image\\n' > "$out/skipped.txt"
  exit 0
fi
git ls-remote --get-url __GIT_URL__ > "$out/effective-url.txt" 2>&1
case "$(cat "$out/effective-url.txt")" in
  https://gitea.osgeo.org/*) ;;
  *) printf 'Git URL rewritten away from Gitea; test skipped\\n' > "$out/skipped.txt"; exit 0 ;;
esac
pin=__PIN__
one() {
  mode=$1
  number=$2
  date -u +%Y-%m-%dT%H:%M:%SZ > "$out/$mode-$number.start"
  if [ "$mode" = pinned ]; then
    timeout -k 2s 35s env GIT_TERMINAL_PROMPT=0 git -c credential.helper= -c http.curloptResolve= -c http.sslVerify=true -c "http.curloptResolve=gitea.osgeo.org:443:$pin" ls-remote __GIT_URL__ HEAD > "$out/$mode-$number.txt" 2>&1
  else
    timeout -k 2s 35s env GIT_TERMINAL_PROMPT=0 git -c credential.helper= -c http.curloptResolve= -c http.sslVerify=true ls-remote __GIT_URL__ HEAD > "$out/$mode-$number.txt" 2>&1
  fi
  code=$?
  printf '%s\\n' "$code" > "$out/$mode-$number.exit"
  date -u +%Y-%m-%dT%H:%M:%SZ > "$out/$mode-$number.end"
  printf 'Git %s attempt %s: exit %s\\n' "$mode" "$number" "$code"
}
until_time=$(( $(date +%s) + __SECONDS__ ))
i=1
while [ "$i" -le __ROUNDS__ ] && [ "$(date +%s)" -lt "$until_time" ]; do
  one normal "$i" &
  normal_pid=$!
  if [ -n "$pin" ]; then
    one pinned "$i" &
    pinned_pid=$!
    wait "$pinned_pid" || :
  fi
  wait "$normal_pid" || :
  i=$(( i + 1 ))
  sleep 1
done
printf 'complete\\n' > "$out/completed.txt"
exit 0
'''
    return text.replace('__GIT_URL__', shlex.quote(GIT_URL)).replace('__PIN__', shlex.quote(address or '')).replace('__SECONDS__', str(seconds)).replace('__ROUNDS__', str(rounds))


def import_git_results(out, meta, records):
    meta.pop('clone_git_missing', None)
    meta.pop('clone_git_partial', None)
    root = out / 'git-runtime'
    if not root.is_dir():
        meta['notes'].append('Original clone-image Git step produced no files. It may not have started; inspect image-pull/step errors in Woodpecker.')
        meta['clone_git_missing'] = True
        return
    meta['clone_runtime'] = {name: read_text(root / filename) for name, filename in {
        'os_release': 'os-release.txt', 'git_version': 'git-version.txt', 'curl_version': 'curl-version.txt',
        'git_libraries': 'git-libraries.txt', 'resolv_conf': 'resolv.conf', 'hosts': 'hosts.txt',
        'proxy_names': 'proxy-names.txt', 'skipped': 'skipped.txt', 'image': 'image.txt'}.items()}
    meta['clone_resolver_difference'] = nameservers(meta['clone_runtime']['resolv_conf']) != meta['configured_resolvers']
    meta['proxy_present'] = meta['proxy_present'] or bool(meta['clone_runtime']['proxy_names'])
    meta['git_available'] = bool(meta['clone_runtime']['git_version'])
    if meta['clone_runtime']['skipped']:
        meta['notes'].append(meta['clone_runtime']['skipped'].strip())
    if not (root / 'completed.txt').exists():
        meta['clone_git_partial'] = True
        meta['notes'].append('Clone-image Git phase did not reach its completion marker; treat its sample as partial.')
    else:
        meta.pop('clone_git_partial', None)
    number = max([record.get('id', 0) for record in records] or [0])
    for path in sorted(root.glob('*.exit')):
        match = re.fullmatch(r'(normal|pinned)-(\d+)\.exit', path.name)
        if not match:
            continue
        mode, repetition = match.groups()
        stem = path.with_suffix('')
        try:
            code = int(read_text(path).strip())
        except ValueError:
            continue
        text = read_text(str(stem) + '.txt', limit=8000)
        number += 1
        records.append({'kind': 'git', 'name': TARGET, 'mode': mode, 'round': int(repetition),
                        'phase': 'clone_git', 'id': number, 'returncode': code,
                        'started_utc': read_text(str(stem) + '.start').strip(),
                        'finished_utc': read_text(str(stem) + '.end').strip(),
                        'outcome': classify_git(text, code), 'details': text[-4000:],
                        'runtime': meta['clone_runtime']['image'].strip() or 'clone-plugin image (tag not recorded)', 'raw_file': str(Path('git-runtime') / (stem.name + '.txt'))})
    meta['git_test_enabled'] = any(record['kind'] == 'git' for record in records)
    if not meta['git_test_enabled']:
        meta['clone_git_missing'] = True
    elif not any(record['kind'] == 'git' and record.get('phase') == 'clone_git' and record.get('mode') == 'normal' for record in records):
        meta['clone_git_partial'] = True
        meta['notes'].append('No normal Git attempt completed in the clone image; pinned-only results cannot establish application recovery.')


def coverage(records):
    groups = {}
    for record in records:
        key = '|'.join(str(record.get(field, '')) for field in ('kind', 'phase', 'resolver', 'name', 'qtype', 'mode'))
        group = groups.setdefault(key, {})
        outcome = record['outcome'] + (':' + str(record.get('rcode')) if record['outcome'] == 'dns_error' and record['kind'] == 'dns' else '')
        group[outcome] = group.get(outcome, 0) + 1
    return groups


def render_report(meta, records, findings):
    lines = ['SAC #3666 DNS diagnosis', '=' * 32,
             'Environment: ' + meta['hostname'] + ' | ' + meta.get('phase', ''),
             'Agent: ' + str(meta.get('ci_environment', {}).get('CI_AGENT_ID', 'not available')),
             'Configured resolvers: ' + (', '.join(meta['configured_resolvers']) or 'not found'),
             'Completed probes: ' + str(len(records)), '']
    if meta.get('incident'):
        incident = meta['incident']
        if incident.get('workflow_url') or incident.get('pipeline_url'):
            lines[6:6] = ['Original workflow: ' + str(incident.get('workflow_url') or incident['pipeline_url'])]
    for index, finding in enumerate(findings, 1):
        lines += [str(index) + '. [' + finding['confidence'].upper() + '] ' + finding['title']]
        for value in finding.get('evidence', []):
            lines.append('   Evidence: ' + value)
        for value in finding.get('fix', []):
            lines.append('   Fix: ' + value)
        for value in finding.get('verify', []):
            lines.append('   Verify: ' + value)
        for value in finding.get('limitations', []):
            lines.append('   Limit: ' + value)
        lines.append('')
    if meta.get('notes'):
        lines += ['Coverage notes:'] + ['- ' + note for note in meta['notes']] + ['']
    lines += ['Follow-up Git counts:' if meta.get('incident') else 'Git counts:']
    for mode in ('normal', 'pinned'):
        counts = collections.Counter(record['outcome'] for record in records if record['kind'] == 'git' and record.get('mode') == mode)
        lines.append('- ' + mode + ': ' + (', '.join(str(count) + ' ' + kind for kind, count in sorted(counts.items())) or 'not tested'))
    lines += ['', 'No system settings were changed. Successful probes do not prove an intermittent fault has recovered.',
              'Python HTTPS is direct and verifies the certificate for gitea.osgeo.org; existing Git proxies may follow another path.',
              'DNS checks warm caches. Re-run on fresh workflows at the normal workflow concurrency to validate a repair.', '']
    return '\n'.join(lines)


def result_exit_code(meta, records, findings):
    if meta.get('interrupted'):
        return 130
    def unexpected(record):
        kind, outcome = record['kind'], record['outcome']
        if outcome in ('tool_error', 'skipped'):
            return False
        if kind == 'dns':
            if record.get('resolver') not in set(meta.get('configured_resolvers', []) + meta.get('upstream_resolvers', [])):
                return False  # A comparison-only path failure is not a production-path failure.
            if record.get('name', '').rstrip('.').endswith('.invalid'):
                return outcome == 'address_answer'
            if record.get('name', '').rstrip('.') not in (TARGET, ALIAS):
                return False
            if outcome == 'truncated':
                return False  # Report separately; TCP comparison determines fallback failure.
            if record.get('qtype') == 'AAAA' and outcome in ('nodata', 'cname_only') and record.get('rcode') == 'NOERROR':
                return False
            return outcome != 'address_answer'
        if kind == 'system':
            return outcome != 'success'
        if kind == 'https':
            return outcome != 'http_response' or int(record.get('http_status') or 0) >= 400
        if kind == 'git':
            return outcome != 'success'
        return False
    if any(unexpected(record) for record in records):
        return 1
    if meta.get('collector_error') or meta.get('clone_git_missing') or meta.get('clone_git_partial') or not records or any(record['outcome'] == 'tool_error' for record in records):
        return 2
    if not any(record['kind'] in ('https', 'git') for record in records):
        return 2
    if not meta.get('configured_resolvers') or not any(record['kind'] == 'dns' for record in records):
        return 2
    return 0


def save_report(out, meta, records, ci=False, emit=True):
    meta['finished_utc'] = utc_now()
    meta['coverage'] = coverage(records)
    findings = diagnose(meta, records)
    if meta.get('observer_skipped_probes'):
        findings = []
    if meta.get('incident'):
        findings = apply_incident(meta, records, findings)
        meta['incident_fingerprints'] = incident_fingerprints(meta)
    report = {'schema': 2, 'meta': meta, 'records': records, 'findings': findings}
    text = render_report(meta, records, findings)
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    (out / 'diagnosis.txt').write_text(text, encoding='utf-8')
    if emit:
        print('\n' + text, flush=True)
        print('Full evidence: ' + str(out / 'report.json'), flush=True)
    if ci:
        # Keep a recoverable report in the CI log; the workspace is ephemeral.
        encoded = base64.b64encode(zlib.compress(json.dumps(report, separators=(',', ':')).encode(), 9)).decode()
        print('SAC_DNS_REPORT_BEGIN')
        for index in range(0, len(encoded), 160):
            print('SAC_DNS_DATA ' + encoded[index:index + 160])
        print('SAC_DNS_REPORT_END', flush=True)
    return result_exit_code(meta, records, findings)


def run_diagnosis(args):
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%dT%H%M%SZ')
    out = Path(args.out or ('sac-dns-' + stamp + '-' + str(os.getpid()))).resolve()
    out.mkdir(parents=True, exist_ok=False)
    meta = inventory(args)
    meta['before_counters'] = sample_counters()
    meta['pin_ip'], meta['pin_source'] = args.ip, 'operator --ip' if args.ip else None
    records = []
    lock = threading.Lock()
    stop = threading.Event()
    old_handlers = {}
    def interrupted(signum, frame):
        stop.set()
        raise KeyboardInterrupt
    if threading.current_thread() is threading.main_thread():
        for signum in (signal.SIGINT, signal.SIGTERM):
            old_handlers[signum] = signal.getsignal(signum)
            signal.signal(signum, interrupted)
    sequence = [0]
    print('SAC #3666 | ' + meta['hostname'] + ' | Python standard library, no installation required', flush=True)
    print('Testing this network namespace for up to ' + str(args.seconds) + ' seconds; diagnosis follows.', flush=True)
    print('Resolvers: ' + ', '.join(meta['configured_resolvers'] + meta['upstream_resolvers'] + meta['compare_resolvers']), flush=True)
    deadline = time.monotonic() + args.seconds
    dns_deadline = [deadline]
    all_resolvers = list(dict.fromkeys(meta['configured_resolvers'] + meta['upstream_resolvers'] + meta['compare_resolvers']))[:8]
    negative = 'sac3666-' + secrets.token_hex(5) + '.invalid'
    meta['negative_control'] = negative

    def record_result(value, repetition, began):
        if value is None:
            return
        with lock:
            sequence[0] += 1
            value.update(id=sequence[0], round=repetition, phase=meta['phase'])
            value.setdefault('started_utc', began)
            value['finished_utc'] = utc_now()
            records.append(value)
            with (out / 'results.jsonl').open('a', encoding='utf-8') as stream:
                stream.write(json.dumps(value) + '\n')

    def task(function, repetition, *values, **kwargs):
        if stop.is_set() or time.monotonic() >= deadline:
            return None
        if function is dns_probe and time.monotonic() >= dns_deadline[0]:
            return None
        began = utc_now()
        result = function(*values, **kwargs)
        if function is dns_probe:
            result['kind'] = 'dns'
        record_result(result, repetition, began)
        return result

    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=getattr(args, 'workers', 6)) as pool:
            for repetition in range(1, args.rounds + 1):
                if stop.is_set() or time.monotonic() >= deadline:
                    break
                jobs = []
                app_timeout = 6 if getattr(args, 'observer_mode', False) else 12
                if getattr(args, 'observer_mode', False):
                    # Reserve part of the bounded window for HTTPS even when
                    # every DNS endpoint times out; queued wire tests are skipped.
                    dns_deadline[0] = min(deadline - 3, time.monotonic() + max(2, args.seconds * .45))
                jobs.append(pool.submit(task, application_probe, repetition, 'system', timeout=min(10, app_timeout)))
                questions = [(TARGET, 'A'), (ALIAS, 'A'), (CONTROL, 'A'), (TARGET, 'AAAA'), (negative, 'A')]
                for name, qtype in questions:
                    for mode in ('udp', 'tcp', 'noedns'):
                        for resolver in all_resolvers:
                            jobs.append(pool.submit(task, dns_probe, repetition, resolver, name, qtype, mode, args.timeout))
                if any(record.get('rcode') == 'SERVFAIL' and record.get('name', '').rstrip('.') == TARGET for record in records):
                    for resolver in all_resolvers:
                        jobs.append(pool.submit(task, dns_probe, repetition, resolver, TARGET, 'A', 'cd', args.timeout))
                completed = [job.result() for job in jobs]
                if not meta['pin_ip']:
                    for record in completed:
                        if record and record.get('addresses') and record.get('name', '').rstrip('.') in (TARGET, ALIAS) and record['outcome'] in ('address_answer', 'success'):
                            # Prefer IPv4 to keep this comparison independent of IPv6 routing.
                            values = [value for value in record['addresses'] if ipaddress.ip_address(value).version == 4]
                            if values:
                                meta['pin_ip'] = values[0]
                                meta['pin_source'] = {'record': record['id'], 'kind': record['kind'], 'resolver': record.get('resolver'), 'name': record.get('name')}
                                break
                tests = [pool.submit(task, application_probe, repetition, 'https', mode='normal', timeout=app_timeout)]
                if meta['pin_ip']:
                    tests.append(pool.submit(task, application_probe, repetition, 'https', mode='pinned', pin=meta['pin_ip'], timeout=app_timeout))
                if meta['git_test_enabled']:
                    tests.append(pool.submit(task, git_probe, repetition, 'normal', meta['pin_ip'], out))
                    if meta['pin_ip']:
                        tests.append(pool.submit(task, git_probe, repetition, 'pinned', meta['pin_ip'], out))
                for future in tests:
                    future.result()
                if repetition % 5 == 0:
                    print('Completed round ' + str(repetition) + ': ' + str(len(records)) + ' probes.', flush=True)
                if time.monotonic() < deadline:
                    time.sleep(min(.5, max(0, deadline - time.monotonic())))
    except KeyboardInterrupt:
        stop.set()
        meta['interrupted'] = True
        print('Interrupted; explaining completed evidence.', flush=True)
    except Exception as error:
        stop.set()
        meta['collector_error'] = type(error).__name__ + ': ' + str(error)
        meta['notes'].append('Collector error: ' + meta['collector_error'])
    finally:
        for signum, handler in old_handlers.items():
            signal.signal(signum, handler)
    meta['after_counters'] = sample_counters()
    if not meta['pin_ip']:
        meta['notes'].append('No destination IPv4 was obtained. Pinned tests were skipped; supply --ip with a separately verified current Gitea address for this comparison.')
    if args.prepare_ci:
        (out / 'sac_dns_debug.py').write_text(Path(__file__).read_text(), encoding='utf-8')
        (out / 'git-probe.sh').write_text(git_script(meta['pin_ip'], seconds=args.seconds, rounds=args.rounds), encoding='utf-8')
        save_report(out, meta, records, emit=False)
        print('Native DNS/HTTPS results saved. Next step tests the actual clone-plugin Git runtime; final diagnosis will follow.', flush=True)
        return 2 if meta.get('collector_error') else 0
    return save_report(out, meta, records, ci=args.ci)


def print_clone_steps(incident):
    """One line per original clone step, so even a healthy clone leaves evidence in the log."""
    print('Original clone steps (' + str(incident.get('source_status')) + ' via ' + str(incident.get('source')) + '):', flush=True)
    for step in incident.get('steps') or []:
        seconds = ''
        try:
            seconds = ' ' + str(int(step['finished']) - int(step['started'])) + 's'
        except (KeyError, TypeError, ValueError):
            pass
        print('  ' + str(step.get('name')) + ': state=' + str(step.get('state')) + ' exit=' + str(step.get('exit_code')) +
              seconds + ' log=' + str(step.get('log_status')) + ' error_events=' + str(len(step.get('events') or [])) +
              (' kind=' + str(step['kind']) if step.get('kind') not in (None, 'none') else ''), flush=True)
    for item in (incident.get('errors') or [])[:4]:
        print('  note: ' + (str(item.get('operation', '')) + ': ' + str(item.get('message', item)) if isinstance(item, dict) else str(item))[:300], flush=True)


def baseline_probe(marker):
    """Query every known resolver once on a healthy clone.

    Without this, resolver reachability is measured only after a failure, so a
    resolver that never answers looks like a cause of the failure.
    """
    try:
        meta = inventory(argparse.Namespace(upstream=[], compare_resolver=[], observer_mode=True, ci=True,
                                            incident=None, prepare_ci=False, rounds=0,
                                            seconds=0, skip_git=True))
        resolvers = list(dict.fromkeys(meta['configured_resolvers'] + meta['upstream_resolvers'] +
                                       meta['compare_resolvers']))
        results = {r: dns_probe(r, TARGET, 'A', 'udp', 2)['outcome'] for r in resolvers[:6]}
    except Exception as error:  # the observer must never fail the workflow
        results = {'error': str(error)[:200]}
    print('SAC_DNS_BASELINE ' + json.dumps({'agent': marker.get('agent'), 'resolvers': results},
                                           separators=(',', ':')), flush=True)


def observe_ci(args):
    """Observe the actual clone before deciding whether active probes are useful."""
    command = [sys.executable, str(Path(__file__).resolve()), '--incident-worker']
    fetched = run_command(command, timeout=16)
    try:
        json_lines = [line for line in fetched['output'].splitlines() if line.startswith('{')]
        incident = json.loads(json_lines[-1]) if fetched['returncode'] == 0 and json_lines else None
    except ValueError:
        incident = None
    if not isinstance(incident, dict):
        incident = {'source': 'woodpecker_api', 'source_status': 'unavailable',
                    'incident_found': None, 'kind': 'unknown', 'exit_code': None,
                    'context': {'workflow_status': os.environ.get('CI_PIPELINE_STATUS', '')},
                    'errors': ['Original log lookup exceeded its 16-second deadline.' if fetched['timeout'] else 'Original log lookup failed: ' + fetched['output'][-500:]],
                    'pipeline_url': os.environ.get('CI_PIPELINE_URL', '')}
    ci_names = ('CI_AGENT_ID', 'CI_AGENT_LABELS', 'CI_PIPELINE_NUMBER', 'CI_PIPELINE_URL',
                'CI_PIPELINE_STATUS', 'CI_WORKFLOW_NUMBER', 'CI_WORKFLOW_NAME', 'CI_COMMIT_SHA')
    meta = {'version': VERSION, 'hostname': socket.gethostname(), 'phase': 'ci_observer',
            'target': TARGET, 'alias': ALIAS, 'ci': True, 'incident': incident,
            'ci_environment': {name: os.environ[name] for name in ci_names if name in os.environ},
            'configured_resolvers': nameservers(read_text('/etc/resolv.conf')),
            'upstream_resolvers': [], 'compare_resolvers': [], 'git_available': False,
            'notes': [], 'observer_skipped_probes': True, 'kernel': platform.release()}
    policy = incident_policy(meta)
    fingerprints = incident_fingerprints(meta)
    print_clone_steps(incident)
    marker = {'agent': (incident.get('context') or {}).get('agent_id', os.environ.get('CI_AGENT_ID')),
              'workflow': os.environ.get('CI_WORKFLOW_NUMBER'),
              'pipeline': os.environ.get('CI_PIPELINE_URL'),
              'kind': policy['kind'], 'recovered': policy['recovered'],
              'original_exit': policy['original_exit_code'],
              'signature': fingerprints['incident_signature'], 'event': fingerprints['event_id']}
    if incident.get('incident_found') is False and incident.get('source_status') == 'ok':
        marker['clone_steps_checked'] = len(incident.get('steps', []))
        print('SAC_DNS_OK ' + json.dumps(marker, separators=(',', ':')), flush=True)
        baseline_probe(marker)
        return 0
    print(('SAC_DNS_INCIDENT ' if policy['observed_incident'] else 'SAC_DNS_OBSERVER_GAP ') +
          json.dumps(marker, separators=(',', ':')), flush=True)
    print(policy['reason'], flush=True)
    # Print original evidence before any probing so a cancelled diagnostic does
    # not hide the failure that caused it to run.
    for finding in apply_incident(meta, [], []):
        if finding['id'] in ('original_incident', 'observer_coverage_gap', 'incident_context_unavailable'):
            print(finding['title'], flush=True)
            for line in finding.get('evidence', []):
                print('  Evidence: ' + str(line), flush=True)
    if not policy['run_extended']:
        if incident.get('source_status') == 'not_ci':
            print('No current Woodpecker workflow could be selected: ' + str(incident.get('reason', '')), flush=True)
            return 0
        out = Path(args.out or ('sac-observer-' + str(os.getpid()))).resolve()
        out.mkdir(parents=True, exist_ok=False)
        meta['notes'].append('Active probes intentionally skipped: ' + policy['reason'])
        save_report(out, meta, [], ci=True)
        return 0
    args.observer_mode = True
    args.incident = incident
    args.ci = True
    args.prepare_ci = False
    args.skip_git = True
    args.workers = min(args.workers, 2)
    args.seconds = min(args.seconds, 20)
    args.rounds = min(args.rounds, 2)
    args.timeout = min(args.timeout, 2)
    code = run_diagnosis(args)
    # This is an observation hook. The YAML also declares failure:ignore so
    # failed observation/startup cannot change a successful build's result.
    return code if code in (2, 130) else 0


def load_report(path):
    path = Path(path)
    if path.is_dir():
        path = path / 'report.json'
    text = path.read_text(encoding='utf-8', errors='replace')
    try:
        report = json.loads(text)
    except ValueError:
        report = None
    if not isinstance(report, dict) or report.get('schema') != 2:
        blocks = re.findall(r'SAC_DNS_REPORT_BEGIN(.*?)SAC_DNS_REPORT_END', text, flags=re.S)
        if len(blocks) != 1:
            raise ValueError('Expected exactly one complete report block in ' + str(path) + '; use the log from one diagnostic workflow')
        chunks = re.findall(r'SAC_DNS_DATA ([A-Za-z0-9+/=]+)', blocks[0])
        if not chunks:
            raise ValueError('No report JSON or SAC_DNS_DATA block found in ' + str(path))
        report = json.loads(zlib.decompress(base64.b64decode(''.join(chunks))))
    if report.get('schema') != 2:
        raise ValueError('Unsupported diagnostic report schema')
    return report


def compare_reports(paths):
    reports = [load_report(path) for path in paths]
    print('SAC #3666 comparison\n' + '=' * 32)
    fields = ('configured_resolvers', 'upstream_resolvers', 'compare_resolvers', 'hosts_override',
              'kernel', 'os_release', 'libc', 'git_version', 'curl_version', 'proxy_present',
              'clone_resolver_difference', 'clone_runtime.image', 'clone_runtime.git_version',
              'clone_runtime.curl_version', 'clone_runtime.git_libraries', 'clone_runtime.resolv_conf')
    def field_value(metadata, field):
        value = metadata
        for part in field.split('.'):
            value = value.get(part) if isinstance(value, dict) else None
        return value
    for field in fields:
        values = [field_value(report['meta'], field) for report in reports]
        if any(value != values[0] for value in values[1:]):
            print('\nDIFFERENCE: ' + field)
            for path, value in zip(paths, values):
                rendered = json.dumps(value, ensure_ascii=True) if not isinstance(value, str) else value.strip()
                print('  ' + str(path) + ': ' + rendered[:1500])
    for path, report in zip(paths, reports):
        print('\nRESULT: ' + str(path))
        findings = [] if report['meta'].get('observer_skipped_probes') else diagnose(report['meta'], report['records'])
        if report['meta'].get('incident'):
            findings = apply_incident(report['meta'], report['records'], findings)
        for finding in findings:
            print('  ' + finding['title'])
            for instruction in finding.get('fix', []):
                print('  Fix: ' + instruction)
    print('\nA configuration difference is a testable lead, not proof of the cause. Change one implicated component, then rerun on fresh workflows at normal concurrency.')
    return 0


def builtin_self_test():
    ident = 17
    name, question = _dns_wire_name(TARGET)
    header = struct.pack('!6H', ident, 0x8180, 1, 1, 0, 0)
    packet = header + question + struct.pack('!HH', 1, 1) + b'\xc0\x0c' + struct.pack('!HHIH', 1, 1, 30, 4) + socket.inet_aton('192.0.2.1')
    assert _dns_parse_response(packet, ident, name, 1)['addresses'] == ['192.0.2.1']
    packet = struct.pack('!6H', ident, 0x8182, 1, 0, 0, 0) + question + struct.pack('!HH', 1, 1)
    assert _dns_parse_response(packet, ident, name, 1)['rcode'] == 'SERVFAIL'
    packet = struct.pack('!6H', ident, 0x8180, 1, 0, 0, 0) + question + struct.pack('!HH', 28, 1)
    assert _dns_parse_response(packet, ident, name, 28)['outcome'] == 'nodata'
    assert classify_git('Could not resolve host: gitea.osgeo.org', 128) == 'dns_error'
    assert classify_git('a' * 40 + '\tHEAD\n', 0) == 'success'
    assert nameservers('nameserver 127.0.0.11\nnameserver 192.0.2.53\n') == ['127.0.0.11', '192.0.2.53']
    workflow = emit_workflow(Path(__file__).read_text(), [])
    assert 'skip_clone: true' in workflow and 'plugin-git:2.11.0' in workflow
    assert '__PIN__' not in git_script('192.0.2.1')
    print('8 offline self-checks passed. Full transport, diagnosis and CI orchestration tests are separate development checks.')
    return 0


def _main():
    parser = argparse.ArgumentParser(description='Self-contained SAC #3666 DNS diagnosis. Python 3.9+ and its standard library are enough. Runs in the current host/container namespace; prints evidence, repair targets and verification steps. No settings are changed.')
    parser.add_argument('--seconds', type=int, default=90, help='Stop starting new probes after this many seconds (default 90); in-flight Git can take another 35 seconds.')
    parser.add_argument('--rounds', type=int, default=30, help='Maximum repeated rounds (default 30).')
    parser.add_argument('--timeout', type=float, default=2, help='Native DNS query timeout in seconds, default 2.')
    parser.add_argument('--workers', type=int, default=6, help='Concurrent probe workers, 1..8; CI observation limits this to two.')
    parser.add_argument('--upstream', action='append', default=[], metavar='IP', help='Confirmed upstream reachable in this namespace, repeatable.')
    parser.add_argument('--compare-resolver', action='append', default=[], metavar='IP', help='Comparison resolver, not asserted to be the actual upstream.')
    parser.add_argument('--ip', help='Separately verified Gitea IPv4 for a DNS-bypass comparison.')
    parser.add_argument('--out', help='New evidence directory; an existing directory is refused.')
    parser.add_argument('--skip-git', action='store_true', help='Run native DNS/system/HTTPS only.')
    parser.add_argument('--ci', action='store_true', help='Also emit a recoverable machine report in the CI log.')
    parser.add_argument('--observe-ci', action='store_true', help='Inspect this ordinary workflow\'s original clone logs; probe only captured network incidents, including recovered errors.')
    parser.add_argument('--incident-worker', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--prepare-ci', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--analyze', type=Path, help='Explain a saved result directory, including a following clone-plugin Git phase.')
    parser.add_argument('--compare', nargs='+', metavar='REPORT', help='Compare report directories, JSON files, or saved Woodpecker logs.')
    parser.add_argument('--emit-woodpecker', type=Path, metavar='YML', help='Generate a self-contained three-step Woodpecker workflow, without a repository clone.')
    parser.add_argument('--runner', action='append', default=[], help='Verified Woodpecker hostname label for workflow generation, repeatable; default one eligible agent.')
    parser.add_argument('--runs', type=int, default=1, help='Workflow repetitions per selected runner, 1..8; default 1.')
    parser.add_argument('--guarded', action='store_true', help='Require sac-dns=3666 labels/filters; agents must be configured to match first.')
    parser.add_argument('--self-test', action='store_true', help='Offline built-in smoke tests.')
    parser.add_argument('--worker', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if sys.version_info < (3, 9):
        parser.error('Python 3.9+ is required')
    if args.worker:
        return worker_main(args.worker)
    if args.incident_worker:
        print(json.dumps(fetch_current_incident()), flush=True)
        return 0
    if args.self_test:
        return builtin_self_test()
    if not 1 <= args.seconds <= 900 or not 1 <= args.rounds <= 200 or not .1 <= args.timeout <= 10 or not 1 <= args.runs <= 8 or not 1 <= args.workers <= 8:
        parser.error('seconds=1..900, rounds=1..200, timeout=0.1..10, runs=1..8, workers=1..8')
    try:
        for value in args.upstream + args.compare_resolver:
            ipaddress.ip_address(value)
        if args.ip:
            ipaddress.IPv4Address(args.ip)
    except ValueError as error:
        parser.error(str(error))
    if args.emit_woodpecker:
        workflow = emit_workflow(Path(__file__).read_text(), args.runner, seconds=args.seconds, guarded=args.guarded, runs=args.runs)
        args.emit_woodpecker.parent.mkdir(parents=True, exist_ok=True)
        with args.emit_woodpecker.open('x', encoding='utf-8') as stream:
            stream.write(workflow)
        print('Created ' + str(args.emit_woodpecker))
        print('Commit this workflow and ci/sac_dns_debug.py in the PR. It runs without cloning the repository.')
        if not args.runner:
            print('Selection: one eligible agent. Paused agents will NOT run this workflow. Supply verified --runner hostname labels to target affected and control agents.')
        if args.guarded:
            print('Guarded selection requires matching sac-dns=3666 agent labels/filters before scheduling is enabled.')
        return 0
    if args.compare:
        if len(args.compare) < 2:
            parser.error('--compare needs at least two reports')
        return compare_reports(args.compare)
    if args.analyze:
        out = args.analyze.resolve()
        report = load_report(out)
        meta, records = report['meta'], report['records']
        records = [record for record in records if record.get('phase') != 'clone_git']
        meta['phase'] = 'ci_final' if args.ci or meta.get('ci') else meta.get('phase', 'direct')
        if (out / 'git-runtime').exists() or (meta.get('ci') and not meta.get('incident')):
            import_git_results(out, meta, records)
        return save_report(out, meta, records, ci=args.ci)
    try:
        if args.observe_ci:
            return observe_ci(args)
        return run_diagnosis(args)
    except FileExistsError:
        parser.error('Output path already exists; use a new --out directory')
    except OSError as error:
        parser.error(str(error))


def main():
    if '--observe-ci' not in sys.argv[1:]:
        return _main()
    # CI observer contract: diagnostics never change a build's result. Whatever
    # happens (bad arguments, exceptions, a hung probe) the process exits 0.
    def expire():
        print('SAC_DNS_WATCHDOG: observer exceeded 150 seconds; abandoned.', flush=True)
        os._exit(0)
    watchdog = threading.Timer(150, expire)
    watchdog.daemon = True
    watchdog.start()
    try:
        code = _main()
        if code not in (0, None):
            print('SAC_DNS_OBSERVER exit status ' + str(code) + ' reported as 0 (observation only).', flush=True)
    except SystemExit as error:
        if error.code not in (0, None):
            print('SAC_DNS_OBSERVER stopped with ' + str(error.code) + ' (reported as 0).', flush=True)
    except BaseException:
        print('SAC_DNS_OBSERVER internal error (reported as 0):\n' + traceback.format_exc(), flush=True)
    finally:
        watchdog.cancel()
    return 0


if __name__ == '__main__':
    sys.exit(main())

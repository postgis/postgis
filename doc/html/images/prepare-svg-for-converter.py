#!/usr/bin/env python3
"""Extract and convert embedded raster data URIs in SVG files for PDF/PNG converters.

Rewrites (xlink:)?href="data:image/(png|gif|jpe?g|webp);base64,..." attributes
to relative, URI-escaped files in ASSET_DIR:
  - Still PNG/GIF/JPEG are extracted directly.
  - Still WebP is converted to PNG via ImageMagick, GraphicsMagick, webpmux+dwebp,
    dwebp, or Pillow (preserving offset/canvas for single-frame ANMF WebP).
  - Animated APNG is composited into a 2x2 storyboard PNG (4 evenly-spaced frames)
    using a pure-stdlib 16-bit RGBA APNG compositor.
  - Animated WebP is composited into a 2x2 storyboard PNG using Pillow, anim_dump,
    webpmux+dwebp, dwebp/gm/magick ANMF frame fallback, or ImageMagick.
"""

from array import array
import base64
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from urllib.parse import quote as uri_quote
import zlib


_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
_VALID_PNG_DEPTHS = {
    0: (1, 2, 4, 8, 16),
    2: (8, 16),
    3: (1, 2, 4, 8),
    4: (8, 16),
    6: (8, 16),
}
_PNG_BPP_MULT = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}

_DATA_URI_PATTERN = (
    rb"((?:xlink:)?href)=([\"'])"
    rb"data:image/(png|gif|jpe?g|webp);base64,([^\"']*)\2"
)
_IMAGE_TAG_RE = re.compile(rb"(<image\b[^>]*>)", re.DOTALL | re.IGNORECASE)
_DATA_URI_RE = re.compile(_DATA_URI_PATTERN, re.IGNORECASE)
_PAR_RE = re.compile(rb"\bpreserveAspectRatio\s*=\s*([\"'])[^\"']*\1")
_TAG_END_RE = re.compile(rb"(\s*/?>)$")
_NUMBERED_PNG_RE_CACHE = {}


def die(msg):
    sys.stderr.write(f"{msg}\n")
    sys.exit(1)


def read_file_raw(path):
    try:
        with open(path, "rb") as fh:
            return fh.read()
    except OSError as exc:
        die(f"Cannot read {path}: {exc}")


def write_file_raw(path, data):
    try:
        with open(path, "wb") as fh:
            fh.write(data)
    except OSError as exc:
        die(f"Cannot write {path}: {exc}")


def copy_file_raw(src, dst):
    try:
        shutil.copyfile(src, dst)
        return True
    except OSError:
        try:
            os.unlink(dst)
        except OSError:
            pass
        return False


def unlink_quiet(path):
    try:
        os.unlink(path)
    except OSError:
        pass


def xml_escape_attr(val):
    return (
        val.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
        .replace("'", "&apos;")
    )


def path_to_uri_ref(abs_path, base_dir):
    rel = os.path.relpath(abs_path, base_dir)
    if os.name == "nt":
        rel = rel.replace("\\", "/")
    # Percent-encode URI delimiters (e.g. '#', '?', '%', '&', spaces) on raw bytes
    # so paths in TMPDIR never turn into fragments or queries in SVG href attributes.
    return uri_quote(os.fsencode(rel), safe=b"A-Za-z0-9-._~/")


def run_quiet(cmd):
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        return proc.returncode == 0
    except OSError:
        return False


def find_magick_tool():
    for tool in ("magick", "convert"):
        if run_quiet([tool, "-version"]):
            return tool
    return None


def find_gm_tool():
    return "gm" if run_quiet(["gm", "version"]) else None


def non_empty_file(path):
    try:
        return os.path.isfile(path) and os.path.getsize(path) > 0
    except OSError:
        return False


def sort_numbered_png_frames(frames_dir, pattern):
    regex = _NUMBERED_PNG_RE_CACHE.get(pattern)
    if regex is None:
        regex = re.compile(pattern)
        _NUMBERED_PNG_RE_CACHE[pattern] = regex
    try:
        entries = os.listdir(frames_dir)
    except OSError:
        return []
    matched = [name for name in entries if regex.search(name)]

    def sort_key(name):
        m = re.search(r"(\d+)\.png$", name)
        return (int(m.group(1)) if m else 0, name)

    matched.sort(key=sort_key)
    return [os.path.join(frames_dir, name) for name in matched]


# ---------------------------------------------------------------------------
# Pure-stdlib PNG / APNG codec and 16-bit RGBA compositor
# ---------------------------------------------------------------------------


def crc_chunk(tag, payload):
    return (
        struct.pack(">I", len(payload))
        + tag
        + payload
        + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
    )


def verify_chunk_crc(ctype, payload, crc_bytes):
    expected = struct.unpack(">I", crc_bytes)[0]
    actual = zlib.crc32(ctype + payload) & 0xFFFFFFFF
    if actual != expected:
        raise ValueError("bad PNG chunk CRC")


def validate_ihdr(payload):
    if len(payload) != 13:
        raise ValueError("bad IHDR length")
    cw, ch, bd, ct, comp, filt, inter = struct.unpack(">IIBBBBB", payload)
    if cw == 0 or ch == 0 or cw > 32768 or ch > 32768 or cw * ch > 64_000_000:
        raise ValueError("PNG dimensions out of range")
    if comp != 0 or filt != 0 or inter != 0:
        raise ValueError("unsupported PNG header")
    if ct not in _VALID_PNG_DEPTHS or bd not in _VALID_PNG_DEPTHS[ct]:
        raise ValueError("unsupported PNG color/depth")
    return cw, ch, bd, ct


def decompress_exact(zdata, expected_len):
    dobj = zlib.decompressobj()
    raw = dobj.decompress(zdata, expected_len + 1)
    if len(raw) > expected_len or dobj.unconsumed_tail:
        raise ValueError("compressed PNG payload exceeds expected scanline length")
    tail = dobj.flush()
    if tail:
        raw += tail
    if not dobj.eof or len(raw) != expected_len:
        raise ValueError("unexpected PNG scanline length")
    return raw


def unfilter_scanlines(raw, w, h, bpp_bits):
    stride = (w * bpp_bits + 7) // 8
    step = max(1, bpp_bits // 8)
    expected = (stride + 1) * h
    if len(raw) != expected:
        raise ValueError("unexpected PNG scanline length")
    rows = []
    prev = bytearray(stride)
    idx = 0
    for _ in range(h):
        ftype = raw[idx]
        idx += 1
        row = bytearray(raw[idx:idx + stride])
        idx += stride
        if ftype == 1:
            for i in range(step, stride):
                row[i] = (row[i] + row[i - step]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                left = row[i - step] if i >= step else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - step] if i >= step else 0
                b = prev[i]
                c = prev[i - step] if i >= step else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        elif ftype != 0:
            raise ValueError("unsupported filter")
        prev = row
        rows.append(row)
    return rows


def rows_to_rgba(rows, w, h, bd, ct, plte, trns):
    out = bytearray(w * h * 4)
    for y, row in enumerate(rows):
        base = y * w * 4
        if ct == 6 and bd == 8:
            out[base:base + w * 4] = row
        elif ct == 6 and bd == 16:
            for x in range(w):
                s = x * 8
                d = base + x * 4
                out[d:d + 4] = bytes((row[s], row[s + 2], row[s + 4], row[s + 6]))
        elif ct == 2 and bd == 8:
            tr = struct.unpack(">HHH", trns[:6]) if (trns is not None and len(trns) >= 6) else None
            for x in range(w):
                s = x * 3
                r, g, b = row[s], row[s + 1], row[s + 2]
                a = 0 if (tr is not None and (r, g, b) == tr) else 255
                d = base + x * 4
                out[d:d + 4] = bytes((r, g, b, a))
        elif ct == 2 and bd == 16:
            tr = struct.unpack(">HHH", trns[:6]) if (trns is not None and len(trns) >= 6) else None
            for x in range(w):
                s = x * 6
                r16, g16, b16 = struct.unpack(">HHH", row[s:s + 6])
                a = 0 if (tr is not None and (r16, g16, b16) == tr) else 255
                d = base + x * 4
                out[d:d + 4] = bytes((r16 >> 8, g16 >> 8, b16 >> 8, a))
        elif ct == 3:
            if not plte or len(plte) % 3 != 0:
                raise ValueError("missing or invalid PLTE")
            for x in range(w):
                if bd == 8:
                    pi = row[x]
                else:
                    ppb = 8 // bd
                    pi = (row[x // ppb] >> (8 - bd - (x % ppb) * bd)) & ((1 << bd) - 1)
                if pi * 3 + 3 > len(plte):
                    raise ValueError("palette index out of range")
                r, g, b = plte[pi * 3:pi * 3 + 3]
                a = trns[pi] if (trns is not None and pi < len(trns)) else 255
                d = base + x * 4
                out[d:d + 4] = bytes((r, g, b, a))
        elif ct == 4 and bd == 8:
            for x in range(w):
                g, a = row[x * 2], row[x * 2 + 1]
                d = base + x * 4
                out[d:d + 4] = bytes((g, g, g, a))
        elif ct == 4 and bd == 16:
            for x in range(w):
                s = x * 4
                d = base + x * 4
                out[d:d + 4] = bytes((row[s], row[s], row[s], row[s + 2]))
        elif ct == 0:
            tval = struct.unpack(">H", trns[:2])[0] if (trns is not None and len(trns) >= 2) else None
            maxv = (1 << bd) - 1
            for x in range(w):
                if bd == 16:
                    gv = struct.unpack(">H", row[x * 2:x * 2 + 2])[0]
                    g8 = gv >> 8
                elif bd == 8:
                    gv = row[x]
                    g8 = gv
                else:
                    ppb = 8 // bd
                    gv = (row[x // ppb] >> (8 - bd - (x % ppb) * bd)) & maxv
                    g8 = (gv * 255) // maxv
                a = 0 if (tval is not None and gv == tval) else 255
                d = base + x * 4
                out[d:d + 4] = bytes((g8, g8, g8, a))
        else:
            raise ValueError("unsupported PNG pixel format")
    return out


def rows_to_rgba16(rows, w, h, bd, ct, plte, trns):
    out = array("H", [0]) * (w * h * 4)
    for y, row in enumerate(rows):
        base = y * w * 4
        if ct == 6 and bd == 16:
            for x in range(w):
                s = x * 8
                r, g, b, a = struct.unpack(">HHHH", row[s:s + 8])
                d = base + x * 4
                out[d], out[d + 1], out[d + 2], out[d + 3] = r, g, b, a
        elif ct == 4 and bd == 16:
            for x in range(w):
                s = x * 4
                g, a = struct.unpack(">HH", row[s:s + 4])
                d = base + x * 4
                out[d], out[d + 1], out[d + 2], out[d + 3] = g, g, g, a
        elif ct == 2 and bd == 16:
            tr = struct.unpack(">HHH", trns[:6]) if (trns is not None and len(trns) >= 6) else None
            for x in range(w):
                s = x * 6
                r, g, b = struct.unpack(">HHH", row[s:s + 6])
                a = 0 if (tr is not None and (r, g, b) == tr) else 65535
                d = base + x * 4
                out[d], out[d + 1], out[d + 2], out[d + 3] = r, g, b, a
        elif ct == 0 and bd == 16:
            tval = struct.unpack(">H", trns[:2])[0] if (trns is not None and len(trns) >= 2) else None
            for x in range(w):
                g = struct.unpack(">H", row[x * 2:x * 2 + 2])[0]
                a = 0 if (tval is not None and g == tval) else 65535
                d = base + x * 4
                out[d], out[d + 1], out[d + 2], out[d + 3] = g, g, g, a
        else:
            rgba8 = rows_to_rgba([row], w, 1, bd, ct, plte, trns)
            for i, v in enumerate(rgba8):
                out[base + i] = v * 257
    return out


def _write_png(path, w, h, color_type, channels, pixels):
    raw = bytearray()
    stride = w * channels
    for y in range(h):
        raw.append(0)
        raw.extend(pixels[y * stride:(y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, color_type, 0, 0, 0)
    data = (
        _PNG_SIGNATURE
        + crc_chunk(b"IHDR", ihdr)
        + crc_chunk(b"IDAT", zlib.compress(bytes(raw)))
        + crc_chunk(b"IEND", b"")
    )
    with open(path, "wb") as fh:
        fh.write(data)


def write_rgb_png(path, w, h, rgb):
    _write_png(path, w, h, 2, 3, rgb)


def write_rgba_png(path, w, h, rgba):
    _write_png(path, w, h, 6, 4, rgba)


def read_png_rgba(path):
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:8] != _PNG_SIGNATURE:
        raise ValueError("not png")
    pos = 8
    w = h = bd = ct = 0
    saw_ihdr = False
    saw_iend = False
    plte = None
    trns = None
    idat = bytearray()
    while pos + 12 <= len(data):
        clen, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        if pos + 12 + clen > len(data):
            raise ValueError("truncated png")
        payload = data[pos + 8:pos + 8 + clen]
        crc_bytes = data[pos + 8 + clen:pos + 12 + clen]
        verify_chunk_crc(ctype, payload, crc_bytes)
        pos += 12 + clen
        if not saw_ihdr:
            if ctype != b"IHDR":
                raise ValueError("IHDR must be first")
            w, h, bd, ct = validate_ihdr(payload)
            saw_ihdr = True
        elif ctype == b"IHDR":
            raise ValueError("duplicate IHDR")
        elif ctype == b"PLTE":
            if len(payload) == 0 or len(payload) % 3 != 0:
                raise ValueError("bad PLTE")
            plte = payload
        elif ctype == b"tRNS":
            trns = payload
        elif ctype == b"IDAT":
            idat.extend(payload)
        elif ctype == b"IEND":
            if len(payload) != 0:
                raise ValueError("bad IEND")
            saw_iend = True
            break
    if not saw_ihdr or not saw_iend or pos != len(data) or not idat:
        raise ValueError("incomplete png")
    bpp_bits = _PNG_BPP_MULT[ct] * bd
    expected_raw = ((w * bpp_bits + 7) // 8 + 1) * h
    raw = decompress_exact(bytes(idat), expected_raw)
    rows = unfilter_scanlines(raw, w, h, bpp_bits)
    out = rows_to_rgba(rows, w, h, bd, ct, plte, trns)
    return w, h, out


def render_storyboard_grid(tiles, cw, ch, dst):
    margin = 2
    pad = 4
    gw = 2 * cw + pad + 2 * margin
    gh = 2 * ch + pad + 2 * margin
    grid = bytearray(b"\xff") * (gw * gh * 3)
    offsets = (
        (margin, margin),
        (cw + margin + pad, margin),
        (margin, ch + margin + pad),
        (cw + margin + pad, ch + margin + pad),
    )
    for tile, (ox, oy) in zip(tiles, offsets):
        for y in range(ch):
            trow = y * cw * 4
            grow = ((oy + y) * gw + ox) * 3
            for x in range(cw):
                si = trow + x * 4
                di = grow + x * 3
                r, g, b, a = tile[si:si + 4]
                if a == 255:
                    grid[di:di + 3] = bytes((r, g, b))
                elif a > 0:
                    inv = 255 - a
                    grid[di] = (r * a + 255 * inv + 127) // 255
                    grid[di + 1] = (g * a + 255 * inv + 127) // 255
                    grid[di + 2] = (b * a + 255 * inv + 127) // 255
    write_rgb_png(dst, gw, gh, grid)


def apng_inspect(data):
    if len(data) < 8 or data[:8] != _PNG_SIGNATURE:
        return False, 1
    pos = 8
    total = len(data)
    while pos + 12 <= total:
        clen, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        if ctype == b"acTL":
            if clen != 8 or clen > total - pos - 12:
                return True, 0
            return True, struct.unpack(">I", data[pos + 8:pos + 12])[0]
        if clen > total - pos - 12 or ctype in (b"IDAT", b"IEND"):
            break
        pos += 12 + clen
    if pos + 8 <= total and data[pos + 4:pos + 8] == b"acTL":
        return True, 0
    return False, 1


def parse_apng_frames(data, allow_single=False):
    if data[:8] != _PNG_SIGNATURE:
        raise ValueError("not png")
    pos = 8
    cw = ch = bd = ct = 0
    saw_ihdr = False
    saw_actl = False
    saw_iend = False
    saw_any_idat = False
    plte = None
    trns = None
    num_frames = 0
    expected_seq = 0
    current_fctl = None
    idat_buf = bytearray()
    saw_default_idat = False
    default_idat = None
    frames_raw = []
    cur_fd = None

    while pos + 12 <= len(data):
        clen, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        if pos + 12 + clen > len(data):
            raise ValueError("truncated PNG chunk")
        payload = data[pos + 8:pos + 8 + clen]
        crc_bytes = data[pos + 8 + clen:pos + 12 + clen]
        verify_chunk_crc(ctype, payload, crc_bytes)
        pos += 12 + clen
        if not saw_ihdr:
            if ctype != b"IHDR":
                raise ValueError("IHDR must be first")
            cw, ch, bd, ct = validate_ihdr(payload)
            saw_ihdr = True
        elif ctype == b"IHDR":
            raise ValueError("duplicate IHDR")
        elif ctype == b"PLTE":
            if len(payload) == 0 or len(payload) % 3 != 0:
                raise ValueError("bad PLTE")
            plte = payload
        elif ctype == b"tRNS":
            trns = payload
        elif ctype == b"acTL":
            if saw_actl or len(payload) != 8:
                raise ValueError("invalid acTL")
            saw_actl = True
            num_frames = struct.unpack(">I", payload[:4])[0]
        elif ctype == b"fcTL":
            if len(payload) != 26:
                raise ValueError("invalid fcTL")
            if current_fctl is not None:
                if cur_fd is not None:
                    if not cur_fd:
                        raise ValueError("empty fdAT frame")
                    frames_raw.append((current_fctl, bytes(cur_fd)))
                    cur_fd = None
                elif idat_buf:
                    frames_raw.append((current_fctl, bytes(idat_buf)))
                    idat_buf.clear()
                else:
                    raise ValueError("fcTL without frame data")
            elif saw_default_idat:
                default_idat = bytes(idat_buf)
                idat_buf.clear()
                saw_default_idat = False
            seq, fw, fh, xo, yo, _dnum, _dden, dop, bop = struct.unpack(">IIIIIHHBB", payload)
            if seq != expected_seq or fw == 0 or fh == 0 or dop not in (0, 1, 2) or bop not in (0, 1):
                raise ValueError("invalid fcTL fields")
            if xo + fw > cw or yo + fh > ch:
                raise ValueError("fcTL frame out of bounds")
            expected_seq += 1
            current_fctl = (fw, fh, xo, yo, dop, bop)
        elif ctype == b"IDAT":
            if current_fctl is not None:
                if cur_fd is not None or frames_raw or default_idat is not None:
                    raise ValueError("unexpected IDAT")
                fw, fh, xo, yo, _dop, _bop = current_fctl
                if fw != cw or fh != ch or xo != 0 or yo != 0:
                    raise ValueError("APNG IDAT frame must match canvas geometry with zero offsets")
            saw_any_idat = True
            if current_fctl is None:
                saw_default_idat = True
            idat_buf.extend(payload)
        elif ctype == b"fdAT":
            if current_fctl is None or idat_buf or len(payload) < 4:
                raise ValueError("invalid fdAT")
            fseq = struct.unpack(">I", payload[:4])[0]
            if fseq != expected_seq:
                raise ValueError("invalid fdAT sequence")
            expected_seq += 1
            if cur_fd is None:
                cur_fd = bytearray()
            cur_fd.extend(payload[4:])
        elif ctype == b"IEND":
            if len(payload) != 0:
                raise ValueError("invalid IEND")
            saw_iend = True
            break

    if not saw_ihdr or not saw_actl or not saw_iend or not saw_any_idat or pos != len(data):
        raise ValueError("incomplete APNG")

    if ct == 3 and not plte:
        raise ValueError("missing PLTE")

    if current_fctl is not None:
        if cur_fd is not None:
            if not cur_fd:
                raise ValueError("empty fdAT frame")
            frames_raw.append((current_fctl, bytes(cur_fd)))
        elif idat_buf:
            frames_raw.append((current_fctl, bytes(idat_buf)))
        else:
            raise ValueError("trailing fcTL without frame data")

    min_frames = 1 if allow_single else 2
    if num_frames < min_frames or len(frames_raw) != num_frames:
        raise ValueError("APNG frame count mismatch")

    if default_idat is not None:
        bpp_bits = _PNG_BPP_MULT[ct] * bd
        expected_raw = ((cw * bpp_bits + 7) // 8 + 1) * ch
        raw_default = decompress_exact(default_idat, expected_raw)
        rows_default = unfilter_scanlines(raw_default, cw, ch, bpp_bits)
        rows_to_rgba(rows_default, cw, ch, bd, ct, plte, trns)

    return cw, ch, bd, ct, plte, trns, frames_raw


def blend_rect16(canvas, cw, sub, fw, fh, x_off, y_off, blend_op):
    max_val = 65535
    half_max = max_val // 2
    for fy in range(fh):
        c_row = (y_off + fy) * cw * 4
        f_row = fy * fw * 4
        for fx in range(fw):
            si = f_row + fx * 4
            di = c_row + (x_off + fx) * 4
            sr, sg, sb, sa = sub[si], sub[si + 1], sub[si + 2], sub[si + 3]
            if blend_op == 0 or sa == max_val:
                canvas[di] = sr
                canvas[di + 1] = sg
                canvas[di + 2] = sb
                canvas[di + 3] = sa
            elif sa > 0:
                dr, dg, db, da = canvas[di], canvas[di + 1], canvas[di + 2], canvas[di + 3]
                inv = max_val - sa
                oa_num = sa * max_val + da * inv
                if oa_num == 0:
                    canvas[di] = canvas[di + 1] = canvas[di + 2] = canvas[di + 3] = 0
                else:
                    oa = (oa_num + half_max) // max_val
                    half = oa_num // 2
                    or_ = (sr * sa * max_val + dr * da * inv + half) // oa_num
                    og_ = (sg * sa * max_val + dg * da * inv + half) // oa_num
                    ob_ = (sb * sa * max_val + db * da * inv + half) // oa_num
                    canvas[di] = min(max_val, or_)
                    canvas[di + 1] = min(max_val, og_)
                    canvas[di + 2] = min(max_val, ob_)
                    canvas[di + 3] = min(max_val, oa)


def clear_rect16(canvas, cw, fw, fh, x_off, y_off):
    zero = array("H", [0]) * (fw * 4)
    for fy in range(fh):
        di = ((y_off + fy) * cw + x_off) * 4
        canvas[di:di + fw * 4] = zero


def apng_to_storyboard(data, out_png):
    try:
        cw, ch, bd, ct, plte, trns, frames_raw = parse_apng_frames(data)
        bpp_bits = _PNG_BPP_MULT[ct] * bd
        n = len(frames_raw)
        pick_indices = [0, (n - 1) // 3, (2 * (n - 1)) // 3, n - 1]
        pick_set = set(pick_indices)
        picked = {}
        canvas = array("H", [0]) * (cw * ch * 4)
        for idx, ((fw, fh, xo, yo, dop, bop), zdata) in enumerate(frames_raw):
            saved = array("H", canvas) if dop == 2 else None
            expected_raw = ((fw * bpp_bits + 7) // 8 + 1) * fh
            raw = decompress_exact(zdata, expected_raw)
            rows = unfilter_scanlines(raw, fw, fh, bpp_bits)
            if bd == 16:
                sub = rows_to_rgba16(rows, fw, fh, bd, ct, plte, trns)
            else:
                sub = array("H", (v * 257 for v in rows_to_rgba(rows, fw, fh, bd, ct, plte, trns)))
            blend_rect16(canvas, cw, sub, fw, fh, xo, yo, bop)
            if idx in pick_set:
                picked[idx] = bytearray((v + 128) // 257 for v in canvas)
            if dop == 1:
                clear_rect16(canvas, cw, fw, fh, xo, yo)
            elif dop == 2:
                canvas = saved
        render_storyboard_grid([picked[idx] for idx in pick_indices], cw, ch, out_png)
        if non_empty_file(out_png):
            return True
    except (OSError, ValueError, struct.error, zlib.error):
        pass
    unlink_quiet(out_png)
    return False


def extract_single_apng_frame(data, out_png):
    try:
        cw, ch, bd, ct, plte, trns, frames_raw = parse_apng_frames(data, allow_single=True)
        if len(frames_raw) != 1:
            return False
        (fw, fh, xo, yo, _dop, _bop), zdata = frames_raw[0]
        bpp_bits = _PNG_BPP_MULT[ct] * bd
        expected_raw = ((fw * bpp_bits + 7) // 8 + 1) * fh
        raw = decompress_exact(zdata, expected_raw)
        rows = unfilter_scanlines(raw, fw, fh, bpp_bits)
        sub = rows_to_rgba(rows, fw, fh, bd, ct, plte, trns)
        canvas = bytearray(cw * ch * 4)
        row_bytes = fw * 4
        for fy in range(fh):
            di = ((yo + fy) * cw + xo) * 4
            si = fy * row_bytes
            canvas[di:di + row_bytes] = sub[si:si + row_bytes]
        write_rgba_png(out_png, cw, ch, canvas)
        if non_empty_file(out_png):
            return True
    except (OSError, ValueError, struct.error, zlib.error):
        pass
    unlink_quiet(out_png)
    return False


# ---------------------------------------------------------------------------
# WebP inspection and Pillow / CLI conversion helpers
# ---------------------------------------------------------------------------


def webp_container_info(data):
    total = len(data)
    if total < 12 or data[:4] != b"RIFF" or data[8:12] != b"WEBP":
        return None
    riff_size = struct.unpack("<I", data[4:8])[0]
    if riff_size < 4 or 8 + riff_size > total:
        return None
    end = 8 + riff_size
    pos = 12
    has_anim = False
    anmf_count = 0
    while pos + 8 <= end:
        tag = data[pos:pos + 4]
        clen = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        padded = clen + (clen % 2)
        if padded > end - pos - 8:
            return None
        if tag == b"ANIM":
            has_anim = True
        elif tag == b"ANMF":
            anmf_count += 1
        pos += 8 + padded
    if pos != end or (has_anim and anmf_count == 0):
        return None
    return (anmf_count if (has_anim and anmf_count > 1) else 0, anmf_count > 0)


def pil_to_storyboard(src_path, out_png, expected_frames=None):
    try:
        from PIL import Image
    except ImportError:
        return False
    try:
        with Image.open(src_path) as im:
            n = getattr(im, "n_frames", 1)
            if n <= 1 or (expected_frames is not None and n != expected_frames):
                return False
            picks = [0, (n - 1) // 3, (2 * (n - 1)) // 3, n - 1]
            picked = {}
            pick_set = set(picks)
            for idx in range(n):
                im.seek(idx)
                if idx in pick_set:
                    picked[idx] = im.convert("RGBA").copy()
                else:
                    im.load()
            tiles = [picked[idx] for idx in picks]
        w, h = tiles[0].size
        margin = 2
        pad = 4
        grid = Image.new("RGBA", (2 * w + pad + 2 * margin, 2 * h + pad + 2 * margin), (255, 255, 255, 255))
        grid.paste(tiles[0], (margin, margin), tiles[0])
        grid.paste(tiles[1], (w + margin + pad, margin), tiles[1])
        grid.paste(tiles[2], (margin, h + margin + pad), tiles[2])
        grid.paste(tiles[3], (w + margin + pad, h + margin + pad), tiles[3])
        grid.convert("RGB").save(out_png, format="PNG")
        if non_empty_file(out_png):
            return True
    except Exception:
        pass
    unlink_quiet(out_png)
    return False


def pil_still_to_png(src_path, out_png):
    try:
        from PIL import Image
    except ImportError:
        return False
    try:
        with Image.open(src_path) as im:
            im.convert("RGBA").save(out_png, format="PNG")
        if non_empty_file(out_png):
            return True
    except Exception:
        pass
    unlink_quiet(out_png)
    return False


def assemble_storyboard_py(out_png, picks):
    try:
        tiles = [read_png_rgba(p) for p in picks]
        cw, ch = tiles[0][0], tiles[0][1]
        if any(t[0] != cw or t[1] != ch for t in tiles):
            raise ValueError("mismatched storyboard tile dimensions")
        render_storyboard_grid([t[2] for t in tiles], cw, ch, out_png)
        if non_empty_file(out_png):
            return True
    except (OSError, ValueError, struct.error, zlib.error):
        pass
    unlink_quiet(out_png)
    return False


def assemble_storyboard_from_frames(frames, out_png, work_dir):
    if len(frames) < 2:
        return False
    n = len(frames)
    picks = [
        frames[0],
        frames[(n - 1) // 3],
        frames[(2 * (n - 1)) // 3],
        frames[n - 1],
    ]
    if assemble_storyboard_py(out_png, picks):
        return True
    tool = find_magick_tool()
    if tool is not None:
        cmd = [
            tool,
            "(", picks[0], picks[1], "-background", "white", "-alpha", "remove",
            "-alpha", "off", "-bordercolor", "white", "-border", "2", "+append", ")",
            "(", picks[2], picks[3], "-background", "white", "-alpha", "remove",
            "-alpha", "off", "-bordercolor", "white", "-border", "2", "+append", ")",
            "-append",
            out_png,
        ]
        if run_quiet(cmd) and non_empty_file(out_png):
            return True
        unlink_quiet(out_png)
    if find_gm_tool() is not None:
        flat = []
        for i in range(4):
            f = os.path.join(work_dir, f"flat-{i}.png")
            if not run_quiet(["gm", "convert", "-background", "white", "-flatten", picks[i], f]) or not non_empty_file(f):
                return False
            flat.append(f)
        row0 = os.path.join(work_dir, "row0.png")
        row1 = os.path.join(work_dir, "row1.png")
        if (
            run_quiet(["gm", "convert", flat[0], flat[1], "-bordercolor", "white", "-border", "2", "+append", row0])
            and run_quiet(["gm", "convert", flat[2], flat[3], "-bordercolor", "white", "-border", "2", "+append", row1])
            and run_quiet(["gm", "convert", row0, row1, "-append", out_png])
            and non_empty_file(out_png)
        ):
            return True
        unlink_quiet(out_png)
    return False


def _webpmux_info(webp_path):
    try:
        proc = subprocess.run(
            ["webpmux", "-info", webp_path],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
        )
    except OSError:
        return None
    if proc.returncode != 0 or not proc.stdout:
        return None
    return proc.stdout


def _le24(buf):
    return buf[0] | (buf[1] << 8) | (buf[2] << 16)


def _riff_chunk(tag, payload):
    pad = b"\x00" if (len(payload) % 2) else b""
    return tag + struct.pack("<I", len(payload)) + payload + pad


def extract_webp_anmf_frames(data):
    """Parse VP8X + ANMF chunks into (cw, ch, [(x, y, fw, fh, dispose, blend_over, frame_webp), ...]).

    Returns None when the container lacks VP8X dimensions or any ANMF frame lacks
    an extractable VP8L/VP8 bitstream chunk.
    """
    total = len(data)
    if total < 12 or data[:4] != b"RIFF" or data[8:12] != b"WEBP":
        return None
    riff_size = struct.unpack("<I", data[4:8])[0]
    if riff_size < 4 or 8 + riff_size > total:
        return None
    end = 8 + riff_size
    pos = 12
    cw = ch = 0
    frames = []
    while pos + 8 <= end:
        tag = data[pos:pos + 4]
        clen = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        padded = clen + (clen % 2)
        if padded > end - pos - 8:
            return None
        payload = data[pos + 8:pos + 8 + clen]
        if tag == b"VP8X" and clen >= 10:
            cw = _le24(payload[4:7]) + 1
            ch = _le24(payload[7:10]) + 1
        elif tag == b"ANMF" and clen >= 16:
            xo = _le24(payload[0:3]) * 2
            yo = _le24(payload[3:6]) * 2
            fw = _le24(payload[6:9]) + 1
            fh = _le24(payload[9:12]) + 1
            flags = payload[15]
            dispose_bg = bool(flags & 1)
            blend_over = not bool((flags >> 1) & 1)
            sub_pos = 16
            alph = None
            bitstream = None
            while sub_pos + 8 <= len(payload):
                stag = payload[sub_pos:sub_pos + 4]
                slen = struct.unpack("<I", payload[sub_pos + 4:sub_pos + 8])[0]
                spad = slen + (slen % 2)
                if spad > len(payload) - sub_pos - 8:
                    return None
                spayload = payload[sub_pos + 8:sub_pos + 8 + slen]
                if stag == b"ALPH":
                    alph = _riff_chunk(stag, spayload)
                elif stag in (b"VP8L", b"VP8 "):
                    bitstream = _riff_chunk(stag, spayload)
                sub_pos += 8 + spad
            if bitstream is None:
                return None
            if alph is not None:
                vp8x = _riff_chunk(
                    b"VP8X",
                    struct.pack("<I", 0x10)
                    + struct.pack("<I", fw - 1)[:3]
                    + struct.pack("<I", fh - 1)[:3],
                )
                body = b"WEBP" + vp8x + alph + bitstream
            else:
                body = b"WEBP" + bitstream
            frame_webp = b"RIFF" + struct.pack("<I", len(body)) + body
            frames.append((xo, yo, fw, fh, dispose_bg, blend_over, frame_webp))
        pos += 8 + padded
    if cw <= 0 or ch <= 0 or not frames:
        return None
    for xo, yo, fw, fh, _d, _b, _w in frames:
        if xo + fw > cw or yo + fh > ch:
            return None
    return cw, ch, frames


def _decode_still_webp_to_png(webp_path, png_path, work_dir):
    if run_quiet(["dwebp", webp_path, "-o", png_path]) and non_empty_file(png_path):
        return True
    unlink_quiet(png_path)
    for tool in ("magick", "convert"):
        if run_quiet([tool, webp_path, f"PNG32:{png_path}"]) and non_empty_file(png_path):
            return True
        unlink_quiet(png_path)
    if run_quiet(["gm", "convert", webp_path, f"PNG32:{png_path}"]) and non_empty_file(png_path):
        return True
    unlink_quiet(png_path)
    return pil_still_to_png(webp_path, png_path)


def _webp_anmf_fallback(webp_bytes, out_png, animated, expected_frames):
    parsed = extract_webp_anmf_frames(webp_bytes)
    if parsed is None:
        return False
    cw, ch, frames = parsed
    if animated:
        if len(frames) < 2 or (expected_frames is not None and len(frames) != expected_frames):
            return False
    elif len(frames) != 1:
        return False

    out_dir = os.path.dirname(os.path.abspath(out_png))
    with tempfile.TemporaryDirectory(prefix="postgis-anmf-", dir=out_dir) as tmpdir:
        try:
            canvas = array("H", [0]) * (cw * ch * 4)
            n = len(frames)
            pick_indices = [0, (n - 1) // 3, (2 * (n - 1)) // 3, n - 1] if animated else [0]
            pick_set = set(pick_indices)
            picked = {}
            for idx, (xo, yo, fw, fh, dispose_bg, blend_over, frame_webp) in enumerate(frames):
                f_webp = os.path.join(tmpdir, f"f-{idx}.webp")
                f_png = os.path.join(tmpdir, f"f-{idx}.png")
                with open(f_webp, "wb") as fh_out:
                    fh_out.write(frame_webp)
                if not _decode_still_webp_to_png(f_webp, f_png, tmpdir):
                    return False
                rw, rh, rgba = read_png_rgba(f_png)
                if rw != fw or rh != fh:
                    return False
                sub = array("H", (v * 257 for v in rgba))
                blend_rect16(canvas, cw, sub, fw, fh, xo, yo, 1 if blend_over else 0)
                if idx in pick_set:
                    picked[idx] = bytearray((v + 128) // 257 for v in canvas)
                if dispose_bg:
                    clear_rect16(canvas, cw, fw, fh, xo, yo)
            if animated:
                render_storyboard_grid([picked[idx] for idx in pick_indices], cw, ch, out_png)
            else:
                write_rgba_png(out_png, cw, ch, picked[0])
            if non_empty_file(out_png):
                return True
        except (OSError, ValueError, struct.error, zlib.error):
            pass
    unlink_quiet(out_png)
    return False


def webp_anim_tools_to_storyboard(webp_path, out_png, expected_frames):
    out_dir = os.path.dirname(os.path.abspath(out_png))
    with tempfile.TemporaryDirectory(prefix="postgis-animdump-", dir=out_dir) as dump_dir:
        if run_quiet(["anim_dump", "-folder", dump_dir, webp_path]):
            frames = sort_numbered_png_frames(dump_dir, r"^dump_\d+\.png$")
            if (
                len(frames) >= 2
                and (expected_frames is None or len(frames) == expected_frames)
                and assemble_storyboard_from_frames(frames, out_png, dump_dir)
            ):
                return True

    info = _webpmux_info(webp_path)
    if not info:
        return False
    m_canvas = re.search(r"Canvas size:\s*(\d+)\s*x\s*(\d+)", info)
    m_nframes = re.search(r"Number of frames:\s*(\d+)", info)
    if not m_canvas or not m_nframes:
        return False
    cw, ch = int(m_canvas.group(1)), int(m_canvas.group(2))
    nframes = int(m_nframes.group(1))
    meta = []
    frame_re = re.compile(
        r"^\s*(\d+):\s+(\d+)\s+(\d+)\s+\S+\s+(\d+)\s+(\d+)\s+\d+\s+(none|background)\s+(yes|no)\b"
    )
    for line in info.splitlines():
        m = frame_re.match(line)
        if m:
            meta.append((
                int(m.group(1)), int(m.group(2)), int(m.group(3)),
                int(m.group(4)), int(m.group(5)), m.group(6), m.group(7),
            ))
    if (
        cw <= 0 or ch <= 0 or nframes < 2
        or len(meta) != nframes
        or (expected_frames is not None and nframes != expected_frames)
    ):
        return False

    gm = find_gm_tool()
    magick = find_magick_tool()
    if gm is None and magick is None:
        return False

    with tempfile.TemporaryDirectory(prefix="postgis-webpmux-", dir=out_dir) as frames_dir:
        canvas = os.path.join(frames_dir, "canvas.png")
        canvas_spec = f"PNG32:{canvas}"
        init_cmd = (
            ["gm", "convert", "-size", f"{cw}x{ch}", "xc:none", canvas_spec]
            if gm is not None
            else [magick, "-size", f"{cw}x{ch}", "xc:none", canvas_spec]
        )
        if not run_quiet(init_cmd) or not non_empty_file(canvas):
            return False

        coalesced = []
        for idx, fw, fh, x, y, dispose, blend in meta:
            f_webp = os.path.join(frames_dir, f"f-{idx}.webp")
            f_png = os.path.join(frames_dir, f"raw-{idx}.png")
            c_png = os.path.join(frames_dir, f"frame-{idx:04d}.png")
            if not run_quiet(["webpmux", "-get", "frame", str(idx), webp_path, "-o", f_webp]) or not non_empty_file(f_webp):
                return False
            if not run_quiet(["dwebp", f_webp, "-o", f_png]) or not non_empty_file(f_png):
                return False
            unlink_quiet(f_webp)
            compose_op = "Over" if blend == "yes" else "Copy"
            geom = f"+{x}+{y}"
            comp_cmd = (
                ["gm", "composite", "-compose", compose_op, "-geometry", geom, f_png, canvas, canvas_spec]
                if gm is not None
                else [magick, canvas, f_png, "-geometry", geom, "-compose", compose_op, "-composite", canvas_spec]
            )
            if not run_quiet(comp_cmd) or not non_empty_file(canvas):
                return False
            if not copy_file_raw(canvas, c_png):
                return False
            coalesced.append(c_png)
            if dispose == "background":
                clr = os.path.join(frames_dir, f"clr-{idx}.png")
                clr_spec = f"PNG32:{clr}"
                if gm is not None:
                    clr_ok = (
                        run_quiet(["gm", "convert", "-size", f"{fw}x{fh}", "xc:none", clr_spec])
                        and run_quiet(["gm", "composite", "-compose", "Copy", "-geometry", geom, clr, canvas, canvas_spec])
                    )
                else:
                    clr_ok = (
                        run_quiet([magick, "-size", f"{fw}x{fh}", "xc:none", clr_spec])
                        and run_quiet([magick, canvas, clr, "-geometry", geom, "-compose", "Copy", "-composite", canvas_spec])
                    )
                unlink_quiet(clr)
                if not clr_ok:
                    return False

        return assemble_storyboard_from_frames(coalesced, out_png, frames_dir)


def webp_single_anmf_to_png(webp_path, png_path):
    out_dir = os.path.dirname(os.path.abspath(png_path))
    with tempfile.TemporaryDirectory(prefix="postgis-animdump-", dir=out_dir) as dump_dir:
        if run_quiet(["anim_dump", "-folder", dump_dir, webp_path]):
            frames = sort_numbered_png_frames(dump_dir, r"^dump_\d+\.png$")
            if frames and non_empty_file(frames[0]) and copy_file_raw(frames[0], png_path):
                return True

    info = _webpmux_info(webp_path)
    if not info:
        return False
    m_canvas = re.search(r"Canvas size:\s*(\d+)\s*x\s*(\d+)", info)
    m_frame = re.search(
        r"^\s*1:\s+(\d+)\s+(\d+)\s+\S+\s+(\d+)\s+(\d+)\s+\d+\s+(?:none|background)\s+(?:yes|no)\b",
        info,
        re.MULTILINE,
    )
    if not m_canvas or not m_frame:
        return False
    cw, ch = int(m_canvas.group(1)), int(m_canvas.group(2))
    fw, fh, x, y = (int(v) for v in m_frame.groups())
    if cw <= 0 or ch <= 0 or fw <= 0 or fh <= 0:
        return False

    with tempfile.TemporaryDirectory(prefix="postgis-webpmux-", dir=out_dir) as frames_dir:
        frame_path = os.path.join(frames_dir, "frame1.webp")
        raw_png = os.path.join(frames_dir, "frame1.png")
        if not run_quiet(["webpmux", "-get", "frame", "1", webp_path, "-o", frame_path]) or not non_empty_file(frame_path):
            return False
        if not run_quiet(["dwebp", frame_path, "-o", raw_png]) or not non_empty_file(raw_png):
            return False

        if x == 0 and y == 0 and fw == cw and fh == ch:
            return copy_file_raw(raw_png, png_path)

        gm = find_gm_tool()
        magick = find_magick_tool()
        if gm is None and magick is None:
            return False
        canvas = os.path.join(frames_dir, "canvas.png")
        canvas_spec = f"PNG32:{canvas}"
        geom = f"+{x}+{y}"
        if gm is not None:
            comp_ok = (
                run_quiet(["gm", "convert", "-size", f"{cw}x{ch}", "xc:none", canvas_spec])
                and run_quiet(["gm", "composite", "-compose", "Copy", "-geometry", geom, raw_png, canvas, canvas_spec])
            )
        else:
            comp_ok = (
                run_quiet([magick, "-size", f"{cw}x{ch}", "xc:none", canvas_spec])
                and run_quiet([magick, canvas, raw_png, "-geometry", geom, "-compose", "Copy", "-composite", canvas_spec])
            )
        return comp_ok and non_empty_file(canvas) and copy_file_raw(canvas, png_path)


def webp_to_png(webp_path, png_path, webp_bytes, animated, has_anmf):
    out_dir = os.path.dirname(os.path.abspath(png_path))
    if animated:
        if pil_to_storyboard(webp_path, png_path, animated):
            return True
        if webp_anim_tools_to_storyboard(webp_path, png_path, animated):
            return True
        if _webp_anmf_fallback(webp_bytes, png_path, animated=True, expected_frames=animated):
            return True
        tool = find_magick_tool()
        if tool is None:
            return False
        with tempfile.TemporaryDirectory(prefix="postgis-coalesce-", dir=out_dir) as frames_dir:
            if not run_quiet([tool, webp_path, "-coalesce", f"PNG32:{os.path.join(frames_dir, 'frame-%04d.png')}"]):
                return False
            frames = sort_numbered_png_frames(frames_dir, r"^frame-\d+\.png$")
            # Storyboards require at least two decoded frames and all declared frames;
            # never mask decoder failures by returning partial frames.
            if len(frames) < 2 or len(frames) != animated:
                return False
            if assemble_storyboard_from_frames(frames, png_path, frames_dir):
                return True
            unlink_quiet(png_path)
            return False

    if has_anmf:
        # Single-frame ANMF WebP can place a smaller frame at an offset on a larger
        # VP8X canvas; preserve canvas dimensions, offset, and transparency.
        if pil_still_to_png(webp_path, png_path):
            return True
        if webp_single_anmf_to_png(webp_path, png_path):
            return True
        if _webp_anmf_fallback(webp_bytes, png_path, animated=False, expected_frames=1):
            return True
        for tool in ("magick", "convert"):
            if run_quiet([tool, f"{webp_path}[0]", f"PNG32:{png_path}"]) and non_empty_file(png_path):
                return True
            unlink_quiet(png_path)
        return False

    for tool in ("magick", "convert"):
        if run_quiet([tool, f"{webp_path}[0]", f"PNG32:{png_path}"]) and non_empty_file(png_path):
            return True
        unlink_quiet(png_path)
    if run_quiet(["gm", "convert", f"{webp_path}[0]", f"PNG32:{png_path}"]) and non_empty_file(png_path):
        return True
    unlink_quiet(png_path)
    with tempfile.TemporaryDirectory(prefix="postgis-frame1-", dir=out_dir) as frames_dir:
        frame_path = os.path.join(frames_dir, "frame1.webp")
        if run_quiet(["webpmux", "-get", "frame", "1", webp_path, "-o", frame_path]) and non_empty_file(frame_path):
            ok = run_quiet(["dwebp", frame_path, "-o", png_path]) and non_empty_file(png_path)
            if ok:
                return True
            unlink_quiet(png_path)
    if run_quiet(["dwebp", webp_path, "-o", png_path]) and non_empty_file(png_path):
        return True
    unlink_quiet(png_path)
    return pil_still_to_png(webp_path, png_path)


# ---------------------------------------------------------------------------
# Main SVG rewriting
# ---------------------------------------------------------------------------


def main(argv):
    if len(argv) != 4:
        die(f"usage: {argv[0]} SOURCE TARGET ASSET_DIR")
    source, target, asset_dir = argv[1], argv[2], argv[3]

    svg = read_file_raw(source)

    os.makedirs(asset_dir, exist_ok=True)
    abs_asset_dir = os.path.realpath(asset_dir)
    if not os.path.isdir(abs_asset_dir):
        die(f"Cannot resolve asset directory {asset_dir}")

    target_parent = os.path.dirname(target) or "."
    if not os.path.isdir(target_parent):
        os.makedirs(target_parent, exist_ok=True)
    abs_target_dir = os.path.realpath(target_parent)
    if not os.path.isdir(abs_target_dir):
        die(f"Cannot resolve target directory {target_parent}")

    index = 0

    def rewrite_embedded_data_uri(extension_bytes, encoded_bytes):
        nonlocal index
        extension = extension_bytes.decode("ascii").lower()
        if extension == "jpeg":
            extension = "jpg"
        index += 1
        cleaned_b64 = re.sub(rb"\s+", b"", encoded_bytes)
        if not cleaned_b64:
            die("Cannot decode empty embedded image data URI")
        try:
            raw = base64.b64decode(cleaned_b64, validate=True)
        except ValueError as exc:
            die(f"Cannot decode embedded image data URI (invalid base64): {exc}")
        if not raw:
            die("Cannot decode empty embedded image data URI")
        is_storyboard = False

        if extension == "webp":
            webp_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.webp")
            out_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.png")
            write_file_raw(webp_path, raw)
            info = webp_container_info(raw)
            if info is None:
                unlink_quiet(webp_path)
                die(f"Cannot convert embedded WebP {webp_path} to PNG (invalid or truncated WebP container)")
            animated, has_anmf = info
            if not webp_to_png(webp_path, out_path, raw, animated, has_anmf):
                unlink_quiet(webp_path)
                if animated:
                    die(
                        f"Cannot convert embedded WebP {webp_path} to PNG "
                        "(animated WebP requires Python Pillow with WebP support, anim_dump, "
                        "dwebp, GraphicsMagick with WebP support, or ImageMagick with WebP support)"
                    )
                die(f"Cannot convert embedded WebP {webp_path} to PNG")
            unlink_quiet(webp_path)
            is_storyboard = bool(animated)
        elif extension == "png":
            has_actl, apng_frames = apng_inspect(raw)
            if has_actl and apng_frames > 1:
                out_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.png")
                if not apng_to_storyboard(raw, out_path):
                    die(f"Cannot convert embedded APNG {out_path} to storyboard PNG")
                is_storyboard = True
            elif has_actl:
                out_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.{extension}")
                if apng_frames != 1 or not extract_single_apng_frame(raw, out_path):
                    die(f"Cannot convert embedded APNG with {apng_frames} frames")
            else:
                out_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.{extension}")
                write_file_raw(out_path, raw)
        else:
            out_path = os.path.join(abs_asset_dir, f"embedded-image-{index:03d}.{extension}")
            write_file_raw(out_path, raw)

        href = xml_escape_attr(path_to_uri_ref(out_path, abs_target_dir))
        return href.encode("ascii"), is_storyboard

    def rewrite_image_tag(match):
        tag = match.group(1)
        is_storyboard = False

        def replace_href(href_match):
            nonlocal is_storyboard
            attr, quote, ext, encoded = href_match.groups()
            href_bytes, sb = rewrite_embedded_data_uri(ext, encoded)
            is_storyboard = sb
            return attr + b"=" + quote + href_bytes + quote

        new_tag, count = _DATA_URI_RE.subn(replace_href, tag, count=1)
        if count and is_storyboard:
            # Storyboards add fixed border/padding pixels, changing W:H slightly;
            # avoid stretching into the original frame box.
            new_tag, par_count = _PAR_RE.subn(rb"preserveAspectRatio=\1xMidYMid meet\1", new_tag, count=1)
            if not par_count:
                new_tag = _TAG_END_RE.sub(rb' preserveAspectRatio="xMidYMid meet"\1', new_tag, count=1)
        return new_tag

    def replace_stray_href(href_match):
        attr, quote, ext, encoded = href_match.groups()
        href_bytes, _sb = rewrite_embedded_data_uri(ext, encoded)
        return attr + b"=" + quote + href_bytes + quote

    svg = _IMAGE_TAG_RE.sub(rewrite_image_tag, svg)
    svg = _DATA_URI_RE.sub(replace_stray_href, svg)
    write_file_raw(target, svg)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

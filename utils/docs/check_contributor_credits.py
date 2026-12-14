#!/usr/bin/env python3

import argparse
import dataclasses
import re
import subprocess
import sys
import unicodedata
import xml.etree.ElementTree as ET
from pathlib import Path
from urllib.parse import urlsplit


DOCBOOK = {"db": "http://docbook.org/ns/docbook"}
XML_ID = "{http://www.w3.org/XML/1998/namespace}id"
XLINK_HREF = "{http://www.w3.org/1999/xlink}href"
AUTHOR_RECORD_SEPARATOR = "\x1e"
AUTHOR_FIELD_SEPARATOR = "\x1f"
TRAILER_SEPARATOR = "\x1d"
RELEASE_DATE_RE = re.compile(r"^\d{4}/(?:\d{2}|xx)/(?:\d{2}|xx)$", re.I)
BULLET_RE = re.compile(r"^\s*-\s+")
TRACKER_PATH_RE = re.compile(r"/(?:ticket|issues|pulls?|merge_requests)/[^/]+", re.I)
NEWS_TEAM_RE = re.compile(r"^\s*([^()]+?)\s+\([^()]*\bTeam\)\s*$", re.I)
IDENTITY_RE = re.compile(r"^(.*?)\s*<([^<>]+)>$")
CREDIT_SUFFIX_RE = re.compile(r"^(.*?)\s*\(([^()]*)\)\s*$")
GITHUB_HANDLE_PATTERN = r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?"
GITHUB_USER_CREDIT_RE = re.compile(
    rf"^@({GITHUB_HANDLE_PATTERN})\s+\(GitHub user\)$"
)
NAMED_GITHUB_USER_CREDIT_RE = re.compile(
    rf"^@({GITHUB_HANDLE_PATTERN})\s+\(GitHub user:\s+([^()@]+)\)$"
)
GITHUB_MENTION_RE = re.compile(rf"@({GITHUB_HANDLE_PATTERN})\b")
NON_ALIAS_CREDIT_SUFFIXES = {("chair",)}
NON_HUMAN_EMAILS = {
    "no@body.net",
    "noreply@anthropic.com",
    "noreply-mt-deepl@weblate.org",
    "noreply-mt-weblate@weblate.org",
    "noreply@weblate.org",
}
NON_HUMAN_NAMES = {
    ("claude", "fable", "5"),
}
NON_PERSON_NEWS_RE = re.compile(
    r"\b(?:bureau|city|company|corporation|foundation|inc\.?|llc|team|"
    r"university)\b",
    re.I,
)
TECHNICAL_NEWS_RE = re.compile(
    r"(?:--|::|[<>=])|^(?:ST|CG|GDT|RT|LWGEOM)_[A-Za-z0-9_]+$|"
    r"^[A-Z][A-Z0-9.+-]*\s+\d[\w.+-]*$",
    re.I,
)
NEWS_PERSON_SEPARATOR_RE = re.compile(r"\s*(?:,\s*(?:and\s+)?|;|&)\s*|\s+and\s+", re.I)


class CreditValidationError(RuntimeError):
    pass


@dataclasses.dataclass
class Contributor:
    name: str
    sources: dict[str, str]


@dataclasses.dataclass
class ValidationResult:
    contributors: dict[tuple[str, ...], Contributor]
    credits: dict[tuple[str, ...], str]
    missing: list[Contributor]
    git_authors: int
    git_coauthors: int
    news_contributors: int


def git(repo, *args, input_text=None):
    try:
        return subprocess.run(
            ["git", *args],
            cwd=repo,
            input=input_text,
            text=True,
            encoding="utf-8",
            check=True,
            capture_output=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError) as exc:
        detail = getattr(exc, "stderr", "") or str(exc)
        raise CreditValidationError(f"git {' '.join(args)} failed: {detail.strip()}") from exc


# A nickname: a lowercase handle, a GitHub handle entry, or any name with a
# digit in it (e.g. "code 666"); personal names carry no digits.
NICK_RE = re.compile(r"^@?[a-z0-9][a-z0-9_.-]*$|\(GitHub user(?:\s*:\s*[^()]*)?\)$|\d")


def contributor_order_key(name):
    """Nicknames and GitHub handles first (easy to spot), then named people."""
    return (0 if NICK_RE.search(name) else 1, normalized_name(name))


def normalized_name(name):
    name = unicodedata.normalize("NFKD", name.strip()).casefold()
    name = "".join(char for char in name if not unicodedata.combining(char))
    return tuple("".join(char if char.isalnum() else " " for char in name).split())


def credit_keys(name):
    match = NAMED_GITHUB_USER_CREDIT_RE.match(name)
    if match:
        return {normalized_name(match.group(1)), normalized_name(match.group(2))}

    match = GITHUB_USER_CREDIT_RE.match(name)
    if match:
        return {normalized_name(match.group(1))}

    match = CREDIT_SUFFIX_RE.match(name)
    if not match:
        key = normalized_name(name)
        return {key} if key else set()

    keys = {normalized_name(match.group(1))}
    suffix = normalized_name(match.group(2))
    if suffix and suffix not in NON_ALIAS_CREDIT_SUFFIXES:
        keys.add(suffix)
    return {key for key in keys if key}


def node_text(node):
    return " ".join("".join(node.itertext()).split())


def news_non_person_attribution_names(credits_path):
    credits_path = Path(credits_path)
    if not credits_path.exists():
        return set()

    try:
        root = ET.parse(credits_path).getroot()
    except ET.ParseError as exc:
        raise CreditValidationError(f"cannot parse {credits_path}: {exc}") from exc

    names = set()
    for entry in root.findall(".//db:varlistentry", DOCBOOK):
        term = entry.find("db:term", DOCBOOK)
        if term is None or node_text(term) != "Corporate Sponsors":
            continue
        for simpara in entry.findall(".//db:simpara", DOCBOOK):
            text = node_text(simpara)
            suffix_match = re.search(
                r"\s*\((?:formerly|now)\s+([^()]*)\)\s*$", text, re.I
            )
            candidate_names = [text, re.sub(r"\s*\([^()]*\)\s*$", "", text).strip()]
            if suffix_match:
                candidate_names.append(suffix_match.group(1).strip())
            for name in candidate_names:
                key = normalized_name(name)
                if key:
                    names.add(key)
    return names


def person_is_credited(name, credits):
    return normalized_name(name) in credits


def credit_member_text(node):
    name = "".join(node.itertext()).strip()
    links = node.findall(".//db:link", DOCBOOK)
    for link in links:
        href = link.get(XLINK_HREF, "")
        if TRACKER_PATH_RE.search(urlsplit(href).path):
            raise CreditValidationError(
                f"Contributor {name!r} links to {href}. Link to a profile or use plain text."
            )
    handles = GITHUB_MENTION_RE.findall(name)
    if handles and not (
        GITHUB_USER_CREDIT_RE.fullmatch(name)
        or NAMED_GITHUB_USER_CREDIT_RE.fullmatch(name)
    ):
        raise CreditValidationError(
            f"GitHub credit {name!r} must use '@handle (GitHub user)' or "
            "'@handle (GitHub user: partial name)'"
        )
    for handle in handles:
        expected_text = f"@{handle}"
        expected_href = f"https://github.com/{handle}"
        if not any(
            "".join(link.itertext()).strip() == expected_text
            and link.get(XLINK_HREF) == expected_href
            for link in links
        ):
            raise CreditValidationError(
                f"GitHub mention {expected_text} must link to {expected_href}"
            )
    return name


def contributor_credit_names(credits_path):
    try:
        root = ET.parse(credits_path).getroot()
    except (OSError, ET.ParseError) as exc:
        raise CreditValidationError(f"cannot parse {credits_path}: {exc}") from exc

    names = []
    for section in root.findall(".//db:section", DOCBOOK):
        section_id = section.get(XML_ID, "")
        if section_id == "psc" or section_id in {
            "credits_core_present",
            "credits_core_past",
        }:
            names.extend(
                credit_member_text(node)
                for node in section.findall(".//db:term", DOCBOOK)
            )
        elif section_id == "credits_other_contributors":
            names.extend(
                credit_member_text(node)
                for node in section.findall(".//db:simplelist/db:member", DOCBOOK)
            )

    credits = {}
    for name in names:
        for key in credit_keys(name):
            credits.setdefault(key, name)
    return credits


def credit_list_issues(credits_path):
    """Return duplicate and ordering errors in the maintained credit lists."""
    try:
        root = ET.parse(credits_path).getroot()
    except (OSError, ET.ParseError) as exc:
        raise CreditValidationError(f"cannot parse {credits_path}: {exc}") from exc

    issues = []
    lines = Path(credits_path).read_text(encoding="utf-8").splitlines()
    line_cursor = 0
    def line_of(name, start=0):
        plain = name.split(" (GitHub user", 1)[0].lstrip("@")
        for number in range(start, len(lines)):
            if plain and plain in lines[number]:
                return number + 1
        return 0

    seen = {}
    for section in root.findall(".//db:section", DOCBOOK):
        section_id = section.get(XML_ID, "")
        if section_id in {"psc", "credits_core_present", "credits_core_past"}:
            nodes = section.findall(".//db:term", DOCBOOK)
            kind = "person"
        elif section_id == "credits_other_contributors":
            nodes = section.findall(".//db:simplelist/db:member", DOCBOOK)
            kind = "person"
        else:
            continue
        section_names = []
        for node in nodes:
            name = credit_member_text(node)
            section_names.append(name)
            current_line = line_of(name, line_cursor)
            line_cursor = max(line_cursor, current_line)
            own_keys = set()
            for key in credit_keys(name):
                if key in own_keys:
                    continue
                own_keys.add(key)
                if key in seen:
                    old_name, old_line = seen[key]
                    issues.append(f"duplicate person {name!r} at lines {old_line} and {current_line}")
                else:
                    seen[key] = (name, current_line)

        # PSC and core team lists are deliberately curated, not alphabetical.
        if section_id == "credits_other_contributors":
            previous = None
            for name in section_names:
                key = contributor_order_key(name)
                if previous is not None and key < previous[0]:
                    issues.append(f"out of order {name!r}; should follow {previous[1]!r}")
                    break
                previous = (key, name)

    # Sponsor list is a separate alphabetical list of organization names.
    for entry in root.findall(".//db:varlistentry", DOCBOOK):
        term = entry.find("db:term", DOCBOOK)
        if term is None or node_text(term) != "Corporate Sponsors":
            continue
        nodes = entry.findall(".//db:itemizedlist/db:listitem/db:simpara", DOCBOOK)
        previous = None
        order_found = False
        org_seen = {}
        for node in nodes:
            name = node_text(node)
            key = normalized_name(name)
            current_line = line_of(name, line_cursor)
            line_cursor = max(line_cursor, current_line)
            if key in org_seen:
                issues.append(f"duplicate organization {name!r} at lines {org_seen[key]} and {current_line}")
            else:
                org_seen[key] = current_line
            if previous is not None and key < previous[0] and not order_found:
                issues.append(f"out of order organization {name!r}; should follow {previous[1]!r}")
                order_found = True
            previous = (key, name)
    return issues


def fix_credit_lists(credits_path):
    """Repair the two alphabetical lists without reserializing their XML."""
    path = Path(credits_path)
    data = path.read_text(encoding="utf-8")
    lines = data.splitlines(keepends=True)

    def row_name(row, tag):
        try:
            wrapped = ET.fromstring(f'<root xmlns="http://docbook.org/ns/docbook" xmlns:xlink="http://www.w3.org/1999/xlink">{row}</root>')
        except ET.ParseError as exc:
            raise CreditValidationError(f"cannot parse credit row: {exc}") from exc
        node = wrapped.find(f".//db:{tag}", DOCBOOK)
        return node_text(node) if node is not None else ""

    def repair(start, end, tag, kind):
        pattern = re.compile(rf"^\s*<{tag}\b.*</{tag}>\s*(?:\r?\n)?$")
        rows = [(i, line) for i, line in enumerate(lines[start:end], start) if pattern.match(line)]
        if not rows:
            return
        chosen = []
        for _, row in rows:
            name = row_name(row, "member" if tag == "member" else "listitem")
            keys = credit_keys(name) if kind == "person" else {normalized_name(name)}
            if tag == "member" and any(key in core_people for key in keys):
                continue
            match = next((i for i, (old_row, old_keys) in enumerate(chosen) if keys & old_keys), None)
            if match is None:
                chosen.append((row, keys))
            elif row.count("<link") > chosen[match][0].count("<link"):
                chosen[match] = (row, chosen[match][1] | keys)
            else:
                chosen[match] = (chosen[match][0], chosen[match][1] | keys)
        kept = [item[0] for item in chosen]
        if tag == "member":
            kept.sort(key=lambda r: contributor_order_key(row_name(r, "member")))
        else:
            kept.sort(key=lambda r: normalized_name(row_name(r, "listitem")))
        first, last = rows[0][0], rows[-1][0]
        lines[first:last+1] = kept

    text = "".join(lines)
    # Fix row groups through byte-preserving line slices.
    lines = text.splitlines(keepends=True)
    core_people = set()
    for section in ET.parse(path).getroot().findall(".//db:section", DOCBOOK):
        if section.get(XML_ID, "") in {"credits_core_present", "credits_core_past"}:
            for node in section.findall(".//db:term", DOCBOOK):
                core_people.update(credit_keys(node_text(node)))
    other_section = next((i for i, line in enumerate(lines) if 'xml:id="credits_other_contributors"' in line), -1)
    if other_section >= 0:
        simple = next((i for i in range(other_section, len(lines)) if "<simplelist" in lines[i]), -1)
        close = next((i for i in range(simple + 1, len(lines)) if "</simplelist>" in lines[i]), -1)
        if simple >= 0 and close >= 0:
            repair(simple + 1, close, "member", "person")
    sponsor = next((i for i, line in enumerate(lines) if "<term>Corporate Sponsors</term>" in line), -1)
    if sponsor >= 0:
        begin = next((i for i in range(sponsor, len(lines)) if "<itemizedlist>" in lines[i]), -1)
        end = next((i for i in range(begin + 1, len(lines)) if "</itemizedlist>" in lines[i]), -1)
        if begin >= 0 and end >= 0:
            repair(begin + 1, end, "listitem", "organization")
    path.write_text("".join(lines), encoding="utf-8")


def add_contributor(contributors, name, source_kind, source_detail):
    key = normalized_name(name)
    if not key:
        return
    contributor = contributors.setdefault(key, Contributor(name=name, sources={}))
    contributor.sources.setdefault(source_kind, source_detail)


def non_human_identity(name, email):
    return (
        email.strip().casefold() in NON_HUMAN_EMAILS
        or normalized_name(name) in NON_HUMAN_NAMES
    )


def git_author_contributors(repo, revision):
    output = git(
        repo,
        "log",
        revision,
        "--no-merges",
        "--use-mailmap",
        f"--format=%aN%x1f%aE%x1f%H%x1e",
    )
    authors = []
    for record in output.split(AUTHOR_RECORD_SEPARATOR):
        fields = record.strip("\n").split(AUTHOR_FIELD_SEPARATOR)
        if len(fields) != 3:
            continue
        name, email, commit = fields
        if not non_human_identity(name, email):
            authors.append((name, email, commit))
    return authors


def coauthor_identities(repo, revision):
    output = git(
        repo,
        "log",
        revision,
        "--format=%H%x1f%(trailers:key=Co-authored-by,valueonly,"
        "separator=%x1d)%x1e",
    )
    identities = []
    for record in output.split(AUTHOR_RECORD_SEPARATOR):
        fields = record.strip("\n").split(AUTHOR_FIELD_SEPARATOR, 1)
        if len(fields) != 2:
            continue
        commit, trailers = fields
        for trailer in trailers.split(TRAILER_SEPARATOR):
            match = IDENTITY_RE.match(trailer.strip())
            if match:
                identities.append((match.group(1), match.group(2), commit))

    if not identities:
        return []

    mailmap_input = "".join(f"{name} <{email}>\n" for name, email, _ in identities)
    mapped = git(repo, "check-mailmap", "--stdin", input_text=mailmap_input).splitlines()
    normalized = []
    for mapped_identity, (_, _, commit) in zip(mapped, identities):
        match = IDENTITY_RE.match(mapped_identity)
        if match and not non_human_identity(match.group(1), match.group(2)):
            normalized.append((match.group(1).strip(), match.group(2), commit))
    return normalized


def unreleased_news_lines(news_path):
    try:
        lines = news_path.read_text(encoding="utf-8").splitlines()
    except OSError as exc:
        raise CreditValidationError(f"cannot read {news_path}: {exc}") from exc

    for index, line in enumerate(lines):
        stripped = line.strip()
        if RELEASE_DATE_RE.fullmatch(stripped) and "xx" not in stripped.casefold():
            return lines[: max(0, index - 1)]
    return lines


def unreleased_news_lines_from_text(text):
    lines = text.splitlines()
    for index, line in enumerate(lines):
        stripped = line.strip()
        if RELEASE_DATE_RE.fullmatch(stripped) and "xx" not in stripped.casefold():
            return lines[: max(0, index - 1)]
    return lines


def news_entry_texts(lines):
    entries = []
    current = []
    for line in lines:
        if BULLET_RE.match(line):
            if current:
                entries.append(" ".join(item.strip() for item in current))
            current = [line]
        elif current and (not line.strip() or line.lstrip().startswith("*")):
            entries.append(" ".join(item.strip() for item in current))
            current = []
        elif current:
            current.append(line)
    if current:
        entries.append(" ".join(item.strip() for item in current))
    return entries


def news_credit_start(flat):
    """Find the opening parenthesis of the final credit, including nested names."""
    if flat.endswith(")"):
        depth = 0
        for index in range(len(flat) - 1, -1, -1):
            depth += (flat[index] == ")") - (flat[index] == "(")
            if depth == 0:
                return index
    return None


def strip_news_affiliations(value, organizations, contributors):
    # Match the longest known organization name first. The comma in
    # "ISciences, LLC" is part of the name, unlike the one before a reporter.
    people, *parts = value.split("/")
    for part in parts:
        separators = list(NEWS_PERSON_SEPARATOR_RE.finditer(part))
        ends = [m.start() for m in separators] + [len(part)]
        for end in reversed(ends):
            if normalized_name(part[:end]) in organizations:
                break
        else:
            # Commas separate people. Keep conjunctions and legal suffixes
            # inside unfamiliar organization names, e.g. "Maps & Data, LLC".
            end = len(part)
            for separator, stop in zip(separators, ends[1:]):
                following = part[separator.end():stop].strip()
                if (separator.group().strip() == ";" or
                        person_is_credited(following, contributors) or
                        ("," in separator.group() and
                         not re.fullmatch(r"(?:Inc|LLC|Ltd|Corp)\.?", following, re.I))):
                    end = separator.start()
                    break
            name = part[:ends[0]].strip()
            if not name:
                raise CreditValidationError("Expected an organization after '/' in NEWS")
            if person_is_credited(name, contributors):
                raise CreditValidationError(
                    f"{name!r} is a contributor. Use a comma between people in NEWS."
                )
        people += part[end:]
    return people


def split_news_people(value, non_person_names=None, contributors=None):
    default_credits = Path(__file__).resolve().parents[2] / "doc" / "credits.xml"
    if non_person_names is None:
        non_person_names = news_non_person_attribution_names(default_credits)
    if contributors is None:
        contributors = contributor_credit_names(default_credits)
    value = strip_news_affiliations(value, non_person_names, contributors)
    people = []
    for candidate in NEWS_PERSON_SEPARATOR_RE.split(value):
        candidate = re.sub(r"^\s*and\s+", "", candidate, flags=re.I)
        candidate = re.sub(
            r"^\s*(?:reported|requested|fixed|patched|implemented)\s+by\s+",
            "",
            candidate,
            flags=re.I,
        ).strip()
        if not candidate or normalized_name(candidate) in non_person_names:
            continue
        if TECHNICAL_NEWS_RE.search(candidate):
            continue
        if NON_PERSON_NEWS_RE.search(candidate):
            raise CreditValidationError(
                f"NEWS attribution {candidate!r} looks like an organization. "
                "Write affiliations as Name / Organization."
            )
        candidate = re.sub(r"\s+(?:from|of)\s+.*$", "", candidate, flags=re.I).strip()
        if normalized_name(candidate) in non_person_names or TECHNICAL_NEWS_RE.search(candidate):
            continue
        if normalized_name(candidate) and re.search(
            r"[^\W\d_]", candidate, re.UNICODE
        ):
            people.append(candidate)
    return people


def news_contributors(news_path, credits):
    news_path = Path(news_path)
    non_person_names = news_non_person_attribution_names(
        news_path.parent / "doc" / "credits.xml"
    )
    lines = unreleased_news_lines(news_path)
    contributors = []
    current = []
    current_line = None

    def finish_entry():
        nonlocal current, current_line
        if current:
            text = " ".join(line.strip() for line in current)
            start = news_credit_start(text)
            if start and text[start - 1].isspace():
                contributors.extend(
                    (name, current_line)
                    for name in split_news_people(text[start + 1:-1], non_person_names, credits)
                )
        current = []
        current_line = None

    for line_number, line in enumerate(lines, 1):
        if BULLET_RE.match(line):
            finish_entry()
            current = [line]
            current_line = line_number
            continue
        if current and (not line.strip() or line.lstrip().startswith("*")):
            finish_entry()
        elif current:
            current.append(line)
        else:
            match = NEWS_TEAM_RE.match(line)
            if match:
                contributors.extend(
                    (name, line_number)
                    for name in split_news_people(match.group(1), non_person_names, credits)
                )
    finish_entry()
    return contributors


def validate(repo, revision="HEAD", require_full_history=True):
    repo = Path(repo).resolve()
    prefix = git(repo, "rev-parse", "--show-prefix").strip()
    if prefix:
        top_level = git(repo, "rev-parse", "--show-toplevel").strip()
        raise CreditValidationError(f"{repo} is not the Git worktree root ({top_level})")
    if require_full_history:
        shallow = git(repo, "rev-parse", "--is-shallow-repository").strip()
        if shallow == "true":
            raise CreditValidationError(
                "contributor validation requires a full, non-shallow Git history"
            )

    credits_path = repo / "doc" / "credits.xml"
    news_path = repo / "NEWS"
    credits = contributor_credit_names(credits_path)
    contributors = {}

    authors = git_author_contributors(repo, revision)
    for name, _email, commit in authors:
        add_contributor(contributors, name, "Git author", commit[:12])

    coauthors = coauthor_identities(repo, revision)
    for name, _email, commit in coauthors:
        add_contributor(contributors, name, "Git co-author", commit[:12])

    news_people = news_contributors(news_path, credits)
    for name, line_number in news_people:
        add_contributor(contributors, name, "unreleased NEWS", f"line {line_number}")

    missing = sorted(
        (
            contributor
            for contributor in contributors.values()
            if not person_is_credited(contributor.name, credits)
        ),
        key=lambda contributor: normalized_name(contributor.name),
    )
    return ValidationResult(
        contributors=contributors,
        credits=credits,
        missing=missing,
        git_authors=len({normalized_name(name) for name, _email, _commit in authors}),
        git_coauthors=len(
            {normalized_name(name) for name, _email, _commit in coauthors}
        ),
        news_contributors=len({normalized_name(name) for name, _line in news_people}),
    )


def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="Check that PostGIS Git and NEWS contributors are credited in the manual."
    )
    parser.add_argument(
        "--repo",
        type=Path,
        default=Path(__file__).resolve().parents[2],
        help="PostGIS worktree root (default: repository containing this script)",
    )
    parser.add_argument(
        "--revision",
        default="HEAD",
        help="Git revision whose reachable history is checked (default: HEAD)",
    )
    parser.add_argument("--fix", action="store_true", help="remove duplicate entries and sort maintained credit lists in place")
    return parser.parse_args(argv)


def main(argv=None):
    args = parse_args(argv)
    credits_path = args.repo / "doc" / "credits.xml"
    if args.fix:
        try:
            fix_credit_lists(credits_path)
        except CreditValidationError as exc:
            print(f"FAIL: {exc}", file=sys.stderr)
            return 2
    try:
        list_issues = credit_list_issues(credits_path)
        result = validate(args.repo, args.revision)
    except CreditValidationError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 2

    if list_issues:
        print("FAIL: doc/credits.xml has duplicate or out-of-order entries:", file=sys.stderr)
        for issue in list_issues:
            print(f"  - {issue}", file=sys.stderr)
        return 1
    if result.missing:
        print(
            f"FAIL: doc/credits.xml is missing {len(result.missing)} contributor(s):",
            file=sys.stderr,
        )
        for contributor in result.missing:
            evidence = ", ".join(
                f"{kind} {detail}" for kind, detail in contributor.sources.items()
            )
            print(f"  - {contributor.name} ({evidence})", file=sys.stderr)
        print(
            "Add each canonical display name to the manual credits, or normalize an alias in .mailmap.",
            file=sys.stderr,
        )
        return 1

    print(
        "PASS: all contributors are credited "
        f"({result.git_authors} Git authors, "
        f"{result.git_coauthors} Git co-authors, "
        f"{result.news_contributors} unreleased NEWS contributors; "
        f"{len(set(result.credits.values()))} manual credit entries)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

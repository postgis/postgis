#!/usr/bin/env python3
"""Validate changed entries in the current unreleased NEWS section."""
import argparse
import re
import subprocess
import sys
from pathlib import Path

from check_contributor_credits import (
    BULLET_RE,
    CreditValidationError,
    contributor_credit_names,
    news_credit_start,
    news_entry_texts,
    news_non_person_attribution_names,
    split_news_people,
    unreleased_news_lines,
    unreleased_news_lines_from_text,
)

INDENT = 10
TICKET = re.compile(r"^\s*-\s+(?:#\d{4,}|GT-\d{3,}|GH-\d{3,}),\s+")


def entries(lines):
    result, current = [], []
    for line in lines:
        if BULLET_RE.match(line):
            if current:
                result.append(current)
            current = [line]
        elif current and (not line.strip() or line.lstrip().startswith("*")):
            result.append(current)
            current = []
        elif current:
            current.append(line)
    if current:
        result.append(current)
    return result


def check_ticket(entry):
    return [] if TICKET.match(entry[0]) else ["entry must start with #NNNN, GT-NNN, or GH-NNN"]


def check_credit(entry, sponsors=None, contributors=None):
    """The entry ends with one credit group; the title may hold parentheses of its own."""
    flat = " ".join(line.strip() for line in entry).rstrip()
    start = news_credit_start(flat)
    if start is None or not flat[start - 1].isspace():
        return ["entry must end with exactly one credit group"]
    if re.search(r"\((?:reported|requested|fixed|implemented) by [^()]*\)\s*$", flat[:start]):
        return ["entry must end with exactly one credit group"]
    credit = flat[start + 1:-1]
    # A fix is "reported by A; fixed by B", a feature "requested by A; implemented by B".
    combined = ((credit.startswith("reported by ") and "; fixed by " in credit) or
                (credit.startswith("requested by ") and "; implemented by " in credit))
    if not combined and re.match(r"^(?:reported|requested|fixed|implemented) by ", credit):
        return ["credit group must use the combined reported by / fixed by form"]
    try:
        people = split_news_people(credit, sponsors, contributors)
    except CreditValidationError as exc:
        return [str(exc)]
    keys = [re.sub(r"\W+", " ", person).strip().casefold() for person in people]
    if len(keys) != len(set(keys)):
        return ["credit group names a person more than once"]
    return []


def check_layout(entry):
    errors = []
    for index, line in enumerate(entry):
        if len(line) > 80:
            errors.append("entry line exceeds 80 columns")
        if index and line.strip() and len(line) - len(line.lstrip()) != INDENT:
            errors.append(f"continuation line must be indented {INDENT} spaces")
    return errors


def check_blank_list(lines):
    errors = []
    for index, line in enumerate(lines):
        if line.strip():
            continue
        before = next((x for x in reversed(lines[:index]) if x.strip()), "")
        after = next((x for x in lines[index + 1:] if x.strip()), "")
        if BULLET_RE.match(before) or (before.startswith("          ") and after.startswith(" - ")):
            if BULLET_RE.match(after):
                errors.append("blank line inside NEWS entry list")
    return errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--base-ref")
    parser.add_argument("news", nargs="?", default="NEWS")
    args = parser.parse_args()
    path = Path(args.news).resolve()
    repo = path.parent
    try:
        current_lines = unreleased_news_lines(path)
        credits = repo / "doc" / "credits.xml"
        sponsors = news_non_person_attribution_names(credits)
        contributors = contributor_credit_names(credits) if credits.exists() else {}
        if args.base_ref:
            base_text = subprocess.run(["git", "show", f"{args.base_ref}:NEWS"], cwd=repo,
                                       check=True, text=True, capture_output=True).stdout
            base_entries = news_entry_texts(unreleased_news_lines_from_text(base_text))
        else:
            base_entries = []
    except (OSError, subprocess.CalledProcessError, CreditValidationError) as exc:
        print(f"FAIL: cannot read NEWS/base: {exc}")
        return 1
    current_entries = entries(current_lines)
    # Compare prose and attribution independently of wrapping; layout is checked
    # on the current unreleased list so rewrapping itself is still validated.
    semantic = lambda entry: re.sub(r"\s+", " ", " ".join(line.strip() for line in entry)).strip()
    old = {re.sub(r"\s+", " ", entry).strip() for entry in base_entries}
    changed = [entry for entry in current_entries if semantic(entry) not in old]
    errors = []
    for entry in changed:
        head = entry[0]
        errors.extend((head, message) for message in check_ticket(entry))
        errors.extend((head, message) for message in check_credit(entry, sponsors, contributors))
    for entry in current_entries:
        errors.extend((entry[0], message) for message in check_layout(entry))
    errors.extend(("NEWS", message) for message in check_blank_list(current_lines))
    for head, message in errors:
        print(f"FAIL: {message}: {head}")
    if errors:
        return 1
    print(f"PASS: {len(changed)} changed unreleased NEWS entries satisfy entry rules")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

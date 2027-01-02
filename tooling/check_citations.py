#!/usr/bin/env python3
"""BTS-PQ-1 Task 0.4: Citation ledger checker.

Verifies that every [R-nnn] citation token in docs/ resolves to a ledger entry
in docs/references.json. Entries with status 'unresolved' must not be cited
with the word 'final' (indicating the claim is treated as settled).

Usage:
    python3 tooling/check_citations.py [--check] [docs_dir]

Exit codes:
    0 - all citations resolve
    1 - unresolved citations found
"""

import json
import os
import re
import sys


def load_ledger(ledger_path):
    """Load the citation ledger from references.json."""
    with open(ledger_path) as f:
        data = json.load(f)
    return data.get("references", {})


def find_citation_tokens(docs_dir):
    """Find all [R-nnn] tokens in markdown files under docs_dir."""
    tokens = set()
    for root, _, files in os.walk(docs_dir):
        for fname in files:
            if not fname.endswith(".md"):
                continue
            fpath = os.path.join(root, fname)
            with open(fpath) as f:
                content = f.read()
            for match in re.finditer(r"\[R-(\d+)\]", content):
                tokens.add(int(match.group(1)))
    return sorted(tokens)


def check_citations(docs_dir, ledger_path):
    """Check all citation tokens in docs_dir against the ledger."""
    ledger = load_ledger(ledger_path)
    tokens = find_citation_tokens(docs_dir)

    errors = []
    for token_num in tokens:
        token_id = f"R-{token_num:03d}"
        if token_id not in ledger:
            errors.append(f"Unresolved citation: {token_id} not found in references.json")
            continue

        entry = ledger[token_id]
        if entry.get("status") == "unresolved":
            # Check if the unresolved entry is cited with the word "final"
            # (which would mean the claim is treated as settled)
            for root, _, files in os.walk(docs_dir):
                for fname in files:
                    if not fname.endswith(".md"):
                        continue
                    fpath = os.path.join(root, fname)
                    with open(fpath) as f:
                        content = f.read()
                    # Check if [R-nnn] appears near the word "final"
                    for match in re.finditer(r"\[R-" + str(token_num) + r"\]", content):
                        start = max(0, match.start() - 100)
                        end = min(len(content), match.end() + 100)
                        context = content[start:end].lower()
                        if "final" in context:
                            errors.append(
                                f"Unresolved citation {token_id} cited as final in {fpath}"
                            )

    return errors


def main():
    docs_dir = sys.argv[1] if len(sys.argv) > 1 else "docs"
    ledger_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(docs_dir, "references.json")

    if not os.path.exists(ledger_path):
        print(f"Error: ledger file not found: {ledger_path}")
        return 1

    errors = check_citations(docs_dir, ledger_path)

    if errors:
        print("Citation check FAILED:")
        for error in errors:
            print(f"  {error}")
        return 1

    print("Citation check PASSED: all citations resolve.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
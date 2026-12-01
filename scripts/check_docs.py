#!/usr/bin/env python3
"""Check relative Markdown file links without third-party dependencies."""

import os
from pathlib import Path
import re
import sys
from urllib.parse import unquote, urlsplit


ROOT = Path(__file__).resolve().parents[1]
# .claude holds agent worktrees: other checkouts, not this tree's documents.
# third_party holds external repositories cloned by make hammer-flow.
SKIP = {".git", ".claude", ".venv", "venv", "__pycache__", "build", "runs", "third_party"}
LINK = re.compile(r"!?\[[^\]\n]*\]\(([^)\n]+)\)")


def main():
    errors = []
    documents = 0
    links = 0
    for directory, children, filenames in os.walk(ROOT):
        children[:] = sorted(name for name in children if name not in SKIP)
        for filename in sorted(filenames):
            if not filename.endswith(".md"):
                continue
            document = Path(directory) / filename
            documents += 1
            fenced = False
            for number, line in enumerate(document.read_text(encoding="utf-8").splitlines(), 1):
                if line.lstrip().startswith(("```", "~~~")):
                    fenced = not fenced
                    continue
                if fenced:
                    continue
                for match in LINK.finditer(line):
                    # Optional Markdown link titles follow a whitespace separator.
                    raw = match.group(1).strip()
                    if raw.startswith("<") and ">" in raw:
                        target = raw[1:raw.index(">")]
                    else:
                        target = raw.split()[0] if raw else ""
                    parsed = urlsplit(target)
                    if parsed.scheme or parsed.netloc or not parsed.path:
                        continue
                    links += 1
                    destination = document.parent / unquote(parsed.path)
                    if not destination.exists():
                        errors.append("{}:{}: missing link target {}".format(
                            document.relative_to(ROOT), number, target))
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print("Checked {} Markdown documents and {} local file links.".format(documents, links))
    return 0


if __name__ == "__main__":
    sys.exit(main())

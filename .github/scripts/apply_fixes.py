#!/usr/bin/env python3
# Applies the fixes exported by run_tidy.py, one git commit per check.
#   apply_fixes.py <fixes dir> <repo root> <checks>
# Each fix is applied once even if several translation units exported it
# (headers), fixes overlapping an earlier one are skipped, and the offsets
# of a later check are shifted by the edits already made in that file.
import os
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

import yaml

fixes_dir, root, checks = sys.argv[1], Path(sys.argv[2]).resolve(), sys.argv[3].split(",")


def relative(path):
    p = Path(os.path.normpath(path)).resolve()
    try:
        rel = p.relative_to(root).as_posix()
    except ValueError:
        return None
    if not rel.startswith("toonz/sources/"):
        return None
    return rel


# check -> file -> set of (offset, length, text)
fixes = defaultdict(lambda: defaultdict(set))
for f in sorted(Path(fixes_dir).glob("*.yaml")):
    data = yaml.safe_load(f.read_text(encoding="utf-8", errors="replace")) or {}
    for d in data.get("Diagnostics") or []:
        name = d.get("DiagnosticName")
        msg = d.get("DiagnosticMessage") or {}
        for r in msg.get("Replacements") or []:
            rel = relative(r["FilePath"])
            if rel:
                fixes[name][rel].add((r["Offset"], r["Length"], r["ReplacementText"]))

done = defaultdict(list)  # file -> [(original offset, length, delta)]


def shifted(path, offset):
    return offset + sum(delta for o, _, delta in done[path] if o < offset)


def overlaps(path, offset, length):
    for o, l, _ in done[path]:
        if offset < o + max(l, 1) and o < offset + max(length, 1):
            return True
    return False


for check in checks:
    if check not in fixes:
        print(f"{check}: no fix")
        continue
    applied = skipped = 0
    for path, reps in sorted(fixes[check].items()):
        data = (root / path).read_bytes()
        reps = sorted(reps)
        taken = []
        for offset, length, text in reps:
            if overlaps(path, offset, length) or any(offset < o + max(l, 1) and o < offset + max(length, 1) for o, l, _ in taken):
                skipped += 1
                continue
            taken.append((offset, length, text))
        for offset, length, text in sorted(taken, reverse=True):
            start = shifted(path, offset)
            data = data[:start] + text.encode("utf-8") + data[start + length:]
        for offset, length, text in taken:
            done[path].append((offset, length, len(text.encode("utf-8")) - length))
        applied += len(taken)
        (root / path).write_bytes(data)
    print(f"{check}: {applied} fixes applied, {skipped} skipped")
    subprocess.run(["git", "add", "-A", "toonz/sources"], cwd=root, check=True)
    if subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=root).returncode:
        msg = f"Apply clang-tidy {check} fixes\n\n{os.environ.get('FIX_TRAILER', '')}".rstrip() + "\n"
        subprocess.run(["git", "commit", "-q", "-F", "-"], input=msg.encode(), cwd=root, check=True)

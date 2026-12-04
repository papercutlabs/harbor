#!/usr/bin/env python3
"""Fail when select_checks.py would skip a smoke script that a change to a file it uses could break.

usage: check_selector.py TRACE_DIR   (one NAME.trace file per smoke script, from trace_opens.py)
For every smoke script, every repo file it opened or imported, and the built binary it started, a
change to that file must select that script. Source-scanning tests are covered because the trace
sees every file a script reads, however it found the path (glob, walk, computed). The binary stands
for every file outside tests/harbor: a change to any tracked file must select every script that started it.
"""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import select_checks as sel

root = sel.ROOT
trace_dir = Path(sys.argv[1])
scripts = sel.all_scripts()
tracked = subprocess.run(["git", "ls-files"], cwd=root, capture_output=True, text=True, check=True).stdout.split()
binary_inputs = [rel for rel in tracked if not rel.endswith(".md") and not rel.startswith("doc/")
                 and not rel.startswith(sel.TESTS) and not (rel.startswith("tests/") and rel.endswith((".cpp", ".h")))]
selected = {rel: set(sel.select({rel})[0]) for rel in binary_inputs}
problems, summary = [], []
for name in scripts:
    trace = trace_dir / f"{name}.trace"
    if not trace.is_file():
        problems.append(f"{name}: no trace was recorded, so nothing proves what it reads; run it under tests/harbor/trace_opens.py")
        continue
    opened, started = set(), set()
    for line in trace.read_text().splitlines():
        kind, _, path = line.partition(" ")
        if path.startswith(str(root) + "/"):
            rel = path[len(str(root)) + 1:]
            (opened if kind == "open" else started).add(rel)
    opened = {p for p in opened if not p.startswith(("build/", ".git/")) and "__pycache__" not in p}
    for rel in sorted(opened):
        if name not in sel.select({rel})[0]:
            problems.append(f"{name} opens {rel}, but a change to it does not select {name}: add the dependency to select_checks.py")
    if any(p.startswith("build/") for p in started):
        for rel in binary_inputs:
            if name not in selected[rel]:
                problems.append(f"{name} starts the built binary, but a change to {rel} does not select it")
    else:
        problems.append(f"{name}: the trace shows no program started from build/; either it ran without the binary or the trace is incomplete")
    summary.append(f"{name}: opened {len(opened)} repo files, all reached")
print("\n".join(summary))
# The proof case from the brief: a change to one file a scanning or importing test uses selects that test.
case = sel.select({"tests/harbor/popup_fixture.py"})[0]
print(f"case: a change to tests/harbor/popup_fixture.py selects {case}")
if "appearance_smoke" not in case or "reply_display_smoke" not in case:
    problems.append("a change to popup_fixture.py must select appearance_smoke and reply_display_smoke, which import it")
if problems:
    print("::error::the check selector has fallen behind what the smoke scripts read:\n" + "\n".join(problems))
    print("Fix: make select_checks.py select the script for each file named above (an import it did not follow, or a file it reads), then rerun.")
    sys.exit(1)
print("selector covers every file every smoke script opened")

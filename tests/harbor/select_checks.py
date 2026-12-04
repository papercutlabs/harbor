#!/usr/bin/env python3
"""Pick the smoke scripts and the ctest run a change needs (PCL-1648, principle 3).

A smoke script drives the built harbor binary, and that binary is built from everything outside
tests/harbor, so a change to any such file runs every script. Only a change confined to the test
files narrows the run:
  - a smoke script, or a Python module it imports (anywhere in its code, function-level imports
    included, followed to the end of the chain): the scripts whose import chain reaches that file;
  - a native test source (tests/harbor/*_test.cpp, tests/*.cpp, tests/unittest.h): the ctest run only;
  - any other file: every script and the ctest run.
check_selector.py proves the rule against a trace of the files each script opens.

usage: select_checks.py [--base REF | --files F...]   prints SMOKE=<names>, CTEST=<0|1>, WHY=<reason>
       and appends them to $GITHUB_OUTPUT when it is set. Without a base or files it selects everything.
"""
import ast
import os
import subprocess
import sys
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TESTS = "tests/harbor/"


@lru_cache(maxsize=None)
def all_scripts():
    return tuple((ROOT / TESTS / "smoke_scripts.txt").read_text().split())


@lru_cache(maxsize=None)
def imports(rel):
    """Repo-relative test modules a file imports, from every import statement in it."""
    found = set()
    for node in ast.walk(ast.parse((ROOT / rel).read_text())):
        names = []
        if isinstance(node, ast.Import):
            names = [a.name for a in node.names]
        elif isinstance(node, ast.ImportFrom):
            names = [node.module or ""] + [a.name for a in node.names]
        for name in names:
            candidate = TESTS + name.split(".")[0] + ".py"
            if name and (ROOT / candidate).is_file():
                found.add(candidate)
    return frozenset(found)


@lru_cache(maxsize=None)
def closure(rel):
    seen, todo = set(), [rel]
    while todo:
        current = todo.pop()
        if current not in seen:
            seen.add(current)
            todo.extend(imports(current))
    return frozenset(seen)


def select(changed):
    """Return (smoke script names, whether ctest runs, reason) for a set of changed repo paths."""
    everything = list(all_scripts())
    smoke, ctest = set(), False
    for path in changed:
        if (path.endswith(".md") or path.startswith("doc/")) and not path.startswith("tests/"):
            continue
        if path.startswith(TESTS) and path.endswith(".py") and path != TESTS + "smoke_scripts.txt":
            smoke |= {s for s in everything if path in closure(TESTS + s + ".py")}
        elif (path.endswith(".cpp") and path.startswith(("tests/harbor/", "tests/")) and path.count("/") <= 2) \
                or path == "tests/unittest.h":
            ctest = True
        else:
            return everything, True, f"{path} is built into the binary or sets how checks run: every check runs"
    return sorted(smoke), ctest, "only test files changed"


def changed_files(base):
    out = subprocess.run(["git", "diff", "--name-only", f"{base}...HEAD"], cwd=ROOT, check=True,
                         capture_output=True, text=True).stdout
    return out.split()


if __name__ == "__main__":
    args = sys.argv[1:]
    if args[:1] == ["--files"]:
        result = select(args[1:])
    elif args[:1] == ["--base"]:
        result = select(changed_files(args[1]))
    else:
        result = (all_scripts(), True, "no base given: every check runs")
    smoke, ctest, why = result
    lines = [f"SMOKE={' '.join(smoke)}", f"CTEST={int(ctest)}", f"WHY={why}"]
    print("\n".join(lines))
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a") as handle:
            handle.write("\n".join(lines) + "\n")

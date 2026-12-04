"""Temporary spike (PCL-1648): per-function coverage of each smoke script's run of the harbor binary."""
import json, os, random, shutil, subprocess, sys
from pathlib import Path

root = Path.cwd()
cov = Path(sys.argv[1])
build = root / "build"
scripts = (root / "tests/harbor/smoke_scripts.txt").read_text().split()
objdir = "CMakeFiles/harbor.dir"
funcs = {}  # script -> {(file, name): count}
report = []
for s in scripts:
    tree = cov / s / str(build).lstrip("/")
    gcdas = sorted((tree / objdir).rglob("*.gcda")) if (tree / objdir).is_dir() else []
    report.append(f"DATA {s}: {len(gcdas)} gcda files under GCOV_PREFIX")
    got = {}
    for gcda in gcdas:
        rel = gcda.relative_to(tree)
        gcno = build / rel.with_suffix(".gcno")
        if gcno.is_file():
            shutil.copy(gcno, gcda.with_suffix(".gcno"))
        out = subprocess.run(["gcov", "--json-format", "--stdout", str(gcda)], cwd=gcda.parent, capture_output=True, text=True)
        for line in out.stdout.splitlines():
            if not line.startswith("{"):
                continue
            for f in json.loads(line).get("files", []):
                name = f["file"]
                name = name[len(str(root)) + 1:] if name.startswith(str(root)) else name
                if name in ("src/harbor/harbor.cpp", "src/main.cpp", "src/ui.cpp") or name.startswith("src/harbor/"):
                    for fn in f.get("functions", []):
                        key = (name, fn.get("demangled_name") or fn["name"])
                        got[key] = got.get(key, 0) + fn["execution_count"]
    funcs[s] = got
print("\n".join(report))
files = ["src/harbor/harbor.cpp", "src/main.cpp", "src/ui.cpp"]
allfuncs = {}
for s, g in funcs.items():
    for (f, n), c in g.items():
        allfuncs.setdefault((f, n), set())
        if c > 0:
            allfuncs[(f, n)].add(s)
for f in files:
    total = [k for k in allfuncs if k[0] == f]
    hit = [k for k in total if allfuncs[k]]
    print(f"FILE {f}: {len(total)} functions in the instrumented build, {len(hit)} executed by at least one script")
for pair in (("reply_click_smoke", "reply_display_smoke"),):
    a, b = pair
    for f in files:
        ca = {k for k, c in funcs.get(a, {}).items() if k[0] == f and c > 0}
        cb = {k for k, c in funcs.get(b, {}).items() if k[0] == f and c > 0}
        print(f"PAIR {f}: {a} covers {len(ca)}, {b} covers {len(cb)}, shared {len(ca & cb)}")
H = "src/harbor/harbor.cpp"
hits = [k for k in allfuncs if k[0] == H and allfuncs[k]]
counts = sorted(len(allfuncs[k]) for k in hits)
if counts:
    q = lambda p: counts[min(len(counts) - 1, int(p * len(counts)))]
    print(f"HIST harbor.cpp executed functions: scripts covering each function: min {counts[0]}, p25 {q(.25)}, median {q(.5)}, p75 {q(.75)}, max {counts[-1]} of {len(scripts)}")
    for t in (1, 5, 10, 20, 28):
        print(f"HIST functions covered by <= {t} scripts: {sum(1 for c in counts if c <= t)} of {len(counts)}")
    random.seed(1)
    for k in (1, 3, 5):
        sizes = [len(set().union(*(allfuncs[x] for x in random.sample(hits, k)))) for _ in range(2000)]
        sizes.sort()
        print(f"SIM change touching {k} random executed harbor.cpp function(s): selects mean {sum(sizes)/len(sizes):.1f}, median {sizes[len(sizes)//2]}, p90 {sizes[int(.9*len(sizes))]} of {len(scripts)} scripts")
print("TOTALFUNCS harbor.cpp executed-or-not:", len([k for k in allfuncs if k[0] == H]))

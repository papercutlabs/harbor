"""Temporary (PCL-1648): run one smoke script and print where its time goes."""
import builtins, runpy, sys, time, atexit
from collections import defaultdict
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_smoke
T = native_smoke.Terminal
tot = defaultdict(lambda: [0, 0.0]); depth = [0]
def wrap(name):
    orig = getattr(T, name)
    def f(self, *a, **k):
        s = time.monotonic(); depth[0] += 1
        try: return orig(self, *a, **k)
        finally:
            depth[0] -= 1
            if depth[0] == 0:
                tot[name][0] += 1; tot[name][1] += time.monotonic() - s
    setattr(T, name, f)
for n in ('__init__', 'send', 'expect', 'expect_gone', 'picker', 'click_text', 'delivered', 'snapshot', 'close', 'wait_backend_shutdown', 'pump', 'resize'):
    if hasattr(T, n): wrap(n)
t0 = time.monotonic(); last = [t0]; label = Path(sys.argv[1]).stem
real_print = builtins.print
def p(*a, **k):
    now = time.monotonic()
    real_print(f'TIMING {label} +{now - t0:6.1f}s (step {now - last[0]:5.1f}s) |', *a, **k); last[0] = now
builtins.print = p
def report():
    real_print(f'TIMING {label} TOTAL {time.monotonic() - t0:.1f}s; time inside Terminal methods (outermost call):')
    for n, (c, s) in sorted(tot.items(), key=lambda x: -x[1][1]): real_print(f'TIMING {label}   {n:24s} calls={c:5d} total={s:6.1f}s')
atexit.register(report)
sys.argv = sys.argv[1:]
runpy.run_path(sys.argv[0], run_name='__main__')

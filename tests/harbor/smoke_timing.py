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
feed = [0, 0.0]
_feed = native_smoke.HarborStream.feed
def timed_feed(self, *a, **k):
    s = time.monotonic()
    try: return _feed(self, *a, **k)
    finally: feed[0] += 1; feed[1] += time.monotonic() - s
native_smoke.HarborStream.feed = timed_feed
import os
sends = defaultdict(lambda: [0, 0.0])
sites = defaultdict(lambda: [0, 0.0])
def measured_send(self, data, wait=None, paints=.15):
    before = len(self.raw); start = time.monotonic()
    os.write(self.master, data.encode() if isinstance(data, str) else data)
    if wait is not None: return self.pump(wait)
    deadline = start + (3 if paints is True else paints)
    gave_up = False
    while len(self.raw) == before:
        if time.monotonic() >= deadline:
            if paints is not True: gave_up = True; break
            raise AssertionError((f'waited 3 s after input {data!r}', self.text))
        self.pump(.01)
    first = time.monotonic() - start
    while True:
        seen = len(self.raw); self.pump(.02)
        if len(self.raw) == seen: break
    total = time.monotonic() - start
    kind = 'no repaint (gave up after paints)' if gave_up else 'repaint'
    if gave_up and paints:
        fr = sys._getframe(1)
        while fr.f_code.co_filename.endswith('smoke_timing.py') or fr.f_code.co_filename.endswith('native_smoke.py') and fr.f_code.co_name in ('send', 'click_text', 'picker', 'clear_draft', 'message_tool', 'delivered', 'resize'):
            fr = fr.f_back
        site = f'{Path(fr.f_code.co_filename).name}:{fr.f_lineno} in {fr.f_code.co_name}'
        sites[site][0] += 1; sites[site][1] += total
    import re
    raw = data if isinstance(data, str) else data.decode('latin1')
    m = re.match(r'\x1b\[<(\d+);\d+;\d+([Mm])', raw)
    what = (f'mouse b={m.group(1)} {"press" if m.group(2)=="M" else "release"}' if m else ('key ' + repr(raw[:12])))
    sends[('give-up: ' if gave_up else 'drew:    ') + what][0] += 1; sends[('give-up: ' if gave_up else 'drew:    ') + what][1] += total
    sends[kind][0] += 1; sends[kind][1] += total
    if not gave_up:
        sends['  of which: wait to first output'][0] += 1; sends['  of which: wait to first output'][1] += first
        sends['  of which: wait for the frame to end'][0] += 1; sends['  of which: wait for the frame to end'][1] += total - first
    return self.text
T.send = measured_send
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
    for n, (c, s) in sorted(sites.items(), key=lambda x: -x[1][1]): real_print(f'TIMING {label}   SITE {n} calls={c} total={s:.1f}s')
    real_print(f'TIMING {label}   pyte feed (screen parsing) calls={feed[0]} total={feed[1]:.1f}s')
    for n, (c, s) in sorted(sends.items()): real_print(f'TIMING {label}   send/{n:42s} calls={c:5d} total={s:6.1f}s')
    for n, (c, s) in sorted(tot.items(), key=lambda x: -x[1][1]): real_print(f'TIMING {label}   {n:24s} calls={c:5d} total={s:6.1f}s')
atexit.register(report)
sys.argv = sys.argv[1:]
runpy.run_path(sys.argv[0], run_name='__main__')

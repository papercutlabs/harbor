"""A slow history frame must leave a gap for queued keys and drag reports."""
import fcntl
import tempfile
import time
from pathlib import Path
from native_smoke import Terminal

# More than one 16 ms frame of native rich-text/layout work on ordinary hosts.
# The history comes through DemoProtocol's usual 50-message response.
#
# PCL-1486 is about order, not speed: while history frames are slow, Harbor must take queued input
# between frames instead of drawing one frame per queued report. Harbor writes one line per drawn
# frame to HARBOR_TEST_FRAME_LOG; a wait here ends when the effect shows (the clipboard file, the typed
# text) and fails only if the frames drawn for it reach half the number of reports sent. A loop that
# draws one frame per report would draw all of them first; one that drains the queue draws a handful.
# No wall-clock budget: a busy runner only makes the same count take longer.
def frames_drawn(log):
    return len(log.read_text().splitlines()) if log.exists() else 0

def wait_for_effect(t, done, log, since, reports, what):
    cap = reports // 2
    while not done():
        t.pump(.005)
        drawn = frames_drawn(log) - since
        assert drawn < cap or done(), f'{what}: {drawn} frames drawn for {reports} queued reports; input is served one frame at a time'
    return frames_drawn(log) - since

def point(t, text):
    y = next(y for y, row in enumerate(t.screen.display) if text in row)
    return t.screen.display[y].index(text), y

# A burst has an exact source string, including Unicode and deletion, so merely
# seeing its last few characters cannot hide missing/reordered earlier input.
burst = 'begin-' + 'abcdefghijklmnop' * 20 + '-你好-café-🙂'
expected = burst[:-1] + 'X-end-of-burst'

# Keep an explicit directory so the ordinary cleanup save can be inspected.
with tempfile.TemporaryDirectory(prefix='harbor-input-latency-') as directory:
    config = Path(directory)/'config'
    clip = Path(directory)/'selection'
    frames = Path(directory)/'frames'
    t = Terminal(cols=72, rows=62, config_dir=config,
                 extra_env={'HARBOR_DEMO_LONG_HISTORY':'1', 'HARBOR_TEST_CLIPBOARD_FILE':str(clip),
                            'HARBOR_TEST_FRAME_LOG':str(frames)})
    try:
        t.picker('Studio');t.expect('selection-sentinel')
        x,y = point(t,'selection-sentinel')
        wire = f'\x1b[<0;{x+1};{y+1}M'
        wire += ''.join(f'\x1b[<32;{x+1+(i%8)};{y+1}M' for i in range(160))
        wire += f'\x1b[<0;{x+8};{y+1}m'
        since = frames_drawn(frames)
        t.send(wire, wait=0)
        selected = wait_for_effect(t, lambda: clip.exists() and clip.read_text(), frames, since, 162, 'Queued selection release')
        assert clip.read_text() == 'selectio', repr(clip.read_text())
        # Escape clears the selection; literal input and a special key retain order.
        t.send(b'\x1b', wait=.15)
        typed = burst + '\x7f' + 'X-end-of-burst'
        since = frames_drawn(frames)
        t.send(typed, wait=0)
        drawn = wait_for_effect(t, lambda: 'X-end-of-burst' in t.text, frames, since, len(typed), 'Queued typing')
    finally:
        t.close()
        # This test owns the explicit config. The detached demo backend holds this
        # lock until its final writes finish, so temp cleanup cannot race it.
        end = time.monotonic() + 15
        while True:
            with (config/'session.lock').open() as lock:
                try:
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    if not (config/'session.sock').exists(): break
                except BlockingIOError:
                    pass
            assert time.monotonic() < end, 'Owned demo backend did not finish shutdown'
            time.sleep(.01)
    drafts = [bytes.fromhex(line.split()[1]).decode() for line in (config/'harbor-state').read_text().splitlines()
              if line and not line.startswith('active ') and line.split()[1] != '-']
    assert drafts == [expected], repr(drafts)
    print(f'PASS long history: {drawn} frames for {len(typed)} typed reports; 162 selection reports + exact copy in {selected} frames; persisted Unicode draft exact')

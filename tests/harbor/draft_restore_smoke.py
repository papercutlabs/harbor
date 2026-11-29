"""A staged photo comes back with its draft text after the window closes and the chat reopens."""
import shlex
import tempfile
from pathlib import Path

from PIL import Image

from inline_photo_paste_smoke import decoded_sends
from native_smoke import Terminal


with tempfile.TemporaryDirectory(prefix='harbor-draft-restore-', dir='/tmp') as temporary:
    root = Path(temporary).resolve()
    config, requests = root / 'cfg', root / 'requests'
    # Duet pastes a screenshot as a clipboard-*.png path in a temporary folder it later deletes.
    shot = root / 'clipboard-screenshot.png'
    Image.new('RGB', (18, 20), color='red').save(shot)
    original = shot.read_bytes()
    env = dict(HARBOR_DEMO_REQUEST_LOG=str(requests))
    t = Terminal(cols=56, rows=34, config_dir=config, extra_env=env)
    try:
        t.picker('Studio')
        t.send('caption kept')
        t.send('\x1b[200~' + shlex.quote(str(shot)) + '\x1b[201~', wait=.4)
        t.expect('[Image #1]')
    finally:
        t.close()
    shot.unlink()
    t = Terminal(cols=56, rows=34, config_dir=config, extra_env=env)
    try:
        t.picker('Studio')
        t.expect('[Image #1]')
        t.expect('caption kept')
        copies = list((config / 'drafts').iterdir())
        assert len(copies) == 1 and copies[0].read_bytes() == original, copies
        t.send(b'\r')
        t.delivered('caption kept')
        assert '[Image #' not in t.text
        assert decoded_sends(requests) == [('studio', 'caption kept', str(copies[0]))], decoded_sends(requests)
    finally:
        t.close()
        t.wait_backend_shutdown()
print('PASS staged photo and caption restored after the window closed; the pasted temporary file was copied')

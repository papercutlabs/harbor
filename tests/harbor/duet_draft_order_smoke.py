"""Two Duet chats closed, then reopened in the other order, each keep their own draft."""
import tempfile
from pathlib import Path

from native_smoke import Terminal


def route(topic):
    return ['--open-telegram-chat', '12345', '--open-telegram-topic', str(topic)]


with tempfile.TemporaryDirectory(prefix='harbor-duet-drafts-', dir='/tmp') as temporary:
    root = Path(temporary).resolve()
    config = root / 'config'
    env = {'HOME': str(root), 'XDG_CONFIG_HOME': str(root), 'HARBOR_DEMO_TOPICS': '1', 'HARBOR_DEMO_ROUTES': '1',
           'DUET_HARBOR_CATALOGUE': str(root / 'catalogue')}
    # Opened Org Walk then Doug: Org Walk takes the first free window slot, Doug the second.
    walk = Terminal(cols=90, config_dir=config, extra_env=env, args=route(421))
    doug = None
    try:
        walk.expect('Org Walk')
        doug = Terminal(cols=90, config_dir=config, extra_env=env, args=route(550))
        doug.expect('Doug')
        walk.send('org walk draft')
        doug.send('doug draft')
    finally:
        walk.close()
        if doug: doug.close()
    # Reopened in the other order, Doug now takes the first slot.
    doug = Terminal(cols=90, config_dir=config, extra_env=env, args=route(550))
    walk = None
    try:
        doug.expect('doug draft')
        assert 'org walk draft' not in doug.text, doug.text
        walk = Terminal(cols=90, config_dir=config, extra_env=env, args=route(421))
        walk.expect('org walk draft')
        assert 'doug draft' not in walk.text, walk.text
    finally:
        doug.close()
        if walk: walk.close()
        doug.wait_backend_shutdown()
print('PASS Duet chats reopened in the other order each restored their own draft')

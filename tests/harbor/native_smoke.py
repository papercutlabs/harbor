"""Exercise Harbor through a real pseudoterminal, using only its offline protocol."""
import codecs
import base64
import hashlib
import io
import re
import subprocess
from PIL import Image
import fcntl
import json
import os
from pathlib import Path
import pty
import select
import signal
import struct
import tempfile
import termios
import time
import pyte

ROOT = Path(__file__).resolve().parents[2]

_incoming_folders = []
def incoming_on_release(count=1):
    """Environment for a demo window whose live incoming messages start only when the returned function is
    called. A fixed HARBOR_DEMO_INCOMING_DELAY_MS lost the race with a check's own set-up on a loaded host, so the
    messages arrived before the check was ready for them (PCL-2124)."""
    folder = tempfile.TemporaryDirectory(prefix='harbor-incoming-')
    _incoming_folders.append(folder)  # removed when the script exits
    trigger = Path(folder.name) / 'go'
    return {'HARBOR_DEMO_INCOMING_AFTER_FILE': str(trigger), 'HARBOR_DEMO_INCOMING_COUNT': str(count)}, trigger.touch

class HarborScreen(pyte.Screen):
    # ncurses uses CSI S/T to move bottom-aligned history efficiently. pyte
    # omits these standard operations; emulate them inside the scroll margins.
    def scroll_up(self, count=1):
        x, y = self.cursor.x, self.cursor.y
        self.cursor.y = self.margins.bottom if self.margins else self.lines - 1
        for _ in range(min(count or 1, self.lines)): self.index()
        self.cursor.x, self.cursor.y = x, y
    def scroll_down(self, count=1):
        x, y = self.cursor.x, self.cursor.y
        self.cursor.y = self.margins.top if self.margins else 0
        for _ in range(min(count or 1, self.lines)): self.reverse_index()
        self.cursor.x, self.cursor.y = x, y

    # Harbor's muted roles are the terminal's faint text (SGR 2). pyte keeps no faint flag, so a
    # faint cell's foreground is recorded as 'faint-<colour>'.
    faint = False
    def select_graphic_rendition(self, *attrs):
        fg = self.cursor.attrs.fg
        if fg.startswith('faint-'): self.cursor.attrs = self.cursor.attrs._replace(fg=fg[6:])
        super().select_graphic_rendition(*attrs)
        params, i = list(attrs) or [0], 0
        while i < len(params):
            if params[i] in (38, 48): i += 3 if i + 1 < len(params) and params[i + 1] == 5 else 5; continue
            if params[i] in (0, 22): self.faint = False
            elif params[i] == 2: self.faint = True
            i += 1
        if self.faint: self.cursor.attrs = self.cursor.attrs._replace(fg='faint-' + self.cursor.attrs.fg)

# Ghostty answers a program's palette queries (OSC 4, 10 and 11) from its theme. The test terminal
# answers from Tokyo Night, so Harbor chooses the same surfaces it does in Ghostty.
THEME = {i: c for i, c in enumerate(['15161e', 'f7768e', '9ece6a', 'e0af68', '7aa2f7', 'bb9af7', '7dcfff', 'a9b1d6',
                                     '414868', 'f7768e', '9ece6a', 'e0af68', '7aa2f7', 'bb9af7', '7dcfff', 'c0caf5'])}
THEME.update({'10': 'c0caf5', '11': '1a1b26'})
QUERY = re.compile(rb'\x1b\](4;(\d+)|10|11);\?(?:\x07|\x1b\\)')
def theme_reply(match):
    key = int(match[2]) if match[2] else match[1].decode()
    c = THEME.get(key)
    if c is None: return b''
    rgb = '/'.join(c[i:i + 2] * 2 for i in (0, 2, 4))
    return f'\x1b]{match[1].decode()};rgb:{rgb}\x1b\\'.encode()

# Harbor's marks (HARBOR_TEST_MARKS): a frame begins and ends, its input is handled and drawn, its state is saved. PART
# is one cut off by the end of a read. READER says whether Harbor or a program it runs is reading the terminal.
MARK = re.compile(rb'\x1b\]7770;(frame|drawn|settled|saved)\x07')
PART = re.compile(rb'\x1b(?:\](?:7(?:7(?:7(?:0(?:;[a-z]*)?)?)?)?)?)?\Z')
READER = re.compile(rb'\x1b\[\?(?:1002[hl]|1049l)')

class HarborStream(pyte.ByteStream):
    csi = dict(pyte.ByteStream.csi, S='scroll_up', T='scroll_down')
    events = pyte.ByteStream.events | {'scroll_up', 'scroll_down'}

# Seconds to wait for something that should happen. It only bounds a failure: a pass goes on the moment the thing
# shows. On the loaded Studio, Harbor or the check itself has stood still for 3.6 s, so 3 s failed good runs
# (PCL-2124). Give a shorter limit only where the time is what the check proves, and say so there.
LIMIT = 15

def answered(ask):
    # Harbor gives a window 2 s to answer a question about itself, and says to inspect again when it did not, as on a
    # host that stood still or in a window still replacing itself. `ask` returns (code, output, error).
    end = time.monotonic() + LIMIT
    while 'outcome is unknown' in (result := ask())[2] and time.monotonic() < end: pass
    return result

class Terminal:
    windows = {}  # config folder -> every window opened on it, for the wait in wait_backend_shutdown
    def __init__(self, cols=56, rows=38, config_dir=None, extra_env=None, executable=None, args=None, ready='Ctrl+/'):
        self.dir = tempfile.TemporaryDirectory(prefix='harbor-native-') if config_dir is None else None
        self.config = str(config_dir) if config_dir is not None else self.dir.name + '/config'
        self.cols, self.rows = cols, rows
        self.screen = HarborScreen(cols, rows)
        self.stream = HarborStream(self.screen)
        self.raw = bytearray()
        self.answered = 0
        self.vt_pending = b''
        self.marks, self.part = dict.fromkeys([b'frame', b'drawn', b'settled', b'saved'], 0), b''  # marks seen, and the start of a cut-off one
        self.reading = self.closed = False
        self.unwaited = False  # something was written, or resized twice, without waiting for its own settled mark
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', rows, cols, 0, 0))
        self.ended, alive = os.pipe()  # the window and the backend it starts inherit `alive`
        self.pid = os.fork()
        if self.pid == 0:
            os.set_inheritable(alive, True)
            os.setsid()
            fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
            for i in range(3): os.dup2(slave, i)
            os.close(self.master)
            os.environ.update(TERM='xterm-256color', LANG='en_US.UTF-8',
                HARBOR_DEMO_FIXTURES=str(ROOT/'tests/harbor/fixtures'), HARBOR_REDUCED_MOTION='1', HARBOR_GRAPHICS='blocks', HARBOR_TEST_MUTE='1', HARBOR_TEST_MARKS='1')
            os.environ.update(extra_env or {})
            exe = Path(executable or os.environ.get('HARBOR_EXECUTABLE', ROOT/'build-harbor/bin/harbor'))
            os.execv(str(exe), [str(exe), '--demo', '-d', self.config] + list(args or []))
        os.close(slave)
        os.close(alive)
        self.windows.setdefault(self.config, []).append(self)
        try:
            self.expect(ready)
            # The frame comes before the chats. A picker opened in between says "No matches" and ignores Enter.
            if ready == 'Ctrl+/': self.wait_for(lambda: 'Waiting for y' not in self.text, 'The conversations never arrived')
        except AssertionError as error:
            trace = self.startup_trace(extra_env)
            self.close()
            raise AssertionError(f'{error}\nHarbor operational trace of this window (pid {self.pid}) and its session backend:\n{trace}') from None
        except Exception:
            self.close()
            raise

    def startup_trace(self, extra_env):
        # A start-up failure shows only what the screen had; Harbor's own trace says why it stopped.
        state = (extra_env or {}).get('XDG_STATE_HOME') or os.path.expanduser('~/.local/state')
        try: rows = [line for line in (Path(state) / 'harbor/operational.jsonl').read_text(errors='replace').splitlines() if line.startswith('{')]
        except OSError as error: return f'no trace readable: {error}'
        pids = {str(self.pid)}
        for line in rows:
            if f'"pid":{self.pid},' in line.replace(' ', '') or f'"pid":"{self.pid}"' in line.replace(' ', ''):
                for found in re.findall(r'child_pid\W+(\d+)', line): pids.add(found)
        mine = [line for line in rows if any(re.search(r'"pid"\s*:\s*"?' + pid + r'\b', line) for pid in pids)]
        return '\n'.join(mine[-60:]) or 'no trace rows for this window'

    @property
    def text(self): return '\n'.join(self.screen.display)
    def pump(self, duration=.15):
        # Never stop inside a frame: a check that looks then sees half of the old screen and half of the new.
        deadline=time.monotonic()+duration
        while (now:=time.monotonic())<deadline or (self.marks[b'frame']>self.marks[b'drawn'] and now<deadline+LIMIT):
            if select.select([self.master], [], [], .02)[0]:
                try: data=os.read(self.master, 262144)
                except OSError: data=b''
                if not data: self.closed=True;break
                # Harbor's marks are counted and taken out, so no check sees them.
                data=self.part+data
                for mark in MARK.finditer(data): self.marks[mark[1]]+=1
                data=MARK.sub(b'',data)
                part=PART.search(data);self.part=part[0] if part else b''
                data=data[:len(data)-len(self.part)]
                seen=len(self.raw)
                self.raw.extend(data)
                for change in READER.finditer(self.raw,max(0,seen-8)): self.reading=change[0].endswith(b'h')
                for query in QUERY.finditer(self.raw, self.answered):
                    os.write(self.master, theme_reply(query)); self.unwaited = True
                    self.answered = query.end()
                # pyte does not implement Kitty APCs; a terminal without graphics ignores them.
                self.vt_pending += data
                while self.vt_pending:
                    start=self.vt_pending.find(b'\x1b_')
                    if start<0:
                        keep=1 if self.vt_pending.endswith(b'\x1b') else 0
                        visible=self.vt_pending[:-keep] if keep else self.vt_pending
                        if visible:self.stream.feed(visible)
                        self.vt_pending=self.vt_pending[-keep:] if keep else b''
                        break
                    if start:self.stream.feed(self.vt_pending[:start])
                    apc_end=self.vt_pending.find(b'\x1b\\',start+2)
                    if apc_end<0:
                        self.vt_pending=self.vt_pending[start:]
                        break
                    self.vt_pending=self.vt_pending[apc_end+2:]
        return self.text
    def send(self, data, wait=None, paints=.15):
        """Write input, then wait until Harbor has handled it and drawn the frame.

        Harbor says so itself, with its settled mark. While a program Harbor runs has the terminal there is no mark:
        the wait then ends at the first output, or after `paints` seconds without any. What another process does
        with the input (a delivered message, a clipboard, an opened file) needs its own wait. An explicit `wait` is
        a fixed pause instead, for input that Harbor cannot act on yet, such as part of a sequence.
        """
        data = data.encode() if isinstance(data, str) else data
        if wait is not None:
            os.write(self.master, data); self.unwaited = True
            return self.pump(wait)
        # A terminal holds 1022 bytes of input. Harbor could handle the first part of more than that, and say so, while
        # the rest still waits to be written, so longer input goes in parts, each cut before an escape sequence.
        parts = [b'']
        for piece in re.split(rb'(?=\x1b)', data) if len(data) > 1000 else [data]:
            if len(parts[-1]) + len(piece) > 1000: parts.append(b'')
            parts[-1] += piece
        for part in filter(None, parts):
            os.write(self.master, part)
            self.handled(f'input {part!r}', paints)
        return self.text

    def handled(self, what, paints=.15):
        before, settled = len(self.raw), self.marks[b'settled']
        deadline = time.monotonic() + LIMIT
        while self.reading and not self.closed and self.marks[b'settled'] == settled:
            assert time.monotonic() < deadline, (f'waited {LIMIT} s for Harbor to handle {what}', self.text)
            self.pump(.01)
        deadline = time.monotonic() + paints
        while self.marks[b'settled'] == settled and len(self.raw) == before and not self.closed and time.monotonic() < deadline:
            self.pump(.01)
        # The mark says the frame is drawn and read. Without one, or when it may belong to an earlier write that
        # nobody waited for, the output going quiet is all there is.
        if self.marks[b'settled'] == settled or self.unwaited:
            self.unwaited = False
            while not self.closed:
                seen = len(self.raw)
                self.pump(.02)
                if len(self.raw) == seen: break
        return self.text
    def expect(self, text, timeout=LIMIT):
        end=time.monotonic()+timeout
        while text not in self.text and time.monotonic()<end: self.pump(.1)
        assert text in self.text, f'Missing {text!r}:\n{self.text}'
    def wait_for(self, predicate, label, timeout=LIMIT):
        # Wait for the screen to reach a state, then fail naming it. The deadline only bounds a failure:
        # a pass returns the moment the state shows, however slow or busy the host is.
        end=time.monotonic()+timeout
        while not predicate() and time.monotonic()<end: self.pump(.02)
        assert predicate(), f'{label}\n{self.text}'
    def pictures(self):
        # A picture draws when its thumbnail is ready, also in a history that is otherwise at rest.
        self.wait_for(lambda:'Loading preview' not in self.text,'A picture never loaded')
    def expect_copy(self, read, expected, notice='Copied'):
        # The notice of an earlier copy can still be on screen, so the clipboard itself says when this one is done.
        end=time.monotonic()+LIMIT
        while (held:=read())!=expected and time.monotonic()<end: self.pump(.02)
        assert held==expected, f'Clipboard holds {held!r}, not {expected!r}:\n{self.text}'
        self.expect(notice)
    def expect_gone(self, text, timeout=LIMIT):
        # A command's screen gives way to Harbor's own on return; nothing announces it.
        end=time.monotonic()+timeout
        while text in self.text and time.monotonic()<end: self.pump(.1)
        assert text not in self.text, f'Still showing {text!r}:\n{self.text}'
    def clear_draft(self, lines=1):
        # Clear independently of display-row wrapping and the line-delete behavior under test.
        self.send(b'\x05', paints=0)  # draws nothing; the next input follows it
        self.send(b'\x17' * max(64, lines * 16))
    def picker(self, name):
        # Waits for the picker to show and to close; a host running dozens of these at once can take
        # more than 3 s to draw a frame, and the wait returns as soon as the event happens.
        self.send(b'\x0b');self.expect('Find a conversation');self.send(name)
        self.wait_for(lambda:'No matches' not in self.text,f'The picker never listed {name!r}');self.send(b'\r')
        deadline=time.monotonic()+LIMIT
        while 'Find a conversation' in self.text and time.monotonic()<deadline: self.pump(.1)
        assert 'Find a conversation' not in self.text, 'Chat picker did not select its result'
    def click_text(self, text, button=0):
        self.expect(text)
        y=next(i for i,line in enumerate(self.screen.display) if text in line)
        x=self.screen.display[y].index(text)+1
        self.send(f'\x1b[<{button};{x+1};{y+1}M')
        self.send(f'\x1b[<{button};{x+1};{y+1}m')
    def message_tool(self, message, tool):
        self.click_text(message, button=2)
        self.expect('Message actions')
        self.click_text('More message tools')
        self.expect('Message tools')
        self.click_text(tool)
    def delivered(self, text):
        # Observe the body in history, outside the composer, rather than a success toast.
        deadline = time.monotonic() + LIMIT
        while time.monotonic() < deadline:
            prompt = next((y for y, line in enumerate(self.screen.display) if '›' in line), self.rows)
            if any(text in line for line in self.screen.display[:max(0, prompt - 1)]):
                assert 'Sent' not in self.text, self.text
                return
            self.pump(.1)
        raise AssertionError(f'Message not delivered: {text!r}:\n{self.text}')
    def snapshot(self, name):
        out=ROOT/'design'/name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.with_suffix('.txt').write_text(self.text)
        out.with_suffix('.raw').write_bytes(self.raw)
        cells=[[{k:getattr(self.screen.buffer[y][x], k) for k in ('data','fg','bg','bold','reverse')} for x in range(self.cols)] for y in range(self.rows)]
        out.with_suffix('.json').write_text(json.dumps(cells))
    def resize(self, cols, rows):
        changed=(cols,rows)!=(self.cols,self.rows)
        self.cols,self.rows=cols,rows
        self.screen.resize(rows,cols)
        fcntl.ioctl(self.master,termios.TIOCSWINSZ,struct.pack('HHHH',rows,cols,0,0))
        os.kill(self.pid,signal.SIGWINCH)
        if changed: self.handled(f'a resize to {cols}x{rows}')
        self.unwaited = True  # the system signals the new size too, so Harbor may handle it twice
    def saved(self):
        # Harbor saves every 2 s and marks each save, also one that changes nothing. The next one covers all input so far.
        saved=self.marks[b'saved']
        self.wait_for(lambda:self.marks[b'saved']>saved,'Harbor never saved its state')
    def saved_state(self):
        self.saved()
        return (Path(self.config)/'harbor-state').read_text()
    def close(self):
        try:self.send(b'\x11',.1)
        except OSError:pass
        exited = False
        # Keep draining owned PTY output while ncurses restores the terminal; on macOS
        # endwin's TCSADRAIN can otherwise wait on this very fixture's unread bytes.
        for _ in range(25):
            result,_=os.waitpid(self.pid,os.WNOHANG)
            if result:
                exited = True
                break
            self.pump(.02)
        if not exited:
            os.kill(self.pid,signal.SIGTERM)
            for _ in range(50):
                result,_=os.waitpid(self.pid,os.WNOHANG)
                if result:
                    exited = True
                    break
                self.pump(.02)
        if not exited:
            os.kill(self.pid,signal.SIGKILL)
            os.waitpid(self.pid,0)
        os.close(self.master)
        if not any(window.running() for window in self.windows.get(self.config, [])):
            self.wait_backend_shutdown()
        if self.dir:
            self.dir.cleanup()

    def running(self):
        try: os.kill(self.pid, 0)
        except ProcessLookupError: return False
        return True

    def wait_backend_shutdown(self):
        # After the last window closes, its backend still writes to the config and state folders, and a check that
        # deletes them then fails (PCL-2124). close() waits here for every process those windows started: each holds
        # the write end of its window's pipe, so the read end reports end of file when the last of them has gone.
        deadline = time.monotonic() + LIMIT
        for window in self.windows.pop(self.config, []):
            left = max(0, deadline - time.monotonic())
            assert select.select([window.ended], [], [], left)[0], f'A process of Harbor window {window.pid} outlived its last window'
            os.close(window.ended)

if __name__=='__main__':
    passed=[]
    def check(name):
        passed.append(name)
        print('PASS',name,flush=True)
    with tempfile.TemporaryDirectory(prefix='harbor-state-test-') as temp:
      config=Path(temp)/'config'
      # A real afplay plays the voice message, and its clock runs on while Harbor pauses it, so the 3.7 s fixture
      # ended before a loaded host reached the resume check. This window gets a 60 s silent one (PCL-2124).
      fixtures=Path(temp)/'fixtures';fixtures.mkdir()
      for fixture in (ROOT/'tests/harbor/fixtures').iterdir():
        if fixture.name!='voice.wav':(fixtures/fixture.name).symlink_to(fixture)
      subprocess.run(['ffmpeg','-v','error','-nostdin','-f','lavfi','-i','anullsrc=r=16000:cl=mono','-t','60',str(fixtures/'voice.wav')],check=True)
      t=Terminal(config_dir=config,extra_env={'HARBOR_DEMO_FIXTURES':str(fixtures)})
      try:
        t.expect('Ctrl+/ Commands');t.picker('Marina');assert 'HARBOR / TELEGRAM' not in t.text and 'connected' not in t.text;check('Native startup and chat search')
        t.send('Hello from Harbor');t.send(b'\r');t.delivered('Hello from Harbor');check('Enter sends through Protocol')
        t.send(b'\x1b');t.expect('MESSAGES');t.send(b'\r');t.expect('Message actions');check('Escape and Enter open message actions')
        t.send(b'\x1b');t.send('Draft kept');t.expect('Draft kept')
        t.picker('Studio');t.send('Studio draft');t.picker('Marina');t.expect('Draft kept');check('Drafts survive switching')
        t.send(b'\x15');t.send('/');t.expect('› /');assert '│ Commands' not in t.text;t.send(b'\x15');check('Slash is literal in an empty composer')
        t.send(b'\x1b/');t.expect('│ Commands');t.send(b'\x1b');assert '› /' not in t.text;check('Option-/ opens commands from an empty composer')
        t.send('literal/');t.expect('literal/');assert '│ Commands' not in t.text;t.send(b'\x1b[47;3u');t.expect('│ Commands');t.send(b'\x1b');t.expect('literal/');assert 'literal//' not in t.text;t.send(b'\x15');check('Slash is literal in nonempty drafts and enhanced Option-/ keeps them')
        t.send('line one');t.send(b'\x1b[13;2u');t.send('line two');t.expect('line two');t.expect('line one');check('CSI-u Shift+Enter inserts newline')
        t.clear_draft(2);t.send('Unicode: 你好 🌊 ǚ ɚ');t.expect('你好');t.expect('ɚ');check('Unicode and special-key code points remain distinct')
        t.send(b'\x1b[107;5u');t.expect('Find a conversation');t.send(b'\x1b');check('Enhanced Ctrl+K finds chats')
        t.send(b'\x1b[107;3u');t.expect('Find a conversation');t.send(b'\x1b');check('Enhanced Option+K finds chats')
        t.send(b'\x15');t.send('Persistent draft')
        t.picker('Saved Messages');t.expect('Note 35:');t.send(b'\x1b[5~');saved_screen=t.screen.display[6:15]
        t.picker('Studio');t.picker('Saved Messages');t.wait_for(lambda:t.screen.display[6:15]==saved_screen,'The reading position changed');check('Reading position survives switching')
        t.picker('Marina');t.expect('Persistent draft');t.send(b'\x15')
        # Use the real mouse-reporting path to select the voice message.
        t.send(b'\x1b[5~');t.message_tool('Voice · voice.wav','Open / play attachment');t.expect('playing');check('Mouse actions start native voice playback')
        t.send(' ');t.expect('paused');t.send(' ');t.expect('playing');check('Playback pauses and resumes in-app')
        t.picker('Studio');check('Switching away stops playback')
        t.picker('Marina');t.send(b'\x1b');t.send('caption')
        fixture=str(ROOT/'tests/harbor/fixtures/new-shelf.md')
        t.send('\x1b[200~'+fixture+'\x1b[201~');t.expect('Preview attachments');t.expect('new-shelf.md');t.click_text('Cancel');t.expect('caption');check('Dropped document confirmation cancels without losing draft')
        t.send('\x1b[200~'+fixture+'\x1b[201~');t.expect('Preview attachments');t.click_text('Send 1 attachment');t.delivered('new-shelf.md');assert 'Preview attachments' not in t.text;check('Dropped document sends only after confirmation')
        t.send('Persistent final draft');t.resize(110,42);t.expect('CONVERSATIONS');t.snapshot('harbor-native-wide');check('Wide layout shows chat list')
        t.resize(50,38);assert 'CONVERSATIONS' not in t.text;t.expect('Persistent final draft');t.snapshot('harbor-native-narrow');check('50-column layout uses full conversation width')
        t.resize(28,15);t.expect('Ctrl+/');t.resize(56,38);check('Small terminal resize does not crash')
      finally:t.close()
      state=config/'harbor-state';assert state.exists();assert state.stat().st_mode & 0o077 == 0
      t=Terminal(config_dir=config)
      try:t.picker('Marina');t.expect('Persistent final draft');check('Drafts persist across restart in a private state file')
      finally:t.close()
    with tempfile.TemporaryDirectory(prefix='harbor-edit-test-') as temp:
      edit_config=Path(temp)/'config'
      t=Terminal(config_dir=edit_config)
      try:
        t.picker('Marina');t.send('Unsent draft sentinel')
        t.message_tool('Keeping this one','Edit message');t.expect('Editing your message')
        t.send(b'\x15');t.send('An edit to cancel');t.send(b'\x1b');t.expect('Unsent draft sentinel')
        t.send('!');t.expect('Unsent draft sentinel!');check('Canceling an edit restores the existing draft and cursor')
        t.message_tool('Keeping this one','Edit message');t.send(b'\x15');t.send('Revised original');t.send(b'\r')
        t.expect('Revised original');t.expect('Unsent draft sentinel!');check('Saving an edit restores the unsent draft')
        t.message_tool('Revised original','Edit message');t.send(b'\x15');t.send('Unfinished edit')
      finally:t.close()
      t=Terminal(config_dir=edit_config)
      try:
        t.picker('Marina');t.expect('Unfinished edit');t.expect('Editing your message');t.send(b'\x1b');t.expect('Unsent draft sentinel!')
        check('Restart during editing preserves both the edit and original draft')
      finally:t.close()
    t=Terminal(extra_env={'HARBOR_DEMO_FAIL_EDIT':'1'})
    try:
      t.picker('Marina');t.send('Keep this normal draft');t.message_tool('Keeping this one','Edit message');t.send(b'\x15');t.send('An edit that fails');t.send(b'\r')
      t.expect('Send failed');t.expect('Keep this normal draft');t.click_text('/ Commands');t.click_text('Recover a failed send')
      t.expect('Editing your message');t.expect('An edit that fails');t.send(b'\x1b');t.expect('Keep this normal draft')
      check('Failed edit recovery retains edit mode and the original unsent draft')
    finally:t.close()
    t=Terminal(extra_env={'HARBOR_DEMO_FAIL_SEND':'1'})
    try:
      t.picker('Marina');t.send('Recover this failed send');t.send(b'\r');t.expect('Send failed');t.expect('Recover this failed send');check('Failed send restores unsent text')
    finally:t.close()
    t=Terminal(extra_env={'HARBOR_DEMO_INCOMING_DELAY_MS':'2200'})
    try:
      t.picker('Marina');t.send(b'\x1b');t.send(b'\x1b');t.send(b'\x07');t.pump(1.7)
      t.expect('A live incoming reply.');check('Incoming reply follows after explicitly choosing Latest')
    finally:t.close()
    env,release=incoming_on_release()
    t=Terminal(extra_env=env)
    try:
      t.picker('Marina');t.send(b'\x1b[5~');release()
      t.expect('↓ 1 new message');assert 'A live incoming reply.' not in t.text
      t.send(b'\x07');t.expect('A live incoming reply.');assert 'new message' not in t.text
      check('Older reading position stays put with a visible new-message action')
    finally:t.close()
    with tempfile.TemporaryDirectory(prefix='harbor-opener-test-') as directory:
      opener=Path(directory)/'opener'
      opener.write_text('#!/usr/bin/env python3\nimport json,sys\nfrom pathlib import Path\nPath(__file__).with_suffix(".json").write_text(json.dumps(sys.argv[1:]))\n')
      opener.chmod(0o700)
      t=Terminal(extra_env={'HARBOR_TEST_OPENER':str(opener)})
      try:
        t.picker('Marina');t.wait_for(lambda:'▀' in t.text,'The video thumbnail never drew its half-block cells')
        t.message_tool('▷ morning.mp4','Open / play attachment')
        result=opener.with_suffix('.json');deadline=time.monotonic()+LIMIT
        while not (result.exists() and result.read_text()) and time.monotonic()<deadline:t.pump(.1)
        # The opener gets the path and the viewer kind (7650beda): a video opens in the default viewer, not Preview.
        assert json.loads(result.read_text())==[str(ROOT/'tests/harbor/fixtures/morning.mp4'),'default']
        check('Video thumbnail action launches an external opener with the exact media path')
      finally:t.close()
    t=Terminal(extra_env={'HARBOR_ICONS':'nerd'})
    try:
      t.picker('Marina');t.expect('\U000f012d');assert '✓✓' not in t.text
      check('Read receipt uses one integrated double-check glyph')
    finally:t.close()
    t=Terminal(extra_env={'HARBOR_GRAPHICS':'kitty'})
    try:
      t.picker('Marina');t.wait_for(lambda:re.search(rb'\x1b_G[^;]*a=p',t.raw),'No picture was placed')
      transfers={};active=None;payload=[];decoded=0
      for match in re.finditer(rb'\x1b_G(.*?)\x1b\\',bytes(t.raw),re.S):
        control,_,chunk=match[1].partition(b';')
        fields=dict(item.split(b'=',1) for item in control.split(b',') if b'=' in item)
        if fields.get(b'a')==b't': active=fields[b'i'];payload=[]
        if chunk and active:
          payload.append(chunk)
          if fields.get(b'm',b'0')==b'0':
            png=base64.b64decode(b''.join(payload));image=Image.open(io.BytesIO(png));image.verify();decoded+=1;active=None
        if fields.get(b'a')==b'p':
          assert fields.get(b'C')==b'1' and fields.get(b'q')==b'2'
          assert int(fields[b'c'])>0 and int(fields[b'r'])>0
      assert decoded>0,'No complete PNG transmitted to the terminal'
      check('Kitty graphics encodes valid PNG chunks and bounded placements')
    finally:t.close()
    with tempfile.TemporaryDirectory(prefix='harbor-config-guard-') as directory:
      sentinel=Path(directory)/'keep.txt';sentinel.write_text('preserve me')
      exe=os.environ.get('HARBOR_EXECUTABLE',str(ROOT/'build-harbor/bin/harbor'))
      result=subprocess.run([exe,'--demo','-s','-d',directory],capture_output=True,text=True,timeout=30)
      assert result.returncode==1 and sentinel.read_text()=='preserve me'
      check('Setup refuses to overwrite an unrelated directory')
    executable=Path(os.environ.get('HARBOR_EXECUTABLE',ROOT/'build-harbor/bin/harbor'))
    (ROOT/'design/harbor-native-validation.json').write_text(json.dumps({'passed':passed,'count':len(passed),'executable':str(executable),'sha256':hashlib.sha256(executable.read_bytes()).hexdigest(),'scope':'Real native executable through PTY using offline Protocol. No live Telegram messages sent.'},indent=2))
    print(str(len(passed))+' native checks passed')

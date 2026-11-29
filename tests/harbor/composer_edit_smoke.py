"""Command-Z undo and Shift-Command-Z redo in the composer; Mac deletion keys in the chat picker."""
from native_smoke import Terminal

UNDO, REDO = b'\x1b[122;9u', b'\x1b[122;10u'  # Ghostty's Kitty encoding of Cmd-Z and Shift-Cmd-Z


def composer(t):
    return next(row for row in t.screen.display if '›' in row).strip()


t = Terminal(cols=56)
try:
    t.picker('Studio')
    # A run of typing is one step; a word delete and a Ctrl+C clear are one step each.
    t.send('hello world')
    t.send(b'\x1b[127;3u')
    assert composer(t) == '› hello', composer(t)
    t.send(UNDO)
    assert composer(t) == '› hello world', composer(t)
    t.send(UNDO)
    assert composer(t) == '›', composer(t)
    t.send(REDO); t.send(REDO)
    assert composer(t) == '› hello', composer(t)
    t.send(b'\x03')
    assert composer(t) == '›', composer(t)
    t.send(UNDO)
    assert composer(t) == '› hello', composer(t)
    # A new edit drops the redo history.
    t.send(UNDO); t.send('x'); t.send(REDO)
    assert composer(t) == '› hello worldx', composer(t)
    print('PASS Cmd-Z/Shift-Cmd-Z undo and redo typing runs, word delete and clear')

    # In the picker filter, Option-Backspace deletes a word and Command-Backspace (Ctrl-U) the filter.
    t.send(b'\x0b'); t.expect('Find a conversation')
    t.send('kle stu')
    t.send(b'\x1b[127;3u')
    assert '│ › kle ' in t.text and 'stu' not in t.text, t.text
    t.send(b'\x15')
    t.expect('search…')
    t.send('kle'); t.expect('Kleya')
    print('PASS Option-Backspace and Command-Backspace edit the picker filter')
finally:
    t.close()

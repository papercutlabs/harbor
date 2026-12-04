"""Run one smoke script and record every repo file it opens or imports and every program it starts.

usage: trace_opens.py LOGFILE SCRIPT [ARGS...]  (appends "open <path>" / "exec <path>" lines to LOGFILE)
Used only by the post-merge selector check (check_selector.py); it changes nothing the script does.
"""
import os
import runpy
import sys
from pathlib import Path

root = str(Path(__file__).resolve().parents[2])
log = open(sys.argv[1], "a", buffering=1)
script = sys.argv[2]


def hook(event, args):
    if event == "open" and isinstance(args[0], (str, bytes, os.PathLike)):
        path = os.path.abspath(os.fsdecode(args[0]))
        if path.startswith(root + os.sep):
            log.write(f"open {path}\n")
    elif event == "import" and args[1]:
        path = os.path.abspath(os.fsdecode(args[1]))
        if path.startswith(root + os.sep):
            log.write(f"open {path}\n")
    elif event == "os.exec":
        log.write(f"exec {os.path.abspath(os.fsdecode(args[0]))}\n")
    elif event == "subprocess.Popen" and args[0]:
        log.write(f"exec {os.path.abspath(os.fsdecode(args[0]))}\n")


sys.addaudithook(hook)
sys.argv = sys.argv[2:]
sys.path.insert(0, str(Path(script).resolve().parent))
runpy.run_path(script, run_name="__main__")

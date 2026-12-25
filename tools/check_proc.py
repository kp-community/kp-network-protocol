# SPDX-License-Identifier: GPL-2.0-or-later
"""How tools/check.py runs a command: its output goes to a log file, and what it starts dies with it.

On Windows check.py puts itself in a job object that kills its members when the last handle to it closes (enter_job),
so that every command it starts, and what those start, dies when check.py ends for any reason, killed or not. On
Linux each command leads a session, kill_all signals it, and where setpriv is installed the command also gets SIGKILL
when the thread that started it ends. kill_all also runs the cleanups registered with on_kill (the remote steps' work
runs on another machine, out of the reach of a Windows job) and then refuses every later start: a lane that is still
between two of its commands cannot begin the next one after the check let go of its locks. Standard library only.
"""

import contextlib
import os
import re
import shutil
import signal
import subprocess
import threading
import time
from collections import namedtuple

LOG_DIR = "build/check-logs"  # under the checkout: every step's log and the scripts steps run
Result = namedtuple("Result", "returncode seconds text")  # text: what this command wrote (stdout and stderr)


class Cancelled(RuntimeError):
    """kill_all was called: no command starts any more."""


_lock = threading.Lock()
_stop = threading.Event()
_children = []  # Popen objects of the commands that may still be running
_cleanups = []  # functions kill_all calls after it killed the commands
_job = None  # the Windows job object handle, once check.py is in it


def reset():
    """Allow commands again after kill_all (a new check in the same process: the tests)."""
    _stop.clear()
    with _lock:
        _children.clear()
        _cleanups.clear()


def cancelled():
    return _stop.is_set()


def raise_if_cancelled():
    if _stop.is_set():
        raise Cancelled("check.py is being stopped")


def on_kill(function):
    """Have kill_all call FUNCTION (it takes no argument) once the commands are killed."""
    with _lock:
        _cleanups.append(function)


def enter_job():
    """Windows: put this process in a job object that kills its members when its handle closes (that is, when check.py
    ends), so that every command started later is in it too. Returns '' (or on another system), else why it could not
    be done: the commands may then outlive check.py."""
    global _job
    if os.name != "nt" or _job:
        return ""
    import ctypes
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [
            ("PerProcessUserTimeLimit", ctypes.c_int64),
            ("PerJobUserTimeLimit", ctypes.c_int64),
            ("LimitFlags", wintypes.DWORD),
            ("MinimumWorkingSetSize", ctypes.c_size_t),
            ("MaximumWorkingSetSize", ctypes.c_size_t),
            ("ActiveProcessLimit", wintypes.DWORD),
            ("Affinity", ctypes.c_size_t),
            ("PriorityClass", wintypes.DWORD),
            ("SchedulingClass", wintypes.DWORD),
        ]

    class Counters(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint64) for n in ("r", "w", "o", "rb", "wb", "ob")]

    class Extended(ctypes.Structure):
        _fields_ = [
            ("Basic", Basic),
            ("Io", Counters),
            ("ProcessMemoryLimit", ctypes.c_size_t),
            ("JobMemoryLimit", ctypes.c_size_t),
            ("PeakProcessMemoryUsed", ctypes.c_size_t),
            ("PeakJobMemoryUsed", ctypes.c_size_t),
        ]

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateJobObjectW.restype = wintypes.HANDLE
    k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    k32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    k32.CloseHandle.argtypes = [wintypes.HANDLE]
    job = k32.CreateJobObjectW(None, None)
    if not job:
        return f"CreateJobObject failed (error {ctypes.get_last_error()})"
    info = Extended()
    info.Basic.LimitFlags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info)):
        error = ctypes.get_last_error()
        k32.CloseHandle(job)
        return f"SetInformationJobObject failed (error {error})"
    if not k32.AssignProcessToJobObject(job, k32.GetCurrentProcess()):
        error = ctypes.get_last_error()
        k32.CloseHandle(job)
        return f"AssignProcessToJobObject failed (error {error})"
    _job = job  # never closed: its closing is check.py's end
    return ""


def script(root, name, lines):
    """Write the bash script build/check-logs/<name>.sh and give its path from the root."""
    relative = f"{LOG_DIR}/{re.sub(r'[^A-Za-z0-9._-]+', '-', name)}.sh"
    path = os.path.join(root, *relative.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return relative


def start(argv, *, shell=False, cwd=None, env=None, out=None, stdin=None, stderr=None):
    """Popen with output to the open file OUT (stderr merged in, unless STDERR says where it goes) and its input from
    the open file STDIN (default: none). Raises Cancelled once kill_all was called."""
    raise_if_cancelled()
    kwargs = {"cwd": cwd, "shell": shell, "env": env, "stdin": stdin or subprocess.DEVNULL, "stdout": out}
    kwargs["stderr"] = subprocess.STDOUT if stderr is None else stderr
    if os.name != "nt":
        kwargs["start_new_session"] = True
        if (
            not shell and shutil.which("setpriv") and shutil.which(argv[0])
        ):  # a program that is not there must not start
            argv = ["setpriv", "--pdeathsig", "KILL", "--", *argv]
    with _lock:
        raise_if_cancelled()
        proc = subprocess.Popen(argv, **kwargs)
        _children.append(proc)
    return proc


def kill_tree(proc):
    """Kill a started command and everything it started."""
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/T", "/F", "/PID", str(proc.pid)],
            capture_output=True,
            check=False,
            stdin=subprocess.DEVNULL,
        )
    elif proc.poll() is None:
        with contextlib.suppress(ProcessLookupError, PermissionError):
            os.killpg(proc.pid, signal.SIGKILL)


def kill_all():
    """Stop: no command starts any more, every running one is killed, and the registered cleanups run."""
    _stop.set()
    with _lock:
        running = [p for p in _children if p.poll() is None]
        cleanups = list(_cleanups)
    for proc in running:
        kill_tree(proc)
    for cleanup in cleanups:
        with contextlib.suppress(Exception):
            cleanup()


def tail(text, lines=25):
    return "\n".join(text.strip().splitlines()[-lines:])


def run(command, *, log, shell=False, cwd=None, env=None, stdin=None):
    """Run COMMAND (an argv list, or a string with shell=True), appending a header and its output to the file LOG;
    STDIN names a file to give it as its input. Returns Result(returncode, seconds, text); returncode is None when
    the command could not start (text says why). Raises Cancelled once kill_all was called."""
    os.makedirs(os.path.dirname(log), exist_ok=True)
    shown = command if isinstance(command, str) else " ".join(command)
    start_time = time.monotonic()
    with open(log, "ab") as out, contextlib.ExitStack() as stack:
        out.write(f"$ {shown}\n".encode())
        out.flush()
        begin = out.tell()
        try:
            given = stack.enter_context(open(stdin, "rb")) if stdin else None
            proc = start(command, shell=shell, cwd=cwd, env=env, out=out, stdin=given)
        except OSError as err:
            return Result(None, 0.0, str(err))
        try:
            code = proc.wait()
        except BaseException:
            kill_tree(proc)
            raise
        out.flush()
        end = os.fstat(out.fileno()).st_size
        with _lock:
            if proc in _children:
                _children.remove(proc)
        seconds = time.monotonic() - start_time
        out.write(f"[exit {code} after {seconds:.1f} s]\n".encode())
    with open(log, "rb") as f:
        f.seek(begin)
        text = f.read(max(end - begin, 0)).decode("utf-8", errors="replace")
    return Result(code, seconds, text)


def pid_start(pid):
    """A number that tells one process with this id from another that has the id later (its start time), or None
    when there is no such process."""
    if pid <= 0:
        return None
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes

        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.OpenProcess.restype = wintypes.HANDLE
        k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        k32.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return None
        times = [wintypes.FILETIME() for _ in range(4)]
        k32.GetProcessTimes.argtypes = [wintypes.HANDLE, *[ctypes.POINTER(wintypes.FILETIME)] * 4]
        code = wintypes.DWORD()
        k32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        got = k32.GetProcessTimes(handle, *[ctypes.byref(t) for t in times])
        running = k32.GetExitCodeProcess(handle, ctypes.byref(code)) and code.value == 259  # STILL_ACTIVE
        k32.CloseHandle(handle)
        if not got or not running:
            return None
        return (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
    try:
        with open(f"/proc/{pid}/stat", encoding="utf-8") as f:
            return int(f.read().rpartition(")")[2].split()[19])  # field 22, after the program name
    except (OSError, ValueError, IndexError):
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return None
        except PermissionError:
            return 0
        return 0


def pid_alive(pid, start_time=None):
    """Whether a process with this id exists; with START_TIME (from pid_start), whether it is that same process, not
    a later one that was given the id."""
    now = pid_start(pid)
    return now is not None and (start_time is None or now == start_time)

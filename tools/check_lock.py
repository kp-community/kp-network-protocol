# SPDX-License-Identifier: GPL-2.0-or-later
"""The locks of tools/check.py.

A check uses most of the machine for a minute, so two checks at once only make both slower. check.py takes a
machine-wide lock before it builds anything, and a per-tree lock so that one checkout is never checked twice at once.

Both are held by the operating system on a file (msvcrt.locking on Windows, fcntl.flock elsewhere), not by the
file's existence: they are released when the process ends, however it ends, so a crashed check leaves no stale lock.
The file also holds who has the lock (pid, checkout, start time), which only informs the message of a check that
has to wait; a holder written by a process that is gone is "stale" and is overwritten by the next one.

Waiting checks queue with one ticket file each in a folder beside the lock, and only the oldest live ticket tries
for the lock, so checks run in the order they asked. A ticket whose process is gone is ignored. The worst case for a
check that finds N-1 others ahead of it is the sum of their run times (about a minute each when the trees are warm);
--wait-timeout bounds the wait, and the check then exits with LOCK_TIMEOUT_EXIT, a status no check result uses.
Standard library only.
"""

import contextlib
import json
import os
import time

import check_proc

LOCK_TIMEOUT_EXIT = 3  # check.py's exit status when the machine's lock was not got in time (1: a step failed)
TREE_BUSY_EXIT = 4  # ... when this checkout is already being checked
LOCK_BYTE = 1 << 20  # Windows: the byte that is locked, beyond the holder's text so that others can read it
NOTE_SECONDS = 15.0  # a waiting check says so this often


class LockTimeout(Exception):
    """The lock was not got within the time given; the message says who has it."""


class OsLock:
    """A lock held by the operating system on the file PATH, with the holder's description kept in the file."""

    def __init__(self, path):
        self.path = path
        self.fd = None

    def try_acquire(self, info):
        """Take the lock without waiting and write INFO (a dict) as the holder; False when another handle holds it."""
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        fd = os.open(self.path, os.O_RDWR | os.O_CREAT)
        try:
            if os.name == "nt":
                import msvcrt

                os.lseek(fd, LOCK_BYTE, os.SEEK_SET)
                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            os.close(fd)
            return False
        self.fd = fd
        os.lseek(fd, 0, os.SEEK_SET)
        os.ftruncate(fd, 0)
        os.write(fd, json.dumps(info).encode("utf-8"))
        return True

    def release(self):
        """Give the lock up; the holder's description is cleared first."""
        if self.fd is None:
            return
        fd, self.fd = self.fd, None
        try:
            os.lseek(fd, 0, os.SEEK_SET)
            os.ftruncate(fd, 0)
            if os.name == "nt":
                import msvcrt

                os.lseek(fd, LOCK_BYTE, os.SEEK_SET)
                msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
        except OSError:
            pass
        finally:
            os.close(fd)


def read_holder(path):
    """The holder description in the lock file PATH as a dict, or None when there is none or it cannot be read."""
    try:
        with open(path, "rb") as f:
            text = f.read(4096).decode("utf-8", errors="replace").strip("\0 \r\n")
        data = json.loads(text) if text else None
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def describe(holder, alive=check_proc.pid_alive, now=time.time):
    """A phrase for a holder description: who, where and for how long; 'stale' when its process is gone."""
    if not holder:
        return "another check"
    pid = holder.get("pid", 0)
    since = f" for {max(0, int(now() - holder.get('time', now()))):d} s" if holder.get("time") else ""
    state = "" if alive(pid, holder.get("start")) else " (its process is gone: stale)"
    return f"the check of pid {pid} in {holder.get('root', '?')}{since}{state}"


def holder_info(root, now=time.time):
    """The description a check writes into a lock it holds."""
    return {"pid": os.getpid(), "start": check_proc.pid_start(os.getpid()), "root": root, "time": int(now())}


# Tickets: one file per waiting check, named <nanoseconds>-<pid>.q, so that sorting the names gives the order; it
# holds the process's start time, so that a later process given the same id is not taken for the waiting one


def make_ticket(folder, clock=time.time_ns):
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, f"{clock():020d}-{os.getpid()}.q")
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"pid": os.getpid(), "start": check_proc.pid_start(os.getpid())}, f)
    return path


def tickets_ahead(folder, ticket, alive=check_proc.pid_alive):
    """The tickets of live processes that are older than TICKET."""
    mine = os.path.basename(ticket)
    ahead = []
    for name in sorted(os.listdir(folder)):
        if name >= mine or not name.endswith(".q"):
            continue
        try:
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                owner = json.load(f)
            pid, start = int(owner["pid"]), owner.get("start")
        except (OSError, ValueError, KeyError, TypeError):
            continue
        if alive(pid, start):
            ahead.append(name)
        else:
            with contextlib.suppress(OSError):
                os.remove(os.path.join(folder, name))  # the check that made it is gone
    return ahead


def acquire(
    lock_path,
    info,
    timeout,
    announce=print,
    clock=time.monotonic,
    sleep=time.sleep,
    alive=check_proc.pid_alive,
    poll=0.5,
):
    """Wait in line for the machine's lock and take it. Returns (OsLock, seconds waited); raises LockTimeout after
    TIMEOUT seconds (None: wait for ever). ANNOUNCE is called with a line about the wait every NOTE_SECONDS."""
    folder = lock_path + ".queue"
    lock = OsLock(lock_path)
    ticket = make_ticket(folder)
    start = clock()
    next_note = start
    try:
        while True:
            ahead = tickets_ahead(folder, ticket, alive)
            if not ahead and lock.try_acquire(info):
                return lock, clock() - start
            now = clock()
            who = describe(read_holder(lock_path), alive)
            if timeout is not None and now - start >= timeout:
                raise LockTimeout(f"gave up after {now - start:.0f} s waiting for {who}")
            if now >= next_note:
                announce(f"check: waiting for {who}; {len(ahead)} other check(s) queued ahead")
                next_note = now + NOTE_SECONDS
            sleep(poll)
    finally:
        with contextlib.suppress(OSError):
            os.remove(ticket)

# SPDX-License-Identifier: GPL-2.0-or-later
"""The remote side of tools/check.py: on a Windows host the Linux steps run on a Linux machine reached over ssh, under
that machine's job runner kp-run. Nothing here knows about steps or tables: every function takes the settings (the
environment), the checkout's root and a step name, and returns text, lists or a check_proc.Result. Standard library
only.

Settings (environment variables; none is ever committed with a value):
    KPNP_REMOTE      user@host of the Linux machine
    KPNP_REMOTE_KEY  the private key ssh logs in with
    KPNP_REMOTE_DIR  the folder under the remote user's home that holds the checks' trees (default .cache/kpnp-checks)

A remote step is one ssh command. Its standard input is a gzip tar of the checkout as check.py sees it: the files git
tracks and the untracked files it does not ignore, under src/, with the step's script as meta/run.sh and the file
list as meta/files. The remote side unpacks it into the step's folder, <dir>/<key>/<step>/, removes the files of
src/ that the list no longer names, and runs the script under "kp-run hold --weight light --memory 3G" (kp-run is
the machine's job runner: the box is shared, and work outside it would block the other user's jobs). The build tree
is <dir>/<key>/<step>/tree, kept between checks, so a check after a small change builds only what changed (the files
keep their modification times). <key> is the first 12 hex digits of the SHA-1 of this machine's name and the
checkout's real path, so every checkout and worktree has its own folders; the key's folder holds a ROOT file naming
the machine and the checkout, so the trees of checkouts that are gone can be found. The tool tests' step also gets a
git index of the tracked files (meta/tracked), so that the cases that list the real tree's files with git see the
same list as here.

The output is streamed back as the ssh command's output; marker lines (@@...) give each phase's status and time, when
the files had arrived (@@SENT), when kp-run let the script start (@@START: the difference is the wait for the
machine) and when it ended (@@END). After the run the tree's test records (junit, ctest's logs, the fuzz logs and
what libFuzzer saved) are fetched into build/check-logs/<step>/.

Limits: the script runs under timeout(1), so that a hung step cannot hold one of the machine's slots without end
whatever the state of the ssh link (time_limit sizes it from the step's estimate, with generous slack). The client
ends its own ssh command after about 45 s of a silent link, but it cannot tell the machine: the limit is what bounds
the work that link carried. The fuzz binaries run at most FUZZ_AT_ONCE together, and every step ends by printing the
peak memory of its scope (@@MEMPEAK, in MiB).

Stopping: kp-run runs a held command in a systemd scope (always: --memory makes it scoped) and stops that scope when
the ssh session that started it ends, so killing the ssh command, as check.py does to every command it started when
it is stopped or killed, stops the remote work. A script that only gets its slots after its session ended exits at
once (KPNP_SSH_PID). check.py also stops this checkout's remote work explicitly when it is stopped (kill_lines), and
at the start of the next check of the checkout.
"""

import hashlib
import io
import ntpath
import os
import platform
import re
import shlex
import shutil
import subprocess
import tarfile

import check_proc

DIR_DEFAULT = ".cache/kpnp-checks"
DIR_RE = re.compile(r"[A-Za-z0-9._-]+(/[A-Za-z0-9._-]+)*")
HOST_RE = re.compile(r"[A-Za-z0-9._-]+@[A-Za-z0-9][A-Za-z0-9.-]*")
HOLD_WEIGHT, HOLD_MEMORY = "light", "3G"  # one of kp-run's two slots, and the memory cap of that weight
BUILD_JOBS = 8  # compilers at once in a remote build (CMAKE_BUILD_PARALLEL_LEVEL): the memory cap is the bound
FUZZ_AT_ONCE = 6  # fuzz binaries running together (250-450 MB each: 32, and 8, at once did not fit the cap)
LIMIT_MIN, LIMIT_FACTOR = (
    1800,
    10,
)  # a script's wall-clock limit: at least this many seconds, or this times its estimate
KILL_GRACE = 30  # seconds between the script's TERM at its limit and the KILL
# The client gives up on a link that is silent for about 45 s (ServerAliveInterval times ServerAliveCountMax).
SSH_OPTIONS = (
    *("-o", "BatchMode=yes", "-o", "ConnectTimeout=20"),
    *("-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=3"),
)
SSH_FAILED = 255  # ssh's own exit status when it could not connect or log in
NO_KP_RUN = "@@NO-KP-RUN"
NO_HOST = "no remote host set"
PHASE_LINE_RE = re.compile(r"^@@PHASE (\w+) (-?\d+) ([\d.]+)$", re.M)
FUZZ_RE = re.compile(r"^@@FUZZBEGIN (\S+)\n(.*?)^@@FUZZEND \1 (-?\d+) ([\d.]+)$", re.M | re.S)
FETCHED = ("junit", "Testing/Temporary", "fuzz-logs", "fuzz-artifacts")  # what fetch brings back from a tree
TREE = "{tree}"  # in a command line given to lane_lines: the build tree


class RemoteError(RuntimeError):
    """The checkout could not be packed (git could not list its files)."""


# ---------------------------------------------------------------------------------------------------------------
# Settings


def unset(env):
    """True when no remote host is set: a remote step is then skipped, except in a full check."""
    return not env.get("KPNP_REMOTE")


def folder(env):
    return env.get("KPNP_REMOTE_DIR") or DIR_DEFAULT


def missing(env):
    """What a remote step needs that is not there or not usable, or ''."""
    host, key = env.get("KPNP_REMOTE"), env.get("KPNP_REMOTE_KEY")
    if not host:
        return "KPNP_REMOTE is not set"
    if not HOST_RE.fullmatch(host):
        return f"KPNP_REMOTE is not user@host: {host}"
    if not key:
        return "KPNP_REMOTE_KEY is not set"
    if not os.path.isfile(os.path.expanduser(key)):
        return f"KPNP_REMOTE_KEY names no file: {key}"
    if not DIR_RE.fullmatch(folder(env)) or {".", ".."} & set(folder(env).split("/")):
        return f"KPNP_REMOTE_DIR is not a folder under the remote home: {folder(env)}"
    if not shutil.which("ssh"):
        return "ssh is not on PATH"
    return ""


def ssh_argv(env, command):
    """The ssh command that runs COMMAND (one line of POSIX shell) on the remote host."""
    key = os.path.expanduser(env["KPNP_REMOTE_KEY"])
    return ["ssh", "-i", key, *SSH_OPTIONS, "-T", env["KPNP_REMOTE"], command]


def node():
    return platform.node().lower()


def key(root):
    """The folder name of a checkout's remote trees: the first 12 hex digits of the SHA-1 of this machine's name and
    the checkout's real path, case and separators normalised."""
    path = os.path.normcase(os.path.realpath(root))
    return hashlib.sha1(f"{node()}\n{path}".encode()).hexdigest()[:12]


def base_expr(env):
    """The folder of every checkout's trees, as a shell expression (it holds $HOME)."""
    return f"$HOME/{folder(env)}"


def checkout_expr(env, root):
    return f"{base_expr(env)}/{key(root)}"


def step_expr(env, root, step):
    """A step's folder (src/, tree/, meta/), as a shell expression."""
    return f"{checkout_expr(env, root)}/{step}"


def shown_tree(env, root, step):
    """Where a step's tree is, for people: host:~/<dir>/<key>/<step>/tree."""
    return f"{env.get('KPNP_REMOTE') or 'KPNP_REMOTE'}:~/{folder(env)}/{key(root)}/{step}/tree"


# ---------------------------------------------------------------------------------------------------------------
# What is sent


def git_lines(root, *args):
    try:
        proc = subprocess.run(["git", "-C", root, *args], capture_output=True, check=False)
    except OSError as err:
        raise RemoteError(f"cannot run git: {err}") from None
    if proc.returncode != 0:
        raise RemoteError(f"git {args[0]} failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return [p for p in proc.stdout.decode("utf-8", "replace").split("\0") if p]


def checkout_files(root):
    """(files, tracked): every file of the checkout as check.py sees it, [(path, executable)] sorted, the paths
    relative with forward slashes: the files git tracks that are on disk, and the untracked files it does not ignore;
    and the set of tracked paths. Raises RemoteError when git cannot list them."""
    executable, tracked = {}, set()
    for entry in git_lines(root, "ls-files", "-z", "--stage"):
        mode, _, path = entry.partition("\t")
        tracked.add(path)
        executable[path] = mode.startswith("100755")
    for path in git_lines(root, "ls-files", "-z", "--others", "--exclude-standard"):
        executable.setdefault(path, False)
    files = [(p, x) for p, x in sorted(executable.items()) if os.path.isfile(os.path.join(root, *p.split("/")))]
    return files, {p for p, _ in files if p in tracked}


def _add_bytes(tar, name, data, mode=0o644):
    info = tarfile.TarInfo(name)
    info.size, info.mode = len(data), mode
    tar.addfile(info, io.BytesIO(data))


def bundle(root, path, lines, files, tracked=None):
    """Write the gzip tar a remote step is sent to PATH: FILES ([(path, executable)], see checkout_files) under src/
    with their modification times, their list as meta/files, the script LINES as meta/run.sh and, given TRACKED, the
    tracked paths as meta/tracked (the remote side builds a git index of them). Returns the number of files."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with tarfile.open(path, "w:gz", compresslevel=1, format=tarfile.PAX_FORMAT) as tar:
        for rel, is_executable in files:
            full = os.path.join(root, *rel.split("/"))
            info = tar.gettarinfo(full, arcname="src/" + rel)
            info.mode = 0o755 if is_executable else 0o644
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            with open(full, "rb") as f:
                tar.addfile(info, f)
        _add_bytes(tar, "meta/files", "\0".join(p for p, _ in files).encode())
        if tracked is not None:
            _add_bytes(tar, "meta/tracked", "\0".join(sorted(tracked)).encode())
        _add_bytes(tar, "meta/run.sh", ("\n".join(lines) + "\n").encode(), 0o755)
    return len(files)


def time_limit(estimate=0):
    """The seconds a remote script may run: LIMIT_FACTOR times the step's estimate in seconds (its history or its
    default, with the fuzz time added by the caller), and at least LIMIT_MIN."""
    return max(LIMIT_MIN, int(LIMIT_FACTOR * (estimate or 0)))


def bootstrap(env, root, step, limit=LIMIT_MIN):
    """The command line (POSIX shell, one line) a remote step's ssh runs: unpack the tar from standard input into the
    step's folder, remove the files of src/ the list no longer names, build the git index when meta/tracked came,
    then hand the script to kp-run hold, under timeout(1) with LIMIT seconds. The unpacking first removes what is
    in the way of a member: a file (or link) where a folder of a member's path comes, before tar runs, since tar
    cannot unlink a path through a file; and a folder where a file comes, which tar removes itself."""
    parts = [
        "set -e",
        "export LC_ALL=C",
        f'd="{step_expr(env, root, step)}"',
        f"command -v kp-run >/dev/null 2>&1 || {{ echo {NO_KP_RUN}; exit 127; }}",
        'mkdir -p "$d/src"',
        f"printf '%s\\t%s\\n' {shlex.quote(node())} {shlex.quote(root)} > \"$d/../ROOT\"",
        'rm -rf "$d/meta"',
        'cat > "$d/in.tar.gz"',
        'tar -tzf "$d/in.tar.gz" | while IFS= read -r m; do p="${m%/}";'
        ' while case "$p" in */*) true;; *) false;; esac; do p="${p%/*}";'
        ' if [ -L "$d/$p" ] || { [ -e "$d/$p" ] && [ ! -d "$d/$p" ]; }; then rm -f "$d/$p"; fi; done; done',
        'tar -xzf "$d/in.tar.gz" -C "$d" --no-same-owner --warning=no-timestamp --unlink-first --recursive-unlink',
        'rm -f "$d/in.tar.gz"',
        'cd "$d/src"',
        "find . -path ./.git -prune -o \\( -type f -o -type l \\) -printf '%P\\0' | sort -z > ../meta/present",
        "sort -z ../meta/files | comm -z -23 ../meta/present - | xargs -0 -r rm -f --",
        "find . -mindepth 1 -type d -empty ! -path ./.git ! -path './.git/*' -delete",
        "if [ -f ../meta/tracked ]; then [ -d .git ] || git init -q; rm -f .git/index;"
        " git update-index --add -z --stdin < ../meta/tracked; fi",
        'echo "@@SENT $(date +%s.%N)"',
        "export KPNP_SSH_PID=$PPID",
        f"exec kp-run hold --weight {HOLD_WEIGHT} --name kpnp-{step} --memory {HOLD_MEMORY}"
        f' -- timeout -k {KILL_GRACE} {int(limit)} bash "$d/meta/run.sh" < /dev/null',
    ]
    return "; ".join(parts)


# ---------------------------------------------------------------------------------------------------------------
# The scripts


def header(env, root, step):
    """The first lines of every remote script: the markers of its start and end, the guard against a session that is
    gone, and the step's source folder as the working folder."""
    return [
        "set -u",
        'echo "@@START $(date +%s.%N)"',
        "peak() { f=/sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)/memory.peak;"
        ' [ -r "$f" ] && echo "@@MEMPEAK $(( $(cat "$f") / 1048576 ))"; return 0; }',
        'end() { peak; echo "@@END $(date +%s.%N)"; }',
        "trap end EXIT",
        'if [ -n "${KPNP_SSH_PID:-}" ] && ! kill -0 "$KPNP_SSH_PID" 2>/dev/null; then',
        '  echo "check: the ssh session that started this step is gone"; exit 1',
        "fi",
        f'd="{step_expr(env, root, step)}"',
        'cd "$d/src" || exit 1',
        f"export PYTHONDONTWRITEBYTECODE=1 CMAKE_BUILD_PARALLEL_LEVEL={BUILD_JOBS}",
        'elapsed() { awk -v s="$1" -v e="$(date +%s.%N)" \'BEGIN{printf "%.2f", e-s}\'; }',
        'phase() { name=$1; shift; echo "@@BEGIN $name"; s=$(date +%s.%N); "$@"; rc=$?;'
        ' echo "@@PHASE $name $rc $(elapsed "$s")"; return $rc; }',
    ]


def words(args):
    """Shell words for a command line; TREE stands for the build tree."""
    return " ".join('"$tree"' if a == TREE else shlex.quote(a) for a in args)


# The name of each test of a `ctest -N` listing, its first word: "  Test #12: peer.pair.demo (Disabled)" gives
# "peer.pair.demo".
SLOW_NAME_SED = r"s/^ *Test *#[0-9]*: *\([^ ]*\).*/\1/p"


def fuzz_block(fuzz):
    """The lines that run the fuzz binaries FUZZ ([(name, script lines)], see check.fuzz_lines), FUZZ_AT_ONCE at a
    time, those the tree has, each into its own log, and then print each one's output between @@FUZZBEGIN and
    @@FUZZEND lines (with its status and seconds)."""
    lines = [
        "fuzz_all() {",
        '  fz="$tree/fuzz-logs"; rm -rf "$fz" "$tree/fuzz-artifacts"; mkdir -p "$fz" "$tree/fuzz-artifacts"',
    ]
    for name, body in fuzz:
        lines += [
            f'  if [ -f "$tree/bin/{name}" ]; then (',
            "    s=$(date +%s.%N)",
            "    (",
            *("      " + line for line in body),
            "    )",
            "    rc=$?",
            f'    echo "$rc $(elapsed "$s")" > "$fz/{name}.status"',
            f'  ) > "$fz/{name}.log" 2>&1 & fi',
            f'  while [ "$(jobs -rp | wc -l)" -ge {FUZZ_AT_ONCE} ]; do wait -n; done',
        ]
    names = " ".join(name for name, _ in fuzz)
    lines += [
        "  wait",
        f"  for n in {names}; do",
        '    [ -f "$fz/$n.log" ] || continue',
        '    echo "@@FUZZBEGIN $n"; cat "$fz/$n.log"',
        '    read -r frc fsecs < "$fz/$n.status" 2>/dev/null || { frc=1; fsecs=0; }',
        '    echo "@@FUZZEND $n $frc $fsecs"',
        "  done",
        "}",
        "phase fuzz fuzz_all",
    ]
    return lines


def lane_lines(env, root, step, commands, slow_label=None, fuzz=()):
    """The script of a remote preset step: configure, build and test on the step's tree and the subjects check, each
    timed and reported as a marker line (@@PHASE name status seconds) that lane_markers reads back; then the fuzz
    binaries FUZZ when given (the clang-fuzz lane of a full check). COMMANDS gives the command line of each phase
    (configure, build, prebuild, test), with TREE for the tree. With SLOW_LABEL (a ctest label regex), the tests it
    names were left out of the test phase and the subjects check is told so."""
    lines = [*header(env, root, step), 'tree="$d/tree"']
    lines += [
        'if [ -f "$tree/CMakeCache.txt" ]; then echo "@@COLD 0"; else echo "@@COLD 1"; fi',
        f"phase configure {words(commands['configure'])} || exit $?",
        f"build_all() {{ {words(commands['build'])} && {{ {words(commands['prebuild'])} || true; }}; }}",
        "phase build build_all || exit $?",
        'rm -f "$tree"/junit/*.xml',
        'not_run=""',
    ]
    if slow_label:
        list_slow = f'ctest --test-dir "$tree" -N -L {shlex.quote(slow_label)}'
        lines += [
            f"slow=$({list_slow} | sed -n {shlex.quote(SLOW_NAME_SED)} | paste -sd, -)",
            '[ -n "$slow" ] && not_run=" --not-run $slow"',
        ]
    lines += [
        f"phase test {words(commands['test'])} || exit $?",
        'phase subjects python3 tools/check_subjects.py --build "$tree"$not_run; subjects=$?',
        'for f in "$tree"/bin/fuzz_*; do n=${f##*/}; case "$n" in *.*) ;;'
        ' *) [ -f "$f" ] && echo "@@FUZZ $n";; esac; done',
    ]
    if fuzz:
        lines += fuzz_block(fuzz)
    return [*lines, "exit $subjects"]


def tools_lines(env, root, step, unittest_argv, data_tests=()):
    """The script that runs the tool tests with the remote python3 in a fresh temp folder, as the phase test.
    DATA_TESTS, [(name, argv)], run after them; every one runs, and the phase fails when any command failed."""
    lines = [
        *header(env, root, step),
        "export KPNP_TEST_TMP=$(mktemp -d /tmp/kpnp-tools.XXXXXX)",
        "trap 'rm -rf \"$KPNP_TEST_TMP\"; end' EXIT",
        "tools_all() {",
        "  rc=0",
        "  " + " ".join(shlex.quote(a) for a in unittest_argv) + " || rc=1",
    ]
    for name, argv in data_tests:
        lines += [f"  echo {shlex.quote('== data test ' + name)}", "  " + " ".join(map(shlex.quote, argv)) + " || rc=1"]
    return [*lines, "  return $rc", "}", "phase test tools_all"]


# ---------------------------------------------------------------------------------------------------------------
# Reading the output


def memory_peak(text):
    """The peak memory in MiB the remote step's scope reached (@@MEMPEAK), or None when it was not printed."""
    found = re.findall(r"^@@MEMPEAK (\d+)$", text, re.M)
    return int(found[-1]) if found else None


def lane_markers(text):
    """(phases, cold, fuzz binaries) from the marker lines of a remote step's output: phases is {name: (status,
    seconds)}; cold is True or False, or None when the script never started."""
    phases = {m.group(1): (int(m.group(2)), float(m.group(3))) for m in PHASE_LINE_RE.finditer(text)}
    cold = re.search(r"^@@COLD (\d)", text, re.M)
    return phases, (cold.group(1) == "1" if cold else None), re.findall(r"^@@FUZZ (\S+)", text, re.M)


def stamps(text):
    """{"SENT", "START", "END"}: the remote clock's time of each marker that is in the output."""
    return {m.group(1): float(m.group(2)) for m in re.finditer(r"^@@(SENT|START|END) ([\d.]+)$", text, re.M)}


def transfer_times(text, seconds):
    """{"send": s, "wait": s} of a remote step that took SECONDS here: send is the time until the files had arrived
    and wait the time kp-run kept the script waiting for the machine. A time the markers cannot give is left out."""
    at, out = stamps(text), {}
    if "SENT" in at and "END" in at:
        out["send"] = round(max(seconds - (at["END"] - at["SENT"]), 0.0), 2)
    if "SENT" in at and "START" in at:
        out["wait"] = round(max(at["START"] - at["SENT"], 0.0), 2)
    return out


def phase_output(text, name):
    """What the phase NAME wrote, from its @@BEGIN line to its @@PHASE line."""
    match = re.search(rf"^@@BEGIN {name}\n(.*?)^@@PHASE {name} ", text, re.M | re.S)
    return match.group(1) if match else text[-4000:]


def fuzz_outcomes(text):
    """{binary: (status, seconds, output)} of the fuzz binaries a remote lane ran."""
    return {m.group(1): (int(m.group(3)), float(m.group(4)), m.group(2)) for m in FUZZ_RE.finditer(text)}


def failure(env, result):
    """Why a remote step's command failed before its script ran, or '' when the script ran: the host could not be
    reached or logged in to, or it has no kp-run."""
    if NO_KP_RUN in result.text:
        return f"kp-run is not installed on {env.get('KPNP_REMOTE')}: every remote step runs under kp-run hold"
    if "@@SENT" in result.text:
        return ""
    if result.returncode == SSH_FAILED:
        last = (result.text.strip().splitlines() or ["no output"])[-1]
        return f"cannot reach {env.get('KPNP_REMOTE')} over ssh: {last}"
    if result.returncode not in (0, None):
        return f"the files could not be sent to {env.get('KPNP_REMOTE')} (exit {result.returncode})"
    return ""


# ---------------------------------------------------------------------------------------------------------------
# Running


def run_step(env, root, step, lines, log, files, tracked=None, limit=LIMIT_MIN):
    """Send the checkout and run the script LINES as the remote step STEP; the result of check_proc.run. The script
    is also written as build/check-logs/<step>.sh and the tar as build/check-logs/<step>.tar.gz."""
    check_proc.script(root, step, lines)
    tar = os.path.join(root, *check_proc.LOG_DIR.split("/"), f"{step}.tar.gz")
    count = bundle(root, tar, lines, files, tracked)
    with open(log, "ab") as f:
        f.write(f"sending {count} files ({os.path.getsize(tar)} bytes packed) to {env['KPNP_REMOTE']}\n".encode())
    return check_proc.run(ssh_argv(env, bootstrap(env, root, step, limit)), log=log, cwd=root, stdin=tar)


def fetch_command(env, root, step):
    paths = " ".join(shlex.quote(p) for p in FETCHED)
    return (
        f'cd "{step_expr(env, root, step)}/tree" 2>/dev/null || exit 0; set --; '
        f'for p in {paths}; do [ -e "$p" ] && set -- "$@" "$p"; done; '
        '[ $# -gt 0 ] || exit 0; exec tar -czf - "$@"'
    )


def fetch(env, root, step, dest):
    """Bring the step's test records (FETCHED) into the folder DEST, which is emptied first. True when it worked."""
    shutil.rmtree(dest, ignore_errors=True)
    os.makedirs(dest, exist_ok=True)
    packed = dest + ".tar.gz"
    try:
        with open(packed, "wb") as out:
            proc = check_proc.start(ssh_argv(env, fetch_command(env, root, step)), out=out, stderr=subprocess.DEVNULL)
            code = proc.wait()
        if code != 0:
            return False
        if os.path.getsize(packed):
            with tarfile.open(packed) as tar:
                tar.extractall(dest, filter="data")
        return True
    except (OSError, tarfile.TarError, check_proc.Cancelled):
        return False
    finally:
        if os.path.exists(packed):
            os.remove(packed)


def kill_lines(env, root):
    """Shell lines that stop this checkout's remote work: the kp-run scopes its processes are in, then what is left
    (a kp-run hold still waiting for the machine). The pattern names the checkout's folder with its first key digit
    in brackets, so that it never matches the shell that runs it."""
    k = key(root)
    pattern = shlex.quote(f"{folder(env)}/[{k[0]}]{k[1:]}/")
    return [
        f'for p in $(pgrep -u "$(id -u)" -f {pattern}); do cg=$(cut -d: -f3 "/proc/$p/cgroup" 2>/dev/null) || continue;'
        ' case "$cg" in */kp-job-*.scope) echo "${cg##*/}";; esac; done'
        ' | sort -u | while read -r unit; do systemctl --user stop "$unit"; done',
        f'pkill -TERM -u "$(id -u)" -f {pattern}',  # TERM first: kp-run hold then removes its status file
        f'sleep 3; pkill -KILL -u "$(id -u)" -f {pattern}',
        "true",
    ]


def call(env, lines, timeout=90):
    """Run LINES on the remote host at once, outside check_proc (which refuses to start anything once check.py is
    being stopped). A check_proc.Result; returncode None when ssh could not be started or timed out."""
    try:
        done = subprocess.run(
            ssh_argv(env, "; ".join(lines)),
            stdin=subprocess.DEVNULL,
            capture_output=True,
            timeout=timeout,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as err:
        return check_proc.Result(None, 0.0, str(err))
    text = (done.stdout + done.stderr).decode("utf-8", "replace")
    return check_proc.Result(done.returncode, 0.0, text)


def kill_lanes(env, root):
    """Stop this checkout's remote work; the Result of the call (returncode SSH_FAILED: the host was not reached)."""
    return call(env, kill_lines(env, root))


def stale_keys(listing, this_node, isdir=os.path.isdir):
    """The keys of LISTING (lines "key<TAB>machine<TAB>checkout path") whose checkout, on this machine, is gone: a
    path on a drive that is there but not a folder. Another machine's checkouts, and a path on a drive that is not
    there now, are kept: absence of a drive proves nothing."""
    stale = []
    for line in listing.splitlines():
        fields = line.split("\t")
        if len(fields) != 3 or not re.fullmatch(r"[0-9a-f]{12}", fields[0]) or fields[1].lower() != this_node:
            continue
        path = fields[2].strip()
        drive = ntpath.splitdrive(path)[0] if re.match(r"^[A-Za-z]:[\\/]", path) else ""
        if drive and not isdir(drive + "\\"):
            continue
        if not drive and not path.startswith("/"):
            continue
        if not isdir(path):
            stale.append(fields[0])
    return stale


def prune(env, isdir=os.path.isdir):
    """Delete the remote trees of this machine's checkouts that no longer exist. Returns the keys removed."""
    listing = call(
        env,
        [
            f'for f in "{base_expr(env)}"/*/ROOT; do [ -f "$f" ] &&'
            ' printf \'%s\\t%s\\n\' "$(basename "$(dirname "$f")")" "$(cat "$f")"; done',
            "true",
        ],
    )
    stale = stale_keys(listing.text, node(), isdir) if listing.returncode == 0 else []
    if stale:
        call(env, [f'rm -rf "{base_expr(env)}/{k}"' for k in stale], timeout=300)
    return stale


def clean(env, root, everything=False):
    """Delete this checkout's remote trees; with everything, also those of this machine's checkouts that are gone.
    Returns (exit status, message lines)."""
    why = missing(env)
    if why:
        return 1, [f"check: {why}"]
    result = call(env, [f'rm -rf "{checkout_expr(env, root)}"'], timeout=300)
    if result.returncode != 0:
        return 1, [f"check: {failure(env, result) or result.text.strip()}"]
    out = [f"removed the remote trees of this checkout on {env['KPNP_REMOTE']} (key {key(root)})"]
    if everything:
        out.append(f"removed the trees of {len(prune(env))} checkout(s) that are gone")
    return 0, out

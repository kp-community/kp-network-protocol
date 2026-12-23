# SPDX-License-Identifier: GPL-2.0-or-later
"""The WSL side of tools/check.py: build trees in the WSL file system, the script a WSL step runs, how its output is
read back, and how what it started is stopped and cleaned up. Nothing here knows about steps or tables: every
function takes the checkout's root (a Windows path) and returns text or lists. Standard library only.

A WSL step is one wsl command that runs one bash script (wsl.exe passes a command line through a shell, so a script
file is the only safe way to give it an argument with ^ | ( ) or $). The script runs in its own session and process
group (setsid) and records the group in <key folder>/<step>.pid with the process's start time. Killing wsl.exe from
Windows does not end what the script started, so check.py kills the group from inside WSL (kill_lanes), when it is
stopped and, for what an earlier check that was killed hard left behind, when the next check of the same checkout
starts.
"""

import hashlib
import ntpath
import os
import re
import shlex
import shutil
import subprocess

import check_proc

WSL_CACHE = ".cache/kpnp-build"  # under the WSL user's home: <key>/<preset>-Linux
PHASE_LINE_RE = re.compile(r"^@@PHASE (\w+) (-?\d+) ([\d.]+)$", re.M)
TREE = "{tree}"  # in a command line given to lane_lines: the build tree


def wsl_root(path):
    """A Windows path as WSL sees it."""
    drive, rest = ntpath.splitdrive(path)
    if not drive:
        return path.replace("\\", "/")
    return f"/mnt/{drive[0].lower()}{rest.replace(chr(92), '/')}"


def missing(env):
    """What a WSL step needs that is not there, or ''."""
    if not env.get("KPNP_WSL_DISTRO"):
        return "KPNP_WSL_DISTRO is not set"
    if not shutil.which("wsl"):
        return "wsl is not on PATH"
    return ""


def argv(distro, root, command):
    return ["wsl", "-d", distro, "--cd", wsl_root(root), "--", *command]


def key(root):
    """The folder name of a checkout's WSL build trees: the first 12 hex digits of the SHA-1 of its real path, case
    and separators normalised (the same checkout reached by another spelling of its path has the same key)."""
    path = os.path.normcase(os.path.realpath(root))
    return hashlib.sha1(path.encode("utf-8")).hexdigest()[:12]


def key_folder(root):
    """The checkout's folder of trees, as a bash expression (it holds $HOME)."""
    return f"$HOME/{WSL_CACHE}/{key(root)}"


def tree_expr(preset, root):
    """The build tree of a preset, as a bash expression: one tree per checkout and preset in the WSL file system."""
    return f"{key_folder(root)}/{preset}-Linux"


def script(root, name, lines):
    """Write the bash script build/check-logs/<name>.sh and give its path from the root."""
    relative = f"{check_proc.LOG_DIR}/{re.sub(r'[^A-Za-z0-9._-]+', '-', name)}.sh"
    path = os.path.join(root, *relative.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return relative


def command(env, root, relative, own_group=False):
    """The wsl command that runs the script RELATIVE; with own_group, in a session of its own (see the module)."""
    return argv(env["KPNP_WSL_DISTRO"], root, [*(["setsid", "-w"] if own_group else []), "bash", relative])


def group_lines(root, step):
    """Bash lines that record the script's process group (it is the leader: see command) and when it started, in
    the checkout's folder, where kill_lines finds it. The script's EXIT trap must remove "$pidfile"."""
    return [
        f'base="{key_folder(root)}"',
        'mkdir -p "$base"',
        f"printf '%s\\n' {shlex.quote(wsl_root(root))} > \"$base/ROOT\"",
        f'pidfile="$base/{step}.pid"',
        'echo "$$ $(awk \'{print $22}\' /proc/$$/stat)" > "$pidfile"',
    ]


def lane_header(root, step, tree):
    """The first lines of a preset step's script: the tree and the step's process group."""
    return ["set -u", f'tree="{tree}"', *group_lines(root, step), "trap 'rm -f \"$pidfile\"' EXIT"]


def words(args):
    """Shell words for a command line; TREE stands for the build tree."""
    return " ".join('"$tree"' if a == TREE else shlex.quote(a) for a in args)


# The name of each test of a `ctest -N` listing, its first word: "  Test #12: peer.pair.demo (Disabled)" gives
# "peer.pair.demo".
SLOW_NAME_SED = r"s/^ *Test *#[0-9]*: *\([^ ]*\).*/\1/p"


def lane_lines(root, step, preset, commands, slow_label=None):
    """The bash script of a preset step: configure, build, test and the subjects check on the tree, each timed and
    reported as a marker line (@@PHASE name status seconds) that lane_markers reads back. COMMANDS gives the command
    line of each phase (configure, build, prebuild, test), with TREE for the tree. With SLOW_LABEL (a ctest label
    regex), the tests it names were left out of the test phase and the subjects check is told so. One wsl command per
    step, not one per phase: starting a WSL command costs seconds on some hosts."""
    lines = lane_header(root, step, tree_expr(preset, root))
    lines += [
        'if [ -f "$tree/CMakeCache.txt" ]; then echo "@@COLD 0"; else echo "@@COLD 1"; fi',
        'phase() { name=$1; shift; echo "@@BEGIN $name"; s=$(date +%s.%N); "$@"; rc=$?; e=$(date +%s.%N);'
        ' echo "@@PHASE $name $rc $(awk -v s="$s" -v e="$e" \'BEGIN{printf "%.2f", e-s}\')"; return $rc; }',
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
        'phase subjects python3 tools/check_subjects.py --build "$tree"$not_run || exit $?',
        'for f in "$tree"/bin/fuzz_*; do n=${f##*/}; case "$n" in *.*) ;;'
        ' *) [ -f "$f" ] && echo "@@FUZZ $n";; esac; done',
    ]
    return lines


def lane_markers(text):
    """(phases, cold, fuzz binaries) from the marker lines of a WSL step's output: phases is {name: (status,
    seconds)}; cold is True or False, or None when the script never started."""
    phases = {m.group(1): (int(m.group(2)), float(m.group(3))) for m in PHASE_LINE_RE.finditer(text)}
    cold = re.search(r"^@@COLD (\d)", text, re.M)
    return phases, (cold.group(1) == "1" if cold else None), re.findall(r"^@@FUZZ (\S+)", text, re.M)


def phase_output(text, name):
    """What the phase NAME wrote, from its @@BEGIN line to its @@PHASE line."""
    match = re.search(rf"^@@BEGIN {name}\n(.*?)^@@PHASE {name} ", text, re.M | re.S)
    return match.group(1) if match else text[-4000:]


def kill_lines(root):
    """Bash lines that kill the process groups the steps of this checkout recorded, when they are still the same
    processes (the start time recorded with the group must match), and forget them."""
    return [
        f'for f in "{key_folder(root)}"/*.pid; do',
        '  [ -f "$f" ] || continue',
        '  read -r pg st < "$f"',
        "  cur=$(awk '{print $22}' \"/proc/$pg/stat\" 2>/dev/null)",
        '  [ "$cur" = "$st" ] && kill -s KILL -- "-$pg" 2>/dev/null',
        '  rm -f "$f"',
        "done",
        "true",
    ]


def kill_lanes(env, root):
    """Kill the process groups of this checkout's steps inside WSL. Runs the command itself, not through
    check_proc (which refuses to start anything once check.py is being stopped). True when it ran."""
    relative = script(root, "wsl-kill", kill_lines(root))
    try:
        done = subprocess.run(
            command(env, root, relative),
            stdin=subprocess.DEVNULL,
            capture_output=True,
            timeout=90,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return done.returncode == 0


def stale_keys(listing, isdir=os.path.isdir):
    """The keys of LISTING (lines "key<TAB>checkout path as WSL sees it") whose checkout is gone: a path under
    /mnt/<drive>/ that is not a folder on a drive that is there. A path elsewhere, or on a drive that is not
    mounted now, is kept: absence of a drive proves nothing."""
    stale = []
    for line in listing.splitlines():
        found_key, _, path = line.partition("\t")
        match = re.fullmatch(r"/mnt/([a-z])(/.*)?", path.strip())
        if re.fullmatch(r"[0-9a-f]{12}", found_key) and match:
            drive = match.group(1).upper() + ":\\"
            folder = drive + (match.group(2) or "").lstrip("/").replace("/", "\\")
            if isdir(drive) and not isdir(folder):
                stale.append(found_key)
    return stale


def cache_call(env, root, name, lines):
    """Run bash LINES in WSL as the script build/check-logs/<name>.sh; the result of check_proc.run."""
    relative = script(root, name, lines)
    log = os.path.join(root, *check_proc.LOG_DIR.split("/"), name + ".log")
    if os.path.exists(log):
        os.remove(log)
    return check_proc.run(command(env, root, relative), log=log, cwd=root)


def prune_cache(env, root, isdir=os.path.isdir):
    """Delete the WSL build trees of checkouts that no longer exist (each key folder names its checkout in a ROOT
    file). Returns the keys removed."""
    listing = cache_call(
        env,
        root,
        "wsl-prune",
        [
            f'for d in "$HOME/{WSL_CACHE}"/*/; do [ -f "$d/ROOT" ] &&'
            ' printf \'%s\\t%s\\n\' "$(basename "$d")" "$(cat "$d/ROOT")"; done',
            "true",
        ],
    )
    stale = stale_keys(listing.text, isdir) if listing.returncode == 0 else []
    if stale:
        cache_call(env, root, "wsl-prune-rm", [f'rm -rf "$HOME/{WSL_CACHE}/{k}"' for k in stale])
    return stale


def clean(env, root, everything=False):
    """Delete this checkout's WSL build trees; with everything, also those of checkouts that are gone. Returns
    (exit status, message lines)."""
    why = missing(env)
    if why:
        return 1, [f"check: {why}"]
    result = cache_call(env, root, "wsl-clean", [f'rm -rf "{key_folder(root)}"'])
    if result.returncode != 0:
        return 1, [result.text]
    out = [f"removed the WSL build trees of this checkout (key {key(root)})"]
    if everything:
        out.append(f"removed the trees of {len(prune_cache(env, root))} checkout(s) that are gone")
    return 0, out


def home(env, root):
    """The WSL user's home folder, or '~' when it cannot be asked."""
    if missing(env):
        return "~"
    got = cache_call(env, root, "wsl-home", ['echo "$HOME"'])
    return got.text.strip().splitlines()[-1] if got.returncode == 0 and got.text.strip() else "~"


def worktree_git_dir(root):
    """(git directory, work tree) as WSL sees them when ROOT is a linked worktree, whose .git file names a Windows
    path that WSL's git cannot follow; None when .git is a folder (or there is none)."""
    try:
        with open(os.path.join(root, ".git"), encoding="utf-8") as f:
            text = f.read().strip()
    except OSError:
        return None
    match = re.match(r"gitdir:\s*(.+)", text)
    if not match:
        return None
    git_dir = match.group(1).strip()
    if not os.path.isabs(git_dir):
        git_dir = os.path.normpath(os.path.join(root, git_dir))
    return wsl_root(git_dir), wsl_root(root)


def tools_lines(root, step, unittest_argv, data_tests=()):
    """The bash script that runs the tool tests under WSL's Python, in a fresh temp folder; in a linked worktree the
    real-tree tests are told where the git directory is (KPNP_GIT_DIR, see check_model). DATA_TESTS, [(name, argv)],
    run after them; every one runs, and the script's status is non-zero when any command failed."""
    lines = [
        *group_lines(root, step),
        "export KPNP_TEST_TMP=$(mktemp -d /tmp/kpnp-tools.XXXXXX)",
        'trap \'rm -rf "$KPNP_TEST_TMP"; rm -f "$pidfile"\' EXIT',
        "export PYTHONDONTWRITEBYTECODE=1",
    ]
    pointers = worktree_git_dir(root)
    if pointers:
        lines += [
            f"export KPNP_GIT_DIR={shlex.quote(pointers[0])}",
            f"export KPNP_GIT_WORK_TREE={shlex.quote(pointers[1])}",
        ]
    quoted = " ".join(shlex.quote(a) for a in unittest_argv)
    if not data_tests:
        return [*lines, quoted]
    lines += ["rc=0", f"{quoted} || rc=1"]
    for name, argv in data_tests:
        lines += [f"echo {shlex.quote('== data test ' + name)}", " ".join(shlex.quote(a) for a in argv) + " || rc=1"]
    return [*lines, "exit $rc"]

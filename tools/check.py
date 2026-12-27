# SPDX-License-Identifier: GPL-2.0-or-later
"""The one check command of libkpnp.

    python tools/check.py [--tier static|quick|full] [--presets a,b] [--fuzz-seconds N] [--jobs N] [--ctest-jobs N]
    python tools/check.py times | where | stamp [REV] | clean-remote [--all]

With no command it runs the checks. The commands only read or tidy: "times" prints the last run against the median
of earlier ones, "where" the build tree of every preset step, "stamp" whether a full check passed on the tree of REV
(default HEAD; exit status 0 or 1), "clean-remote" deletes this checkout's build trees on the remote Linux host
(--all: also those of this machine's checkouts that are gone).

Tiers. full (the default) is everything below: use it before reporting work done and before every merge. quick is
for checking while working: every lane but the tools steps, with the fuzz run left out (the fuzz targets are still
built and their smoke tests run) and the tests labelled slow (unit.sha256_long, 1.5 GiB of hashing) left out of
ctest. It becomes full by itself when a build file (CMakeLists.txt, *.cmake, CMakePresets.json), cmake/, fuzz/,
tools/ or code split by system (<name>_win32.c, <name>_posix.c) changed, in the working tree or on this branch since
main, and when git cannot say what changed (--no-escalate keeps it quick). static is the model, subjects and style
checks only. --presets names the steps to run (tier "subset"). Every tier but full says "not a merge check". A full
run that passed on a clean checkout is stamped in the history with the checkout's tree id.

Steps. model, subjects and ruff run first, one after another (about a second); then the lanes run at once, the
longest first (by the history's medians), and the table shows their steps in this order:
  model     tools/check_model.py; its R5 and R7 review lists are printed every time and written, with the
            findings, to build/model-check.json
  subjects  tools/check_subjects.py on tests/subjects; again after each preset step that passed, with --build on
            that step's tree, as the step "subjects <step>"
  ruff      "ruff check" and "ruff format --check" on tools/ and tests/, with the rule set below
  tools     the tests of tools/tests (python -m unittest) once with the host's Python, with KPNP_TEST_TMP a fresh
            folder in the system temp; on Windows again with the remote Linux host's python3 as the step
            remote-tools (its copy of the checkout gets a git index of the tracked files, so that the real-tree
            cases list the same files). The step fails when a test module of tools/tests ran no test. The same
            step then runs the ctest tests labelled tools that are not modules of tools/tests (they run over the
            repository's data: the second codec's unit tests, the vectors against it, the vector files and their
            JSON mirrors, the fuzz seeds), by the same commands as their ctest registrations (DATA_TESTS); each
            must pass. All tests labelled tools stay registered (a plain
            ctest runs them) but the presets' ctest runs leave them out (-LE "^tools$"): they test Python code and
            data, which no compiler of a preset changes
  presets   every preset in CMakePresets.json, as three phases (configure, build, test: cmake --preset, cmake
            --build --preset, ctest --preset --parallel N); on Windows a preset that also runs on Linux runs a
            second time on the remote Linux host, as the step remote-<name>, and a Linux-only preset runs there
            under its own name. N is --ctest-jobs: 8 when one or two preset steps run, else 4. The build phase
            also builds the target kpnp_prebuild with ninja's -k 0, so that the header and must-not-compile tests
            find their objects built; a failure there is that test's, not the build's. A remote step is one ssh
            command (see check_remote.py): it sends the checkout as check.py sees it (the tracked files and the
            untracked files git does not ignore) as a tar, which the host unpacks into the step's folder, and runs
            one script (build/check-logs/<step>.sh) that does the three phases and the subjects check, under the
            host's job runner (kp-run hold --weight light --memory 3G: the host is shared, and its runner keeps
            its jobs and ours from running over each other). Each phase's time is reported, with the time the
            files took to send and the time spent waiting for the host (send, wait). Its build tree stays on the
            host between checks: ~/<dir>/<key>/<step>/tree (KPNP_REMOTE_DIR, default .cache/kpnp-checks), <key>
            being the first 12 hex digits of the SHA-1 of this machine's name and this checkout's real path, so
            that every checkout and worktree has its own trees. The key's folder holds a ROOT file naming the
            machine and the checkout, and the trees of this machine's checkouts that no longer exist are deleted
            at the start of a check (only when their drive is there). The tree's test records (junit, ctest's
            logs, the fuzz logs and what libFuzzer saved) are fetched into build/check-logs/<step>/
  metrics   the function metrics script on the compile_commands.json of the clang preset's build, in the clang lane
            when the clang preset passed
  fuzz      each fuzz_<name> binary of the clang-fuzz tree's bin folder for --fuzz-seconds (default 30), 8 at a time,
            in the clang-fuzz lane when the clang-fuzz preset passed: its smoke driver t_fuzz_<name>_smoke first
            writes the seeds of fuzz/corpus/<name>/seeds.txt as a corpus to <tree>/fuzz-corpus/<name>, which
            libFuzzer then starts from (and adds to), with -max_len=4096 and the dictionary fuzz/dict/<name>.txt
            when there is one. On Windows the fuzz binaries run on the remote host at the end of the clang-fuzz
            step's own script (no second wait for the host), and what libFuzzer saves goes to the tree's
            fuzz-artifacts folder, which is fetched
--jobs N runs at most N lanes at once (--jobs 1 gives one lane after another). The CMake fragment folders
(cmake/src, tests/cmake, fuzz/cmake) are read when the tree is configured, which every check does: after adding a
file to one, configure again (cmake --preset <name>) before building by hand.

Locks. A check that builds takes two locks, held by the operating system (they die with the process, so a crashed
check leaves nothing stale; see check_lock.py): one for this checkout's build/ folder, which is never waited for
(a second check of the same checkout is refused, exit status 4), and the machine's, at %LOCALAPPDATA%\\kpnp\\check.lock
(~/.local/state/kpnp/check.lock elsewhere), which queues checks in the order they asked, with a line every 15 s
saying who is ahead. A check waits at most --wait-timeout seconds (default 1800) and then exits with status 3;
waiting for N-1 checks costs the sum of their run times. --no-wait skips the machine's lock (to overlap on
purpose) but never the tree's. A static run takes no lock.

Stopping. Every command runs in a process tree that dies with check.py (check_proc.py). A remote step runs on the
host in a systemd scope that its job runner stops when the step's ssh session ends, so killing the ssh command stops
it; check.py also stops this checkout's remote work when it is interrupted, and whatever a check that was killed
hard left there is stopped when the next check of the checkout starts. Once a check is stopped no command starts any
more.

Times and logs: every step and every phase is timed. The table has a time column and ends with the wall time and
whether the build trees were new ("cold") or already there ("warm"). The run is written to build/check-times.json
(steps, phases, the slowest tests, the time spent waiting for the lock, the lanes and ctest jobs used) and appended
to <state>/check-history.jsonl, where <state> is %LOCALAPPDATA%\\kpnp (Windows) or ~/.local/state/kpnp;
KPNP_STATE_DIR overrides it. "times" marks a step slower than the median of the 10 runs before it (same host, tier
and warmth) by more than 25 % and 5 s. Each step's commands and their whole output are in
build/check-logs/<step>.log; a failed step prints its last lines, the failed tests and the command to repeat the
failed phase. The junit files of the test programs (<tree>/junit/*.xml) are deleted before every ctest run, so that
the subjects check never reads one from an earlier run.

Results: "ok"; "FAILED" (the step failed, or could not start because a variable or a tool is missing, or the
remote host could not be reached or has no kp-run: the reason is given); "skipped" when this kind of host cannot run
the step at all (the MSVC presets and the remote runs on Linux), and for a remote step when KPNP_REMOTE is not set,
except in a full check, where that is a failure. The exit status is 1 when any step FAILED.

How a preset is launched comes from CMakePresets.json: the host (the windows-base or linux-base condition it
inherits), the architecture (architecture.value) and the C compiler (CMAKE_C_COMPILER):
  Windows-only preset                  inside the MSVC environment for its architecture
  Linux-only preset                    natively on Linux; on the remote Linux host on Windows
  preset for both hosts                natively on Linux, and on the remote Linux host on Windows (remote-<name>);
                                       natively on Windows, inside the MSVC environment (the host's architecture)
                                       unless its compiler is gcc, which brings its own headers and libraries
check.py does not look for compilers: CMake does, and a missing one fails the step's configure.

Environment variables (the script names no path, host or user of its own):
    KPNP_MSVC_ENV        the script that sets up the MSVC environment; run as "<script> [arch] && <command>", with
                         no argument for x86
    KPNP_CLANG           the clang to use on Windows; its folder is put on PATH for presets run inside the MSVC
                         environment with a compiler other than cl (the clang preset's toolchain file reads it too)
    KPNP_REMOTE          user@host of the Linux machine that runs the Linux steps of a check on Windows (for
                         example user@linux-box): reached with ssh (BatchMode: the key must log in without a
                         prompt, and the host's key must already be known), it needs bash, GNU tar and find, git,
                         python3, CMake, Ninja, gcc and clang, and its job runner kp-run on PATH. When it is not set
                         the remote steps are skipped, except in a full check, where they fail
    KPNP_REMOTE_KEY      the private key ssh logs in to KPNP_REMOTE with
    KPNP_REMOTE_DIR      the folder under the remote user's home that holds the trees (default .cache/kpnp-checks)
    KPNP_METRICS_SCRIPT  the function metrics script; run as "python <script> --tidy --exclude <fixtures> --exclude
                         <other host's files> --build-dir build/clang-<host>" (the fixture trees of tools/tests are
                         test data, not part of a build; files named <name>_win32.c or <name>_posix.c belong to one
                         host, and the other host's are not in this host's build)
    KPNP_STATE_DIR       where the history is kept (default: see above)
"""

import argparse
import contextlib
import datetime
import json
import ntpath
import os
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from collections import namedtuple
from concurrent.futures import ThreadPoolExecutor, wait

import check_lock
import check_proc
import check_remote

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
HOST = "Windows" if os.name == "nt" else "Linux"
MODEL_JSON = os.path.join("build", "model-check.json")
LINE_LENGTH = ["--line-length", "120"]
RUFF_CHECK = ["ruff", "check", *LINE_LENGTH, "--select", "E,F,W,I,UP,B,SIM,RUF", "tools", "tests"]
RUFF_FORMAT = ["ruff", "format", "--check", *LINE_LENGTH, "tools", "tests"]
SUBJECTS = os.path.join(TOOLS, "check_subjects.py")
METRICS_ARGS = ["--tidy", "--exclude", "^tools/tests/fixtures/"]
# Code split by system lives in files named for it (<name>_win32.c, <name>_posix.c); the other host's half is not in
# this host's compile database, so the metrics step leaves it out.
OTHER_HOST_FILES = {"Windows": r"_posix\.c$", "Linux": r"_win32\.c$"}
FUZZ_PREFIX = "fuzz_"
FUZZ_TREE = "build/clang-fuzz-Linux"
FUZZ_BIN = FUZZ_TREE + "/bin"
FUZZ_MAX_LEN = 4096
FUZZ_SECONDS = 30  # per fuzz binary (--fuzz-seconds)
LOG_DIR = os.path.join(*check_proc.LOG_DIR.split("/"))
TIMES_JSON = os.path.join("build", "check-times.json")
HISTORY = "check-history.jsonl"
PHASES = ("configure", "build", "test")
PREBUILD_TARGET = "kpnp_prebuild"  # see the CMake file that defines it, cmake/kpnp_testing.cmake
CTEST_JOBS = 8  # tests ctest runs at once in one preset step when one or two steps run (--ctest-jobs)
CTEST_JOBS_MANY = 4  # ... when more run at once: they share the machine
WAIT_TIMEOUT = 1800  # seconds a check waits for the machine's lock (--wait-timeout)
LOCK_NAME = "check.lock"
TOOLS_STEP, REMOTE_TOOLS_STEP = "tools", "remote-tools"
REMOTE = "remote"  # the launch of a preset step on the remote Linux host
TOOLS_TESTS = "tools/tests"
LABEL_TOOLS, LABEL_SLOW = "tools", "slow"
ONLY_TOOLS = f"^{LABEL_TOOLS}$"  # ctest -LE: anchored, so that no other label that holds the word is left out
ONLY_SLOW = f"^{LABEL_SLOW}$"
SKIP_LABELS = f"^({LABEL_TOOLS}|{LABEL_SLOW})$"  # the quick tier also leaves out the tests labelled slow
TIERS = ("static", "quick", "full")
# what makes a quick check a full one: a build file, the presets, cmake/, fuzz/, tools/ or code split by system
ESCALATE_RE = re.compile(
    r"(^|/)CMakeLists\.txt$|\.cmake$|^CMakePresets\.json$|^cmake/|^fuzz/|^tools/|_(win32|posix)\.[ch]$"
    r"|/(win32|posix|platform)/"
)
# seconds a lane takes, to start the longest first when the history has no run of it yet
DEFAULT_SECONDS = {
    "clang-fuzz": 90,
    "clang-asan": 60,
    "gcc-shared": 55,
    "remote-clang": 55,
    "remote-gcc": 55,
    "remote-tools": 55,
}
SLOW_COUNT = 5
HISTORY_MEDIAN = 10  # "times" compares with the median of this many earlier runs
SLOWER_RATIO, SLOWER_SECONDS = 1.25, 5.0  # "times" marks a step slower by more than 25 % and 5 s
TEST_LINE_RE = re.compile(r"Test\s+#\d+:\s+(\S+)\s+\.+.*?([\d.]+) sec")
FAILED_LINE_RE = re.compile(r"^\s*\d+ - (\S+) \((.+?)\)\s*$", re.M)

# phases: {"configure": seconds, ...} of a preset step; slowest: [[test, seconds], ...]; cold: its tree was new
Step = namedtuple("Step", "name status detail seconds phases slowest cold", defaults=("", 0.0, None, None, None))
Preset = namedtuple("Preset", "name host arch compiler")  # host: "Windows", "Linux" or None for both
Run = namedtuple("Run", "step preset launch")  # launch: "msvc", "remote", "native", "tools" or "remote-tools"


# ---------------------------------------------------------------------------------------------------------------
# Presets


def load_presets(path):
    """The workflow presets of a CMakePresets.json, in file order, with what their configure preset inherits."""
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    configure = {p["name"]: p for p in data.get("configurePresets", [])}

    def chain(name):
        preset = configure[name]
        yield preset
        parents = preset.get("inherits", [])
        for parent in [parents] if isinstance(parents, str) else parents:
            yield from chain(parent)

    def first(name, get):
        return next((v for v in map(get, chain(name)) if v is not None), None)

    def host(p):
        cond = p.get("condition") or {}
        if cond.get("type") == "equals" and cond.get("lhs") == "${hostSystemName}":
            return cond.get("rhs")
        return None

    def arch(p):
        value = p.get("architecture")
        return value.get("value") if isinstance(value, dict) else value

    presets = []
    for workflow in data.get("workflowPresets", []):
        name = next(s["name"] for s in workflow["steps"] if s["type"] == "configure")
        compiler = first(name, lambda p: p.get("cacheVariables", {}).get("CMAKE_C_COMPILER"))
        presets.append(Preset(workflow["name"], first(name, host), first(name, arch), compiler))
    return presets


def plan_runs(presets, host=None):
    """The preset steps, in order: (step name, preset, launch). The list is the same on every host but for how a
    step is launched; a step this kind of host cannot run is skipped when it runs (cannot_run)."""
    host = host or HOST
    runs = []
    for p in presets:
        if p.host == "Windows":
            runs.append(Run(p.name, p, "msvc"))
        elif p.host == "Linux":
            runs.append(Run(p.name, p, "native" if host == "Linux" else REMOTE))
        else:
            native = "native" if host == "Linux" or p.compiler == "gcc" else "msvc"
            runs.append(Run(p.name, p, native))
            runs.append(Run("remote-" + p.name, p, REMOTE))
    return runs


def plan_tools(host=None):
    """The steps that run the tests of tools/tests: once with the host's Python (tools), and on a Windows host
    once more on the remote Linux host (remote-tools). They are not part of any preset step's ctest run (see
    phase_args)."""
    runs = [Run(TOOLS_STEP, None, TOOLS_STEP)]
    if (host or HOST) == "Windows":
        runs.append(Run(REMOTE_TOOLS_STEP, None, REMOTE_TOOLS_STEP))
    return runs


def host_arch():
    machine = platform.machine().lower()
    return {"amd64": "x64", "x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}.get(machine, "x86")


def cannot_run(run, host=None):
    """Why this kind of host cannot run the step at all, or ''."""
    host = host or HOST
    if host == "Windows":
        return ""
    if run.launch == "msvc":
        return "needs a Windows host"
    if run.launch == REMOTE:
        return "remote runs are for a Windows host (on Linux the preset runs natively)"
    return ""


def missing_for(run, env=None):
    """What the step needs that is not there (a variable or a tool), or ''."""
    env = os.environ if env is None else env
    if run.launch == "msvc":
        script = env.get("KPNP_MSVC_ENV")
        if not script:
            return "KPNP_MSVC_ENV is not set"
        if not os.path.isfile(script):
            return f"KPNP_MSVC_ENV names no file: {script}"
        clang = env.get("KPNP_CLANG")
        if clang and run.preset.compiler != "cl" and not os.path.isfile(clang):
            return f"KPNP_CLANG names no file: {clang}"
        return ""
    if run.launch in (REMOTE, REMOTE_TOOLS_STEP):
        return check_remote.missing(env)
    if run.launch == TOOLS_STEP:
        return ""
    if not shutil.which("cmake"):
        return "cmake is not on PATH"
    return ""


def replace_preset(argv, preset, replacement):
    """ARGV with its "--preset", PRESET pair replaced by the words REPLACEMENT."""
    out, i = [], 0
    while i < len(argv):
        if argv[i] == "--preset" and argv[i + 1] == preset:
            out += replacement
            i += 2
        else:
            out.append(argv[i])
            i += 1
    return out


def phase_args(preset, phase, ctest_jobs=CTEST_JOBS, skip_slow=False):
    """The cmake or ctest command line of one phase of a preset step. The tests labelled tools are not run here:
    the tools steps run them once for the whole check (see run_tools); with skip_slow the tests labelled slow are
    left out too. ctest runs ctest_jobs tests at once; the tests that build in the tree share a resource lock, and
    no test writes a path another test writes."""
    labels = SKIP_LABELS if skip_slow else ONLY_TOOLS
    return {
        "configure": ["cmake", "--preset", preset],
        "build": ["cmake", "--build", "--preset", preset],
        "prebuild": ["cmake", "--build", "--preset", preset, "--target", PREBUILD_TARGET, "--", "-k", "0"],
        "test": ["ctest", "--preset", preset, "--parallel", str(ctest_jobs), "-LE", labels],
    }[phase]


def remote_commands(preset, ctest_jobs, skip_slow):
    """The command line of each phase of a remote step, for check_remote.lane_lines: the tree is named, not the
    preset (with a preset ctest runs the preset's own tree, and ignores --test-dir)."""
    tree = [check_remote.TREE]
    commands = {p: phase_args(preset, p, ctest_jobs, skip_slow) for p in (*PHASES, "prebuild")}
    commands["configure"] = [*commands["configure"], "-B", check_remote.TREE]
    for phase in ("build", "prebuild"):
        commands[phase] = replace_preset(commands[phase], preset, tree)
    # the settings of the test presets: output on failure, an empty selection is an error
    commands["test"] = replace_preset(
        commands["test"], preset, ["--test-dir", check_remote.TREE, "--output-on-failure", "--no-tests=error"]
    )
    return commands


def cmd_quote(arg):
    """One argument for a cmd.exe command line: in double quotes when it holds anything cmd reads."""
    return f'"{arg}"' if re.search(r'[\s^&|<>()%!"]', arg) else arg


def launch_command(run, argv, env=None):
    """(command, shell) that runs ARGV (a cmake or ctest command line) of a step that does not run on the remote
    host (see run_remote_lane): in the MSVC environment, or as it is on the host."""
    env = os.environ if env is None else env
    if run.launch == "native":
        return argv, False
    arch = run.preset.arch or host_arch()
    setup = f'"{env["KPNP_MSVC_ENV"]}"' + ("" if arch == "x86" else " " + arch)
    clang = env.get("KPNP_CLANG")
    if clang and run.preset.compiler != "cl":
        setup += f' && set "PATH={ntpath.dirname(clang)};%PATH%"'
    return f"{setup} && {' '.join(cmd_quote(a) for a in argv)}", True


# ---------------------------------------------------------------------------------------------------------------
# Logs and steps


def state_dir():
    """The machine's folder for what outlives one check (the history): %LOCALAPPDATA%\\kpnp on Windows,
    $XDG_STATE_HOME/kpnp (~/.local/state/kpnp) elsewhere; KPNP_STATE_DIR overrides both."""
    override = os.environ.get("KPNP_STATE_DIR")
    if override:
        return override
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
    else:
        base = os.environ.get("XDG_STATE_HOME") or os.path.join(os.path.expanduser("~"), ".local", "state")
    return os.path.join(base, "kpnp")


def lane_log(step, root=None):
    """The log file of a step: build/check-logs/<step>.log (every command of the step, with its output)."""
    name = re.sub(r"[^A-Za-z0-9._-]+", "-", step)
    return os.path.join(root or ROOT, LOG_DIR, name + ".log")


def reset_log(step):
    """Start a step's log afresh and give its path."""
    path = lane_log(step)
    if os.path.exists(path):
        os.remove(path)
    return path


def execute(argv, name, shell=False, log=None):
    """Run a command in the repository root, as the step NAME; the output goes to the step's log, and its tail
    to the table's detail when it fails."""
    log = log or reset_log(name)
    result = check_proc.run(argv, log=log, shell=shell, cwd=ROOT)
    if result.returncode is None:
        return Step(name, "FAILED", result.text)
    if result.returncode == 0:
        return Step(name, "ok", "", result.seconds)
    tail = check_proc.tail(result.text)
    return Step(name, "FAILED", f"exit {result.returncode}\n{tail}", result.seconds)


def slowest_tests(text, count=SLOW_COUNT):
    """[[test, seconds], ...] for the slowest tests in ctest's output, slowest first."""
    seen = {m.group(1): float(m.group(2)) for m in TEST_LINE_RE.finditer(text)}
    return [[name, secs] for name, secs in sorted(seen.items(), key=lambda kv: -kv[1])[:count]]


def failed_tests(text):
    """The tests ctest lists under "The following tests FAILED:"."""
    _, found, tail = text.partition("The following tests FAILED:")
    return [f"{m.group(1)} ({m.group(2)})" for m in FAILED_LINE_RE.finditer(tail)] if found else []


def clear_junit(tree):
    """Delete the junit files of an earlier ctest run, so that no later check reads one this run did not write (a
    test left out of this run, or a file from another tier)."""
    folder = os.path.join(tree, "junit")
    if os.path.isdir(folder):
        for name in os.listdir(folder):
            if name.endswith(".xml"):
                os.remove(os.path.join(folder, name))


def failure_detail(phase, result, shown):
    """The table's detail for a phase that failed: its last lines, the failed tests and a command to repeat it."""
    lines = [f"{phase} exit {result.returncode}", check_proc.tail(result.text)]
    failed = failed_tests(result.text)
    if failed:
        lines.append("failed tests: " + ", ".join(failed))
    lines.append("reproduce: " + shown)
    return "\n".join(lines)


def slow_tests(run, env, log):
    """The tests the quick tier does not run (those labelled slow), listed by ctest -N."""
    command, shell = launch_command(run, ["ctest", "--preset", run.preset.name, "-N", "-L", ONLY_SLOW], env)
    result = check_proc.run(command, log=log, shell=shell, cwd=ROOT)
    return re.findall(r"Test\s+#\d+:\s+(\S+)", result.text) if result.returncode == 0 else []


def run_preset(run, host=None, env=None, ctest_jobs=CTEST_JOBS, skip_slow=False):
    """One preset step: configure, build and test as separate commands, each timed. Returns (the step, the tests
    this run left out beyond those labelled tools: the subjects check must not look for their junit files)."""
    why = cannot_run(run, host) or missing_for(run, env)
    if why:
        return Step(run.step, "skipped" if cannot_run(run, host) else "FAILED", why), []
    log = reset_log(run.step)
    tree = os.path.join(ROOT, build_dir(run, host))
    cold = not os.path.isfile(os.path.join(tree, "CMakeCache.txt"))
    phases, slowest, not_run = {}, None, []

    def step(status, detail=""):
        return Step(run.step, status, detail, sum(phases.values()), phases, slowest, cold), not_run

    for phase in PHASES:
        check_proc.raise_if_cancelled()
        if phase == "test":
            clear_junit(tree)
            if skip_slow:
                not_run = slow_tests(run, env, log)
        command, shell = launch_command(run, phase_args(run.preset.name, phase, ctest_jobs, skip_slow), env)
        result = check_proc.run(command, log=log, shell=shell, cwd=ROOT)
        phases[phase] = round(result.seconds, 2)
        if result.returncode is None:
            slowest = None
            return step("FAILED", result.text)
        if result.returncode != 0:
            slowest = None
            return step("FAILED", failure_detail(phase, result, command if shell else " ".join(command)))
        if phase == "build":
            command, shell = launch_command(run, phase_args(run.preset.name, "prebuild"), env)
            phases[phase] = round(phases[phase] + check_proc.run(command, log=log, shell=shell, cwd=ROOT).seconds, 2)
        if phase == "test":
            slowest = slowest_tests(result.text)
    return step("ok")


def tools_unittest_argv(python):
    return [python, "-m", "unittest", "discover", "-v", "-s", TOOLS_TESTS, "-p", "test_*.py"]


# The ctest tests labelled tools that are not wrappers of a module of tools/tests: each runs a script over the
# repository's data. {name: argv without the interpreter}, as the tests' registrations in tests/cmake give them
# (paths relative to the root, where the tools steps run them); a test of tools/tests checks the two agree.
DATA_TESTS = {
    "xcodec.unit": ["tests/xcodec/test_x09.py"],
    "vectors.x09": [
        *[
            "tools/kpnp_vectors.py",
            "check",
            "--require",
            "all",
            "--expect-fail",
            "tests/xcodec/known_disagreements.txt",
        ],
        *["--testee", "{python}", "tests/xcodec/testee_x09.py", "--", "vectors"],
    ],
    "xdelivery.unit": ["tests/xdelivery/test_xd11.py"],
    "vectors.xd11": [
        *["tools/kpnp_vectors.py", "xcheck", "--require", "delivery"],
        *["--expect-fail", "tests/xdelivery/known_disagreements.txt"],
        *["--testee", "{python}", "tests/xdelivery/testee_xd11.py", "--", "vectors/delivery"],
    ],
    "vectors.json": ["tools/kpnp_vecfmt.py", "--check", "vectors"],
    "fuzz.seeds.vectors": ["tools/kpnp_fuzzseeds.py", "--check", "--root", "."],
}


def data_test_commands(python):
    """[(name, argv)] of every data test, run with PYTHON."""
    return [(name, [python, *(python if a == "{python}" else a for a in args)]) for name, args in DATA_TESTS.items()]


def tools_ran(text, root=None):
    """'' when the unittest output says that every test module of tools/tests ran a test and the run passed, else
    what is wrong."""
    folder = os.path.join(root or ROOT, *TOOLS_TESTS.split("/"))
    modules = (
        sorted(n[:-3] for n in os.listdir(folder) if re.fullmatch(r"test_\w+\.py", n)) if os.path.isdir(folder) else []
    )
    ran = re.search(r"^Ran (\d+) tests? in", text, re.M)
    if not ran or int(ran.group(1)) == 0:
        return "no test ran"
    if not re.search(r"^OK\b", text, re.M):
        return "the tests did not pass"
    missing = [m for m in modules if not re.search(rf"\({re.escape(m)}\.[^)]*\) \.\.\. ok", text)]
    return f"no test of {', '.join(missing)} passed" if missing else ""


def remove_tree(path):
    """shutil.rmtree that also removes what git made read-only."""

    def writable(func, target, _excinfo):
        os.chmod(target, 0o700)
        func(target)

    shutil.rmtree(path, onerror=writable)


def run_data_tests(first, log, env):
    """FIRST (the result of the unittest run) with the data tests run after it, each in the root: the first one that
    fails ends the run with its exit status and a first line that names it; the seconds and the output add up."""
    seconds, text = first.seconds, first.text
    for name, argv in data_test_commands(sys.executable):
        result = check_proc.run(argv, log=log, cwd=ROOT, env=env)
        seconds += result.seconds
        if result.returncode != 0:
            why = (
                result.text
                if result.returncode is None
                else f"data test {name} failed: {' '.join(argv)}\n{result.text}"
            )
            return check_proc.Result(result.returncode or 1, seconds, f"{text}{why}")
        text += result.text
    return check_proc.Result(first.returncode, seconds, text)


def remote_stop(run, env, opts, host=None):
    """The step to report instead of running a remote step, or None when it can run: skipped on a Linux host (which
    runs the presets natively) and when no remote host is set (but failed in a full check), failed when a setting is
    wrong or the host could not be reached at the start of the check (opts.remote_problem)."""
    if cannot_run(run, host):
        return Step(run.step, "skipped", cannot_run(run, host))
    why = missing_for(run, env)
    if why and check_remote.unset(env):
        if not opts.remote_required:
            return Step(run.step, "skipped", f"{check_remote.NO_HOST} (KPNP_REMOTE)")
        return Step(run.step, "FAILED", f"{why}: a full check runs the Linux steps on the remote host")
    if why or opts.remote_problem:
        return Step(run.step, "FAILED", why or opts.remote_problem)
    return None


def remote_limit(run, opts, extra=0):
    """The wall-clock limit in seconds of a remote script: from the step's expected time, EXTRA seconds more (the
    fuzz binaries' time, which the default does not count)."""
    expected = opts.expected.get(run.step) or DEFAULT_SECONDS.get(run.step, 0)
    return check_remote.time_limit(expected + extra)


def send_and_run(run, env, lines, tracked=False, limit=check_remote.LIMIT_MIN):
    """Send the checkout and run LINES as the remote step RUN. Returns (result, None), or (None, the failed step)
    when the checkout could not be packed, the command could not start or the host could not be reached. The tree's
    test records are fetched once the files had arrived."""
    log = reset_log(run.step)
    try:
        files, tracked_paths = check_remote.checkout_files(ROOT)
    except check_remote.RemoteError as err:
        return None, Step(run.step, "FAILED", f"the checkout could not be packed: {err}")
    tracked_arg = tracked_paths if tracked else None
    result = check_remote.run_step(env, ROOT, run.step, lines, log, files, tracked_arg, limit)
    if result.returncode is None:
        return None, Step(run.step, "FAILED", result.text, result.seconds)
    if "@@SENT" in result.text:
        check_remote.fetch(env, ROOT, run.step, os.path.join(ROOT, LOG_DIR, run.step))
    why = check_remote.failure(env, result)
    if why:
        return None, Step(run.step, "FAILED", f"{why}\n{check_proc.tail(result.text, 5)}", result.seconds)
    return result, None


def reproduce(run):
    """The command that repeats a remote step (its script is build/check-logs/<step>.sh)."""
    return f"python tools/check.py --presets {run.step} (script: {check_proc.LOG_DIR}/{run.step}.sh)"


def phase_summary(times):
    return ", ".join(f"{name} {seconds:.1f} s" for name, seconds in times.items())


def run_remote_tools(run, env, opts):
    """The tool tests on the remote host (remote-tools): one script runs the unittest discovery and the data tests
    with its python3, as the phase test; its copy of the checkout has a git index of the tracked files."""
    stop = remote_stop(run, env, opts)
    if stop:
        return stop
    lines = check_remote.tools_lines(env, ROOT, run.step, tools_unittest_argv("python3"), data_test_commands("python3"))
    result, failed = send_and_run(run, env, lines, tracked=True, limit=remote_limit(run, opts))
    if failed:
        return failed
    phases = check_remote.lane_markers(result.text)[0]
    moved = check_remote.transfer_times(result.text, result.seconds)
    seconds = max(result.seconds - moved.get("wait", 0.0), 0.0)
    shown = reproduce(run)
    if "test" not in phases:
        return Step(run.step, "FAILED", failure_detail("test", result, shown), seconds, moved)
    status, test_seconds = phases["test"]
    times = {**moved, "test": round(test_seconds, 2)}
    output = check_remote.phase_output(result.text, "test")
    if status != 0:
        failed_run = check_proc.Result(status, test_seconds, output)
        return Step(run.step, "FAILED", failure_detail("test", failed_run, shown), seconds, times)
    problem = tools_ran(output)
    if problem:
        return Step(run.step, "FAILED", f"{problem}\nreproduce: {shown}", seconds, times)
    return Step(run.step, "ok", phase_summary(times), seconds, times)


def run_tools(run, env=None, opts=None):
    """The tool tests of tools/tests, with the host's Python (tools) or on the remote host (remote-tools).
    KPNP_BUILD_DIR is not set, so the case that reads a build tree skips: the subjects pass after each preset step
    runs the same command on every tree."""
    env = os.environ if env is None else env
    if run.launch == REMOTE_TOOLS_STEP:
        return run_remote_tools(run, env, opts or Options())
    log = reset_log(run.step)
    tmp = tempfile.mkdtemp(prefix="kpnp-tools-")
    try:
        child_env = {k: v for k, v in os.environ.items() if k != "KPNP_BUILD_DIR"}
        child_env.update(KPNP_TEST_TMP=tmp, PYTHONDONTWRITEBYTECODE="1")
        command = tools_unittest_argv(sys.executable)
        result = check_proc.run(command, log=log, cwd=ROOT, env=child_env)
        if result.returncode == 0:
            result = run_data_tests(result, log, child_env)
    finally:
        remove_tree(tmp)
    phases = {"test": round(result.seconds, 2)}
    shown = " ".join(command)
    if result.returncode is None:
        return Step(run.step, "FAILED", result.text, result.seconds, phases)
    if result.returncode != 0:
        return Step(run.step, "FAILED", failure_detail("test", result, shown), result.seconds, phases)
    problem = tools_ran(result.text)
    if problem:
        return Step(run.step, "FAILED", f"{problem}\nreproduce: {shown}", result.seconds, phases)
    return Step(run.step, "ok", "", result.seconds, phases)


def remote_lane_steps(run, result, shown):
    """[the preset step, its subjects step (when the phases before it passed)] from one remote step's run. The
    seconds of the preset step are the whole command's less the wait for the host, the subjects check and the fuzz
    run; its phases are the time to send the files, the wait and the script's own phases."""
    phases, cold, _ = check_remote.lane_markers(result.text)
    times = {name: round(secs, 2) for name, (_, secs) in phases.items() if name in PHASES}
    moved = check_remote.transfer_times(result.text, result.seconds)
    subjects_seconds = phases.get("subjects", (0, 0.0))[1]
    after = moved.get("wait", 0.0) + subjects_seconds + phases.get("fuzz", (0, 0.0))[1]
    total = max(result.seconds - after, sum(times.values()))
    times = {**moved, **times}
    for name in PHASES:
        if name not in phases or phases[name][0] != 0:
            output = check_remote.phase_output(result.text, name) if name in phases else result.text
            failed = check_proc.Result(phases[name][0] if name in phases else result.returncode, 0, output)
            return [Step(run.step, "FAILED", failure_detail(name, failed, shown), total, times, None, cold)]
    slowest = slowest_tests(check_remote.phase_output(result.text, "test"))
    steps = [Step(run.step, "ok", phase_summary(times), total, times, slowest, cold)]
    name = "subjects " + run.step
    if "subjects" not in phases:
        steps.append(Step(name, "FAILED", failure_detail("subjects", result, shown)))
    elif phases["subjects"][0] != 0:
        out = check_proc.Result(
            phases["subjects"][0], subjects_seconds, check_remote.phase_output(result.text, "subjects")
        )
        steps.append(Step(name, "FAILED", failure_detail("subjects", out, shown), subjects_seconds))
    else:
        steps.append(Step(name, "ok", "", subjects_seconds, {"subjects": round(subjects_seconds, 2)}))
    return steps


def remote_fuzz(run, opts):
    """[(binary, script lines)] the clang-fuzz lane runs at the end of its remote script: every registered target,
    for opts.fuzz_seconds, saving what libFuzzer finds in the tree's fuzz-artifacts folder. Empty when the lane
    does not fuzz, or when the targets cannot be read (the fuzz step then says why)."""
    if run.step != "clang-fuzz" or not opts.fuzz:
        return []
    try:
        targets = sorted(fuzz_targets())
    except ValueError:
        return []
    return [(n, fuzz_lines(n, opts.fuzz_seconds, "$tree", artifacts='"$tree/fuzz-artifacts/"')) for n in targets]


def run_remote_lane(run, env=None, opts=None):
    """A preset step on the remote host, as one script (see check_remote.lane_lines). Returns (steps, the script's
    output, or None when it did not run)."""
    env = os.environ if env is None else env
    opts = opts or Options()
    stop = remote_stop(run, env, opts)
    if stop:
        return [stop], None
    fuzz = remote_fuzz(run, opts)
    lines = check_remote.lane_lines(
        env,
        ROOT,
        run.step,
        remote_commands(run.preset.name, opts.ctest_jobs, opts.skip_slow),
        ONLY_SLOW if opts.skip_slow else None,
        fuzz,
    )
    batches = -(-len(fuzz) // check_remote.FUZZ_AT_ONCE)
    result, failed = send_and_run(run, env, lines, limit=remote_limit(run, opts, batches * opts.fuzz_seconds))
    if failed:
        return [failed], None
    return remote_lane_steps(run, result, reproduce(run)), result.text


def run_model():
    """The model check, with its R5 and R7 counts and lists in the detail (ok or not)."""
    out = os.path.join(ROOT, MODEL_JSON)
    if os.path.exists(out):
        os.remove(out)  # never report the lists of an earlier run
    step = execute([sys.executable, os.path.join(TOOLS, "check_model.py"), ROOT, "--json", out], "model")
    try:
        with open(out, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return step
    r5 = [f"R5 {name}: {site}" for name, sites in data["r5"].items() for site in sites]
    r7 = ["R7 " + item for item in data["r7"]]
    summary = f"R5: {len(r5)}, R7: {len(r7)} (lists in {MODEL_JSON.replace(os.sep, '/')})"
    detail = "\n".join([summary, *r5, *r7])
    if step.status == "FAILED":
        detail = f"{detail}\n{step.detail}"
    return step._replace(detail=detail)


def build_dir(run, host=None):
    """The build tree of a preset step on this host, relative to the root: build/<preset>-<host>. (A remote step's
    tree is on the remote host: check_remote.shown_tree.)"""
    system = "Windows" if run.launch == "msvc" else host or HOST
    return os.path.join("build", f"{run.preset.name}-{system}")


def run_subjects(build=None, name="subjects", not_run=()):
    """The subjects check; with a build tree, also every test and case against that tree, but for the tests NOT_RUN
    (those this tier left out, which wrote no junit file)."""
    argv = [sys.executable, SUBJECTS]
    if build:
        argv += ["--build", os.path.join(ROOT, build)]
    if not_run:
        argv += ["--not-run", ",".join(not_run)]
    step = execute(argv, name)
    return step._replace(phases={"subjects": round(step.seconds, 2)})


def run_ruff():
    if not shutil.which("ruff"):
        return [
            Step("ruff check", "FAILED", "ruff is not on PATH"),
            Step("ruff format", "FAILED", "ruff is not on PATH"),
        ]
    return [execute(RUFF_CHECK, "ruff check"), execute(RUFF_FORMAT, "ruff format")]


def gate(steps, name, what):
    """None when the step `name` ran and passed in this run, else the Step that says why `what` does not run."""
    prior = next((s for s in steps if s.name == name), None)
    if prior is None:
        return Step(what, "FAILED", f"the {name} preset did not run")
    if prior.status == "skipped":
        return Step(what, "skipped", f"the {name} preset was skipped: {prior.detail}")
    if prior.status != "ok":
        return Step(what, "FAILED", f"the {name} preset did not pass")
    return None


def run_metrics(steps, host=None, env=None):
    env = os.environ if env is None else env
    stop = gate(steps, "clang", "metrics")
    if stop:
        return stop
    script = env.get("KPNP_METRICS_SCRIPT")
    if not script:
        return Step("metrics", "FAILED", "KPNP_METRICS_SCRIPT is not set")
    if not os.path.isfile(script):
        return Step("metrics", "FAILED", f"KPNP_METRICS_SCRIPT names no file: {script}")
    tree = "build/clang-" + (host or HOST)
    if not os.path.isfile(os.path.join(ROOT, tree, "compile_commands.json")):
        return Step("metrics", "FAILED", "no compile_commands.json in " + tree)
    other = ["--exclude", OTHER_HOST_FILES[host or HOST]]
    return execute([sys.executable, script, *METRICS_ARGS, *other, "--build-dir", tree], "metrics")


def fuzz_binaries(folder):
    """The fuzz targets of a bin folder: files named fuzz_<name> (no extension)."""
    if not os.path.isdir(folder):
        return []
    return sorted(
        n
        for n in os.listdir(folder)
        if n.startswith(FUZZ_PREFIX) and "." not in n and os.path.isfile(os.path.join(folder, n))
    )


def fuzz_registered():
    folder = os.path.join(ROOT, "fuzz", "cmake")
    return os.path.isdir(folder) and any(n.endswith(".cmake") for n in os.listdir(folder))


FUZZ_CALL_RE = re.compile(r"\bkpnp_add_fuzz\s*\(([^)]*)\)")
FUZZ_NAME_RE = re.compile(r"""(?<![\w-])NAME\s+(?:"([\w-]+)"|'([\w-]+)'|([\w-]+))""")


def fuzz_targets():
    """The fuzz_<name> targets the tree being checked registers: the NAME of each kpnp_add_fuzz call in fuzz/cmake
    (quoted or not, after any other keyword; comments left out). Raises ValueError when a call has no NAME."""
    folder = os.path.join(ROOT, "fuzz", "cmake")
    if not os.path.isdir(folder):
        return set()
    names = set()
    for n in sorted(os.listdir(folder)):
        if not n.endswith(".cmake"):
            continue
        with open(os.path.join(folder, n), encoding="utf-8") as f:
            text = re.sub(r"#\[(=*)\[.*?\]\1\]", "", f.read(), flags=re.DOTALL)  # block comments
        text = re.sub(r"#.*", "", text)  # line comments
        calls = FUZZ_CALL_RE.findall(text)
        found = [next(g for g in m.groups() if g) for m in map(FUZZ_NAME_RE.search, calls) if m]
        if len(found) != len(calls):
            raise ValueError(f"fuzz/cmake/{n}: {len(calls)} kpnp_add_fuzz call(s) but {len(found)} NAME(s)")
        names.update(FUZZ_PREFIX + name for name in found)
    return names


def fuzz_lines(name, seconds, tree, root=None, artifacts=None):
    """The bash script that fuzzes the binary `name` of the build tree TREE (a bash expression), run in the root:
    its smoke driver writes the seed corpus into the tree, then libFuzzer runs over that corpus (and the
    dictionary, when the target has one). ARTIFACTS (a bash expression) is where libFuzzer saves what it finds
    (default: the working folder)."""
    root = root or ROOT
    target = name[len(FUZZ_PREFIX) :]
    corpus = f'"$tree/fuzz-corpus/{target}"'
    run = f'"$tree/bin/{name}" -max_total_time={seconds} -max_len={FUZZ_MAX_LEN}'
    dictionary = f"fuzz/dict/{target}.txt"
    if os.path.isfile(os.path.join(root, *dictionary.split("/"))):
        run += f" -dict={dictionary}"
    if artifacts:
        run += f" -artifact_prefix={artifacts}"
    return [
        "set -e",
        f'tree="{tree}"',
        f"mkdir -p {corpus}",
        f'"$tree/bin/t_{name}_smoke" --write-corpus {corpus} fuzz/corpus/{target}/seeds.txt',
        f"{run} {corpus}",
    ]


def fuzz_outcome(name, outcome):
    """The fuzz step of one binary that ran in a remote lane, from its (status, seconds, output), or None when the
    lane did not run it; the output goes to the step's log."""
    step = "fuzz " + name
    log = reset_log(step)
    if outcome is None:
        return Step(step, "FAILED", "the clang-fuzz lane's script did not run it")
    status, seconds, text = outcome
    os.makedirs(os.path.dirname(log), exist_ok=True)
    with open(log, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    if status == 0:
        return Step(step, "ok", "", seconds)
    return Step(step, "FAILED", f"exit {status}\n{check_proc.tail(text)}", seconds)


def run_fuzz(steps, seconds, binaries=None, tree=FUZZ_TREE, outcomes=None):
    """The fuzz step of every registered fuzz_<name> binary of the clang-fuzz tree TREE. On a Linux host the binaries
    are read from the tree and run here; for a remote lane BINARIES names those its script listed and OUTCOMES gives
    what each did ({binary: (status, seconds, output)}: they ran at the end of the lane's script). A binary the tree
    does not register (one left by another commit) is not run; a registered target with no binary fails the step."""
    stop = gate(steps, "clang-fuzz", "fuzz")
    if stop:
        return [stop]
    if binaries is None:
        binaries = fuzz_binaries(os.path.join(ROOT, *FUZZ_BIN.split("/")))
    try:
        targets = fuzz_targets()
    except ValueError as err:
        return [Step("fuzz", "FAILED", str(err))]
    missing = sorted(targets - set(binaries))
    if missing:
        return [Step("fuzz", "FAILED", f"registered fuzz target(s) with no binary in {tree}: {', '.join(missing)}")]
    binaries = [b for b in binaries if b in targets]
    if not binaries:
        if fuzz_registered():
            return [Step("fuzz", "FAILED", f"fuzz targets are registered but the tree has no fuzz_* binary ({tree})")]
        return [Step("fuzz", "ok", "no fuzz target is registered yet (fuzz/cmake/ is empty)")]
    if outcomes is not None:
        return [fuzz_outcome(name, outcomes.get(name)) for name in binaries]

    def fuzz_one(name):
        command = ["bash", check_proc.script(ROOT, "fuzz-" + name, fuzz_lines(name, seconds, tree))]
        return execute(command, "fuzz " + name)

    with ThreadPoolExecutor(max_workers=len(binaries)) as pool:  # each binary is its own process, a fixed time
        return list(pool.map(fuzz_one, binaries))


# ---------------------------------------------------------------------------------------------------------------
# Timing records


def git_run(*args, raw=False):
    """The output of a git command in the root (stripped, unless RAW), or None when git is not there or the command
    fails."""
    try:
        proc = subprocess.run(["git", "-C", ROOT, *args], capture_output=True, text=True, check=False)
    except OSError:
        return None
    if proc.returncode != 0:
        return None
    return proc.stdout if raw else proc.stdout.strip()


def checkout_state():
    """{"head", "tree", "clean"} of the checkout now: its commit, the tree of that commit, and whether the working
    tree has no change. A part git cannot say is '' (and clean is False)."""
    status = git_run("status", "--porcelain")
    return {
        "head": git_run("rev-parse", "HEAD") or "",
        "tree": git_run("rev-parse", "HEAD^{tree}") or "",
        "clean": status == "",
    }


def build_record(steps, started, wall, tier, state=None, root=None):
    """The record of one run, as written to build/check-times.json and one line of the history. STATE is the
    checkout's state (checkout_state) when the run began; the run is stamped clean only if it is still the state
    when the run ended."""
    cold = [s.cold for s in steps if s.cold is not None]
    state = dict(state or checkout_state())
    unchanged = checkout_state() == state
    state["clean"] = bool(state["clean"]) and unchanged
    return {
        "started": datetime.datetime.fromtimestamp(started).isoformat(timespec="seconds"),
        "root": root or ROOT,
        **state,
        "host": HOST,
        "tier": tier,
        "wall": round(wall, 1),
        "warmth": "none" if not cold else "cold" if all(cold) else "warm" if not any(cold) else "mixed",
        "ok": not any(s.status == "FAILED" for s in steps),
        "steps": [
            {
                "name": s.name,
                "status": s.status,
                "seconds": round(s.seconds, 2),
                "phases": s.phases or {},
                "slowest": s.slowest or [],
                "cold": s.cold,
            }
            for s in steps
        ],
    }


def write_record(record, root=None):
    """build/check-times.json (this checkout's last run) and a line of the machine's history."""
    path = os.path.join(root or ROOT, TIMES_JSON)
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(record, f, indent=1)
        os.makedirs(state_dir(), exist_ok=True)
        with open(os.path.join(state_dir(), HISTORY), "a", encoding="utf-8") as f:
            f.write(json.dumps(record) + "\n")
    except OSError as err:
        print(f"check: cannot write the timing record: {err}", file=sys.stderr)


def read_history(path=None):
    """The history records, oldest first; a line that is not JSON is left out."""
    path = path or os.path.join(state_dir(), HISTORY)
    records = []
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                try:
                    records.append(json.loads(line))
                except ValueError:
                    continue
    except OSError:
        pass
    return records


def compare_times(records, latest):
    """[(step, latest seconds, median of earlier runs or None, slower)] for the steps of LATEST, against the median
    of up to HISTORY_MEDIAN records before it with the same host, tier and warmth; slower is True when the step
    took more than SLOWER_RATIO times the median and SLOWER_SECONDS more."""
    same = [
        r
        for r in records
        if r is not latest
        and r["host"] == latest["host"]
        and r["tier"] == latest["tier"]
        and r.get("warmth") == latest.get("warmth")
        and r.get("ok")
    ][-HISTORY_MEDIAN:]
    rows = []
    for step in latest["steps"]:
        before = [s["seconds"] for r in same for s in r["steps"] if s["name"] == step["name"] and s["status"] == "ok"]
        median = statistics.median(before) if before else None
        slower = (
            median is not None and step["seconds"] > median * SLOWER_RATIO and step["seconds"] - median > SLOWER_SECONDS
        )
        rows.append((step["name"], step["seconds"], median, slower))
    return rows


def print_times(records):
    if not records:
        print("check: no history yet (run the check once)")
        return 0
    latest = records[-1]
    rows = compare_times(records, latest)
    where = f"{latest['started']} in {latest['root']} ({latest['tier']}, {latest.get('warmth')})"
    print(f"last run {where}: {latest['wall']} s")
    width = max(len(row[0]) for row in rows)
    print(f"{'step':<{width}}  {'last':>7}  {'median':>7}")
    for name, seconds, median, slower in rows:
        shown = "-" if median is None else f"{median:.1f}"
        print(f"{name:<{width}}  {seconds:7.1f}  {shown:>7}{'  SLOWER' if slower else ''}")
    return 0


def lane_seconds(record, lane):
    """The seconds the lane LANE took in a history record: its step and the steps that follow it in the lane."""
    names = {lane, "subjects " + lane}
    if lane == "clang":
        names.add("metrics")
    parts = [
        s["seconds"]
        for s in record["steps"]
        if s["status"] == "ok" and (s["name"] in names or (lane == "clang-fuzz" and s["name"].startswith("fuzz ")))
    ]
    return sum(parts) if parts else None


def expected_seconds(records, steps):
    """{lane: seconds} for the lanes in STEPS: the median of the last runs of this host in the history, else the
    default (DEFAULT_SECONDS), else nothing."""
    recent = [r for r in records if r.get("host") == HOST and r.get("ok")][-HISTORY_MEDIAN:]
    out = {}
    for lane in steps:
        seen = [t for r in recent if (t := lane_seconds(r, lane)) is not None]
        out[lane] = statistics.median(seen) if seen else DEFAULT_SECONDS.get(lane, 0)
    return out


# ---------------------------------------------------------------------------------------------------------------
# Tiers and what changed


def changed_files(base="main"):
    """The paths changed in the working tree (git status, renames and copies with their old paths too) and on this
    branch since it left BASE; None when git cannot say."""
    status = git_run("status", "--porcelain", "-z", "--untracked-files=all", raw=True)
    if status is None:
        return None
    paths, fields, i = set(), status.split("\0"), 0
    while i < len(fields):
        entry = fields[i]
        i += 1
        if len(entry) < 4:
            continue
        paths.add(entry[3:])
        if ("R" in entry[:2] or "C" in entry[:2]) and i < len(fields):
            paths.add(fields[i])  # a rename or copy lists its old path in the next field
            i += 1
    if git_run("rev-parse", "--verify", "--quiet", base) is not None:
        diff = git_run("diff", "--name-only", "--no-renames", "-z", f"{base}...HEAD", raw=True)
        if diff is None:
            return None
        paths.update(p for p in diff.split("\0") if p)
    return sorted(p for p in paths if p)


def escalation_reason(paths):
    """Why a quick check must be a full one: the first changed path that says so, or that git could not say what
    changed (PATHS is None); '' when it need not."""
    if paths is None:
        return "git could not say what changed"
    path = next((p for p in paths if ESCALATE_RE.search(p)), "")
    return f"{path} changed" if path else ""


def stamp_record(records, tree):
    """The latest history record of a full check that passed on a clean checkout of TREE, or None."""
    found = [r for r in records if r.get("tier") == "full" and r.get("ok") and r.get("clean") and r.get("tree") == tree]
    return found[-1] if found else None


def print_stamp(rev):
    """stamp: whether a full check passed on the tree of REV, as the history says."""
    tree = git_run("rev-parse", f"{rev}^{{tree}}")
    if not tree:
        print(f"check: cannot read the tree of {rev}")
        return 2
    found = stamp_record(read_history(), tree)
    if not found:
        print(f"no passing full check recorded for tree {tree[:12]} ({rev}) on a clean checkout")
        return 1
    print(
        f"full check passed for tree {tree[:12]} ({rev}) at {found['started']} in {found['wall']} s on {found['host']}"
    )
    return 0


# ---------------------------------------------------------------------------------------------------------------
# Running everything


def print_table(steps):
    width = max([len(s.name) for s in steps] + [4])
    print(f"{'step':<{width}}  {'result':<8}  {'time':>6}  detail")
    for s in steps:
        first, _, rest = s.detail.partition("\n")
        seconds = f"{s.seconds:.1f}s" if s.seconds else ""
        print(f"{s.name:<{width}}  {s.status:<8}  {seconds:>6}  {first}")
        if rest:
            print("\n".join("    " + line for line in rest.splitlines()))


class Options:
    """What a run of the lanes is told: how many tests ctest runs at once, how long to fuzz, how many lanes run at
    once (None: all), the tier, and how long each lane is expected to take (to start the longest first). A remote
    step is skipped when no remote host is set unless remote_required (a full check); remote_problem, when set, is
    why the remote host cannot be used (found at the start of the check), and every remote step fails with it."""

    def __init__(self, ctest_jobs=CTEST_JOBS, fuzz_seconds=FUZZ_SECONDS, jobs=None, tier="full", expected=None):
        self.ctest_jobs = ctest_jobs
        self.fuzz_seconds = fuzz_seconds
        self.jobs = jobs
        self.tier = tier
        self.expected = expected or {}
        self.skip_slow = tier == "quick"
        self.fuzz = tier != "quick"  # the quick tier builds the fuzz targets and runs their smoke tests, not libFuzzer
        self.remote_required = False
        self.remote_problem = ""


def default_ctest_jobs(runs):
    """8 tests at once when one or two preset steps run, 4 when more share the machine."""
    return CTEST_JOBS if len([r for r in runs if r.preset is not None]) <= 2 else CTEST_JOBS_MANY


def run_lane(r, opts):
    """One lane: a preset step with its subjects check (and metrics after clang, fuzzing after clang-fuzz), or one
    of the tools steps. Returns its steps in the order the table shows them."""
    check_proc.raise_if_cancelled()
    if r.launch in (TOOLS_STEP, REMOTE_TOOLS_STEP):
        return [run_tools(r, opts=opts)]
    fuzz = {}
    if r.launch == REMOTE:
        steps, text = run_remote_lane(r, None, opts)
        fuzz = {
            "binaries": check_remote.lane_markers(text or "")[2],
            "tree": check_remote.shown_tree(os.environ, ROOT, r.step),
            "outcomes": check_remote.fuzz_outcomes(text or ""),
        }
    else:
        step, not_run = run_preset(r, ctest_jobs=opts.ctest_jobs, skip_slow=opts.skip_slow)
        steps = [step]
        if step.status == "ok":
            check_proc.raise_if_cancelled()
            steps.append(run_subjects(build_dir(r), "subjects " + r.step, not_run))
    check_proc.raise_if_cancelled()
    if r.step == "clang":
        steps.append(run_metrics(steps))
    if r.step == "clang-fuzz" and opts.fuzz:
        steps += run_fuzz(steps, opts.fuzz_seconds, **fuzz)
    return steps


def run_lane_safely(r, opts, report=None):
    """run_lane, with an error inside it (a bug of check.py, or the check being stopped) shown as the lane's
    failure, not a lost thread."""
    begin = time.monotonic()
    try:
        steps = run_lane(r, opts)
    except check_proc.Cancelled:
        steps = [Step(r.step, "FAILED", "the check was stopped")]
    except Exception as err:
        steps = [Step(r.step, "FAILED", f"check.py failed in this lane: {type(err).__name__}: {err}")]
    if report:
        report(r.step, steps, time.monotonic() - begin)
    return steps


@contextlib.contextmanager
def interrupt_flag():
    """While inside, a Ctrl-C (SIGINT) sets the flag this yields instead of raising KeyboardInterrupt wherever the
    main thread is. Outside the main thread no KeyboardInterrupt arrives, and the flag stays unset."""
    flag = threading.Event()
    try:
        old = signal.signal(signal.SIGINT, lambda signum, frame: flag.set())
    except ValueError:  # not the main thread
        yield flag
        return
    try:
        yield flag
    finally:
        signal.signal(signal.SIGINT, old)


def run_all(runs, opts=None, report=None):
    """The lanes, at most opts.jobs at a time (the longest first); their steps, in the order of RUNS. REPORT is
    called as each lane ends, with the step name, its steps and its seconds. A Ctrl-C while it runs only sets a flag
    (interrupt_flag); it then kills the commands, waits until every lane thread has ended and raises
    KeyboardInterrupt."""
    opts = opts or Options()
    order = sorted(
        range(len(runs)), key=lambda i: -opts.expected.get(runs[i].step, DEFAULT_SECONDS.get(runs[i].step, 0))
    )
    workers = max(1, min(opts.jobs or len(runs), len(runs)))
    with interrupt_flag() as interrupted:
        pool = ThreadPoolExecutor(max_workers=workers)
        try:
            futures = {i: pool.submit(run_lane_safely, runs[i], opts, report) for i in order}
            pending = set(futures.values())
            # in turns: a Ctrl-C only sets the flag, and on Windows it does not end a wait without a time limit
            while pending and not interrupted.is_set():
                _, pending = wait(pending, timeout=0.5)
            if interrupted.is_set():
                raise KeyboardInterrupt
            results = {i: future.result() for i, future in futures.items()}
        except BaseException:
            check_proc.kill_all()
            pool.shutdown(wait=True, cancel_futures=True)  # every lane that started has ended, the queued never start
            raise
        pool.shutdown()
    if interrupted.is_set():  # a Ctrl-C after the last lane ended is not lost
        raise KeyboardInterrupt
    return [step for i in range(len(runs)) for step in results[i]]


_report_lock = threading.Lock()


def report_lane(name, steps, seconds):
    """A line on the screen when a lane ends, so that a minute of work is not silent."""
    failed = [s.name for s in steps if s.status == "FAILED"]
    with _report_lock:
        print(f"  {name}: {'FAILED (' + ', '.join(failed) + ')' if failed else 'ok'} in {seconds:.0f} s", flush=True)


def lock_checks(root, wait, timeout, announce=print):
    """Take the locks of a check that builds: this tree's (never waited for: a second check of one checkout is a
    mistake) and, unless WAIT is false, the machine's. Returns (locks to release, seconds waited, exit status or
    None, message)."""
    tree = check_lock.OsLock(os.path.join(root, "build", LOCK_NAME))
    info = check_lock.holder_info(root)
    if not tree.try_acquire(info):
        who = check_lock.describe(check_lock.read_holder(tree.path))
        return [], 0.0, check_lock.TREE_BUSY_EXIT, f"check: this checkout is already being checked by {who}"
    if not wait:
        return [tree], 0.0, None, ""
    try:
        machine, waited = check_lock.acquire(os.path.join(state_dir(), LOCK_NAME), info, timeout, announce=announce)
    except check_lock.LockTimeout as err:
        tree.release()
        return [], 0.0, check_lock.LOCK_TIMEOUT_EXIT, f"check: {err}"
    return [tree, machine], waited, None, ""


def prepare_remote(env):
    """Before the lanes: stop what a check of this checkout that was killed hard left on the remote host, delete the
    trees of this machine's checkouts that are gone, and have a stopped check stop this checkout's remote work.
    Returns why the host cannot be used ('' when it can, or when its settings are missing: each step says so)."""
    if check_remote.missing(env):
        return ""
    got = check_remote.kill_lanes(env, ROOT)
    if got.returncode is None or got.returncode == check_remote.SSH_FAILED:
        last = (got.text.strip().splitlines() or ["no answer"])[-1]
        return f"cannot reach {env['KPNP_REMOTE']} over ssh: {last}"
    check_remote.prune(env)
    check_proc.on_kill(lambda: check_remote.kill_lanes(env, ROOT))
    return ""


def print_where(runs, env=None):
    """where: the build tree of every preset step."""
    env = os.environ if env is None else env
    for r in runs:
        if r.launch in (TOOLS_STEP, REMOTE_TOOLS_STEP):
            continue
        remote = r.launch == REMOTE
        shown = check_remote.shown_tree(env, ROOT, r.step) if remote else os.path.join(ROOT, build_dir(r))
        print(f"{r.step:<16} {shown}")
    return 0


def clean_remote(env=None, everything=False):
    """clean-remote: delete this checkout's trees on the remote host (and, with everything, those of this machine's
    checkouts that are gone)."""
    status, lines = check_remote.clean(os.environ if env is None else env, ROOT, everything)
    print("\n".join(lines))
    return status


def build_parser(runs):
    parser = argparse.ArgumentParser(description="libkpnp checks: model, subjects, style, presets, metrics, fuzzing")
    parser.add_argument(
        "--tier",
        choices=TIERS,
        default="full",
        help="static: the model, subjects and style checks only; quick: every lane but the tools steps, the fuzz "
        "run and the slow tests, for checking while working (it becomes full when a build file, the presets, "
        "cmake/, fuzz/, tools/ or platform code changed); full (default): everything, before a merge",
    )
    parser.add_argument(
        "--no-escalate", action="store_true", help="keep the quick tier whatever changed (to measure it, or to bisect)"
    )
    parser.add_argument(
        "--presets", help="comma-separated preset steps (default: all); known: " + ", ".join(r.step for r in runs)
    )
    parser.add_argument("--fuzz-seconds", type=int, default=FUZZ_SECONDS, help="seconds per fuzz binary")
    parser.add_argument(
        "--ctest-jobs", type=int, help="tests ctest runs at once in a step (default 8 for one or two steps, else 4)"
    )
    parser.add_argument("--jobs", type=int, help="steps that run at once (default: all; 1 runs them one by one)")
    parser.add_argument(
        "--no-wait",
        action="store_true",
        help="do not queue for the machine's lock: run at once, even beside another check (this checkout's own "
        "lock still holds)",
    )
    parser.add_argument(
        "--wait-timeout",
        type=int,
        default=WAIT_TIMEOUT,
        help=f"seconds to wait for the machine's lock (default {WAIT_TIMEOUT}); exit status "
        f"{check_lock.LOCK_TIMEOUT_EXIT} when it was not got, {check_lock.TREE_BUSY_EXIT} when this checkout is "
        "already being checked",
    )
    commands = parser.add_subparsers(dest="command", metavar="[command]", help="none: run the checks")
    commands.add_parser("times", help="print the last run against the median of earlier ones")
    commands.add_parser("where", help="print the build tree of every preset step")
    stamp = commands.add_parser("stamp", help="say whether a full check passed on the tree of REV (exit 0 or 1)")
    stamp.add_argument("rev", nargs="?", default="HEAD")
    clean = commands.add_parser("clean-remote", help="delete this checkout's build trees on the remote Linux host")
    clean.add_argument("--all", action="store_true", help="also the trees of this machine's checkouts that are gone")
    return parser


def main(argv=None):
    runs = plan_tools() + plan_runs(load_presets(os.path.join(ROOT, "CMakePresets.json")))
    parser = build_parser(runs)
    args = parser.parse_args(argv)
    if args.command == "times":
        return print_times(read_history())
    if args.command == "stamp":
        return print_stamp(args.rev)
    if args.command == "where":
        return print_where(runs)
    if args.command == "clean-remote":
        return clean_remote(everything=args.all)
    if args.presets:
        wanted = args.presets.split(",")
        unknown = [n for n in wanted if n not in {r.step for r in runs}]
        if unknown:
            parser.error("unknown preset step(s): " + ", ".join(unknown))
        runs = [r for r in runs if r.step in wanted]
    tier = args.tier
    if tier == "quick" and not args.no_escalate:
        reason = escalation_reason(changed_files())
        if reason:
            tier = "full"
            print(f"check: the quick tier became full: {reason}")
    if tier == "quick" and not args.presets:
        runs = [r for r in runs if r.launch not in (TOOLS_STEP, REMOTE_TOOLS_STEP)]  # a tools/ change makes it full
    label = "subset" if args.presets and tier != "static" else tier
    locks, waited = [], 0.0
    check_proc.reset()
    if tier != "static":
        locks, waited, status, message = lock_checks(ROOT, not args.no_wait, args.wait_timeout)
        if status is not None:
            print(message, file=sys.stderr)
            return status
    why = check_proc.enter_job()
    if why:
        print(f"check: commands may outlive check.py if it is killed: {why}", file=sys.stderr)
    opts = Options(
        args.ctest_jobs or default_ctest_jobs(runs),
        args.fuzz_seconds,
        args.jobs,
        tier,
        expected_seconds(read_history(), [r.step for r in runs]),
    )
    opts.remote_required = label == "full"
    started, begin = time.time(), time.monotonic()
    before = checkout_state()
    try:
        steps = [run_model(), run_subjects()]
        if tier != "static":
            steps += run_ruff()
            if HOST == "Windows" and any(r.launch in (REMOTE, REMOTE_TOOLS_STEP) for r in runs):
                opts.remote_problem = prepare_remote(os.environ)
            steps += run_all(runs, opts, report_lane)
    finally:
        check_proc.kill_all()  # nothing a step started outlives the check (an interrupt, an error)
        for lock in locks:
            lock.release()
        check_proc.reset()  # every lane thread has ended: a later check in this process may start commands
    wall = time.monotonic() - begin
    print_table(steps)
    record = build_record(steps, started, wall, label, before)
    record.update(lock_wait=round(waited, 1), lanes=opts.jobs or len(runs), ctest_jobs=opts.ctest_jobs)
    trees = "" if record["warmth"] == "none" else f"{record['warmth']} trees; "
    note = "" if label == "full" else ": not a merge check"
    print(f"wall {wall:.0f} s ({trees}tier {label}{note})")
    if tier != "static":  # a one-second run says nothing, and the tool tests run it in the real tree
        write_record(record)
    return 1 if any(s.status == "FAILED" for s in steps) else 0


if __name__ == "__main__":
    sys.exit(main())

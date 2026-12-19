# SPDX-License-Identifier: GPL-2.0-or-later
"""The one check command of libkpnp.

    python tools/check.py [--quick] [--presets a,b] [--fuzz-seconds N]

Steps, in order:
  model     tools/check_model.py; its R5 and R7 review lists are printed every time and written, with the
            findings, to build/model-check.json
  subjects  tools/check_subjects.py on tests/subjects; again after each preset step that passed, with --build on
            that step's tree (build/<preset>-<host>), as the step "subjects <step>"
  ruff      "ruff check" and "ruff format --check" on tools/, with the rule set below
  presets   the workflow preset (configure, build, test) of every preset in CMakePresets.json; on Windows a preset
            that also runs on Linux runs a second time in WSL, as the step wsl-<name>
  metrics   the function metrics script on the compile_commands.json of the clang preset's build, when the clang
            preset ran and passed in this run
  fuzz      each fuzz_<name> binary of build/clang-fuzz-Linux/bin for --fuzz-seconds (default 30), when the
            clang-fuzz preset ran and passed in this run: its smoke driver t_fuzz_<name>_smoke first writes the
            seeds of fuzz/corpus/<name>/seeds.txt as a corpus to build/clang-fuzz-Linux/fuzz-corpus/<name>, which
            libFuzzer then starts from (and adds to), with -max_len=4096 and the dictionary fuzz/dict/<name>.txt
            when there is one
--quick runs the model and subjects steps only (the subjects check without a tree); --presets runs the named steps
only (metrics and fuzzing follow the clang and clang-fuzz steps). Nothing here opens a socket.

Results: "ok"; "FAILED" (the step failed, or could not start because a variable or a tool is missing: the reason
is given); "skipped" only when this kind of host cannot run the step at all (the MSVC presets and the WSL runs on
Linux). The exit status is 1 when any step FAILED.

How a preset is launched comes from CMakePresets.json: the host (the windows-base or linux-base condition it
inherits), the architecture (architecture.value) and the C compiler (CMAKE_C_COMPILER):
  Windows-only preset                  inside the MSVC environment for its architecture
  Linux-only preset                    natively on Linux; in WSL on Windows
  preset for both hosts                natively on Linux, and in WSL on Windows (wsl-<name>); natively on Windows,
                                       inside the MSVC environment (the host's architecture) unless its compiler is
                                       gcc, which brings its own headers and libraries
check.py does not look for compilers: CMake does, and a missing one fails the step's configure.

Environment variables (the script names no path of its own):
    KPNP_MSVC_ENV        the script that sets up the MSVC environment; run as "<script> [arch] && <command>", with
                         no argument for x86
    KPNP_CLANG           the clang to use on Windows; its folder is put on PATH for presets run inside the MSVC
                         environment with a compiler other than cl (the clang preset's toolchain file reads it too)
    KPNP_WSL_DISTRO      the WSL distribution that runs the Linux presets and the fuzz binaries
    KPNP_METRICS_SCRIPT  the function metrics script; run as "python <script> --tidy --exclude <fixtures> --exclude
                         <other host's files> --build-dir build/clang-<host>" (the fixture trees of tools/tests are
                         test data, not part of a build; files named <name>_win32.c or <name>_posix.c belong to one
                         host, and the other host's are not in this host's build)
"""

import argparse
import json
import ntpath
import os
import platform
import shutil
import subprocess
import sys
import time
from collections import namedtuple

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
HOST = "Windows" if os.name == "nt" else "Linux"
MODEL_JSON = os.path.join("build", "model-check.json")
LINE_LENGTH = ["--line-length", "120"]
RUFF_CHECK = ["ruff", "check", *LINE_LENGTH, "--select", "E,F,W,I,UP,B,SIM,RUF", "tools"]
RUFF_FORMAT = ["ruff", "format", "--check", *LINE_LENGTH, "tools"]
SUBJECTS = os.path.join(TOOLS, "check_subjects.py")
METRICS_ARGS = ["--tidy", "--exclude", "^tools/tests/fixtures/"]
# Code split by system lives in files named for it (<name>_win32.c, <name>_posix.c); the other host's half is not in
# this host's compile database, so the metrics step leaves it out.
OTHER_HOST_FILES = {"Windows": r"_posix\.c$", "Linux": r"_win32\.c$"}
FUZZ_PREFIX = "fuzz_"
FUZZ_BIN = "build/clang-fuzz-Linux/bin"
FUZZ_CORPUS = "build/clang-fuzz-Linux/fuzz-corpus"
FUZZ_MAX_LEN = 4096

Step = namedtuple("Step", "name status detail seconds", defaults=("", 0.0))
Preset = namedtuple("Preset", "name host arch compiler")  # host: "Windows", "Linux" or None for both
Run = namedtuple("Run", "step preset launch")  # launch: "msvc", "wsl" or "native"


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
            runs.append(Run(p.name, p, "native" if host == "Linux" else "wsl"))
        else:
            native = "native" if host == "Linux" or p.compiler == "gcc" else "msvc"
            runs.append(Run(p.name, p, native))
            runs.append(Run("wsl-" + p.name, p, "wsl"))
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
    if run.launch == "wsl":
        return "WSL runs need a Windows host"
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
    if run.launch == "wsl":
        if not env.get("KPNP_WSL_DISTRO"):
            return "KPNP_WSL_DISTRO is not set"
        if not shutil.which("wsl"):
            return "wsl is not on PATH"
        return ""
    if not shutil.which("cmake"):
        return "cmake is not on PATH"
    return ""


def wsl_root(path=None):
    """A Windows path as WSL sees it (the repository root by default)."""
    path = path or ROOT
    drive, rest = ntpath.splitdrive(path)
    if not drive:
        return path.replace("\\", "/")
    tail = rest.replace("\\", "/")
    return f"/mnt/{drive[0].lower()}{tail}"


def wsl_argv(distro, command):
    return ["wsl", "-d", distro, "--cd", wsl_root(), "--", *command]


def preset_command(run, env=None):
    """(command, shell) that runs the step's workflow preset."""
    env = os.environ if env is None else env
    cmake = ["cmake", "--workflow", "--preset", run.preset.name]
    if run.launch == "wsl":
        return wsl_argv(env["KPNP_WSL_DISTRO"], cmake), False
    if run.launch == "native":
        return cmake, False
    arch = run.preset.arch or host_arch()
    setup = f'"{env["KPNP_MSVC_ENV"]}"' + ("" if arch == "x86" else " " + arch)
    clang = env.get("KPNP_CLANG")
    if clang and run.preset.compiler != "cl":
        setup += f' && set "PATH={ntpath.dirname(clang)};%PATH%"'
    return f"{setup} && {' '.join(cmake)}", True


# ---------------------------------------------------------------------------------------------------------------
# Steps


def execute(argv, name, shell=False):
    """Run a command in the repository root; its output is kept for the table's detail when it fails."""
    start = time.monotonic()
    try:
        proc = subprocess.run(
            argv, cwd=ROOT, shell=shell, capture_output=True, text=True, check=False, errors="replace"
        )
    except OSError as err:
        return Step(name, "FAILED", str(err))
    seconds = time.monotonic() - start
    if proc.returncode == 0:
        return Step(name, "ok", "", seconds)
    tail = "\n".join((proc.stdout + proc.stderr).strip().splitlines()[-25:])
    return Step(name, "FAILED", f"exit {proc.returncode}\n{tail}", seconds)


def run_preset(run, host=None, env=None):
    why = cannot_run(run, host)
    if why:
        return Step(run.step, "skipped", why)
    why = missing_for(run, env)
    if why:
        return Step(run.step, "FAILED", why)
    command, shell = preset_command(run, env)
    return execute(command, run.step, shell)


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
    """The build tree of a preset step, relative to the root: build/<preset>-<host>, the host being the one that
    configured it (WSL runs configure on Linux)."""
    if run.launch == "wsl":
        system = "Linux"
    elif run.launch == "msvc":
        system = "Windows"
    else:
        system = host or HOST
    return os.path.join("build", f"{run.preset.name}-{system}")


def run_subjects(build=None, name="subjects"):
    """The subjects check; with a build tree, also every test and case against that tree."""
    argv = [sys.executable, SUBJECTS]
    if build:
        argv += ["--build", os.path.join(ROOT, build)]
    return execute(argv, name)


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
    build_dir = "build/clang-" + (host or HOST)
    if not os.path.isfile(os.path.join(ROOT, build_dir, "compile_commands.json")):
        return Step("metrics", "FAILED", "no compile_commands.json in " + build_dir)
    other = ["--exclude", OTHER_HOST_FILES[host or HOST]]
    return execute([sys.executable, script, *METRICS_ARGS, *other, "--build-dir", build_dir], "metrics")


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


def fuzz_commands(name, seconds, root=None):
    """The two commands of the fuzz binary `name`, run in the root: its smoke driver writes the seed corpus into the
    build tree, then libFuzzer runs over that corpus (and the dictionary, when the target has one)."""
    root = root or ROOT
    target = name[len(FUZZ_PREFIX) :]
    corpus = f"{FUZZ_CORPUS}/{target}"
    write = [f"./{FUZZ_BIN}/t_{name}_smoke", "--write-corpus", corpus, f"fuzz/corpus/{target}/seeds.txt"]
    run = [f"./{FUZZ_BIN}/{name}", f"-max_total_time={seconds}", f"-max_len={FUZZ_MAX_LEN}"]
    dictionary = f"fuzz/dict/{target}.txt"
    if os.path.isfile(os.path.join(root, *dictionary.split("/"))):
        run.append(f"-dict={dictionary}")
    return write, [*run, corpus]


def run_fuzz(steps, seconds, host=None, env=None):
    env = os.environ if env is None else env
    stop = gate(steps, "clang-fuzz", "fuzz")
    if stop:
        return [stop]
    binaries = fuzz_binaries(os.path.join(ROOT, *FUZZ_BIN.split("/")))
    if not binaries:
        if fuzz_registered():
            return [Step("fuzz", "FAILED", f"fuzz targets are registered but {FUZZ_BIN} has no fuzz_* binary")]
        return [Step("fuzz", "ok", "no fuzz target is registered yet (fuzz/cmake/ is empty)")]
    out = []
    for name in binaries:
        os.makedirs(os.path.join(ROOT, *FUZZ_CORPUS.split("/"), name[len(FUZZ_PREFIX) :]), exist_ok=True)
        commands = fuzz_commands(name, seconds)
        if (host or HOST) == "Windows":
            commands = [wsl_argv(env["KPNP_WSL_DISTRO"], c) for c in commands]
        step = execute(commands[0], "fuzz " + name)
        if step.status == "ok":
            step = execute(commands[1], "fuzz " + name)
        out.append(step)
    return out


def print_table(steps):
    width = max([len(s.name) for s in steps] + [4])
    print(f"{'step':<{width}}  {'result':<8}  detail")
    for s in steps:
        first, _, rest = s.detail.partition("\n")
        first = first or (f"{s.seconds:.0f}s" if s.seconds else "")
        print(f"{s.name:<{width}}  {s.status:<8}  {first}")
        if rest:
            print("\n".join("    " + line for line in rest.splitlines()))


def run_all(runs, fuzz_seconds):
    """The preset steps, each one that passed followed by the subjects check on its tree, then metrics (after
    clang) and fuzzing (after clang-fuzz) when those were chosen."""
    steps = []
    for r in runs:
        steps.append(run_preset(r))
        if steps[-1].status == "ok":
            steps.append(run_subjects(build_dir(r), "subjects " + r.step))
    names = {r.step for r in runs}
    if "clang" in names:
        steps.append(run_metrics(steps))
    if "clang-fuzz" in names:
        steps += run_fuzz(steps, fuzz_seconds)
    return steps


def main(argv=None):
    runs = plan_runs(load_presets(os.path.join(ROOT, "CMakePresets.json")))
    parser = argparse.ArgumentParser(description="libkpnp checks: model, subjects, style, presets, metrics, fuzzing")
    parser.add_argument("--quick", action="store_true", help="the model check and the subjects check only")
    parser.add_argument(
        "--presets", help="comma-separated preset steps (default: all); known: " + ", ".join(r.step for r in runs)
    )
    parser.add_argument("--fuzz-seconds", type=int, default=30, help="seconds per fuzz binary (default 30)")
    args = parser.parse_args(argv)
    if args.presets:
        wanted = args.presets.split(",")
        unknown = [n for n in wanted if n not in {r.step for r in runs}]
        if unknown:
            parser.error("unknown preset step(s): " + ", ".join(unknown))
        runs = [r for r in runs if r.step in wanted]
    steps = [run_model(), run_subjects()]
    if not args.quick:
        steps += run_ruff()
        steps += run_all(runs, args.fuzz_seconds)
    print_table(steps)
    return 1 if any(s.status == "FAILED" for s in steps) else 0


if __name__ == "__main__":
    sys.exit(main())

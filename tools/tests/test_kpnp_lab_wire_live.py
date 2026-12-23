# SPDX-License-Identifier: GPL-2.0-or-later
"""lab.wire_live: the simulator's own counters against the wire accountant, on a run made now.

    python tools/tests/test_kpnp_lab_wire_live.py KPNP_ESIM SCENARIO OUT_DIR

Runs `kpnp-esim lab SCENARIO --time 0` with every client captured (the C side counts each datagram where it enters a
link; the capture holds the same datagrams), then tools/kpnp_lab_wire.py on the capture, and compares, both ways, the
run window's bytes, header bytes, datagrams, bytes and count by message type and datagrams by cause, and the
datagrams the codec refused. The two count independently: the C side with the library's public codec, the
accountant with the second codec written from the RFC alone. A stored extract would not catch a later change to
either; this does. The files go to OUT_DIR (the test's binary folder), never the source tree; the scenario is copied
there under its own name and without "dump 1", so that the run writes nothing the scenario's own test or the second
codec's test reads. Exit status 0 when every figure agrees, 1 when one differs, 2 when a program could not be run.
"""

import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WIRE = os.path.join(os.path.dirname(HERE), "kpnp_lab_wire.py")
MAX_PEERS = 64  # every client of any scenario the simulator runs
DIRS = ("s2c", "c2s")


def run(argv, what):
    done = subprocess.run(argv, capture_output=True, text=True, timeout=600, check=False)
    if done.returncode != 0:
        tail = " | ".join((done.stdout + done.stderr).strip().splitlines()[-3:])
        raise RuntimeError(f"{what} exited {done.returncode}: {tail}")


def c_figures(case):
    """{name: value} of the run window as the C side counted it."""
    out = {}
    for d in DIRS:
        b = case["bytes"][d]["run"]
        g = case["datagrams"][d]["run"]
        out[f"{d}.bytes"] = b["total"]
        out[f"{d}.header"] = b["header"]
        out[f"{d}.count"] = g["total"]
        out[f"{d}.by_type"] = b["by_type"]
        out[f"{d}.by_cause"] = g["by_cause"]
    refused = case.get("refused", case["datagrams"].get("refused"))  # a case member; inside datagrams before
    if refused is not None:
        out["refused.count"] = refused["count"]
        out["refused.connectionless"] = refused["connectionless"]
    return out


def wire_figures(result, with_refused):
    """{name: value} of the accountant's result, in the C side's names."""
    out = {}
    for d in DIRS:
        g = result["datagrams"][d]
        out[f"{d}.bytes"] = g["bytes"]
        out[f"{d}.header"] = g["header"]
        out[f"{d}.count"] = g["count"]
        out[f"{d}.by_type"] = g["by_type"]
        out[f"{d}.by_cause"] = g["by_cause"]
    if with_refused:
        out["refused.count"] = result["capture"]["malformed"]
        out["refused.connectionless"] = result["capture"]["connectionless"]
    return out


def own_copy(scenario, out):
    """The scenario copied into OUT under the name <name>-live, its client 0 chain (dump 1) left out."""
    with open(scenario, encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r"^(scenario:\s*\S+)", r"\1-live", text, count=1, flags=re.M)
    text = re.sub(r" dump 1\b", "", text)
    path = os.path.join(out, os.path.splitext(os.path.basename(scenario))[0] + "-live.txt")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return path


def main(argv):
    if len(argv) != 3:
        print(__doc__.strip().splitlines()[2].strip(), file=sys.stderr)
        return 2
    esim, scenario, out = (os.path.abspath(a) for a in argv)
    os.makedirs(out, exist_ok=True)
    scenario = own_copy(scenario, out)
    stem = os.path.join(out, os.path.splitext(os.path.basename(scenario))[0])
    json_path, capture, wire = stem + ".json", stem + ".capture.txt", stem + ".wire.json"
    lab = [esim, "lab", scenario, "--json", json_path, "--capture", capture, "--capture-peers", str(MAX_PEERS)]
    try:
        run([*lab, "--time", "0", "--alloc", "plain"], "kpnp-esim lab")
        run([sys.executable, WIRE, capture, "--json", wire, "--whatif", "", "--source", "lib"], "kpnp_lab_wire.py")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as err:
        print(f"lab.wire_live: {err}", file=sys.stderr)
        return 2
    with open(json_path, encoding="utf-8") as f:
        case = json.load(f)["cases"][0]
    with open(wire, encoding="utf-8") as f:
        result = json.load(f)
    mine = c_figures(case)
    theirs = wire_figures(result, "refused.count" in mine)
    differ = [
        f"{name}: C {mine[name]} against the accountant {theirs[name]}" for name in mine if mine[name] != theirs[name]
    ]
    capture_info = result["capture"]
    if capture_info["findings_total"] or capture_info["snapshots"]["undecodable"]:
        differ.append(f"the accountant has findings: {capture_info['findings'][:3]}")
    if not capture_info["complete"]:
        differ.append("the capture's end line is missing or does not count its lines")
    if differ:
        print("\n".join(f"lab.wire_live: {line}" for line in differ))
        return 1
    print(f"lab.wire_live: {len(mine)} figures agree ({capture_info['datagrams']} datagrams)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

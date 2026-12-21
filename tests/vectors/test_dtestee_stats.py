# SPDX-License-Identifier: GPL-2.0-or-later
"""Smoke test for kpnp-dtestee's `stats` op (error before open, all 36 fields and values after traffic)."""

import subprocess
import sys

DELIVERY_FIELDS = [
    "opened",
    "age",
    "datagrams_sent",
    "datagrams_received",
    "datagrams_discarded",
    "bytes_sent",
    "bytes_received",
    "empty_sent",
    "lost_by_count",
    "lost_by_time",
    "stream0_sent",
    "stream0_resent",
    "stream0_delivered",
    "stream1_sent",
    "stream1_resent",
    "stream1_delivered",
    "stream_held_max",
    "reorder_max",
    "rtt_latest",
    "rtt_min",
    "rtt_max",
    "rtt_smoothed",
    "rtt_sum",
    "rtt_samples",
    "peer_ack_delay_max",
    "paced",
    "window_stalled",
    "direct_dropped",
    "direct_to_stream",
    "diagnostics",
]
SESSION_FIELDS = [
    "snaps_sent",
    "snaps_dropped",
    "snaps_received",
    "snaps_incomplete",
    "levels",
    "level",
]
ALL_FIELDS = DELIVERY_FIELDS + SESSION_FIELDS


def run_pipe(exe, text):
    proc = subprocess.run([exe], check=False, input=text, text=True, capture_output=True, timeout=30)
    assert proc.returncode == 0, f"exit {proc.returncode}: stderr={proc.stderr!r}"
    blocks = []
    cur = []
    for line in proc.stdout.splitlines():
        if line == "end":
            blocks.append(cur)
            cur = []
        else:
            cur.append(line)
    assert not cur, f"unterminated reply block: {cur!r}"
    return blocks


def parse_kv(block):
    assert block[0] == "ok", f"expected ok, got {block!r}"
    out = {}
    for line in block[1:]:
        k, v = line.split(" = ", 1)
        out[k] = int(v)
    return out


def main():
    exe = sys.argv[1]

    # 1. Calling stats before open must fail with error.
    blocks = run_pipe(exe, "op stats\nend\n")
    assert len(blocks) == 1 and blocks[0][0].startswith("error"), f"expected error, got {blocks!r}"

    # 2. Open, send a HELLO, poll it out, receive a short-header discard, then query stats.
    script = (
        "op open\n"
        "side = client\n"
        "conn = 42\n"
        "now = 1000\n"
        "peer = none\n"
        "end\n"
        "op send\n"
        "now = 1000\n"
        "type = 9\n"
        "stream = 0\n"
        'body = x"01 01 01"\n'
        "end\n"
        "op poll\n"
        "now = 2000\n"
        "end\n"
        "op recv\n"
        "now = 3500\n"
        'bytes = x"40 01 02"\n'
        "end\n"
        "op stats\n"
        "end\n"
    )
    blocks = run_pipe(exe, script)
    assert len(blocks) == 5, f"expected 5 replies, got {blocks!r}"
    assert blocks[0] == ["ok"]
    assert blocks[1] == ["ok"]
    assert blocks[2][0] == "ok"
    poll_kv = dict(line.split(" = ", 1) for line in blocks[2][1:])
    sent_bytes = len(bytes.fromhex(poll_kv["bytes"].removeprefix('x"').removesuffix('"')))
    assert blocks[3] == ["discard"]

    st = parse_kv(blocks[4])
    expected_keys = {f"stats/{name}" for name in ALL_FIELDS}
    assert set(st.keys()) == expected_keys, f"key mismatch: {set(st.keys()) ^ expected_keys}"
    assert st["stats/opened"] == 1000
    assert st["stats/age"] == 2500
    assert st["stats/datagrams_sent"] == 1
    assert st["stats/bytes_sent"] == sent_bytes
    assert st["stats/datagrams_received"] == 0
    assert st["stats/datagrams_discarded"] == 1
    assert st["stats/stream0_sent"] == 5
    assert st["stats/diagnostics"] == 1
    for name in SESSION_FIELDS:
        assert st[f"stats/{name}"] == 0, f"{name} should be 0, got {st[f'stats/{name}']}"


if __name__ == "__main__":
    main()

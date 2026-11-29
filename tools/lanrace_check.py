#!/usr/bin/env python3
"""Checks a race over the link's setup and states (`3DS Files/source/lanrace.c`,
NFSU2-3DS's TASKS #321c, NFSUG-3DS #96c).

After lanlobby's GO each racer sends the server its car (its FECarConfig and
name), the server sends every racer the table, each loads, the server starts
every racer at once, and from then on each car's state goes to the server
and on to the other racers. tools/src/lanrace_test.c runs up to four
consoles of it in one process over a fake star whose reliable links have a
window and whose unreliable channel loses; its header lists what it checks.

    python tools/lanrace_check.py [-v]
    python tools/lanrace_check.py --mutate [--only NAME,...] [--jobs N]

--mutate breaks lanrace.c one rule at a time (MUTATIONS) and checks the
harness catches each; EQUIVALENT says why the few it cannot are harmless.
"""
import argparse
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hostlib as hostbuild            # noqa: E402  (NFSU2's hostbuild)
import mutpar                           # noqa: E402

HARNESS = "tools/src/lanrace_test.c"
LR = "3DS Files/source/lanrace.c"
SOURCES = [HARNESS, LR]


def build_harness(tmp):
    return hostbuild.build(tmp, SOURCES, name="lanrace_test")


def faults(lines):
    for ln in reversed(lines):
        if ln.startswith("faults "):
            return int(ln.split()[1])
    return -1


def diff(base, got, quiet=False):
    n = faults(got)
    if n == 0:
        return 0
    if not quiet:
        for ln in got:
            if ln.startswith("  FAULT"):
                print(ln)
    return n if n > 0 else 1


def M(name, before, after):
    return (name, LR, before, after)


MUTATIONS = [
    # -- the wire
    M("lr-car-name", "    memcpy(b + LANRACE_CFG_SIZE, c->name, LAN_NAME_MAX);\n", ""),
    M("lr-car-len", "    if (n != LANRACE_CAR_WIRE_MAX) return 0;\n", ""),
    M("lr-car-term", "    c->name[LAN_NAME_MAX - 1] = 0;\n    return 1;", "    return 1;"),
    M("lr-state-steer", "    put16(b + 67, (uint16_t)s->steer);\n", ""),
    M("lr-state-score", "    put32(b + 76, s->score);\n", ""),
    M("lr-state-short", "if (n < LANRACE_STATE_WIRE || b[0] >= LAN_CONSOLES) return 0;",
      "if (b[0] >= LAN_CONSOLES) return 0;"),
    M("lr-state-vel", "        putf(b + 43 + 4 * k, s->vel[k]);\n", ""),
    # -- pieces
    M("lr-piece-size", "            if (k > PIECE) k = PIECE;\n", ""),
    M("lr-piece-order", "if (total > cap || off != *got || off + k > total) return 0;",
      "if (total > cap || off + k > total) return 0;"),
    M("lr-piece-window", "            if (!send(R, c, o->type, b, (size_t)(4 + k), 1)) break;\n",
      "            send(R, c, o->type, b, (size_t)(4 + k), 1);\n"),
    # -- the server
    M("lr-relay-from", "        if (c != from && c != R->self && is_racer(R, c))",
      "        if (c != R->self && is_racer(R, c))"),
    M("lr-relay-state", "        relay(R, c, LANRACE_MSG_STATE, d, n, 0);\n", ""),
    M("lr-relay-finish", "        relay(R, c, LANRACE_MSG_FINISH, d, 9, 1);\n", ""),
    M("lr-finish-score", "        R->finishScore[c] = get32(d + 5);\n", ""),
    M("lr-wait-cars", "        if ((R->carIn & R->in) != R->in) {",
      "        if (0) {"),
    M("lr-wait-loads", "        if ((R->loaded & R->in) != R->in) {",
      "        if (0) {"),
    M("lr-patience", "            if (R->now - R->since < LANRACE_PATIENCE_MS) return;\n"
      "            for (c = 0; c < LAN_CONSOLES; c++)\n"
      "                if (is_racer(R, c) && !((R->carIn >> c) & 1))",
      "            return;\n"
      "            for (c = 0; c < LAN_CONSOLES; c++)\n"
      "                if (is_racer(R, c) && !((R->carIn >> c) & 1))"),
    M("lr-own-load", "        if (R->stage == LANRACE_LOADING) return;   // its own still loading\n", ""),
    M("lr-dead-link", "        if (c != R->self && is_racer(R, c) && !R->net->alive(R->net->ctx, c))",
      "        if (0)"),
    M("lr-drop-tell", "    relay(R, c, LANRACE_MSG_LEFT, &b, 1, 1);\n", ""),
    M("lr-abort-two", "    if (R->stage < LANRACE_RACING && bits(R->in) < 2) {",
      "    if (R->stage < LANRACE_RACING && bits(R->in) < 1) {"),
    M("lr-table-left", "        if (!is_racer(R, c)) continue;        // left: not in the table\n", ""),
    # -- a racer
    M("lr-racer-from", "    if (from != 0) return;                     // the server's alone\n", ""),
    M("lr-table-self", "    if (!is_racer(R, R->self)) goto bad;\n", ""),
    M("lr-start-hold", "        if (R->stage != LANRACE_HOLD && R->stage != LANRACE_LOADING) break;",
      "        if (0) break;"),
    M("lr-left-self", "        if (d[0] == R->self) {\n            abort_race(R, \"the server took this console out\");\n"
      "            break;\n        }\n", ""),
    M("lr-server-lost", "    } else if (!R->net->alive(R->net->ctx, 0)) {",
      "    } else if (0) {"),
    M("lr-leave-send", "        send(R, 0, LANRACE_MSG_LEFT, &b, 1, 1);\n        say(R, \"lanrace: left the race\");",
      "        say(R, \"lanrace: left the race\");"),
    M("lr-put-racing", "    if (R->stage != LANRACE_RACING || !R->racing) return;\n    lanrace_encode_state",
      "    if (!R->racing) return;\n    lanrace_encode_state"),
    M("lr-event-order", "    *out = R->ev[R->evHead];\n",
      "    *out = R->ev[(R->evHead + R->evCount - 1) % LANRACE_EVENTS];\n"),
]

EQUIVALENT = {
    # The server sends the table only to the racers it lists (it builds it from
    # the GO's grid), so a racer never gets one without itself; the check
    # guards a table from no well-behaved server.
    "lr-table-self": "a well-behaved server's table always lists its receiver",
    # A racing server's own bit is in `in`, so (loaded & in) != in already
    # holds START until its own load; the line differs only once patience has
    # dropped the server itself (its own load hung: the game is stuck anyway).
    "lr-own-load": "the server's own bit in `in` already holds START",
}


def run_harness(exe, out, timeout):
    return mutpar.run_exe([exe], out, timeout)


def mutate_pass(only=None, jobs=None):
    todo = [m for m in MUTATIONS if only is None or m[0] in only]
    if only:
        unknown = set(only) - {m[0] for m in MUTATIONS}
        if unknown:
            print("no such mutation: %s" % ", ".join(sorted(unknown)))
            return 1
    with tempfile.TemporaryDirectory() as tmp:
        exe = build_harness(tmp)
        out = Path(tmp) / "base.txt"
        t0 = time.monotonic()
        rc = run_harness(exe, out, 600)
        took = time.monotonic() - t0
        base = out.read_text(encoding="latin-1").splitlines()
        if rc != 0 or "faults 0" not in base:
            print("base already fails -- fix that before mutating")
            return 1
        print("base: %d lines, 0 faults, %.1f s" % (len(base), took),
              flush=True)
    limit = mutpar.timeout_for(took)
    tally = mutpar.run_pass(
        todo, SOURCES, "lanrace_test",
        lambda exe, out: run_harness(exe, out, limit),
        base, diff, EQUIVALENT, jobs)
    return mutpar.summarize(todo, only, EQUIVALENT, tally)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-v", action="store_true", help="the races' log lines")
    ap.add_argument("--mutate", action="store_true")
    ap.add_argument("--only", metavar="NAME,...",
                    help="with --mutate, only these mutations")
    ap.add_argument("--jobs", type=int, metavar="N",
                    help="with --mutate, mutants at once (default %d)"
                    % mutpar.JOBS)
    args = ap.parse_args()
    if args.mutate:
        sys.exit(mutate_pass(args.only.split(",") if args.only else None,
                             args.jobs))
    with tempfile.TemporaryDirectory() as tmp:
        exe = build_harness(tmp)
        out = Path(tmp) / "out.txt"
        argv = [exe] + (["-v"] if args.v else [])
        rc = mutpar.run_exe(argv, out, 600)
        lines = out.read_text(encoding="latin-1").splitlines()
    for ln in lines:
        print(ln)
    sys.exit(1 if rc or "faults 0" not in lines else 0)


if __name__ == "__main__":
    main()

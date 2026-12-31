# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Loops that poll a register, with and without the fast-forward: the same console, end state, clocks and ticks.

poll.py <athrill3 of the test> <memory map> <device configuration> <ELF of poll_test.c> <CPU MHz> [snapshot] [--jit]

--jit: the runs with the fast-forward use the JIT, those without it do not. Snapshots need the same setting.
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

SKIPPED, NOT_SKIPPED = True, False
KINDS = {
    "a": (SKIPPED, "only the read"),
    "b": (SKIPPED, "five instructions"),
    "c": (NOT_SKIPPED, "a limit that counts"),
    "d": (NOT_SKIPPED, "counts in memory"),
    "e": (NOT_SKIPPED, "a read with an effect"),
    "f": (NOT_SKIPPED, "a value that changes without an event"),
    "g": (NOT_SKIPPED, "a trap with mret"),
    "h": (NOT_SKIPPED, "a load that faults"),
    "i": (SKIPPED, "a function without a stack"),
    "j": (NOT_SKIPPED, "a function with a stack"),
    "k": (SKIPPED, "an interrupt ends the wait"),
    "l": (SKIPPED, "input from outside ends the wait"),
    "n": (NOT_SKIPPED, "the same state every second turn"),
    "o": (NOT_SKIPPED, "a long turn"),
    "q": (NOT_SKIPPED, "sets the clock back"),
    "r": (NOT_SKIPPED, "reads the clock"),
    "s": (NOT_SKIPPED, "stores the same value"),
}
CLOCKS = {80: 1, 160: 2, 20: 3}	# poll_test.c
END = 4000000
SAVES_USEC = (20, 50, 80, 120, 200, 450, 1000)


def files(directory):
    return {p.relative_to(directory): p.read_bytes() for p in directory.rglob("*") if p.is_file()}


class Runner:
    def __init__(self, exe, memory, config, elf, mhz, jit, work):
        self.exe, self.memory, self.elf, self.work = exe, memory, elf, Path(work)
        self.rate, self.jit = CLOCKS[mhz], jit
        self.base = Path(config).read_text()

    def run(self, kind, fast, batch=0, end=END, extra="", group=()):
        settings = self.work / "device.txt"
        jit = self.jit and bool(fast or group) and not extra	# a trace turns it off
        settings.write_text(f"{self.base}DEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_POLL_FAST_FORWARD {fast}\n"
                            f"DEBUG_FUNC_MAX_BATCH_CLOCKS {batch}\nDEVICE_CONFIG_RISCV_JIT {int(jit)}\n{extra}")
        environment = dict(os.environ)
        if "--restore" not in group:	# a snapshot has the input so far
            environment["POLL_KIND"] = f"0:{chr(self.rate << 5 | ord(kind) & 0x1f)}"
            if kind == "l":
                environment["POLL_INPUT"] = "70001:x"
        command = [self.exe, *group, "-c1", "-m", self.memory, "-d", str(settings), "-t", str(end), self.elf]
        result = subprocess.run(command, capture_output=True, timeout=60, cwd=self.work, env=environment)
        ran = re.search(rb"JIT blocks run=[1-9]", result.stderr) is not None
        if ran and not jit or jit and not ran and batch != 1 and "--restore" not in group:	# one clock needs no block, nor does a sleep
            raise SystemExit(f"{kind} batch={batch} {group}: the JIT did not run as asked\n{result.stderr[-1500:].decode(errors='replace')}")
        if group:
            if result.returncode:
                raise SystemExit(f"{kind} {group}\n{result.stderr[-2000:].decode(errors='replace')}")
            return None
        final = re.search(rb"^FINAL .*$", result.stderr, re.M)
        ticks = re.search(rb"^TICKS \d+$", result.stderr, re.M)
        loops = re.search(rb"^POLL FAST FORWARD loops=(\d+)", result.stderr, re.M)
        if not final or not ticks or bool(loops) != bool(fast):
            raise SystemExit(f"{kind} fast={fast} exit={result.returncode}\n{result.stderr[-2000:]!r}")
        # Without the notes on a load that faults: a JIT looks up the address more often.
        console = re.sub(rb"^(search_region|mpu_get_data|ERROR:can not load data).*\n", b"", result.stdout, flags=re.M)
        return console, final[0], ticks[0], int(loops[1]) if loops else 0


def main():
    failures = []
    snapshot = "snapshot" in sys.argv
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        runner = Runner(*sys.argv[1:5], int(sys.argv[5]), "--jit" in sys.argv, directory)

        def check(kind, what, good):
            if not good:
                failures.append((kind, what))
                print(f"FAILED {kind} {KINDS[kind][1]}: {what}", flush=True)

        for kind, (skipped, name) in KINDS.items():
            whole = {}
            for batch in (1, 2, 7, 100, 0):	# 0: the default, 1024
                plain, fast = (runner.run(kind, on, batch) for on in (0, 1))
                if b"SELFTEST PASS" not in plain[0]:
                    raise SystemExit(f"{kind}: {plain[0]!r}")
                check(kind, f"batch {batch}: console", plain[0] == fast[0])
                check(kind, f"batch {batch}: end state", plain[1] == fast[1])
                check(kind, f"batch {batch}: ticks", plain[2] == fast[2])
                whole[batch] = fast
            # The input comes at the end of a batch, so its clock depends on the batch.
            if kind != "l":
                check(kind, "the length of the batch", len({(r[0], r[1]) for r in whole.values()}) == 1)
            # The output of the program has waits, too. They are the same for every kind.
            loops = whole[0][3]
            check(kind, f"{loops} loops skipped", (loops > OUTPUT_LOOPS) == skipped)
            # The end of the run, at 12 clocks in a row within the first wait
            for end in range(20000, 20012):
                results = [runner.run(kind, on, 0, end)[:3] for on in (0, 1)]
                check(kind, f"end at {end}", results[0] == results[1])
            if snapshot:
                saves(runner, kind, check)
            print(f"{kind} {name}: loops={loops}", flush=True)
        trace = [runner.run("a", on, 0, 30000, "DEBUG_FUNC_RISCV_TRACE 1\n") for on in (0, 1)]
        check("a", "trace", trace[0][:3] == trace[1][:3] and trace[1][3] == 0)
    raise SystemExit(bool(failures))


def saves(runner, kind, check):
    """Every file of a snapshot, taken with and without, and taken again after going on in the other way."""
    for on in (0, 1):
        group = ["--max-delay-usec", "50"]
        for time in SAVES_USEC:
            group += ["--save", f"{time}us:{runner.work / f'{kind}{on}-{time}'}"]
        runner.run(kind, on, group=[*group, "--machine"])
    for on in (0, 1):
        for time, following in zip(SAVES_USEC, SAVES_USEC[1:]):
            check(kind, f"saved at {time} us", files(runner.work / f"{kind}0-{time}") == files(runner.work / f"{kind}1-{time}"))
            again = runner.work / f"{kind}{on}-{time}-again"
            if kind == "l" and time * 160 < 70001:	# its input is still to come
                continue
            runner.run(kind, on, group=["--max-delay-usec", "50", "--restore", str(runner.work / f"{kind}{1 - on}-{time}"),
                                        "--save", f"{following}us:{again}", "--machine"])
            check(kind, f"on from {time} us", files(again) == files(runner.work / f"{kind}0-{following}"))


OUTPUT_LOOPS = 25	# the same for every kind

if __name__ == "__main__":
    main()

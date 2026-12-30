# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Restore AtomVM on the ESP32-C3 at ten moments, and compare every file of the next save and the rest of the console.

atomvm.py <athrill3> <memory map> <device tree> <flash image> <ELF of the mask ROM> <0 or 1: clock skipping> [--jit] [--poll]

--poll: the runs that go on use DEVICE_CONFIG_POLL_FAST_FORWARD 1, the first one does not.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import run as saves

# ms: the mask ROM, the bootloader, the check of the image, then the start of ESP-IDF and AtomVM
TIMES = [5, 60, 200, 300, 330, 350, 365, 380, 390, 400, 410]
# Allow the slower boot to reach the final UART line after the last save.
END = 500
CLOCKS_PER_MS = 160000


def compare(exe, memory, tree, flash, rom, skip, times, end, done, coming, jit=False, poll=False):
    """Save at all times but the last, and restore each. done is in the console at the end, coming in each rest.

    With the JIT the saves are also compared with those of a run without it."""
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        config = work / "device.txt"
        settings = (f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {flash}\n"
                    f"DEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n")
        config.write_text(settings)

        def run(log, points, restore=None):
            fast = poll and restore is not None
            if poll:
                config.write_text(settings + jit * "DEVICE_CONFIG_RISCV_JIT 1\n" + f"DEVICE_CONFIG_POLL_FAST_FORWARD {int(fast)}\n")
            args = [exe, "--max-delay-usec", "1000"]
            if restore:
                args += ["--restore", str(restore)]
            for time, path in points:
                args += ["--save", f"{time}ms:{path}"]
            args += ["--machine", "-c1", "-m", memory, "-d", str(config), "-t", str(end * CLOCKS_PER_MS),
                     "--console-log", str(log), rom]
            result = subprocess.run(args, cwd=work, capture_output=True)
            if result.returncode:
                raise SystemExit((result.stdout + result.stderr).decode(errors="replace")[-3000:])
            if b"JIT 1" in config.read_bytes() and not re.search(rb"JIT blocks run=[1-9]", result.stderr):
                raise SystemExit("No JIT blocks ran")
            if (b"POLL FAST FORWARD loops" in result.stderr) != fast:
                raise SystemExit("the fast-forward was not used as asked")
            return log.read_bytes()

        if jit and not poll:
            plain = run(work / "plain.txt", [(t, work / f"plain-{t}") for t in times])
            config.write_text(settings + "DEVICE_CONFIG_RISCV_JIT 1\n")
        whole = run(work / "whole.txt", [(t, work / f"at-{t}") for t in times])
        if done not in whole:
            raise SystemExit(f"{done.decode()} is not in the console:\n{whole.decode(errors='replace')[-3000:]}")
        if jit and not poll:
            for time in times:
                difference = saves.compare(work / f"plain-{time}", work / f"at-{time}", jit=True)
                if difference:
                    raise SystemExit(f"JIT save at {time} ms: {difference}")
            if plain != whole:
                raise SystemExit("JIT console differs")
            print(f"Compared {len(times)} JIT and interpreter saves", flush=True)
        failures = 0
        for time, following in zip(times, times[1:]):
            again = work / f"again-{following}"
            rest = run(work / f"rest-{time}.txt", [(following, again)], work / f"at-{time}")
            different = saves.compare(work / f"at-{following}", again)
            # The program has to be under way: its result is still to come.
            good = not different and whole.endswith(rest) and coming in rest
            failures += not good
            print(f"from {time} ms to {following} ms: differences {different or 0}, "
                  f"{len(rest)} of {len(whole)} console bytes to come: {'same' if good else 'FAILED'}", flush=True)
    return failures


def main():
    arguments = [a for a in sys.argv[1:] if not a.startswith("--")]
    raise SystemExit(compare(*arguments, TIMES, END, b"AtomVM finished with return value: ok", b"hello_world",
                             "--jit" in sys.argv, "--poll" in sys.argv) != 0)


if __name__ == "__main__":
    main()

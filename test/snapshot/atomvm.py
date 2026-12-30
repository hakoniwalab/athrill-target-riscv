# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Restore AtomVM on the ESP32-C3 at ten moments, and compare every file of the next save and the rest of the console.

atomvm.py <athrill3> <memory map> <device tree> <flash image> <ELF of the mask ROM> <0 or 1: clock skipping>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

# ms: the mask ROM, the bootloader, the check of the image, then the start of ESP-IDF and AtomVM
TIMES = [5, 60, 200, 300, 330, 350, 365, 380, 390, 400, 410]
# Allow the slower boot to reach the final UART line after the last save.
END = 500
CLOCKS_PER_MS = 160000


def files(directory):
    return {p.relative_to(directory): p.read_bytes() for p in directory.rglob("*") if p.is_file()}


def compare(exe, memory, tree, flash, rom, skip, times, end, done, coming):
    """Save at all times but the last, and restore each. done is in the console at the end, coming in each rest."""
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        config = work / "device.txt"
        config.write_text(f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {flash}\n"
                          f"DEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n")

        def run(log, saves, restore=None):
            args = [exe, "--max-delay-usec", "1000"]
            if restore:
                args += ["--restore", str(restore)]
            for time, path in saves:
                args += ["--save", f"{time}ms:{path}"]
            args += ["--machine", "-c1", "-m", memory, "-d", str(config), "-t", str(end * CLOCKS_PER_MS),
                     "--console-log", str(log), rom]
            result = subprocess.run(args, cwd=work, capture_output=True)
            if result.returncode:
                raise SystemExit((result.stdout + result.stderr).decode(errors="replace")[-3000:])
            return log.read_bytes()

        whole = run(work / "whole.txt", [(t, work / f"at-{t}") for t in times])
        if done not in whole:
            raise SystemExit(f"{done.decode()} is not in the console:\n{whole.decode(errors='replace')[-3000:]}")
        failures = 0
        for time, following in zip(times, times[1:]):
            again = work / f"again-{following}"
            rest = run(work / f"rest-{time}.txt", [(following, again)], work / f"at-{time}")
            expected, restored = files(work / f"at-{following}"), files(again)
            different = [str(p) for p in sorted(expected.keys() | restored.keys())
                         if expected.get(p) != restored.get(p)]
            # The program has to be under way: its result is still to come.
            good = not different and whole.endswith(rest) and coming in rest
            failures += not good
            print(f"from {time} ms to {following} ms: differences {different or 0}, "
                  f"{len(rest)} of {len(whole)} console bytes to come: {'same' if good else 'FAILED'}", flush=True)
    return failures


def main():
    raise SystemExit(compare(*sys.argv[1:], TIMES, END, b"AtomVM finished with return value: ok", b"hello_world") != 0)


if __name__ == "__main__":
    main()

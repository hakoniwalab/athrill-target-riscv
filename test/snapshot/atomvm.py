# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Restore AtomVM on the ESP32-C3 at ten moments, and compare every file of the next save and the rest of the console.

atomvm.py <athrill3> <memory map> <device tree> <flash image> <ELF of the mask ROM> <0 or 1: clock skipping> [--jit]
"""
from pathlib import Path
import subprocess
import sys
import tempfile

from run import compare

# ms: the mask ROM, the bootloader, the check of the image, then the start of ESP-IDF and AtomVM
TIMES = [5, 60, 200, 300, 330, 350, 365, 380, 390, 400, 410]
END = TIMES[-1] + 20
CLOCKS_PER_MS = 160000


def main():
    jit = sys.argv[-1] == "--jit"
    exe, memory, tree, flash, rom, skip = sys.argv[1:-1] if jit else sys.argv[1:]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        config = work / "device.txt"
        settings = (f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {flash}\n"
                    f"DEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n")
        config.write_text(settings)

        def run(log, saves, restore=None, expect_jit=False):
            args = [exe, "--max-delay-usec", "1000"]
            if restore:
                args += ["--restore", str(restore)]
            for time, path in saves:
                args += ["--save", f"{time}ms:{path}"]
            args += ["--machine", "-c1", "-m", memory, "-d", str(config), "-t", str(END * CLOCKS_PER_MS),
                     "--console-log", str(log), rom]
            result = subprocess.run(args, cwd=work, capture_output=True)
            if result.returncode:
                raise SystemExit((result.stdout + result.stderr).decode(errors="replace")[-3000:])
            if expect_jit and (b"JIT blocks run=" not in result.stderr or b"JIT blocks run=0 " in result.stderr):
                raise SystemExit("No JIT blocks ran")
            return log.read_bytes()

        if jit:
            plain = run(work / "plain.txt", [(t, work / f"plain-{t}") for t in TIMES])
            config.write_text(settings + "DEVICE_CONFIG_RISCV_JIT 1\n")
        whole = run(work / "whole.txt", [(t, work / f"at-{t}") for t in TIMES], expect_jit=jit)
        if b"AtomVM finished with return value: ok" not in whole:
            raise SystemExit("AtomVM did not finish")
        if jit:
            for time in TIMES:
                diff = compare(work / f"plain-{time}", work / f"at-{time}", jit=True)
                if diff:
                    raise SystemExit(f"JIT save at {time}ms: {diff}")
            if plain != whole:
                raise SystemExit("JIT console differs")
            print(f"Compared {len(TIMES)} JIT and interpreter saves", flush=True)
        failures = 0
        for time, following in zip(TIMES, TIMES[1:]):
            again = work / f"again-{following}"
            rest = run(work / f"rest-{time}.txt", [(following, again)], work / f"at-{time}")
            different = compare(work / f"at-{following}", again)
            # The program has to be under way: its result is still to come.
            good = not different and whole.endswith(rest) and b"hello_world" in rest
            failures += not good
            print(f"from {time} ms to {following} ms: differences {different or 0}, "
                  f"{len(rest)} of {len(whole)} console bytes to come: {'same' if good else 'FAILED'}", flush=True)
    raise SystemExit(failures != 0)


if __name__ == "__main__":
    main()

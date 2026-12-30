# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Compare the console of each machine with its own run in isolation."""

from pathlib import Path
import subprocess
import sys
import tempfile


def command(memory, config, elf, log):
    return ["--machine", "-c1", "-m", memory, "-d", config,
            "-t6000000", "--console-log", log, elf]


def run(args):
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(result.stdout.decode(errors="replace"))
    return [line for line in result.stdout.splitlines() if line.startswith(b"FINAL ")]


def compare(log, expected):
    if log.read_bytes() != expected:
        raise SystemExit(f"Console differs from the solo run in {log}")


def main():
    mode, athrill, runner, config, memory_a, elf_a, memory_b, elf_b = sys.argv[1:]
    with tempfile.TemporaryDirectory(dir=".") as directory:
        path = Path(directory)
        a, b = path / "a.log", path / "b.log"
        first = command(memory_a, config, elf_a, a)
        second = command(memory_b, config, elf_b, b)
        finals = run([athrill, *first]) + run([athrill, *second])
        expected = a.read_bytes(), b.read_bytes()
        if expected[0] == expected[1] or any(b"SELFTEST PASS" not in log for log in expected):
            raise SystemExit(f"Unexpected solo output {expected!r}")
        a.unlink()
        b.unlink()
        if mode == "pair":
            paired = run([athrill, *first, *second])
            if len(finals) != 2 or sorted(finals) != sorted(paired):
                raise SystemExit(f"Final CPU states differ from the solo runs: {finals!r} vs {paired!r}")
        else:
            first_config = config
            if mode == "failure":
                first_config = path / "bad.txt"
                first_config.write_text("DEVICE_CONFIG_DEVICE_TREE missing.dtb\n")
            run([runner, mode, memory_a, first_config, elf_a, a, memory_b, config, elf_b, b])
        if mode == "pair":
            compare(a, expected[0])
            compare(b, expected[1])
        elif mode == "failure":
            compare(path / "b.log0", expected[1])
        else:
            for round_number in range(20):
                compare(path / f"a.log{round_number}", expected[0])
                compare(path / f"b.log{round_number}", expected[1])


if __name__ == "__main__":
    main()

# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Compare each machine's console and final state with its run in isolation."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def command(memory, config, elf, log):
    return ["--machine", "-c1", "-m", memory, "-d", config,
            "-t6000000", "--console-log", log, "--log", f"{log}.diag", elf]


def run(args):
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(result.stdout.decode(errors="replace"))


def output(log, jit):
    diagnostics = Path(f"{log}.diag").read_bytes().splitlines()
    final = [line for line in diagnostics if line.startswith(b"FINAL ")]
    if len(final) != 1:
        raise SystemExit(f"Expected one final state in {log}.diag: {diagnostics!r}")
    reports = [line for line in diagnostics if line.startswith(b"INFO: JIT blocks run=")]
    if jit:
        if len(reports) != 1 or not re.match(rb"INFO: JIT blocks run=[1-9][0-9]* ", reports[0]):
            raise SystemExit(f"Expected executed JIT blocks in {log}.diag: {reports!r}")
        print(reports[0].decode())
    elif reports:
        raise SystemExit(f"Unexpected JIT report in {log}.diag: {reports!r}")
    return log.read_bytes(), final[0]


def compare(log, jit, expected):
    if output(log, jit) != expected:
        raise SystemExit(f"Console or final state differs from the solo run in {log}")


def main():
    mode, athrill, runner, config, memory_a, elf_a, memory_b, elf_b = sys.argv[1:]
    rounds = int(os.environ.get("ATHRILL_MACHINE_TEST_ROUNDS", "20"))
    if rounds < 1:
        raise SystemExit("Expected at least one round")
    jit_a = mode in ("repeat-jit", "repeat-mixed", "failure-jit")
    jit_b = mode in ("repeat-jit", "failure-jit")
    with tempfile.TemporaryDirectory(dir=".") as directory:
        path = Path(directory)
        a, b = path / "a.log", path / "b.log"
        jit_config = path / "jit.txt"
        if jit_a or mode == "pair-jit":
            jit_config.write_text(Path(config).read_text() + "\nDEVICE_CONFIG_RISCV_JIT 1\n")
        config_a = jit_config if jit_a else config
        config_b = jit_config if jit_b else config
        first = command(memory_a, config_a, elf_a, a)
        second = command(memory_b, config_b, elf_b, b)
        run([athrill, *first])
        run([athrill, *second])
        expected_a, expected_b = output(a, jit_a), output(b, jit_b)
        consoles = expected_a[0], expected_b[0]
        if consoles[0] == consoles[1] or any(b"SELFTEST PASS" not in log for log in consoles):
            raise SystemExit(f"Unexpected solo output {consoles!r}")
        if mode == "pair-jit":
            for jit, settings in ((False, config), (True, jit_config)):
                run([runner, "repeat", memory_a, settings, elf_a, a,
                     memory_b, settings, elf_b, b, "1"])
                pair = [path / "a.log0", path / "b.log0"]
                for log, expected in zip(pair, (expected_a, expected_b)):
                    compare(log, jit, expected)
                clocks = [Path(f"{log}.clock").read_text() for log in pair]
                if not jit:
                    reference = clocks
                elif clocks != reference:
                    raise SystemExit(f"Machine clocks differ: {reference} and {clocks}")
            return
        if mode == "pair":
            run([athrill, *first, *second])
            compare(a, jit_a, expected_a)
            compare(b, jit_b, expected_b)
            return

        failure = mode in ("failure", "failure-jit")
        if failure:
            config_a = path / "bad.txt"
            config_a.write_text("DEVICE_CONFIG_DEVICE_TREE missing.dtb\n" +
                                ("DEVICE_CONFIG_RISCV_JIT 1\n" if jit_a else ""))
        run([runner, "failure" if failure else "repeat", memory_a, config_a, elf_a, a,
             memory_b, config_b, elf_b, b, str(rounds)])
        for round_number in range(1 if failure else rounds):
            if not failure:
                compare(path / f"a.log{round_number}", jit_a, expected_a)
            compare(path / f"b.log{round_number}", jit_b, expected_b)


if __name__ == "__main__":
    main()

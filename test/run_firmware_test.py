#!/usr/bin/env python3
"""Run one firmware program on athrill3 and turn its output into a test result.

The test passes only when the expected line appears in athrill3's output
and no "FAIL " line appears before it. Interactive runs (-i) receive the
given debugger commands on stdin (for example "serial 0 Z" and "cont");
athrill3 is stopped as soon as the expected line appears or the wall-clock
timeout expires.
"""
import argparse
from pathlib import Path
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time

import console


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--athrill", required=True)
    parser.add_argument("--memory", required=True)
    parser.add_argument("--device-config")
    parser.add_argument("--elf", required=True)
    parser.add_argument("--expect", default="SELFTEST PASS",
                        help="line that marks success")
    parser.add_argument("--clocks", type=int,
                        help="athrill3 -t limit for background runs")
    parser.add_argument("--compare-jit", action="store_true")
    parser.add_argument("--command", action="append", default=[],
                        help="debugger command for an interactive run (repeatable)")
    parser.add_argument("--timeout", type=float, default=60.0,
                        help="wall-clock limit in seconds")
    return parser.parse_args()


def build_command(args):
    command = [args.athrill, "-c1", "-m", args.memory]
    if args.device_config:
        command += ["-d", args.device_config]
    if args.command:
        command.append("-i")
    elif args.clocks:
        command.append(f"-t{args.clocks}")
    command.append(args.elf)
    return command


def run(args):
    process = subprocess.Popen(
        build_command(args),
        stdin=subprocess.PIPE if args.command else subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    if args.command:
        process.stdin.write(("\n".join(args.command) + "\n").encode())
        process.stdin.flush()
    # A pipe cannot be waited for with a time limit on Windows, a queue can.
    chunks = queue.Queue()

    def read_output():
        while chunk := process.stdout.read1(65536):
            chunks.put(chunk)
        chunks.put(b"")

    threading.Thread(target=read_output, daemon=True).start()
    output = b""
    deadline = time.monotonic() + args.timeout
    expected = args.expect.encode()
    while time.monotonic() < deadline:
        try:
            chunk = chunks.get(timeout=max(0.0, deadline - time.monotonic()))
        except queue.Empty:
            break
        if not chunk:
            break
        output += chunk
        if expected in output:
            break
    if process.poll() is None:
        process.kill()
    process.wait()
    return output.decode(errors="replace")


def compare_jit(args):
    """Let both guests reach the clock limit so the final state is available."""
    command = build_command(args)
    with tempfile.TemporaryDirectory() as directory:
        config = Path(directory) / "jit.txt"
        config.write_text(Path(args.device_config).read_text() + "\nDEVICE_CONFIG_RISCV_JIT 1\n")
        for jit in (False, True):
            if jit:
                command[command.index("-d") + 1] = str(config)
            result = console.run(command, timeout=args.timeout)
            final = re.findall(rb"^FINAL .+$", result.stderr, re.M)
            clock = re.search(rb"EXIT for timeout\((\d+)\)\.\n$", result.stdout)
            if result.returncode != 1 or len(final) != 1 or not clock:
                raise SystemExit(f"Unexpected end of run: {result.stdout[-1000:]!r}\n{result.stderr[-1000:]!r}")
            if not jit:
                reference = result.stdout, final
                continue
            report = re.search(rb"^INFO: JIT blocks run=[1-9]\d* .*$", result.stderr, re.M)
            if not report:
                raise SystemExit("Missing executed JIT blocks")
            if (result.stdout, final) != reference:
                raise SystemExit(f"Console, final clock or state differs: {reference!r}\n{result.stdout!r}\n{final!r}")
            print(report[0].decode())
            print(final[0].decode())
            return result.stdout.decode(errors="replace")


def main():
    args = parse_args()
    output = compare_jit(args) if args.compare_jit else run(args)
    sys.stdout.write(output)
    before_marker = output.split(args.expect, 1)[0]
    if args.expect not in output:
        print(f"\nTEST RESULT: FAIL (missing '{args.expect}')")
        return 1
    failed = [line for line in before_marker.splitlines() if line.startswith("FAIL ")]
    if failed:
        print(f"\nTEST RESULT: FAIL ({len(failed)} failed check(s))")
        return 1
    print("\nTEST RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())

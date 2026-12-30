# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""AtomVM on the ESP32-C3 in the network of the model: wifi.erl, compiled by build-wifi.sh.

wifi.py <athrill3> <memory map> <device tree> <flash image with AtomVM> <ELF of the mask ROM> run|snapshot [--jit]

run: it joins, gets an address, and gets its data back, the same in each run, with and without clock skipping. It joins
neither with another name nor if it asks for a password.
snapshot: restored at moments of all that, it goes on as if nothing had happened.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.append(str(Path(__file__).resolve().parent.parent / "snapshot"))
import atomvm  # noqa: E402

PROGRAM = 0x210000
PREBUILT = Path(__file__).resolve().parent.parent / "prebuilt"
LINES = [b"joined", b"{address,{192,168,77,2}}", b"udp_done", b"tcp_done", b"AtomVM finished with return value: ok"]
ADVICE = b"The network has no password"
END_MS = 10000
# From before the search for the network to the end of the TCP connection
TIMES = [900, 1205, 1210, 1215, 1220, 1240, 1800, 2240, 2280, 2450, 3200, 4200, 4700, 5200, 5700, 6400]


def console(exe, memory, tree, flash, rom, skip, config, jit):
    """What the program prints, without the first and the last lines, which are of Athrill, and the simulator's messages."""
    config.write_text(f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {flash}\n"
                      f"DEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n" + ("DEVICE_CONFIG_RISCV_JIT 1\n" if jit else ""))
    result = subprocess.run([exe, "-c1", "-m", memory, "-d", str(config), f"-t{END_MS * atomvm.CLOCKS_PER_MS}", rom],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if jit and not re.search(rb"JIT blocks run=[1-9]", result.stderr):
        raise SystemExit("No JIT blocks ran")
    return result.stdout.partition(b"AtomVM init.")[2].partition(b"EXIT for timeout")[0], result.stderr


def main():
    jit = sys.argv[-1] == "--jit"
    exe, memory, tree, image, rom, what = sys.argv[1:-1] if jit else sys.argv[1:]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)

        def program(name):
            flash = work / f"{name}.bin"
            flash.write_bytes(Path(image).read_bytes()[:PROGRAM].ljust(PROGRAM, b"\xff")
                              + (PREBUILT / f"{name}.avm").read_bytes())
            return flash

        flash = program("wifi")
        if what == "snapshot":
            raise SystemExit(atomvm.compare(exe, memory, tree, flash, rom, 1, TIMES, END_MS, b"tcp_done", b"tcp_done",
                                            jit) != 0)
        runs = [console(exe, memory, tree, flash, rom, skip, work / "open.txt", with_jit)
                for skip, with_jit in ((1, jit), (1, False), (0, jit))]
        text = [printed for printed, _ in runs]
        lines = text[0].splitlines()
        print(f"joined, address, UDP, TCP: {[line in lines for line in LINES]}")
        print(f"the same again: {text[1] == text[0]}, without clock skipping: {text[2] == text[0]}")
        good = all(line in lines for line in LINES) and text[0] == text[1] == text[2] and ADVICE not in runs[0][1]
        for name in ("wifi-other-name", "wifi-password"):
            printed, messages = console(exe, memory, tree, program(name), rom, 1, work / "other.txt", jit)
            lines = printed.splitlines()
            stayed = b"not_joined" in lines and b"joined" not in lines
            advice = messages.count(ADVICE)
            print(f"{name}: {'does not join' if stayed else 'FAILED'}, told to take the password out: {advice}")
            good = good and stayed and advice == (name == "wifi-password")
    raise SystemExit(not good)


if __name__ == "__main__":
    main()

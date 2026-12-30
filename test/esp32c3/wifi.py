# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""AtomVM on the ESP32-C3 in the network of the model: wifi.erl.

wifi.py <athrill3> <memory map> <device tree> <flash image with AtomVM> <ELF of the mask ROM> run|snapshot

run: it joins, gets an address, and gets its data back, the same in each run, with and without clock skipping. It joins
neither with another name nor if it asks for a password.
snapshot: restored at moments of all that, it goes on as if nothing had happened.
"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.append(str(Path(__file__).resolve().parent.parent / "snapshot"))
import atomvm  # noqa: E402
import avm  # noqa: E402

PROGRAM = 0x210000
SKIPPED = 77
LINES = [b"joined", b"{address,{192,168,77,2}}", b"udp_done", b"tcp_done", b"AtomVM finished with return value: ok"]
END_MS = 10000
# From before the search for the network to the end of the TCP connection
TIMES = [900, 1465, 1470, 1475, 1480, 1500, 2000, 2520, 2560, 2700, 3500, 4500, 5000, 5500, 6000, 6600]


def console(exe, memory, tree, flash, rom, skip, config):
    """What the program prints. The first and the last lines are of Athrill."""
    config.write_text(f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {flash}\n"
                      f"DEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n")
    result = subprocess.run([exe, "-c1", "-m", memory, "-d", str(config), f"-t{END_MS * atomvm.CLOCKS_PER_MS}", rom],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return result.stdout.partition(b"AtomVM init.")[2].partition(b"EXIT for timeout")[0]


def main():
    exe, memory, tree, image, rom, what = sys.argv[1:]
    erlc = shutil.which("erlc")
    if not erlc:
        print("erlc, the compiler of Erlang, is not installed")
        raise SystemExit(SKIPPED)
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)

        def program(name, ssid, password):
            pack = avm.compile_module(erlc, Path(__file__).with_name("wifi.erl"), work, SSID=ssid, PSK=password)
            flash = work / f"{name}.bin"
            flash.write_bytes(Path(image).read_bytes()[:PROGRAM].ljust(PROGRAM, b"\xff") + pack)
            return flash

        flash = program("open", "myssid", "")
        if what == "snapshot":
            raise SystemExit(atomvm.compare(exe, memory, tree, flash, rom, 1, TIMES, b"tcp_done", b"tcp_done") != 0)
        text = [console(exe, memory, tree, flash, rom, skip, work / "open.txt") for skip in (1, 1, 0)]
        lines = text[0].splitlines()
        print(f"joined, address, UDP, TCP: {[line in lines for line in LINES]}")
        print(f"the same again: {text[1] == text[0]}, without clock skipping: {text[2] == text[0]}")
        good = all(line in lines for line in LINES) and text[0] == text[1] == text[2]
        for name, ssid, password in [("other name", "other", ""), ("password", "myssid", "a password")]:
            lines = console(exe, memory, tree, program("other", ssid, password), rom, 1, work / "other.txt").splitlines()
            stayed = b"not_joined" in lines and b"joined" not in lines
            print(f"{name}: {'does not join' if stayed else 'FAILED'}")
            good = good and stayed
    raise SystemExit(not good)


if __name__ == "__main__":
    main()

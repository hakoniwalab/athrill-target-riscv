#!/usr/bin/env python3
# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Time calculations and the start of AtomVM on emulators of the ESP32-C3, and print the tables of the README.

The time is the CPU time of the emulator's process. A calculation is timed at two lengths, and the difference is
divided by its clocks, so starting and stopping do not count. All emulators must print the same clocks and the same
result. The emulators run in turn, and each round starts with another one.

One process beside them stays busy all the time. esp-emulator sleeps to keep the pace of the chip, and a computer with
nothing else to do lowers its clock then: the same work took up to four times the CPU time.
"""
import argparse
import atexit
import datetime
import hashlib
import os
from pathlib import Path
import platform
import re
from statistics import median
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
# name, rounds of the short and of the long run. The short one outlasts the characters printed before it.
PROGRAMS = [("tables", 100, 5500), ("chain", 40000, 2500000), ("calls", 100, 9000)]
STARTED = "AtomVM application terminated"
START_CLOCKS = 80000000  # half a second, for athrill3, which has no option to stop at a text


def build(args, work, program, rounds):
    """A flash image: header, segments, checksum and SHA-256, as the mask ROM wants them."""
    elf = work / "program.elf"
    objects = []
    for source in ("start.S", "kernels.c"):
        objects.append(work / f"{source}.o")
        subprocess.run([*args.cc.split(), "-march=rv32imc_zicsr", "-mabi=ilp32", "-mno-relax", "-O2", "-ffreestanding",
                        "-fno-builtin", "-Wall", f"-DPROGRAM={program}", f"-DROUNDS={rounds}U",
                        "-c", HERE / source, "-o", objects[-1]], check=True)
    subprocess.run([*args.ld.split(), "-m", "elf32lriscv", "-static", "-T", HERE / "link.ld", *objects, "-o", elf], check=True)
    data = elf.read_bytes()
    entry, table = struct.unpack_from("<II", data, 24)
    segments = []
    for i in range(struct.unpack_from("<H", data, 44)[0]):
        kind, offset, address, _, size = struct.unpack_from("<5I", data, table + 32 * i)
        if kind == 1 and size:
            segments.append((address, data[offset:offset + size] + bytes(-size % 4)))
    image = struct.pack("<BBBBI", 0xe9, len(segments), 2, 0x2f, entry)
    image += struct.pack("<BBBBHBHHIB", 0xee, 0, 0, 0, 5, 0, 0, 0xffff, 0, 1)
    checksum = 0xef
    for address, content in segments:
        image += struct.pack("<II", address, len(content)) + content
        for byte in content:
            checksum ^= byte
    image += bytes(15 - len(image) % 16) + bytes([checksum])
    image += hashlib.sha256(image).digest()
    path = work / f"{program}-{rounds}.bin"
    path.write_bytes(image.ljust(4 << 20, b"\xff"))
    return path


def run(command, until, retry=False):
    """CPU seconds, and the output, which must have the text."""
    with tempfile.TemporaryFile() as output:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT)
        _, _, usage = os.wait4(process.pid, 0)
        output.seek(0)
        text = output.read().decode("latin-1")
    if until not in text:
        if retry:
            return None
        sys.exit(f"{until} did not come: {' '.join(map(str, command))}\n{text[-2000:]}")
    return usage.ru_utime + usage.ru_stime, text


def emulators(args, work):
    """name -> function (flash image, clocks, text at the end) -> command"""
    def athrill(jit, poll=0, skip=1):
        def command(flash, clocks, until):
            config = work / f"{flash.stem}-{jit}{poll}{skip}.txt"
            config.write_text(f"DEVICE_CONFIG_DEVICE_TREE {args.board}\nDEVICE_CONFIG_FLASH_main {flash}\nDEVICE_CPU_FREQ 160\n"
                              f"DEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_RISCV_JIT {jit}\nDEVICE_CONFIG_POLL_FAST_FORWARD {poll}\n"
                              f"DEVICE_CONFIG_DEVICE_TICK_SKIP {skip}\n")
            return [args.athrill, "-c1", "-m", HERE.parents[1] / "test/esp32c3/memory.txt", "-d", config, f"-t{clocks}", rom]
        return command
    rom = work / "rom.elf"
    subprocess.run([sys.executable, HERE.parents[1] / "tools/esp32c3_rom.py", args.rom, rom], check=True, stdout=subprocess.DEVNULL)
    settings = work / "esp-emu.json"
    settings.write_text('{"autoupdate": false}\n')  # the same version in every round
    found = {"Athrill, JIT and fast-forward": athrill(1, 1), "Athrill, JIT": athrill(1), "Athrill, interpreter": athrill(0)}
    all_ticks = dict(zip(found, (athrill(1, 1, 0), athrill(1, 0, 0), athrill(0, 0, 0))))
    if args.esp_emu:
        found["esp-emulator"] = lambda flash, clocks, until: [
            args.esp_emu, "--config", settings, "--chip", "esp32c3", "--rom", args.rom, "--firmware", flash, "--console", "uart0",
            "--log-color", "never", "--timeout", "120s", "--exit-on", until]
    if args.esp32sim:
        found["esp32sim"] = lambda flash, clocks, until: [
            args.esp32sim, "--boot", "rom", "--rom", args.rom, "--flash-image", flash, "--console", "uart0",
            "--no-dump", "--max-seconds", "60", "--exit-on", until]
    return found, all_ticks


def check_settings(name, text, skip=True):
    if name.startswith("Athrill"):
        for setting, wanted, sign in (("fast-forward", "fast-forward" in name, "POLL FAST FORWARD loops"),
                                      ("JIT", "JIT" in name, "JIT blocks run="), ("tick skipping", skip, "device tick skipping on")):
            if wanted != (sign in text):
                sys.exit(f"{name}: {setting} is {'off' if wanted else 'on'}. Was athrill3 built with it?")


def git(directory):
    result = subprocess.run(["git", "-C", directory, "describe", "--always", "--dirty", "--abbrev=7", "--exclude", "*"], capture_output=True, text=True)
    return result.stdout.strip() or "unknown"


def host():
    if sys.platform == "darwin":
        chip = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True, text=True).stdout.strip()
        return f"{chip}, macOS {platform.mac_ver()[0]}"
    chip = re.search(r"model name\s*: (.*)", Path("/proc/cpuinfo").read_text())
    return f"{chip[1] if chip else platform.machine()}, {platform.freedesktop_os_release()['PRETTY_NAME']}"


def table(title, unit, rows, names, digits):
    print(f"\n| {title} | " + " | ".join(names) + " |\n| --- |" + " ---: |" * len(names))
    for row, values in rows:
        best = min(value[0] for value in values) if all(values) else None
        cells = [f"{'**' if v[0] == best else ''}{v[0]:.{digits}f}{'**' if v[0] == best else ''} ({v[1]:.{digits}f})" if v else "" for v in values]
        print(f"| {row} | " + " | ".join(cells) + " |")
    print(f"\n{unit}: median (least)")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--athrill", type=Path, required=True, help="athrill3, built with the JIT and the fast-forward of polling loops")
    parser.add_argument("--board", type=Path, required=True, help="esp32c3.dtb of athrill-device")
    parser.add_argument("--rom", type=Path, required=True, help="esp32c3_rev3_rom.elf")
    parser.add_argument("--atomvm", type=Path, help="flash image with AtomVM and hello_world")
    parser.add_argument("--esp-emu", type=Path)
    parser.add_argument("--esp32sim", type=Path, help="esp32sim-c3")
    parser.add_argument("--version", action="append", default=[], metavar="NAME=TEXT", help="for the list of versions")
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--max-load", type=float, default=2.0, help="refuse to start when the load average is above")
    parser.add_argument("--cc", default=os.environ.get("CC", "clang --target=riscv32-unknown-elf"))
    parser.add_argument("--ld", default=os.environ.get("LD", "ld.lld"))
    args = parser.parse_args()
    for name in ("athrill", "board", "rom", "atomvm", "esp_emu", "esp32sim"):
        if getattr(args, name):
            setattr(args, name, getattr(args, name).resolve(strict=True))
    before = os.getloadavg()
    if before[0] > args.max_load:
        sys.exit(f"The load average is {before[0]:.1f}. Stop other work first, or see --max-load.")
    neighbour = subprocess.Popen([sys.executable, "-c", "while True: pass"])
    atexit.register(neighbour.kill)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        who, all_ticks = emulators(args, work)
        names = list(who)
        images = {(p, rounds): build(args, work, p, rounds) for p, (_, *lengths) in enumerate(PROGRAMS) for rounds in lengths}
        times, answers = {}, {}
        for turn in range(args.rounds + 1):  # the first one finds the clocks and fills the file cache
            for name in names[turn % len(names):] + names[:turn % len(names)]:
                for key, image in images.items():
                    # athrill3 sleeps after the end; as long after the short run as after the long one
                    clocks, result = 1 << 25, None
                    while key not in answers and not result:  # the first run of all: it has to find them
                        clocks *= 2
                        result = run(who[name](image, clocks, "DONE"), "DONE", clocks < 1 << 34)
                    seconds, text = result or run(who[name](image, 9000000 + answers[key][0], "DONE"), "DONE")
                    check_settings(name, text)
                    found = re.search(r"clocks (\w{8}) result (\w{8})", text)
                    answer = int(found[1], 16), found[2]
                    if answers.setdefault(key, answer) != answer:
                        sys.exit(f"{name} differs in {PROGRAMS[key[0]][0]}: {answer}, not {answers[key]}")
                    if turn:
                        times.setdefault((name, *key), []).append(seconds)
                for key, commands in (("start", who), ("start, all ticks", all_ticks)):
                    if not args.atomvm or name not in commands:
                        continue
                    seconds, text = run(commands[name](args.atomvm, START_CLOCKS, STARTED), STARTED)
                    if "hello_world" not in text:
                        sys.exit(f"{name}: no hello_world")
                    check_settings(name, text, commands is who)
                    if name in all_ticks:  # the console and the final clocks and registers, the same with every setting
                        end = text[text.index("ESP-ROM"):text.index(STARTED)], re.search(r"^FINAL.*", text, re.M)[0]
                        if answers.setdefault("start", end) != end:
                            sys.exit(f"{name}, {key}: another console or another end")
                    if turn:
                        times.setdefault((name, key), []).append(seconds)
    after = os.getloadavg()
    rows, lengths = [], []
    for p, (program, short, long) in enumerate(PROGRAMS):
        clocks = answers[p, long][0] - answers[p, short][0]
        lengths.append(f"{program} {clocks / 1e6:.0f} M")
        rows.append((program, [[how(b - a for a, b in zip(times[name, p, short], times[name, p, long])) / clocks * 1e9
                                for how in (median, min)] for name in names]))
    print(f"{host()}, {datetime.date.today()}, {args.rounds} rounds, load average {before[0]:.1f} before and {after[0]:.1f} after")
    root = HERE.parents[1]
    core = re.search(r"^athrill (\w{7})", (root / "versions.txt").read_text(), re.M)[1]
    print(f"Athrill: athrill {core} (versions.txt), " + ", ".join(f"{d.name} {git(d)}" for d in (root, args.board.parents[2])), *args.version, sep="; ")
    print("Clocks timed: " + ", ".join(lengths))
    table("ns per instruction", "CPU time per instruction", rows, names, 2)
    if args.atomvm:
        table("seconds", "CPU time from power on to the end of AtomVM's hello_world",
              [(row, [[how(times[name, key]) for how in (median, min)] if (name, key) in times else None for name in names])
               for row, key in (("AtomVM start", "start"), ("the same, with every tick", "start, all ticks"))], names, 3)


if __name__ == "__main__":
    main()

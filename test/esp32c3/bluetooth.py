"""Check the ESP32-C3 companion ROM and its ELF against the guest's own calls."""
import itertools
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
PREBUILT = HERE.parent / "prebuilt"
PROGRAM = PREBUILT / "esp32c3-bluetooth-test.elf"
EXPECTED = (HERE / "bluetooth.expected").read_bytes()
MEMORY = HERE / "memory.txt"
ELF = "DEVICE_CONFIG_ESP32_BLUETOOTH_ELF"
INIT = b"esp_bt_controller_init"
JIT = "DEVICE_CONFIG_RISCV_JIT 1\nDEVICE_CONFIG_RISCV_JIT_MIN_LENGTH 1\n"
POLL = "DEVICE_CONFIG_POLL_FAST_FORWARD 1\n"


def configure(config, board, elf, settings):
    config.write_text((f"DEVICE_CONFIG_DEVICE_TREE {board.as_posix()}\n" if board else "")
                      + "DEVICE_CPU_FREQ 40\n"
                      "DEVICE_CONFIG_DEVICE_TICK_SKIP 1\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 0\n"
                      + (f"{ELF} {elf.as_posix()}\n" if elf else "") + settings)


def run(athrill, work, elf, settings="", program=PROGRAM, board=PREBUILT / "esp32c3-bluetooth.dtb", options=()):
    config = work / "config.txt"
    configure(config, board, elf, settings)
    args = [athrill, *options, "-c1", "-m", MEMORY, "-d", config, "-t", "120000", program]
    result = subprocess.run(args, cwd=work, capture_output=True, timeout=30)
    return result.returncode, (result.stdout + result.stderr).replace(b"\r\n", b"\n")


def check(condition, output):
    if not condition:
        raise SystemExit(output[-2000:].decode(errors="replace"))


def configurations(modes):
    for jit, poll, batch in itertools.product(["", JIT] if "jit" in modes else [""],
                                               ["", POLL] if "poll" in modes else [""], [1, 1024]):
        yield jit + poll + f"DEBUG_FUNC_MAX_BATCH_CLOCKS {batch}\n"


def compare(athrill, work, modes, program, expected, extra=""):
    counts = set()
    for settings in configurations(modes):
        status, output = run(athrill, work, program, settings + extra, program=program)
        check(status == 1 and expected in output and b"EXIT for timeout(120000)" in output, output)
        if POLL in settings and "CLOCKS 1024" in settings and program == PROGRAM:
            check(re.search(rb"POLL FAST FORWARD loops=[1-9]", output), output)
        if JIT in settings and "CLOCKS 1024" in settings:
            check(re.search(rb"JIT blocks run=[1-9]", output), output)
        final = re.search(rb"^FINAL .* halt=1 .* mcause=0x0+$", output, re.M)
        check(final, output)
        counts.add(final.group())
    check(len(counts) == 1, repr(counts).encode())
    print(f"{program.stem} has the same console, clocks and final state in all modes")


def sections_of(data):
    start, = struct.unpack_from("<I", data, 32)
    size, count = struct.unpack_from("<HH", data, 46)
    return [start + i * size for i in range(count)]


def remap(athrill, work, modes):
    program = PREBUILT / "esp32c3-bluetooth-remap.elf"
    data = program.read_bytes()
    flash = next(p for p in sections_of(data) if struct.unpack_from("<I", data, p + 12)[0] == 0x42000000)
    offset, size = struct.unpack_from("<II", data, flash + 16)
    page = data[offset:offset + size].ljust(65536, b"\0")
    changed = bytearray(page)
    struct.pack_into("<I", changed, 12, 0x00800513)  # li a0, 8
    (work / "flash.bin").write_bytes(page + changed)
    compare(athrill, work, modes, program, b"C3 end\n", "DEVICE_CONFIG_FLASH_main flash.bin\n")


def variants(athrill, work, disabled, modes):
    data = PROGRAM.read_bytes()
    sections = sections_of(data)
    table = next(p for p in sections if struct.unpack_from("<I", data, p + 4)[0] == 2)
    offset, length, link = struct.unpack_from("<III", data, table + 16)
    strings, = struct.unpack_from("<I", data, sections[link] + 16)
    for symbol in range(offset, offset + length, 16):
        name, address, _, _, _, index = struct.unpack_from("<IIIBBH", data, symbol)
        if data.startswith(INIT + b"\0", strings + name):
            break
    else:
        raise SystemExit("no init in test program")
    text = sections[index]
    base, code = struct.unpack_from("<II", data, text + 12)
    first = code + address - base
    elf = work / "symbols.elf"
    for settings in ["", JIT] if "jit" in modes else [""]:
        # Change a byte beyond the first instruction, in the ELF alone.
        changed = bytearray(data)
        changed[first + 12] ^= 1
        elf.write_bytes(changed)
        _, output = run(athrill, work, elf, settings)
        check(b"C3 not redirected: " + INIT in output, output)

        # As with objcopy --only-keep-debug, the code has no file bytes.
        # A segment with no file bytes may still have a page-aligned offset.
        symbols = bytearray(data)
        struct.pack_into("<I", symbols, text + 4, 8)  # SHT_NOBITS
        ph, = struct.unpack_from("<I", data, 28)
        ph_size, ph_count = struct.unpack_from("<HH", data, 42)
        for i in range(ph_count):
            struct.pack_into("<I", symbols, ph + i * ph_size + 4, 0x10000)
            struct.pack_into("<I", symbols, ph + i * ph_size + 16, 0)
        elf.write_bytes(symbols)
        _, output = run(athrill, work, elf, settings)
        check(EXPECTED in output and output.count(b"has no code: cannot check that it belongs to the program") == 1,
              output)
    _, output = run(athrill, work, None)
    check(b"C3 not redirected: esp_bt_controller_get_status" in output, output)
    for board in (disabled, None):
        status, output = run(athrill, work, PROGRAM, board=board)
        check(status != 0 and b"needs athrill,esp32-vhci enabled" in output, output)
    # A missing optional entry is skipped. Its original stub runs.
    optional = b"esp_bt_controller_disable"
    elf.write_bytes(data.replace(optional + b"\0", b"_" * len(optional) + b"\0"))
    _, output = run(athrill, work, elf)
    check(b"C3 not redirected: " + optional in output, output)
    for name in (INIT, b"xTaskCreatePinnedToCore", b"vTaskDelete", b"vTaskDelay"):
        elf.write_bytes(data.replace(name + b"\0", b"_" * len(name) + b"\0"))
        _, output = run(athrill, work, elf)
        check(b"missing " + name in output, output)
    for pos in (28, 32, table + 16, table + 20, table + 24, text + 16, sections[link] + 16, offset + 16,
                symbol + 8):
        damaged = bytearray(data)
        struct.pack_into("<I", damaged, pos, 0xfffffff0)
        elf.write_bytes(damaged)
        _, output = run(athrill, work, elf)
        check(b"cannot use" in output and b"EXIT for timeout" not in output, output)
    for damaged in (data[:20], data[:table + 4] + bytes(4) + data[table + 8:]):
        elf.write_bytes(damaged)
        _, output = run(athrill, work, elf)
        check(b"cannot use" in output, output)
    print("Checked code, symbols alone, the disabled board and damaged ELFs")


def files(folder):
    return {p.relative_to(folder): p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def snapshot(athrill, work, modes):
    # At 40 MHz, cover the two cycles, including the callback's own TX.
    # Check the H4 input count and the unread bytes of the current reply.
    elf = work / "symbols.elf"
    elf.write_bytes(PROGRAM.read_bytes())
    options = ["--max-delay-usec", "1"]
    machine = ["--machine", "--console-log", "console.txt"]
    moments = (2, 8, 14, 18, 26, 30, 39, 44, 50, 52, 65, 81, 86, 103, 108, 121, 123, 128, 160, 210, 276, 425, 500)
    partial = {39: (1, 0), 44: (0, 2), 52: (0, 6), 81: (3, 0), 86: (0, 8),
               103: (4, 0), 210: (0, 12), 276: (4, 0)}
    reference = None
    for i, settings in enumerate(configurations(modes)):
        folder = work / str(i)
        folder.mkdir()
        cuts = moments if "CLOCKS 1024" in settings and POLL not in settings else (39, 44)
        saves = [arg for time in cuts for arg in ("--save", f"{time}us:at-{time}")]
        status, output = run(athrill, folder, elf, settings, options=options + saves + ["--save", "2900us:end"] + machine)
        check(status == 0 and (folder / "console.txt").read_bytes() == EXPECTED, output)
        final = files(folder / "end")
        for time in cuts:
            saved = folder / f"at-{time}"
            manifest = json.loads((saved / "snapshot.json").read_text())
            part = next(p for p in manifest["machines"][0]["parts"] if p["type"] == "athrill,esp32-vhci")
            state = (saved / part["file"]).read_bytes()
            remaining, = struct.unpack_from("<I", state, 5)
            used, = struct.unpack_from("<I", state, 33)
            if time in partial:
                check((used, remaining) == partial[time], f"{time} us, TX {used}, RX {remaining}".encode())
            restore = options + ["--restore", saved, "--save", f"2900us:again-{time}"] + machine
            status, output = run(athrill, folder, elf, settings, options=restore)
            check(status == 0 and files(folder / f"again-{time}") == final, output)
            check(EXPECTED.endswith((folder / "console.txt").read_bytes()), output)

        # The manifest records settings. The state itself must agree across modes.
        del final[Path("snapshot.json")]
        if reference is None:
            reference = final
        check(final == reference, b"Different final state across modes")

    # The same name and addresses, but different file contents.
    elf.write_bytes(PROGRAM.read_bytes() + b"\0")
    for changed in (elf, None):
        status, output = run(athrill, folder, changed, settings, options=options + ["--restore", saved] + machine)
        check(status != 0 and b"BLUETOOTH_ELF" in output, output)
    print("Restored partial packets in both directions and refused a different or absent ELF")


def main():
    athrill, disabled = (Path(path).resolve() for path in sys.argv[1:3])
    modes = sys.argv[3:]
    with tempfile.TemporaryDirectory() as name:
        work = Path(name)
        compare(athrill, work, modes, PROGRAM, EXPECTED)
        compare(athrill, work, modes, PREBUILT / "esp32c3-bluetooth-restart.elf",
                (HERE / "bluetooth-restart.expected").read_bytes())
        remap(athrill, work, modes)
        variants(athrill, work, disabled, modes)
        if "snapshot" in modes:
            snapshot(athrill, work, modes)


if __name__ == "__main__":
    main()

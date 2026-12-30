#!/usr/bin/env python3
"""Make a program for Athrill from Espressif's ELF of the ESP32-C3 mask ROM.

    tools/esp32c3_rom.py esp32c3_rev3_rom.elf esp32c3-rom.elf

The input is in https://github.com/espressif/esp-rom-elfs/releases. It has
its data at the addresses in RAM where the ROM uses it, so it cannot be
loaded as it is. The output is the ROM as the chip has it: 384 KiB at
0x40000000, with the initial values of the data where the ROM's start-up
code copies them from, and the symbols.
"""
import struct
import sys

ROM = 0x40000000
ROM_SIZE = 0x60000
ROM1_DATA = 0x3FF00000  # the data address of ROM 1, which is at ROM + 0x40000
ROM1_OFFSET = 0x40000
# The table that the start-up code of the ROM for chip v0.3 and later copies by:
# start and end in RAM, source in ROM, 0.
COPY_TABLE = (0x40059200, 0x40059400)
PAGE = 0x1000
WRONG_ROM = "this is not the ROM of chip v0.3 (esp32c3_rev3_rom.elf)"


def words(data, offset, count):
    return struct.unpack_from(f"<{count}I", data, offset)


def segments(elf):
    offset, count = words(elf, 28, 1)[0], struct.unpack_from("<H", elf, 44)[0]
    return [words(elf, offset + 32 * i, 8) for i in range(count)]


def sections(elf):
    table = words(elf, 32, 1)[0]
    count, names = struct.unpack_from("<HH", elf, 48)
    headers = [words(elf, table + 40 * i, 10) for i in range(count)]
    result = {}
    for header in headers:
        start = headers[names][4] + header[0]
        name = elf[start:elf.index(b"\0", start)].decode()
        result[name] = header
    return result


def content(elf, header):
    return elf[header[4]:header[4] + header[5]]


def rom_image(elf, parts):
    rom = bytearray(ROM_SIZE)
    for kind, offset, _, address, size, *_ in segments(elf):
        if kind == 1 and size and ROM <= address < ROM + ROM_SIZE:
            rom[address - ROM:address - ROM + size] = elf[offset:offset + size]
    constants = parts[".rodata.interface"]
    start = constants[3] - ROM1_DATA + ROM1_OFFSET
    rom[start:start + constants[5]] = content(elf, constants)
    copied = 0
    for entry in range(COPY_TABLE[0] - ROM, COPY_TABLE[1] - ROM, 16):
        start, end, source, _ = words(rom, entry, 4)
        if start == end:
            continue
        if not (0x3FC80000 <= start < end <= 0x3FCE0000 and ROM <= source < ROM + ROM_SIZE):
            sys.exit(WRONG_ROM)
        for header in parts.values():
            address, size = header[3], header[5]
            if header[1] == 1 and size and start <= address < end:
                data = content(elf, header)[:end - address]
                at = source - ROM + address - start
                rom[at:at + len(data)] = data
                copied += len(data)
    if copied == 0:
        sys.exit(WRONG_ROM)
    return rom


def program(rom, symbols, strings):
    names = b"\0.text\0.symtab\0.strtab\0.shstrtab\0"
    at_symbols = PAGE + len(rom)
    at_strings = at_symbols + len(symbols)
    at_names = at_strings + len(strings)
    body = bytes(rom) + symbols + strings + names
    body += bytes(-len(body) % 4)
    headers = bytes(40)
    headers += struct.pack("<10I", 1, 1, 6, ROM, PAGE, len(rom), 0, 0, 4, 0)
    headers += struct.pack("<10I", 7, 2, 0, 0, at_symbols, len(symbols), 3, 1, 4, 16)
    headers += struct.pack("<10I", 15, 3, 0, 0, at_strings, len(strings), 0, 0, 1, 0)
    headers += struct.pack("<10I", 23, 3, 0, 0, at_names, len(names), 0, 0, 1, 0)
    start = b"\x7fELF\1\1\1" + bytes(9)
    start += struct.pack("<HHIIIIIHHHHHH", 2, 243, 1, ROM, 52, PAGE + len(body), 1, 52, 32, 1, 40, 5, 4)
    start += struct.pack("<8I", 1, PAGE, ROM, ROM, len(rom), len(rom), 5, PAGE)
    return start.ljust(PAGE, b"\0") + body + headers


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as file:
        elf = file.read()
    if elf[:6] != b"\x7fELF\1\1":
        sys.exit("not a 32-bit little-endian ELF file")
    parts = sections(elf)
    output = program(rom_image(elf, parts), content(elf, parts[".symtab"]), content(elf, parts[".strtab"]))
    with open(sys.argv[2], "wb") as file:
        file.write(output)


if __name__ == "__main__":
    main()

# Copyright 2026 Hakoniwa Laboratory
# SPDX-License-Identifier: MIT
"""Make a pack for AtomVM of one Erlang module with start/0."""
from pathlib import Path
import struct
import subprocess
import zlib

HEADER = b"#!/usr/bin/env AtomVM\n\0\0"
CHUNKS = {b"AtU8", b"Code", b"ExpT", b"LocT", b"ImpT", b"LitU", b"FunT", b"StrT"}
START, MODULE = 1, 2


def atoms(data):
    """Since OTP 28 a negative count says that each length is a compact number. AtomVM v0.6 wants a byte."""
    count, = struct.unpack(">i", data[:4])
    if count >= 0:
        return data
    result, at = struct.pack(">I", -count), 4
    for _ in range(-count):
        size = data[at] >> 4
        if data[at] & 8:
            size = data[at] >> 5 << 8 | data[at + 1]
            at += 1
        at += 1
        result += bytes([size]) + data[at:at + size]
        at += size
    return result


def section(flags, name, body):
    name += b"\0" * (4 - len(name) % 4)
    return struct.pack(">III", 12 + len(name) + len(body), flags, 0) + name + body


def pack(module, beam):
    if beam[:4] != b"FOR1" or beam[8:12] != b"BEAM":
        raise ValueError("not a BEAM file")
    chunks, at = b"", 12
    while at < len(beam):
        name, size = struct.unpack(">4sI", beam[at:at + 8])
        data = beam[at + 8:at + 8 + size]
        at += 8 + (size + 3) // 4 * 4
        if name == b"LitT":
            plain, = struct.unpack(">I", data[:4])
            name, data = b"LitU", zlib.decompress(data[4:]) if plain else data[4:]
        if name == b"AtU8":
            data = atoms(data)
        if name in CHUNKS:
            chunks += struct.pack(">4sI", name, len(data)) + data + b"\0" * (-len(data) % 4)
    beam = b"FOR1" + struct.pack(">I", len(chunks) + 4) + b"BEAM" + chunks
    return HEADER + section(START | MODULE, module.encode() + b".beam", beam) + section(0, b"end", b"")


def compile_module(erlc, source, directory, **macros):
    """The pack of an Erlang source. The macros are strings."""
    source = Path(source)
    defines = [f'-D{name}="{value}"' for name, value in macros.items()]
    subprocess.run([erlc, *defines, "-o", str(directory), str(source)], check=True)
    return pack(source.stem, (Path(directory) / f"{source.stem}.beam").read_bytes())

#!/usr/bin/env python3
"""Pack compiled Erlang modules for AtomVM. The program starts in the first one.

avm_pack.py OUTPUT.avm FIRST.beam [OTHER.beam ...]

The format is the one that AtomVM's documentation describes ("Packbeam Format").
"""
from pathlib import Path
import struct
import sys
import zlib

# AtomVM uses these chunks of a module
CHUNKS = (b"AtU8", b"Code", b"ExpT", b"LocT", b"ImpT", b"LitT", b"LitU", b"FunT", b"StrT", b"Type")
START, MODULE = 1, 2


def pad(data):
    return data + bytes(-len(data) % 4)


def module(path):
    data = path.read_bytes()
    if data[:4] != b"FOR1" or data[8:12] != b"BEAM":
        raise SystemExit(f"{path}: not a compiled Erlang module")
    chunks, at = b"", 12
    while at < len(data):
        name, size = struct.unpack_from(">4sI", data, at)
        body = data[at + 8:at + 8 + size]
        at += 8 + len(pad(body))
        if name not in CHUNKS:
            continue
        if name == b"LitT":  # AtomVM on a small chip wants the literals uncompressed
            name, body = b"LitU", zlib.decompress(body[4:]) if struct.unpack_from(">I", body)[0] else body[4:]
        chunks += struct.pack(">4sI", name, len(body)) + pad(body)
    return struct.pack(">4sI4s", b"FOR1", len(chunks) + 4, b"BEAM") + chunks


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    archive = b"#!/usr/bin/env AtomVM\n\0\0"
    for index, name in enumerate(sys.argv[2:]):
        path = Path(name)
        entry, body = pad(path.name.encode() + b"\0"), pad(module(path))
        flags = MODULE if index else MODULE | START
        archive += struct.pack(">III", 12 + len(entry) + len(body), flags, 0) + entry + body
    Path(sys.argv[1]).write_bytes(archive + struct.pack(">III", 0, 0, 0) + b"end\0")


if __name__ == "__main__":
    main()

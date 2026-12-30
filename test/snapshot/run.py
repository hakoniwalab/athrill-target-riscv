"""Compare every file at the next boundary after a fresh ESP32-C3 restore."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console

HERE = Path(__file__).resolve().parent
MHZ = 160
HITS = {"interrupt", "nested", "WFI", "User", "UART queue"}
PC = 31 * 4
PRIVILEGE = PC + 4
MSTATUS = PRIVILEGE + 4
MCAUSE = MSTATUS + 5 * 4
HALT = 432


def run(args, work, delay, end, saves, restore=None):
    command = [str(args.exe), "--max-delay-usec", str(delay)]
    if restore:
        command += ["--restore", str(restore)]
    for time, path in saves:
        command += ["--save", f"{time}us:{path}"]
    command += ["--machine", "-c1", "-m", str(HERE / "memory.txt"), "-d", str(work / "device.txt"),
                "-t", str(end * MHZ), "--console-log", str(work / "console.txt"), str(args.guest)]
    return console.run(command, cwd=work, timeout=50)


def word(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def inspect(path, hits):
    manifest = json.loads((path / "snapshot.json").read_text())
    parts = manifest["machines"][0]["parts"]
    core = next(p for p in parts if p["kind"] == "cpu")
    assert (core["type"], core["version"], core["size"]) == ("riscv-esp32c3", 3, 482)
    cpu = (path / core["file"]).read_bytes()
    controller = next(p for p in parts if p["kind"] == "interrupt-controller")
    assert (controller["type"], controller["version"]) == ("espressif,esp32c3-intmtx", 1)
    uart = next(p for p in parts if p["type"] == "espressif,esp32c3-uart")
    # ena, raw and 19 registers precede tx_count in UART version 2.
    if word((path / uart["file"]).read_bytes(), 21 * 4):
        hits.add("UART queue")
    # The SRAM blocks file has a size and a u64 offset before each 4 KiB block.
    ram = (path / "0/3fc80000.mem").read_bytes()
    assert struct.unpack_from("<Q", ram, 8 + 8 + 4096)[0] == 4096
    failure, rounds, checksum, depth, sent = struct.unpack_from("<5I", ram, 8 + 2 * 8 + 4096)
    if failure or not rounds or not checksum or not sent or depth > 2:
        raise AssertionError(f"{path}: failure={failure} rounds={rounds} checksum={checksum} depth={depth} sent={sent}")
    if word(cpu, PRIVILEGE) == 0:
        hits.add("User")
    if cpu[HALT]:
        hits.add("WFI")
    if depth and word(cpu, MCAUSE) & 0x80000000:
        hits.add("interrupt")
    if depth == 2 and word(cpu, MCAUSE) == 0x80000007 and word(cpu, MSTATUS) & 0x1800 == 0x1800:
        hits.add("nested")


def files(path):
    return {p.relative_to(path): p.read_bytes() for p in path.rglob("*") if p.is_file()}


def compare(expected, restored):
    left, right = files(expected), files(restored)
    for name in sorted(left.keys() | right.keys()):
        if left.get(name) != right.get(name):
            a, b = left.get(name, b""), right.get(name, b"")
            offset = next((i for i, pair in enumerate(zip(a, b)) if pair[0] != pair[1]), min(len(a), len(b)))
            return f"{name} at byte {offset}"
    return None


def reject_invalid(args, work, source, time):
    for offset, value, reason in [(PRIVILEGE, 2, "invalid privilege"), (PC, 1, "misaligned pc"),
                                  (MSTATUS, 1 << 31, "invalid mstatus"),
                                  (476, 0x00000101, "conflicting reset requests"),
                                  (478, 0x40380001, "invalid start address"),
                                  (478, 0x60008000, "invalid start address")]:
        bad = work / f"invalid-{offset}-{value}"
        shutil.copytree(source, bad)
        manifest = json.loads((bad / "snapshot.json").read_text())
        part = next(p for p in manifest["machines"][0]["parts"] if p["kind"] == "cpu")
        path = bad / part["file"]
        cpu = bytearray(path.read_bytes())
        struct.pack_into("<I", cpu, offset, value)
        path.write_bytes(cpu)
        # Exercise CPU validation beyond the host's integrity check.
        part["sha256"] = hashlib.sha256(cpu).hexdigest()
        (bad / "snapshot.json").write_text(json.dumps(manifest))
        output = work / "started"
        result = run(args, work, 1, time + 20, [(time + 1, output)], bad)
        if (result.returncode == 0 or reason.encode() not in result.stderr or output.exists()
                or b"FINAL " in result.stderr or b"OK\n" in result.stdout):
            raise AssertionError(f"{reason}: {result.stdout!r} {result.stderr!r}")
        print(f"Refused before start: {reason}", flush=True)


def sweep(args, work, delay, count):
    (work / "device.txt").write_text(f"""DEVICE_CPU_FREQ {MHZ}
DEVICE_CONFIG_DEVICE_TREE {args.board}
DEVICE_CONFIG_CONSOLE_STDIN 0
DEBUG_FUNC_ENABLE_SKIP_CLOCK {args.skip}
""")
    start = (500 // delay) * delay
    saves = [(t, work / f"at-{t}") for t in range(start, start + (count + 1) * delay, delay)]
    original = run(args, work, delay, saves[-1][0] + delay, saves)
    if original.returncode or b"OK\n" not in original.stdout:
        raise AssertionError(f"{original.stdout!r} {original.stderr!r}")
    hits = set()
    for _, path in saves:
        inspect(path, hits)
    differences = []
    for (time, source), (next_time, expected) in zip(saves, saves[1:]):
        output = work / f"restored-{time}"
        result = run(args, work, delay, next_time + delay, [(next_time, output)], source)
        if result.returncode:
            raise AssertionError(f"{source}: {result.stderr.decode()}")
        diff = compare(expected, output)
        if diff:
            differences.append((time, diff))
    print(f"skip={args.skip} delay={delay}us restores={count} differences={len(differences)} "
          f"hits={sorted(hits)}", flush=True)
    if differences:
        print(differences[:10], flush=True)
    if delay == 1:
        reject_invalid(args, work, saves[0][1], start)
    if hits != HITS:
        raise AssertionError(f"Missing {HITS - hits}")
    return len(differences)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("guest", type=Path)
    parser.add_argument("board", type=Path)
    parser.add_argument("skip", type=int, choices=[0, 1])
    args = parser.parse_args()
    args.exe = args.exe.resolve()
    args.guest = args.guest.resolve()
    args.board = args.board.resolve()
    differences = 0
    for delay, count in [(1, 100), (3, 24), (7, 24)]:
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
            differences += sweep(args, Path(directory), delay, count)
    if differences:
        raise SystemExit(f"{differences} mismatched restores")


if __name__ == "__main__":
    main()

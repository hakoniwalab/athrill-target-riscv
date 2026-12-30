"""Save and restore two ESP32-C3 boards while their I/O is running."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import tempfile
import time

from run import MHZ, compare, console, word

DELAY = 5
# A round of the EEPROM ends at about 5.9 ms. The moments pass through its page write, the wait and all of a SPI round.
TIMES = range(5450, 6551, 55)
END = 24000
EVENTS = ("5:boot:down,6:boot:up,9:boot:down", "7:boot:down,8:boot:up")
PARTS = ("ledc", "gpio", "i2c", "spi", "gdma", "saradc")


def run(args, work, saves, restore=None, mutation=None):
    command = [args.exe, "--max-delay-usec", str(DELAY)]
    if restore:
        command += ["--restore", restore]
    for t, path in saves:
        command += ["--save", f"{t}us:{path}"]
    end = TIMES[1] if mutation else END
    env = os.environ.copy()
    logs = []
    for i, events in enumerate(EVENTS):
        env[f"BUTTONS{i}"] = events
        settings = work / f"device{i}.txt"
        settings.write_text(f"""DEVICE_CPU_FREQ {MHZ}
DEVICE_CONFIG_DEVICE_TREE {args.board}
DEVICE_CONFIG_CONSOLE_STDIN 0
DEVICE_CONFIG_BUTTON_EVENTS {{BUTTONS{i}}}
DEBUG_FUNC_ENABLE_SKIP_CLOCK {args.skip}
DEVICE_CONFIG_DEVICE_TICK_SKIP {args.skip}
DEVICE_CONFIG_RISCV_JIT {int(args.jit)}
""")
        logs.append(work / f"console{i}.txt")
        command += ["--machine", "-c1", "-m", args.memory, "-d", settings,
                    "-t", str(end * MHZ + 1), "--console-log", logs[-1], args.guest]
    result = console.run(command, cwd=work, env=env, timeout=30)
    finals = sorted(line for line in result.stderr.splitlines() if line.startswith(b"FINAL "))
    if mutation and result.returncode and not finals and not any(path.exists() for _, path in saves):
        prefix = f"ERROR: snapshot: machine 0: device {mutation}:".encode()
        for line in result.stderr.splitlines():
            if line.startswith(prefix):
                print(f"refused {line.decode(errors='replace')}")
                return None
    if result.returncode or len(finals) != 2:
        raise AssertionError(f"{result.stdout[-500:]!r} {result.stderr[-1000:]!r}")
    if (b"JIT blocks run=" in result.stderr) != args.jit:
        raise AssertionError("JIT blocks did not run as asked")
    return [p.read_bytes() for p in logs], finals


def guest(path, i):
    # SRAM has a size, then a u64 offset before each 4 KiB block.
    ram = (path / str(i) / "3fc80000.mem").read_bytes()
    for offset in range(8, len(ram), 8 + 4096):
        if word(ram, offset + 8) == 0x49334333:
            return struct.unpack_from("<25I", ram, offset + 8)
    raise AssertionError(f"{path} machine {i} missing guest state")


def part(machine, name):
    item = next(p for p in machine["parts"] if p["type"] == "espressif,esp32c3-" + name)
    if item["version"] != 1:
        raise AssertionError(f"Unexpected {name} version")
    return item


def inspect(path, t, hits):
    manifest = json.loads((path / "snapshot.json").read_text())
    machines = manifest["machines"]
    if len(machines) != 2 or manifest["time_ns"] != 1000 * t:
        raise AssertionError(f"Wrong boundary at {t} us")
    positions = []
    states = []
    busy = set()
    for i, machine in enumerate(machines):
        clock = (path / str(i) / "clock.bin").read_bytes()
        if struct.unpack_from("<Q", clock)[0] != t * MHZ:
            raise AssertionError(f"Wrong clock at {t} us on machine {i}")
        state = guest(path, i)
        states.append(state)
        if state[1] or not state[9]:
            raise AssertionError(f"Guest at {t} us on machine {i} {state}")
        # UART0 v2 saves the FIFO and the byte on the wire separately.
        uart = next(p for p in machine["parts"] if p["name"] == "/soc/serial@60000000")
        if uart["version"] != 2:
            raise AssertionError("Expected UART version 2")
        data = (path / uart["file"]).read_bytes()
        queued = word(data, 84)
        transmitting = data[92 + queued + word(data, 88)]
        positions.append(state[10] - queued - transmitting)
        if t == END:
            if min(state[2:8]) < 3 or state[11:13] != (3, 1):
                raise AssertionError(f"Incomplete self-test on machine {i} {state}")
            print(f"machine {i} rounds {state[2:8]} edges {state[8]} checksum {state[9]:08x} "
                  f"last periods in us {[v / 16 for v in state[19:25]]}")
            continue
        parts = {name: (path / part(machine, name)["file"]).read_bytes() for name in PARTS}
        # v1 fields in esp32_*.c. I2C state and busy, SPI due, GDMA runs
        # for six channels, LEDC fade[0], ADC due[0].
        active = {
            "i2c": parts["i2c"][185:187] == b"\x01\x01",
            "spi": any(parts["spi"][140:148]),
            "gdma": any(parts["gdma"][159:309:25]),
            "ledc": parts["ledc"][196],
            "saradc": any(parts["saradc"][83:91]),
        }
        current = {name for name, running in active.items() if running}
        busy.update(current)
        if len(current) >= 3:
            busy.add("three or more")
        if len(current) == 5:
            busy.add("all five")
    edges = tuple(state[8] for state in states)
    if t == END:
        if edges != (3, 2) or states[0][9] == states[1][9]:
            raise AssertionError(f"Unexpected final button counts or checksums {edges}")
    else:
        if edges[0] > edges[1] == 0 and states[0][9] != states[1][9]:
            busy.add("edges")
        hits.update(busy)
    return positions


def mutate(args, work, source, following):
    # Change one active field on machine 0, keeping the manifest hash valid.
    changes = [
        ("ledc", 201, 1),       # steps[0]
        ("gpio", 0, 64),        # OUT GPIO 6
        ("i2c", 188, 1),        # moved
        ("spi", 141, 128),      # due
        ("gdma", 164, 1),       # pos[0]
        ("saradc", 84, 128),    # due[0]
    ]
    for name, offset, mask in changes:
        bad = work / f"changed-{name}"
        shutil.copytree(source, bad)
        manifest = json.loads((bad / "snapshot.json").read_text())
        item = part(manifest["machines"][0], name)
        path = bad / item["file"]
        data = bytearray(path.read_bytes())
        data[offset] ^= mask
        path.write_bytes(data)
        item["sha256"] = hashlib.sha256(data).hexdigest()
        (bad / "snapshot.json").write_text(json.dumps(manifest))
        output = work / f"after-{name}"
        print(f"mutation {name} byte {offset} xor {mask} ", end="")
        if run(args, work, [(TIMES[1], output)], bad, item["name"]) is None:
            continue
        difference = compare(following, output)
        if not difference:
            raise AssertionError(f"Mutation of {name} went unnoticed")
        print(f"changed {difference}")


def sweep(args, work):
    saves = [(t, work / f"at-{t}") for t in TIMES]
    # The host refuses saves at the timeout. Capture both full CPU and
    # clock parts at the last boundary, one clock before the FINAL lines.
    end = work / "end"
    logs, finals = run(args, work, saves + [(END, end)])
    for i, log in enumerate(logs):
        if log.count(b"SELFTEST PASS\n") != 1 or b"SELFTEST FAIL" in log:
            raise AssertionError(f"Machine {i} console {log[-180:]!r}")
    hits = Counter()
    positions = [inspect(path, t, hits) for t, path in saves]
    inspect(end, END, hits)
    required = {"i2c", "spi", "gdma", "ledc", "saradc", "edges", "three or more"}
    print(f"skip {args.skip} saves {TIMES[0]} to {TIMES[-1]} us step {TIMES.step} hits {dict(sorted(hits.items()))}",
          flush=True)
    if required - hits.keys():
        raise AssertionError(f"Missing {required - hits.keys()}")
    for index, ((t, source), (next_time, expected)) in enumerate(zip(saves, saves[1:])):
        output = work / f"restored-{t}"
        targets = [(next_time, output), (END, work / f"restored-end-{t}")]
        rest, final = run(args, work, targets, source)
        difference = compare(expected, output)
        if difference:
            raise AssertionError(f"{t} to {next_time} us {difference}")
        for i, start in enumerate(positions[index]):
            if rest[i] != logs[i][start:]:
                raise AssertionError(f"Console {i} after {t} us differs at position {start}")
        if final != finals:
            raise AssertionError(f"Final CPU states differ after {t} us {finals} {final}")
        difference = compare(end, targets[-1][1])
        if difference:
            raise AssertionError(f"Final snapshot differs in {difference}")
    print(f"{len(saves) - 1} restores matched both consoles and CPU states through {END} us")
    mutate(args, work, saves[0][1], saves[1][1])


def main():
    parser = argparse.ArgumentParser()
    for name in ("exe", "memory", "board", "guest"):
        parser.add_argument(name, type=lambda s: Path(s).resolve())
    parser.add_argument("skip", type=int, choices=[0, 1])
    parser.add_argument("--jit", action="store_true")
    args = parser.parse_args()
    start = time.monotonic()
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        sweep(args, Path(directory))
    print(f"Host time {time.monotonic() - start:.2f} s")


if __name__ == "__main__":
    main()

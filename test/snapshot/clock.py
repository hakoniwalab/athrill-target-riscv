"""Restore the C3 clock guest at shared microsecond boundaries."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from run import compare


def cpu_part(path):
    manifest = json.loads((path / "snapshot.json").read_text())
    part = next(p for p in manifest["machines"][0]["parts"] if p["kind"] == "cpu")
    return manifest, part, path / part["file"]


def main():
    exe, memory, config, elf = map(Path, sys.argv[1:])
    # The 452 us boundary falls inside the RC_FAST to crystal write.
    times = [1, 52, 53, 54, 79, 80, 100, 183, 184, 195, 197, 200, 203, 204, 216, 217]
    times += list(range(220, 232))
    times += [334, 335, 451, 452, 453, 505, 508, 520, 521, 573, 574, 589, 650]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        settings = work / "device.txt"
        settings.write_text(config.read_text() + "DEVICE_CONFIG_CONSOLE_STDIN 0\n")
        machine = ["--machine", "-c1", "-m", memory, "-d", settings, "-t1600000", elf]

        def run(options):
            return subprocess.run([exe, "--max-delay-usec", "1", *options, *machine],
                                  cwd=work, capture_output=True, timeout=50)

        saves = [arg for t in times for arg in ("--save", f"{t}us:{work / str(t)}")]
        original = run(saves)
        if original.returncode or b"SELFTEST PASS\n" not in original.stdout:
            raise AssertionError(f"{original.stdout!r} {original.stderr!r}")
        waits = {}
        for t in times:
            _, part, path = cpu_part(work / str(t))
            assert part["version"] == 3
            waits[t] = struct.unpack_from("<QQ", path.read_bytes(), 451)
        assert waits[452] == (4, 18) and waits[200] == (0, 0), waits
        for t, following in zip(times, times[1:]):
            output = work / f"restored-{t}"
            result = run(["--restore", work / str(t), "--save", f"{following}us:{output}"])
            if result.returncode or b"SELFTEST PASS\n" not in result.stdout:
                raise AssertionError(f"{t}us: {result.stdout!r} {result.stderr!r}")
            diff = compare(work / str(following), output)
            if diff:
                raise AssertionError(f"{t}us to {following}us: {diff}")
        print(f"{len(times) - 1} restores, {sum(bool(waits[t][0]) for t in times[:-1])} during waits")

        # At 200 us the PLL runs at 160 MHz. A wait of one is already too long.
        source = work / "200"
        manifest, part, path = cpu_part(source)
        cpu = bytearray(path.read_bytes())
        struct.pack_into("<Q", cpu, 451, 1)
        path.write_bytes(cpu)
        part["sha256"] = hashlib.sha256(cpu).hexdigest()
        (source / "snapshot.json").write_text(json.dumps(manifest))
        result = run(["--restore", source])
        if not result.returncode or b"invalid CPU wait" not in result.stderr or b"FINAL " in result.stderr:
            raise AssertionError(f"{result.stdout!r} {result.stderr!r}")


if __name__ == "__main__":
    main()

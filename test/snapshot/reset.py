"""Restore around each reset and compare the next boundary byte for byte."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from run import HALT, PRIVILEGE, compare, word


def main():
    exe, memory, config, elf = map(Path, sys.argv[1:])
    # At 1 MHz one shared microsecond is one clock. These are the reset
    # boundaries of the prebuilt guest, before the first instruction back.
    resets = (118, 274, 451, 629, 815, 990, 1177, 1361, 1537)
    times = sorted(t + offset for t in resets for offset in (-2, -1, 0, 1))
    times += [1539, 1540, 1541, 1542, 1543]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        settings = work / "device.txt"
        settings.write_text(Path(config).read_text().replace("DEVICE_CPU_FREQ 160", "DEVICE_CPU_FREQ 1") +
                            "DEVICE_CONFIG_CONSOLE_STDIN 0\nDEBUG_FUNC_MAX_BATCH_CLOCKS 7\n")
        machine = ["--machine", "-c1", "-m", memory, "-d", settings, "-t16000", elf]

        def run(options):
            result = subprocess.run([exe, "--max-delay-usec", "1", *options, *machine],
                                    cwd=work, capture_output=True, timeout=50)
            if result.returncode or b"SELFTEST PASS\n" not in result.stdout:
                raise AssertionError(f"{result.stdout!r} {result.stderr!r}")

        saves = [arg for t in times for arg in ("--save", f"{t}us:{work / str(t)}")]
        run(saves)
        for index, t in enumerate(resets):
            path = work / str(t)
            parts = json.loads((path / "snapshot.json").read_text())["machines"][0]["parts"]
            cpu = (path / next(p["file"] for p in parts if p["kind"] == "cpu")).read_bytes()
            expected = bytes((index == 1, index == 0))
            if (cpu[460:462] != expected or cpu[HALT] != (index >= 2) or
                    word(cpu, PRIVILEGE) != (0 if index == 0 else 3) or word(cpu, 462) != 0x40380000):
                raise AssertionError(f"Unexpected state at {t}us")
        for t, next_time in zip(times, times[1:]):
            output = work / f"restored-{t}"
            run(["--restore", work / str(t), "--save", f"{next_time}us:{output}"])
            diff = compare(work / str(next_time), output)
            if diff:
                raise AssertionError(f"{t}us to {next_time}us: {diff}")
        print(f"{len(times) - 1} restores, including both pending software resets")


if __name__ == "__main__":
    main()

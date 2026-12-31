"""Two machines on a radio. Save after transmission, before delivery."""
from pathlib import Path
import subprocess
import sys
import tempfile

from bluetooth import PREBUILT, MEMORY, check, configurations, configure, files


def run(athrill, bus, work, settings, restore=False):
    args = [athrill, "--device-bus", bus, "--bus-config", "buses.json", "--max-delay-usec", "10"]
    if restore:
        args += ["--restore", "middle", "--save", "3000us:again"]
    else:
        args += ["--save", "500us:middle", "--save", "3000us:end"]
    for role in ("advertise", "scan"):
        program = PREBUILT / ("esp32c3-bluetooth-" + role + ".elf")
        config = work / (role + ".txt")
        configure(config, PREBUILT / "esp32c3-bluetooth-bus.dtb", program, settings)
        args += ["--machine", "-c1", "-m", MEMORY, "-d", config, "-t", "120040",
                 "--console-log", role + ".log", program]
    result = subprocess.run(args, cwd=work, capture_output=True, timeout=30)
    check(result.returncode == 0, result.stdout + result.stderr)
    return [(work / (role + ".log")).read_bytes() for role in ("advertise", "scan")]


def main():
    athrill, bus = (Path(path).resolve() for path in sys.argv[1:3])
    report = b"C3 heard C3 at C0:00:00:00:00:02\n"
    for settings in configurations(sys.argv[3:]):
        with tempfile.TemporaryDirectory() as name:
            work = Path(name)
            (work / "buses.json").write_text('{"buses":[{"name":"air","type":"radio","cycle_us":1000}]}')
            record = run(athrill, bus, work, settings)
            check(record == [b"C3 advertising\n", b"C3 scanning\n" + report], b"".join(record))
            restored = run(athrill, bus, work, settings, restore=True)
            check(restored == [b"", report], b"".join(restored))
            check(files(work / "end") == files(work / "again"), b"Different state after restore")
    print("The scanner heard the advertisement before and after restoring both machines")


if __name__ == "__main__":
    main()

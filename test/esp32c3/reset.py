"""Compare the console and final hart state across clock settings."""
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console as console_output


def main():
    exe, memory, config, elf, program = sys.argv[1:]
    limit = 200 if program == "reset" else 1100
    reference = None
    with tempfile.TemporaryDirectory(dir=".") as directory:
        settings = Path(directory) / "device.txt"
        for batch in (1, 7, 1024):
            for skip, ticks in ((0, 0), (1, 0), (0, 1), (1, 1)):
                settings.write_text(Path(config).read_text() +
                                    f"DEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n"
                                    f"DEVICE_CONFIG_DEVICE_TICK_SKIP {ticks}\n"
                                    f"DEBUG_FUNC_MAX_BATCH_CLOCKS {batch}\n")
                result = console_output.run([exe, "-c1", "-m", memory, "-d", settings, "-t1600000", elf], timeout=30)
                final = re.search(rb"^FINAL minstret=(\d+) .* priv=3 halt=1 .* mcause=0x0+$", result.stderr, re.M)
                label = f"batch={batch} skip={skip} ticks={ticks}"
                output = result.stdout.partition(b"DEBUG_FUNC_FT_LOG_SIZE=")[2].partition(b"\n")[2]
                console, _, timeout = output.partition(b"EXIT for timeout(")
                # The reset guest ends in an unbounded sleep. The clock guest
                # keeps a ten-clock timer deadline through its final sleep.
                if (f"key=DEVICE_CONFIG_DEVICE_TICK_SKIP value={ticks}\n".encode() not in result.stdout + result.stderr or
                        result.returncode != 1 or not final or not 0 < int(final[1]) < limit or
                        b"cannot reset" in result.stderr or
                        console != b"SELFTEST PASS\n" or
                        (program == "clock" and timeout != b"1600000).\n")):
                    raise SystemExit(f"{label} {result.stdout[-500:]!r} {result.stderr[-500:]!r}")
                if reference is None:
                    reference = console, final[0]
                if (console, final[0]) != reference:
                    raise SystemExit(f"{label} {final[0]!r} != {reference!r}")
                print(label, output.decode().strip(), final[0].decode())


if __name__ == "__main__":
    main()

"""Compare the guest's final hart state across clock settings."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    exe, memory, config, elf = sys.argv[1:]
    reference = None
    with tempfile.TemporaryDirectory(dir=".") as directory:
        settings = Path(directory) / "device.txt"
        for batch in (1, 7, 1024):
            for skip in (0, 1):
                settings.write_text(Path(config).read_text() +
                                    f"DEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n"
                                    f"DEBUG_FUNC_MAX_BATCH_CLOCKS {batch}\n")
                result = subprocess.run([exe, "-c1", "-m", memory, "-d", settings, "-t1600000", elf],
                                        capture_output=True, timeout=30)
                final = re.search(rb"^FINAL minstret=(\d+) .* priv=3 halt=1 .* mcause=0x0+$", result.stderr, re.M)
                label = f"batch={batch} skip={skip}"
                if (result.returncode != 1 or not final or not 0 < int(final[1]) < 200 or
                        b"cannot reset" in result.stderr or
                        result.stdout.count(b"SELFTEST PASS\n") != 1 or b"SELFTEST FAIL" in result.stdout):
                    raise SystemExit(f"{label} {result.stdout[-500:]!r} {result.stderr[-500:]!r}")
                if reference is None:
                    reference = final[0]
                if final[0] != reference:
                    raise SystemExit(f"{label} {final[0]!r} != {reference!r}")
                print(label, final[0].decode())


if __name__ == "__main__":
    main()

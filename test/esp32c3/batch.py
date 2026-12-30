"""Compare every console byte, the final CPU state and the end clock with single stepping."""
from difflib import unified_diff
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import console as console_output


def run(exe, memory, config, elf, plugin, batch, skip, jit):
    label = f"plugin={bool(plugin)} batch={batch or 'default'} skip={skip}"
    with tempfile.TemporaryDirectory() as directory:
        settings = Path(directory) / "device.txt"
        text = Path(config).read_text() + f"DEBUG_FUNC_ENABLE_SKIP_CLOCK {skip}\n"
        if jit:
            text += "DEVICE_CONFIG_RISCV_JIT 1\n"
        if batch:
            text += f"DEBUG_FUNC_MAX_BATCH_CLOCKS {batch}\n"
        if plugin:
            text += f"DEVICE_CONFIG_DEVICE_PLUGIN_0 vendor%2Cplugin={plugin}\n"
        settings.write_text(text)
        result = console_output.run([exe, "-c1", "-m", memory, "-d", str(settings), "-t1600000", elf], timeout=60)
    console = result.stdout.partition(b"BATCH START\n")[2]
    final = re.search(rb"^FINAL .* halt=1 .* mcause=0x0000000080000003$", result.stderr, re.M)
    ticks = re.search(rb"^TICKS (\d+)$", result.stderr, re.M)
    # The background runner exits with status 1 at the requested clock.
    if (result.returncode != 1 or not final or not ticks or
            not console.endswith(b"SELFTEST PASS\nEXIT for timeout(1600000).\n") or
            b"SHA 00000000 bf1678ba " not in console or
            console.count(b"." * 128 + b"\nUART ") != 2 or
            b"RX 00000002 00004142 " not in console or b"RX after 00000000 00000001 " not in console):
        raise SystemExit(f"{label} exit={result.returncode}\n{result.stdout[-1000:]!r}\n{result.stderr[-1000:]!r}")
    if jit and batch is None:
        report = re.search(rb"^INFO: JIT blocks run=[1-9]\d* .*$", result.stderr, re.M)
        if not report:
            raise SystemExit(f"{label} no JIT blocks executed")
        print(report[0].decode())
    print(f"{label} ticks={int(ticks[1])}")
    return console + final[0] + b"\n", int(ticks[1])


def main():
    jit = sys.argv[1] == "--jit"
    exe, memory, config, elf, *plugins = sys.argv[2 if jit else 1:]
    reference = run(exe, memory, config, elf, None, 1, 0, False)[0] if jit else None
    counts = {}
    for plugin in [None, *plugins]:
        for batch in (1, 2, 7, None):
            for skip in (0, 1):
                output, ticks = run(exe, memory, config, elf, plugin, batch, skip, jit)
                if reference is None:
                    reference = output
                    print(reference.decode())
                if output != reference:
                    diff = unified_diff(reference.decode().splitlines(), output.decode().splitlines(),
                                        fromfile="batch=1 skip=0", tofile=f"batch={batch} skip={skip}")
                    raise SystemExit("\n".join(diff))
                counts[bool(plugin), batch, skip] = ticks
    # A plugin restores the old rule for the same guest and batch length.
    for skip in (0, 1):
        if counts[False, 1, skip] != counts[bool(plugins), 1, skip]:
            raise SystemExit("Single stepping took different numbers of ticks")
        baseline = counts[bool(plugins), None if plugins else 1, skip]
        if counts[False, None, skip] >= baseline:
            raise SystemExit("Built-in reads did not save any ticks")
    if counts[False, 1, 1] >= counts[False, 1, 0]:
        raise SystemExit("The final sleep did not skip any clocks")


if __name__ == "__main__":
    main()

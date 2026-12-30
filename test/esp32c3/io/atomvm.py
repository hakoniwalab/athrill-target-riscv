"""Run one of the AtomVM programs of this folder on the unchanged AtomVM, and check its output and its pins.

atomvm.py <athrill3> <memory map> <device tree> <pin_log module> <flash image> <ELF of the mask ROM> <program.avm>
          <0 or 1: tick skipping> [--jit]
"""
import os
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import console

PROGRAM_AT, PROGRAM_SPACE = 0x210000, 0x100000
CLOCKS = 320000000  # two seconds


def check(ok, what):
    if not ok:
        raise SystemExit(f"FAILED: {what}")


def near(value, expected, tolerance, what):
    check(abs(value - expected) <= tolerance, f"{what}: {value}, not {expected} +- {tolerance}")


def gpio_blink(lines, pins):
    check(lines == ["{button,high}", "{pressed,9,low}", "{pressed,9,high}", "done"], lines)
    check([level for _, level in pins["GPIO9"]][-2:] == [0, 1], pins["GPIO9"])
    for (time, _), expected in zip(pins["GPIO9"][-2:], (1.5, 1.6)):
        near(time, expected, 1e-4, "button")
    # Four blinks. The program writes GPIO 5 before gpio:init/1 too: JTAG has the pin then, and nothing is seen.
    lamp, other = pins["GPIO5"], pins["GPIO2"]
    check([level for _, level in lamp] == [1, 0] * 4, lamp)
    check([level for _, level in other] == [1, 0, 1, 0, 1, 0, 1], other)
    for (start, _), (end, _) in zip(lamp, lamp[1:]):
        near(end - start, 0.05, 0.001, "blink")
    for (time, _), (after, _) in zip(lamp[1:], other):
        check(0 < after - time < 1e-5, f"GPIO 2 follows GPIO 5: {lamp} {other}")


def pwm_fade(lines, pins):
    check(lines == ["{timer,ok}", "{channel,ok}", "{freq,1000}", "{duty,768}", "{stop,ok}", "done"], lines)
    edges = pins["GPIO5"]
    rising = [time for time, level in edges if level]
    widths = [end - start for (start, level), (end, _) in zip(edges, edges[1:]) if level]
    # 20 ms, the fade and 200 ms. The last pulse can end with ledc:stop.
    check(len(rising) > 200, f"{len(rising)} periods")
    for start, end in zip(rising, rising[1:]):
        near(end - start, 0.001, 2e-6, "period")
    for width in widths[:18]:
        near(width, 0.00025, 2e-6, "a quarter")
    for width in widths[-60:-1]:
        near(width, 0.00075, 2e-6, "three quarters")
    middle = widths[18:-60]
    check(all(a <= b + 2e-6 for a, b in zip(middle, middle[1:])) and len({round(w * 1e6) for w in middle}) > 20,
          f"fade {middle}")


def i2c_talk(lines, pins):
    check(lines == ["{who_am_i,{ok,<<16>>}}", "{write,ok}", '{same,true,<<"thirty-two bytes make one page.">>}',
                    "{nobody,{error,esp_fail}}", "done"], lines)


def adc_read(lines, pins):
    # AtomVM's name of the attenuation, and the board's millivolts
    for line, (pin, attenuation, voltage, top) in zip(lines, [
            (0, "db_0", 550, 750), (1, "db_2_5", 825, 1050), (2, "db_6", 1650, 1300), (3, "db_11", 3300, 2500)]):
        match = re.fullmatch(r"\{%d,%s,\{ok,\{(\d+),(\d+)\}\}\}" % (pin, attenuation), line)
        check(match, line)
        raw, millivolts = map(int, match.groups())
        if voltage <= top:
            near(millivolts, voltage, 10, line)
        else:  # more than the attenuation can take
            check(raw == 4095 and top <= millivolts < voltage, line)
    check(len(lines) == 5 and lines[-1] == "done", lines)


def spi_talk(lines, pins):
    check(lines == ["{id,<<0,127,127,127,127,127,127,194,34,8>>}", "{same,true,203}", "{channel_1,1024}", "done"], lines)


def main():
    jit = sys.argv[-1] == "--jit"
    exe, memory, tree, plugin, flash, rom, program, skip = sys.argv[1:-1] if jit else sys.argv[1:]
    program = Path(program)
    archive = program.read_bytes()
    check(len(archive) <= PROGRAM_SPACE, "the program is too large")
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        work = Path(directory)
        image = bytearray(Path(flash).read_bytes())
        end = PROGRAM_AT + PROGRAM_SPACE
        image += b"\xff" * (end - len(image))
        image[PROGRAM_AT:end] = archive.ljust(PROGRAM_SPACE, b"\xff")
        (work / "flash.bin").write_bytes(image)
        # Commas and colons reach the setting only through the environment.
        environment = dict(os.environ, PIN_LOG=f"test,pin-log={plugin}", BUTTONS="1500:boot:down,1600:boot:up")
        config = work / "device.txt"
        config.write_text(f"DEVICE_CONFIG_DEVICE_TREE {tree}\nDEVICE_CONFIG_FLASH_main {work / 'flash.bin'}\n"
                          "DEVICE_CONFIG_DEVICE_PLUGIN_0 {PIN_LOG}\nDEVICE_CONFIG_BUTTON_EVENTS {BUTTONS}\n"
                          "DEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CPU_FREQ 160\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\n"
                          f"DEVICE_CONFIG_DEVICE_TICK_SKIP {skip}\n" + ("DEVICE_CONFIG_RISCV_JIT 1\n" if jit else ""))
        result = console.run([exe, "-c1", "-m", memory, "-d", str(config), f"-t{CLOCKS}", rom],
                             env=environment, timeout=200)
    output = result.stdout.decode(errors="replace")
    errors = result.stderr.decode(errors="replace")
    print(output, errors, sep="\n")
    # athrill3 without --machine returns 1 at the end of -t.
    check("EXIT for timeout" in output + errors and "Starting application..." in output, f"exit code {result.returncode}")
    check(not jit or re.search(r"JIT blocks run=[1-9]", errors), "no JIT blocks ran")
    lines = [line for line in output.split("Starting application...", 1)[1].splitlines()
             if line.startswith("{") or line == "done"]
    pins = {"GPIO5": [], "GPIO9": [], "GPIO2": []}
    for name, level, time in re.findall(r"PIN (\w+)=(\d) at ([\d.]+) s", errors):
        pins[name].append((float(time), int(level)))
    {f.__name__: f for f in (gpio_blink, pwm_fade, i2c_talk, adc_read, spi_talk)}[program.stem](lines, pins)
    print(f"{program.stem}, tick skipping {skip}{", JIT" if jit else ""}: PASS")


if __name__ == "__main__":
    main()

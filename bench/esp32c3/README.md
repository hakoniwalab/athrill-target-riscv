# Speed of ESP32-C3 emulators

`run.py` times three calculations and the start of AtomVM on Athrill with its two ways to go faster, and, if you name
them, on [esp-emulator](https://github.com/espressif/esp-emulator) and
[esp32sim](https://github.com/mikroverk/esp32sim). It prints two tables in Markdown.

What it measures is how fast an emulator calculates on your computer. It says nothing about the speed of a real chip.

| Program | What it does |
| --- | --- |
| `tables` | fills and sorts a table, CRC-32 bit by bit, follows a linked list, multiplies, divides |
| `chain` | 128 instructions in a row, each needs the result of the one before |
| `calls` | sorts a list through a function pointer, multiplies small matrices, a state machine on text, CRC-16 |

The [README](../../README.md#speed-of-the-esp32-c3) has our result, measured with v0.3.0.

## Repeat it

You need git, CMake 3.16, a C and C++ compiler, pkg-config, libyaml, clang with RISC-V, lld, Python 3.10, and Rust for
esp32sim. For pkg-config and libyaml: `brew install pkgconf libyaml` or `apt install pkg-config libyaml-dev`.
Start in an empty directory. Everything stays in it.

**1. Athrill.** `versions.txt` has the commits that belong together.

```sh
git clone https://github.com/hakoniwalab/athrill-target-riscv.git
git clone https://github.com/toppers/athrill.git
git clone https://github.com/hakoniwalab/athrill-device.git
git clone https://github.com/zherczeg/sljit.git
for name in athrill athrill-device sljit; do
  git -C $name checkout -q $(awk -v name=$name '$1 == name { print $2 }' athrill-target-riscv/versions.txt)
done

cmake -S athrill-target-riscv -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DRISCV_XLEN=32 -DRISCV_ESP32C3=ON -DATHRILL_ENABLE_JIT=ON -DATHRILL_ENABLE_POLL_FAST_FORWARD=ON \
  -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_SOURCE_DIR=$PWD/athrill \
  -DATHRILL_DEVICE_DIR=$PWD/athrill-device -DATHRILL_SLJIT_DIR=$PWD/sljit
cmake --build build --parallel 4
```

**2. The ROM of the chip, and AtomVM with `hello_world`.** They are not part of Athrill.

```sh
curl -LO https://github.com/espressif/esp-rom-elfs/releases/download/20260528/esp-rom-elfs-20260528.tar.gz
tar xzf esp-rom-elfs-20260528.tar.gz esp32c3_rev3_rom.elf

curl -LO https://github.com/atomvm/AtomVM/releases/download/v0.6.6/AtomVM-esp32c3-v0.6.6.img
curl -LO https://github.com/atomvm/AtomVM/releases/download/v0.6.6/hello_world-v0.6.6.avm
cp AtomVM-esp32c3-v0.6.6.img atomvm.bin
dd if=hello_world-v0.6.6.avm of=atomvm.bin bs=65536 seek=33 conv=notrunc
```

**3. The other two emulators.** Leave out one, or both, and its option in step 4. This is esp-emulator for a Mac with
Apple silicon. Its [release](https://github.com/espressif/esp-emulator/releases/tag/v1.7.0) has the other systems.

```sh
curl -LO https://github.com/espressif/esp-emulator/releases/download/v1.7.0/esp-emu-1.7.0-aarch64-apple-darwin.tar.gz
tar xzf esp-emu-1.7.0-aarch64-apple-darwin.tar.gz --strip-components 1

git clone https://github.com/mikroverk/esp32sim.git
git -C esp32sim checkout -q d2f515c4959b33cae645e3f8885925f9360f42d1
cargo build --release --locked --manifest-path esp32sim/cli/Cargo.toml --target-dir esp32sim-build
```

**4. Measure**, with nothing else running. It takes about five minutes.

```sh
athrill-target-riscv/bench/esp32c3/run.py --athrill build/athrill3 \
  --board athrill-device/boards/esp32c3/esp32c3.dtb --rom esp32c3_rev3_rom.elf --atomvm atomvm.bin \
  --esp-emu ./esp-emu --esp32sim esp32sim-build/release/esp32sim-c3 \
  --version "esp-emulator 1.7.0" --version "esp32sim d2f515c"
```

If clang or lld has another name on your computer, add `--cc "<clang> --target=riscv32-unknown-elf"` and `--ld <ld.lld>`.
`--rounds 1 --max-load 99` is a quick try on a busy computer.

## What is measured

- The time is the CPU time of the emulator's process.
- Each program runs at two lengths. The difference in time divided by the difference in clocks leaves out the start
  and the end of the process. These programs take one clock per instruction in all of these emulators.
- The emulators run in turn, five rounds after one that does not count. The tables show the median and, in
  parentheses, the least.
- All emulators must print the same clocks and the same result, or the script stops.
- One more process stays busy during the measurement. esp-emulator sleeps between its steps to keep the pace of the
  chip. Without a busy neighbour the computer lowers its clock then, and esp-emulator would look up to four times slower
  than it is. The other emulators take the same time with it and without.
- It refuses to start while the load average is above 2.
- The three columns of Athrill are the same program with other settings: `DEVICE_CONFIG_RISCV_JIT` and
  `DEVICE_CONFIG_POLL_FAST_FORWARD`, which counts the turns of a loop that waits for the UART at once
  ([how](https://github.com/toppers/athrill/blob/master/docs/poll-fast-forward.md)). A build without the JIT interprets
  about 10% faster.
- All three also have `DEVICE_CONFIG_DEVICE_TICK_SKIP 1`, which leaves out the ticks of devices that wait for nothing.
  It is off unless you set it. The row "the same, with every tick" is the start of AtomVM without it. The script stops if the
  console, the final clocks or the final registers differ between any of Athrill's settings.

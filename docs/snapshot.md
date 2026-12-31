# RISC-V snapshots

The ESP32-C3 can save a machine at a shared time boundary and resume it with
`athrill3 --machine`. Build with `ATHRILL_ENABLE_MULTI_INSTANCE=ON`,
`RISCV_XLEN=32` and `RISCV_ESP32C3=ON`. Use the same program, board, memory
map, settings and `--max-delay-usec` for both runs. The format can change.

For snapshots with the JIT, also build with `-DATHRILL_ENABLE_JIT=ON` and set
`DEVICE_CONFIG_RISCV_JIT 1` in the machine's device configuration. The host
records this setting in `snapshot.json` under `must_match` and refuses a restore
if you add, remove or change it. At the same clock, the saved state files are
byte-identical with and without the JIT. The manifest differs by the setting.

## AtomVM

With the ROM and the flash image of the [README](../README.md#running-an-esp-idf-or-atomvm-image), save while
AtomVM starts, and go on from there as often as you like:

```sh
run="--machine -c1 -m test/esp32c3/memory.txt -d device_config.txt -t 200000000 esp32c3-rom.elf"
athrill3 --save 400ms:ready $run
athrill3 --restore ready $run
```

The second run resumes in the middle of the start, even of a line, and
prints `hello_world`.
CTest `snapshot-esp32c3-atomvm-skip-0` and `-1` restore at ten moments, from the mask ROM to AtomVM.
`snapshot-esp32c3-wifi` restores at 15 moments of a program that joins a Wi-Fi network and sends data. That works while the other end is in the
simulation. With a cable of the host, `DEVICE_CONFIG_WIFI_TCP_PORT`, a restore ends the connection, and the chip joins again by itself.

## Bluetooth LE

The `bluetooth` part records the size and hash of the ELF for the companion ROM when configured. Restore needs the same ELF and rebuilds the redirects at startup. The board saves the callbacks, task handle and packets in progress.

CTest `esp32c3-bluetooth` restores during both directions of a packet exchange. `esp32c3-bluetooth-bus` saves both machines after transmission and before delivery of an advertisement.

## Two machines with their I/O running

`test/esp32c3/io_test.c` keeps GPIO, LEDC, I2C, SPI, DMA and ADC busy at the same time, driven by interrupts and
without the ROM. CTest `snapshot-esp32c3-io-skip-0` and `-1` run two machines with it, whose buttons are pressed at
different times. They save at 21 moments, restore 20 of them, and compare every file of the next save, both consoles
and the end. The board is that of the [AtomVM programs](../README.md#gpio-pwm-i2c-adc-and-spi-from-atomvm).

## Try the SRAM guest

The guest and its board are in `test/prebuilt`. The guest uses the same startup and
linker script as the UART test; its board has UART0 and SYSTIMER. From the
target checkout, set `build` to the configured C3 build directory.

```sh
build=../out/c15-c3
cmake --build "$build" -j1
ctest --test-dir "$build" -R 'state-fields|snapshot-esp32c3' --output-on-failure
```

`test/prebuilt/build.sh` builds the guest and the board again. The tests compare every file after each restore.
The `snapshot-esp32c3-jit-skip-0` and `-1` tests include a save inside the checksum loop
after the guest overwrites code in SRAM. They and `snapshot-esp32c3-atomvm-jit-skip-0`
and `-1` also compare saves at the same clocks with the JIT on and off.

To try one pair of saves, use fresh directory names.

```sh
printf 'DEVICE_CPU_FREQ 160\nDEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_DEVICE_TREE %s\n' \
  "$PWD/test/prebuilt/esp32c3-snapshot.dtb" > "$build/snapshot-device.txt"
run() {
  "$build/athrill3" --max-delay-usec 1 "$@" --machine -c1 \
    -m test/snapshot/memory.txt -d "$build/snapshot-device.txt" -t 80500 \
    test/prebuilt/esp32c3-snapshot.elf
}
run --save 500us:ready --save 501us:first
run --restore ready --save 501us:second
diff -r first second
```

## Contents and refusals

The CPU part saves x1–x31, PC, privilege, all CSRs, both internal counters,
halt state and the pending device access flag. RV64 adds the floating-point
registers and FCSR. The C3 interrupt matrix has its own part. Loading it
recomputes the pending interrupt without waking the hart. Athrill saves the
clock, memory, console and board models.

The ESP32-C3 CPU part is version 3. It saves the initial PC and the pending
CPU and system reset flags. A pending request takes effect after the next
device tick. Restore rejects conflicting requests and a misaligned or
invalid start address. `snapshot-esp32c3-reset` compares the next save after
each of 40 restores, including both pending software resets.

The CPU part also saves the remaining wait (`busy`). A write that speeds
up the CPU can still be waiting at the previous rate. In that case the
part includes the old period. The CPU check rejects a halted hart with a
wait and a wait that reaches the saved old period. The system model reports
the current rate after the CPU part loads. Restore then checks the wait
against that rate, or the longer old period for a clock write, before
running. `snapshot-esp32c3-clock` compares 40 restores, including a save
during a clock change.

x0 is always zero. Decode pages, memory windows, PMP caches and instruction
scratch are rebuilt or cleared. After restore the JIT starts with empty page
tables and translates blocks again from the restored code. Saving clears the memory window and lookup
hints so both runs start their next access the same way.

RV64 and plain RV32 map a PLIC, which still lacks snapshot support. Saves
also fail for active RISC-V tracing, failed machines or devices, and board
models without state support. Restore checks the CPU type, version, register
values and the usual Athrill snapshot requirements before running.

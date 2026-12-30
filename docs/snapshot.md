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
run="--machine -c1 -m test/esp32c3/memory.txt -d device_config.txt -t 80000000 esp32c3-rom.elf"
athrill3 --save 400ms:ready $run
athrill3 --restore ready $run
```

The second run goes on in the middle of the start, even of a line, and prints `hello_world` after about 0.2 s, without the start from the
mask ROM, which takes about 1.5 s (Apple silicon).
CTest `snapshot-esp32c3-atomvm-skip-0` and `-1` restore at ten moments, from the mask ROM to AtomVM.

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

x0 is always zero. Decode pages, memory windows, PMP caches and instruction
scratch are rebuilt or cleared. After restore the JIT starts with empty page
tables and translates blocks again from the restored code. Saving clears the memory window and lookup
hints so both runs start their next access the same way.

RV64 and plain RV32 map a PLIC, which still lacks snapshot support. Saves
also fail for active RISC-V tracing, failed machines or devices, and board
models without state support. Restore checks the CPU type, version, register
values and the usual Athrill snapshot requirements before running.

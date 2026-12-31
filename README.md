# Athrill RISC-V target

The RV64 target of [Athrill](https://github.com/toppers/athrill). It runs firmware built for the AIFoundry / OpenHW
Foundation **Erbium** board unchanged: **PX4** on NuttX, flown in SIH or with the Hakoniwa Drone x500 in MuJoCo, and
**Zephyr** applications built for Zephyr's own `erbium` board.

| Firmware | What is shown |
| --- | --- |
| PX4 `aifoundry_erbium_default` (upstream PX4 board target) | SIH quadcopter on NuttX; MAVLink to QGroundControl in the `_mavlink` build |
| PX4 `aifoundry_erbium_hakoniwa` | flies the Hakoniwa Drone x500 (Processor-in-the-Loop), [docs/hakoniwa.md](docs/hakoniwa.md) |
| Zephyr `hello_world`, `synchronization`, `philosophers`, built for Zephyr's `erbium` | run unchanged on the same board, [examples/zephyr](examples/zephyr) |

The board comes from its Devicetree, athrill-device's `boards/erbium/erbium.dtb`, which includes Zephyr's
`openhwgroup/erbium.dtsi`. PX4 and Zephyr run on the same blob; nothing in Athrill is specific to either.
The [STM32 target](https://github.com/hakoniwalab/athrill-target-stm32) does the same on Cortex-M7, with PX4,
ArduPilot and Zephyr.

Prebuilt `athrill3` (macOS arm64, Linux x86_64), the three PX4 ELFs (`aifoundry_erbium_default`, `_mavlink`,
`_hakoniwa`) and the Zephyr sample ELFs:
[Release v0.2.0](https://github.com/hakoniwalab/athrill-target-riscv/releases/tag/v0.2.0).

See the [configuration reference](docs/configuration.md) for every Erbium target parameter and the link to the
common Athrill options, memory map, and core parameters.

## Status

- **ISA:** RV64IMFC with Zicsr and Zifencei; Machine and User mode
  (`ecall`, `ebreak`, `mret`, `wfi`); 16 PMP entries (OFF, TOR, NA4, NAPOT).
  Supervisor CSRs are stored but Supervisor mode is not used yet.
- **RV32** (`-DRISCV_XLEN=32`, a build of its own): a plain RV32IMC hart with
  Zicsr, Zifencei and Zicntr without `time`, Machine and User mode and 16 PMP
  entries, without FPU or a board. Misaligned loads and stores
  trap, `mstatus.MPRV` reads 0, and the CSRs are in
  `src/cpu/cpu_exec/csr_rv32.c`. The RV64 build does not contain this code.
- **Erbium behaviour** (default, `-DRISCV_ERBIUM_COMPAT=ON`): misaligned scalar
  loads/stores are allowed, cycle/retired-instruction CSRs read 0, and
  `fence.i`, `fdiv.s`, `fsqrt.s` and the 64-bit FP conversions raise the
  Erbium-specific cause 30; denormal inputs and results are flushed to zero,
  and a denormal input is reported in fcsr bit 31.
  `-DRISCV_ERBIUM_COMPAT=OFF` builds the standard RV64 behaviour used for
  comparisons with the Sail model.
- **Devices:** the board comes from a Devicetree
  (`DEVICE_CONFIG_DEVICE_TREE`, [athrill-device](https://github.com/hakoniwalab/athrill-device)
  `boards/erbium/erbium.dtb`): the Erbium UART (16-character TX FIFO sending
  one character every 30 clocks of the virtual clock, RX FIFO, TX-empty and
  RX interrupts), the machine timer (`mtime`/`mtimecmp`) and the system
  registers are athrill-device models. The target keeps the hart's local
  interrupts, the PLIC and a bring-up byte output register at `0x10000000`.
  The build needs athrill-device next to this checkout
  (`-DATHRILL_DEVICE_DIR` to place it elsewhere). On Erbium every device
  register access ends the CPU batch. On the ESP32-C3 without plugins,
  models call `end_batch` for reads that need a tick before the next instruction.
- **Software:** NuttX `minion:nsh` boots, NuttX `ostest` passes, PX4
  `aifoundry_erbium_default` runs (see [PX4](#px4)), and Zephyr's samples run (see [Zephyr](#zephyr)).
- **Decoder:** mask/match tables generated from `riscv-opcodes` (see below),
  a two-level cold decoder, and a decode cache with one array of decoded
  instructions per 4 KiB code page (two-byte granularity), allocated on
  first execution. A cache hit is reused only at the same
  privilege and PMP setting it was fetched with, and only when the
  instruction bytes are unchanged. In batched execution, runs of cached
  instructions up to the next jump or system instruction (through
  conditional branches not taken) execute as one block without
  per-instruction checks; a store into a block's code
  drops it. Results and clocks are the same as one instruction at a time.

## ESP32-C3 CPU

Build with `-DRISCV_XLEN=32 -DRISCV_ESP32C3=ON` to select the ESP32-C3 hart.
The option defaults to off. In `memory.txt`, map both addresses of each
internal memory you use. SRAM 1 (384 KiB) starts at `0x3fc80000` and
`0x40380000`. ROM 1 (128 KiB) starts at `0x3ff00000` and `0x40040000`.
Each data-bus range needs its own region. The instruction-bus region can
include ROM 0. The two addresses share the loaded bytes. The flash window
(8 MiB at `0x3c000000` and `0x42000000`) works the same way: map it as ROM.
Only device models write it.

The mask ROM uses CSRs that the Technical Reference Manual does not list:
`ustatus`, `utvec`, `uepc` and `ucause`, which are only kept, and the
performance counter registers at `0x800` to `0x802` too.

Triggers never fire. The performance counter counts only CYCLE and INST.
The interrupt controller
is a model of athrill-device; `src/device/intc/esp32c3_intc.c` connects it, and
`mip` holds the one interrupt that it offers. The CPU GPIO CSRs have
no pin connections and input reads zero. The emulator accepts accesses
through the instruction bus that are narrower than a word or lack word
alignment. The chip requires aligned word accesses there.

The board is `boards/esp32c3` of athrill-device. Its README says what is modelled
and what only keeps its registers.

### CPU clock

`DEVICE_CPU_FREQ` sets the simulation clock in MHz. The ESP32-C3 starts at
20 MHz. The system registers select the divided crystal, RC_FAST or the PLL
at 80 or 160 MHz. This needs athrill-device ABI 1.39 and its system model.

Each instruction runs on the first of N clocks, where N is the simulation
frequency divided by the CPU frequency, rounded to the nearest integer
with a minimum of one. A clock write uses the old rate. The next instruction
uses the new one. Devices keep running during the wait. Interrupts are
taken after it. A halt ends it immediately. The wait adds nothing to the
instruction counters.

In interactive mode (`-i`), `next` advances one simulation clock. At 20 MHz
with `DEVICE_CPU_FREQ 160`, seven steps after an instruction leave the PC
in place. `elaps` shows the instruction count and the simulation clocks.

### Resets

Software and watchdog resets restart the hart at the ELF entry. With the mask
ROM this is the chip's reset vector. A program without the ROM starts again
at its own entry with its RAM as it is. Flash, SRAM and RTC RAM retain their
contents. A CPU reset leaves the devices and interrupt matrix running. Core
and system resets also reset the matrix and board devices. RTC_CNTL records
the cause, keeps STORE0 through CPU and core resets and clears it on a system
reset. The RTC timer continues throughout. A CPU reset keeps the selected
rate. Core and system resets restore 20 MHz. Every reset ends the wait.

The request ends the instruction batch. The reset takes effect after the
device tick, before the next instruction. The simulation clock continues
and the `FINAL` instruction count starts again at each reset.

### Running an ESP-IDF or AtomVM image

The start is that of the chip: the mask ROM loads the bootloader from the flash,
and the bootloader the application. Nothing in the image is changed. You need:

- **The mask ROM.** Get `esp32c3_rev3_rom.elf` from Espressif's
  [esp-rom-elfs](https://github.com/espressif/esp-rom-elfs/releases) and make a
  program of it. It is not part of Athrill.
- **The image of the flash**, up to 4 MB, from address 0. For AtomVM that is the image
  of a [release](https://github.com/atomvm/AtomVM/releases) with a program at
  `0x210000` (33 blocks of 64 KiB). For ESP-IDF, `esptool.py merge_bin` makes one.

```sh
tools/esp32c3_rom.py esp32c3_rev3_rom.elf esp32c3-rom.elf

cp AtomVM-esp32c3-v0.6.6.img flash.bin
dd if=hello_world-v0.6.6.avm of=flash.bin bs=65536 seek=33 conv=notrunc

cat > device_config.txt <<EOF
DEVICE_CONFIG_DEVICE_TREE <athrill-device>/boards/esp32c3/esp32c3.dtb
DEVICE_CONFIG_FLASH_main flash.bin
DEVICE_CPU_FREQ 160
DEBUG_FUNC_ENABLE_SKIP_CLOCK 1
EOF

athrill3 -c1 -m test/esp32c3/memory.txt -d device_config.txt -t200000000 esp32c3-rom.elf
```

```text
AtomVM init.
Starting application...
hello_world
AtomVM finished with return value: ok
```

The parts that wait for nothing need no tick. Build with
`-DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON` and add `DEVICE_CONFIG_DEVICE_TICK_SKIP 1`
to leave these ticks out. Both are off by default.

With these settings `-t` counts 160 MHz simulation clocks. The last AtomVM
log line reaches the console after about 74 million clocks.
The flash image is only read: what a program writes is gone at the end.

CMake registers the test `firmware-esp32c3-atomvm` when `<build>/firmware` has
`esp32c3-rom.elf` and `esp32c3-atomvm-flash.bin`, made as above.

A run can be saved and gone on from later: [docs/snapshot.md](docs/snapshot.md).

### Bluetooth LE

Enable `&bluetooth` in the board as in [bluetooth-board.dts](test/esp32c3/bluetooth-board.dts) and give the ELF of the program in `device_config.txt`:

```
DEVICE_CONFIG_ESP32_BLUETOOTH_ELF program.elf
```

The simulator redirects the ESP-IDF controller and VHCI calls to a 4 KiB companion ROM at `0x41ff0000`. It uses the program's FreeRTOS functions to run the callbacks on core 0. The ROM and the VHCI registers at `0x600f0000` are additions to the chip. The ELF needs its symbol table. With code, the simulator checks up to the first 16 bytes of each function. With symbols alone it redirects by address and prints a notice. A restore needs the same ELF.

The unmodified NimBLE examples `bleprph` and `blecent` of ESP-IDF 5.5.5 run this way: two ESP32-C3 connect, read, write and notify.

To let machines hear each other, give each `&bluetooth` node the same `athrill,bus` name and use `--device-bus` and `--bus-config` to provide a bus of that name and type `radio`. A restart of core 0 returns the configured controller to idle and clears its callbacks and task handle.

The [Bluetooth models](https://github.com/hakoniwalab/athrill-device/blob/main/docs/bluetooth.md) describe the radio bus and the commands. To rebuild the ROM, run `src/device/build_bluetooth_rom.sh` with clang, ld.lld, llvm-objcopy and llvm-nm.

### Wi-Fi

**This Wi-Fi has no password, by design. Give your program an empty one**, and it joins:

```erlang
network:start([{sta, [{ssid, <<"myssid">>}, {psk, <<>>}]}])
```

Keep the empty `psk`: AtomVM v0.6.6 crashes at the start of Wi-Fi if it is missing. If a program still has a password, it does not join, and
the simulator says so.

With `boards/esp32c3/esp32c3-wifi.dtb` instead of `esp32c3.dtb` the chip has Wi-Fi, and an access point `myssid` is near.
A small computer behind it gives an address and returns what it gets on port 7 of UDP and TCP. All of that is in the simulation, and each run
is the same.

`test/esp32c3/wifi.erl` joins, sends data and checks what comes back. The tests `firmware-esp32c3-wifi` and, with
`ATHRILL_ENABLE_MULTI_INSTANCE=ON`, `snapshot-esp32c3-wifi` need the files above. They also try another name and a
password, which the program must not get in with. `test/prebuilt` has the program packed.

To reach the host and the Internet instead: [the board's README](https://github.com/hakoniwalab/athrill-device/blob/main/boards/esp32c3/README.md#wi-fi).

### GPIO, PWM, I2C, ADC and SPI from AtomVM

`test/esp32c3/io` has five Erlang programs that use AtomVM's own `gpio`, `ledc`, `i2c`, `esp_adc` and `spi`
modules. They run on the same unchanged AtomVM. `test/prebuilt` has them packed (`.avm`), with their board.

| Program | What it does | It prints |
| --- | --- | --- |
| `gpio_blink` | blinks a lamp on GPIO 5 and one on GPIO 2, waits for a button on GPIO 9 | `{pressed,9,low}` |
| `pwm_fade` | 1 kHz on GPIO 5, a duty of 1/4 that fades to 3/4 in 100 ms | `{duty,768}` |
| `i2c_talk` | asks a magnetometer (IST8310) for its number, writes and reads an EEPROM (24LC64) | `{who_am_i,{ok,<<16>>}}` |
| `adc_read` | reads 0.55, 0.825, 1.65 and 3.3 V on GPIO 0 to 3, each with another attenuation | `{0,db_0,{ok,{2750,546}}}` |
| `spi_talk` | writes and reads a 32 KiB FRAM with DMA, reads an A/D converter (MCP3204) | `{same,true,203}` |

Start with the files of the last section. The program goes to the same place in the flash:

```sh
dd if=test/prebuilt/gpio_blink.avm of=flash.bin bs=65536 seek=33 conv=notrunc

cat > device_config.txt <<EOF
DEVICE_CONFIG_DEVICE_TREE test/prebuilt/esp32c3-io.dtb
DEVICE_CONFIG_FLASH_main flash.bin
DEVICE_CPU_FREQ 160
DEBUG_FUNC_ENABLE_SKIP_CLOCK 1
DEVICE_CONFIG_BUTTON_EVENTS {BUTTONS}
EOF

export BUTTONS=1500:boot:down,1600:boot:up
athrill3 -c1 -m test/esp32c3/memory.txt -d device_config.txt -t320000000 esp32c3-rom.elf
```

```text
Starting application...
{button,high}
{pressed,9,low}
{pressed,9,high}
done
```

`BUTTONS` says when the button is pressed and released, in milliseconds. `-t320000000` is two seconds.

The board is [`board.dts`](test/esp32c3/io/board.dts): the ESP32-C3 of athrill-device with a few parts more. For other
parts copy it, and compile it with `cpp` and `dtc` as `test/prebuilt/build.sh` does. For a program of your own you
need `erlc`, from Erlang/OTP 27 or later:

```sh
erlc +r27 my_program.erl
tools/avm_pack.py my_program.avm my_program.beam
```

- GPIO 4 to 7 belong to JTAG after a reset, on the chip as here. Call `gpio:init/1` before you use them as GPIO.
- I2C and SPI chips are children of `i2c0` and `spi2` in the board. The pin numbers in the program do not choose them.
- AtomVM numbers the chip select lines of SPI by the names of the devices, in alphabetical order.

With the ROM and the image in `<build>/firmware` CMake registers `esp32c3-atomvm-<program>-skip-0`, and `-skip-1` with
tick skipping. The tests also check the times of the pins, which `pin_log.c` prints.

### Test programs

`test/esp32c3/build.sh` builds small programs without the ROM and ESP-IDF:

```sh
test/esp32c3/build.sh <build>/firmware/esp32c3-uart-test.elf uart_test.c
test/esp32c3/build.sh <build>/firmware/esp32c3-interrupt-test.elf interrupt_test.c
test/esp32c3/build.sh <build>/firmware/esp32c3-batch-test.elf batch_test.c
test/esp32c3/build.sh <build>/firmware/esp32c3-reset-test.elf reset_test.c
test/esp32c3/build.sh <build>/firmware/esp32c3-clock-test.elf clock_test.c
test/esp32c3/build.sh <build>/firmware/esp32c3-poll-test.elf poll_test.c
```

The tests `firmware-esp32c3-uart`, `firmware-esp32c3-interrupt` and `esp32c3-batch` take
them from there, else from `test/prebuilt`. The batch test compares the console, final CPU
state and end clock with one instruction per batch and counts device ticks.
`esp32c3-reset` checks nine resets with clock skipping on and off and batch
limits of 1, 7 and 1024 clocks. `esp32c3-clock` uses the same settings to
check the CPU rate against SYSTIMER and `mpccr`, including interrupt and
reset handling.
With `-DATHRILL_ENABLE_POLL_FAST_FORWARD=ON` there is also `esp32c3-poll`: many kinds of waiting loops, at three CPU
clocks, give the same results with and without `DEVICE_CONFIG_POLL_FAST_FORWARD 1`
([configuration](docs/configuration.md)).

## Faster: a block JIT

The optional JIT works on RV32, ESP32-C3 and RV64, including runs with several machines.
Each machine translates a block with [sljit](https://github.com/zherczeg/sljit) the first time
it runs the whole block and chains blocks together. When only part of a block fits the
remaining clocks, the interpreter runs that prefix. ESP32-C3 [snapshots](docs/snapshot.md)
work with the JIT enabled.

Integer arithmetic, logic, shifts, branches and jumps run as host code.
RV64 Erbium also runs integer and single-precision loads and stores directly.
On RV32 and ESP32-C3, `lb`, `lbu`, `lh`, `lhu`, `lw`, `sb`, `sh` and `sw` use separate
64-entry read and write tables for 4 KiB pages of RAM and ROM. A hit runs without a C call.
The interpreter handles misses, devices, loads to x0, stores that may touch decoded code and
accesses crossing a page. Misaligned accesses within a page can run directly on ESP32-C3.
**The output stays bit-identical.**

PX4 `aifoundry_erbium_mavlink`, 15 virtual seconds, Apple M2 Pro, the same binary (2026-11-10):

| | Host time | Real-time factor |
| --- | ---: | ---: |
| Interpreter | 9.7 s | 1.55 |
| **JIT** | **3.3 s** | **4.5** |

Both runs print the same console bytes and retire the same 1,493,367,748 instructions. A differential test
(`athrill-jit-diff`) runs the interpreter and the JIT on the same state and compares the whole hart, the clock and
memory after every call.
The ESP32-C3 tests whose names end in `-jit` repeat a test with the JIT: resets, CPU clocks, Wi-Fi, the AtomVM
programs and their snapshots.

The JIT is off by default. It needs the [sljit](https://github.com/zherczeg/sljit) checkout next to `athrill`
(at the commit in [versions.txt](versions.txt)), the CMake option `-DATHRILL_ENABLE_JIT=ON` and, in the device configuration,
`DEVICE_CONFIG_RISCV_JIT 1` for each machine that shall use it.

## Speed of the ESP32-C3

How fast three emulators run ESP32-C3 programs on the same computer.
The numbers are about the emulators. They say nothing about the speed of a real chip.

CPU time per emulated instruction in nanoseconds, the median of five runs and the least in parentheses. Less is faster.

| ns per instruction | Athrill, JIT and fast-forward | Athrill, JIT | Athrill, interpreter | esp-emulator | esp32sim |
| --- | ---: | ---: | ---: | ---: | ---: |
| Tables: sort, CRC-32, linked list | 0.66 (0.65) | 0.64 (0.63) | 4.79 (4.76) | 3.31 (3.27) | 2.81 (2.79) |
| Chain: each instruction needs the one before | 0.96 (0.95) | 0.95 (0.95) | 4.24 (4.24) | 2.96 (2.93) | 2.09 (2.07) |
| Calls: list sort, matrices, text, CRC-16 | 0.57 (0.56) | 0.57 (0.57) | 5.02 (4.98) | 3.37 (3.34) | 2.86 (2.84) |

| seconds of CPU time | Athrill, JIT and fast-forward | Athrill, JIT | Athrill, interpreter | esp-emulator | esp32sim |
| --- | ---: | ---: | ---: | ---: | ---: |
| AtomVM, from power on to the end of `hello_world` | 0.102 (0.100) | 0.266 (0.262) | 0.406 (0.402) | 0.093 (0.092) | 0.104 (0.103) |
| the same, without `DEVICE_CONFIG_DEVICE_TICK_SKIP 1` | 0.184 (0.182) | 0.348 (0.348) | 0.491 (0.486) | | |

All three columns of Athrill have `DEVICE_CONFIG_DEVICE_TICK_SKIP 1`. It leaves out the ticks of devices that wait for
nothing. It is off unless you set it, and the last row shows the start without it.

AtomVM starts fastest on esp-emulator. Athrill with JIT and fast-forward takes about as long as esp32sim. Without the
fast-forward Athrill is slower than both at the start, and without its JIT also at the calculations.

Apple M2 Pro, macOS 27.2.1, 2026-12-31, load average 1.4 before and 4.0 after. Athrill v3.3.0, athrill-target-riscv v0.3.0,
athrill-device v0.3.0, [esp-emulator](https://github.com/espressif/esp-emulator) 1.7.0,
[esp32sim](https://github.com/mikroverk/esp32sim) d2f515c. In the calculations all of them printed the same results
and counted the same clocks. [bench/esp32c3](bench/esp32c3/README.md) has the programs and the steps to repeat it from an empty directory.

## Debugging with GDB or LLDB

`athrill3 -g<port>` starts a GDB remote server: break in PX4 or NuttX, step,
read the backtrace, registers (including FPU and machine CSRs) and memory,
from GDB or LLDB. [docs/debugging.md](docs/debugging.md) has the steps.

## PX4

[docs/px4-erbium.md](docs/px4-erbium.md) builds the upstream PX4
`aifoundry_erbium_default` firmware and runs it on Athrill (SIH quadcopter on
NuttX), with an optional MAVLink build for QGroundControl.

[docs/hakoniwa.md](docs/hakoniwa.md) flies PX4 with the Hakoniwa Drone x500 in MuJoCo (Processor-in-the-Loop),
with the sensor device of [athrill-device](https://github.com/hakoniwalab/athrill-device).

## Zephyr

[examples/zephyr](examples/zephyr) builds Zephyr's `hello_world`, `synchronization` and `philosophers` for Zephyr's
`erbium` board, unchanged, and checks them on Athrill. `synchronization` must give 9 alternating greetings in 5
virtual seconds, and every philosopher must eat at least 10 times in 30. Zephyr's Erbium support (board, SoC, the
Erbium UART driver) is upstream; nothing is added for it here.

```sh
examples/zephyr/run.sh hello_world-erbium.elf 1
```

## Opcode generation

The generated decoder files are pinned to `riscv/riscv-opcodes` commit
`f24ac23ec9fa947011781a09cd6fd25a7c36dc45`, licensed BSD-3-Clause. Regenerate
the files from a checkout at that commit (Python 3.10 or later):

```sh
tools/generate_riscv_opcodes.py /path/to/riscv-opcodes
```

The selected sources are RV32/RV64 I, M, F, C, Zicsr, Zifencei, and system
instructions. Masks, matches and immediate layouts come from riscv-opcodes;
the selection of enabled instructions and the expansion of compressed
instructions into base instructions are the generator's own tables (MIT).
Each generated file states which parts come from where and carries the
riscv-opcodes license. Do not edit the generated files.

`test/crosscheck_decoder.py --dump build/athrill-decoder-dump` checks the
decoder against GNU objdump, whose RISC-V opcode tables are independent of
riscv-opcodes: sampled 32-bit words of every enabled instruction plus random
words, and all 16-bit compressed encodings with their expansion. It needs
the Docker toolchain image, or LLVM's tools with `--llvm-objdump PATH`
(`--xlen 32` for the RV32 tables). With `-DLLVM_OBJDUMP_PATH=<directory>` it
is the CTest `decoder-crosscheck-llvm`.

## Tests

`ctest` runs the host unit tests (usage, PMP, clock counters, decoder, device
register access, UART TX timing) and the core's malformed ELF test. The
bare-metal programs under `test/` (RV64I and RV64F self-tests, PMP and
decode-cache, CSR write, fetch at region ends, memory regions, Erbium devices,
benchmarks) are built with the RISC-V cross toolchain in Docker and then
registered as CTests automatically:

```sh
docker build -t athrill-riscv-toolchain:ubuntu24 tools/docker
test/build-firmware.sh build/firmware
cmake -S . -B build -DNUTTX_ELF=/path/to/nuttx   # NUTTX_ELF is optional
cmake --build build && (cd build && ctest)
```

For acceptance runs configure with `-DRISCV_FIRMWARE_TESTS=ON`: the firmware
is then built as part of the build and rebuilt when its sources change, the
objdump decoder cross-check becomes a CTest, and configuration fails if Docker
or Python is missing. Without it, a configure that finds no firmware warns
that the firmware tests are not registered.

`test/prebuilt` has the programs of the tests with several machines and of the
snapshots, so that these need no RISC-V compiler. They contain only sources of
this repository; `test/prebuilt/build.sh` builds them again (last with clang
22.1.8 and LLD 20.1.5). Programs in `<build>/firmware` come first.

Each self-test prints `PASS <check>` / `FAIL <check>` lines and ends with
`SELFTEST PASS` or `SELFTEST FAIL <count>`; `test/run_firmware_test.py`
fails the CTest unless `SELFTEST PASS` appears with no `FAIL` line. With
`NUTTX_ELF` set, the NuttX test boots `minion:nsh`, types `help` and
expects the builtin-app list. `-DRISCV_ERBIUM_COMPAT=OFF` builds the
standard RV64 behaviour (only the standard FP self-test applies).

riscv-tests can be run with `test/run-riscv-tests.sh <athrill3> <riscv-tests/isa>`.

`tools/compare_sail_trace.py` runs a program on Athrill and on the
[Sail RISC-V model](https://github.com/riscv/sail-riscv) (tried with release
0.17.1) and compares PC, privilege, registers, stores, traps and CSRs after every
instruction, up to the store to `tohost`:

```sh
S=/path/to/sail-riscv
tools/compare_sail_trace.py --athrill build32/athrill3 --sail $S/bin/sail_riscv_sim \
  --sail-config $S/share/sail-riscv/config/rv32d_v128_e32.json \
  --sail-override test/sail/rv32imc.json rv32ui-p-add
```

`test/sail/rv32imc.json` sets Sail to what the RV32 build implements.
`tools/random_rv_program.py` writes random I, M and C programs for it (riscv-tests
environment). They end with a checksum of all registers and memory in `ra` and
`sp`, which Athrill prints when it ends: a run without a trace, which uses the
faster execution paths, must print the same values as the traced run.

## Checkout and build

Place this repository next to the Athrill core and
[athrill-device](https://github.com/hakoniwalab/athrill-device), at the commits
in [versions.txt](versions.txt), which were tested together:

```text
workspace/
  athrill/
  athrill-device/
  athrill-target-riscv/
```

You need CMake 3.16, a C and C++ compiler, and Python 3 for the tests.
CMake finds libyaml through `pkg-config`: install both, with
`brew install pkgconf libyaml` or `apt install pkg-config libyaml-dev`.

Then build and test with:

```sh
cmake -S athrill-target-riscv -B build/riscv \
  -DCMAKE_BUILD_TYPE=Release -DRISCV_DEVICE_TESTS=OFF
cmake --build build/riscv --parallel 4
ctest --test-dir build/riscv --output-on-failure
```

Use `-DATHRILL_SOURCE_DIR=/path/to/athrill` for a non-sibling core checkout.
Leave out `-DRISCV_DEVICE_TESTS=OFF` to build and run athrill-device's own tests too: more than 4000.

This builds the RV64 target. For the ESP32-C3 add `-DRISCV_XLEN=32 -DRISCV_ESP32C3=ON`;
step 1 of [bench/esp32c3](bench/esp32c3/README.md) has all commands of the fastest build.

`tools/hako.py` drives CMake from Python. It builds the ESP32-C3 with the JIT and the fast-forward of polling loops.
`build` builds only `athrill3`, `smoke` checks the UART test program, `test` builds and runs the CTest suite, and
`install` installs `athrill3-esp32c3`. It takes [sljit](https://github.com/zherczeg/sljit) and
[libyaml](https://github.com/yaml/libyaml) from checkouts next to this one. On Windows it builds with Zig and Ninja,
without the JIT.

```sh
python3 tools/hako.py doctor
python3 tools/hako.py build
python3 tools/hako.py smoke
python3 tools/hako.py test
python3 tools/hako.py --install-dir ../install install
```

For RV64 (Erbium) copy `hakoniwa-build.yaml`, set `chip: rv64` and another `dir` in it, and name it with `--config`.
That installs `athrill3-rv64`.

On Windows the compiler is [Zig](https://ziglang.org), with Ninja, a checkout of libyaml
and the toolchain file of athrill-device: [the CI](.github/workflows/ctest.yml) has the
commands. Not on Windows: `ATHRILL_ENABLE_JIT` (not tried) and GDB.
The common `ATHRILL_ENABLE_EXDEV`, `ATHRILL_ENABLE_HAKONIWA`, and
`ATHRILL_ENABLE_LTO` options are passed through to the core build.

A minimal run looks like:

```sh
build/riscv/athrill3 -c1 -m memory.txt -t 1000 firmware.elf
```

`-t` is a limit in clocks: the run ends there with exit status 1.

For example, firmware linked at `0x80000000` needs a map containing a covering
region such as `ROM, 0x80000000, 64` (size is in KiB). `test/erbium/` has the
memory map and device config for Erbium programs such as NuttX.

## Licence and provenance

Target files are released under the MIT License in this repository. No
source file was copied from `athrill-target-v850e2m`, `athrill-target-rh850f1x`
or any other emulator (including AIFoundry sw-sysemu, which was used only as a
behaviour reference for Erbium devices and as a trace oracle); there are no
files carrying the TOPPERS License header. The generated decoder files contain
data from riscv-opcodes under its BSD-3-Clause license, as stated in each
file. The Athrill core remains under its own existing licence.

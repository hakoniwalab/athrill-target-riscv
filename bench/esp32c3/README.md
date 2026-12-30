# Speed of ESP32-C3 emulators

`run.py` times three calculations and the start of AtomVM on Athrill, with and without the JIT, and, if you name
them, on [esp-emulator](https://github.com/espressif/esp-emulator) and
[esp32sim](https://github.com/mikroverk/esp32sim). It prints two tables in Markdown.

What it measures is how fast an emulator calculates on your computer. It says nothing about the speed of a real chip.

| Program | What it does |
| --- | --- |
| `tables` | fills and sorts a table, CRC-32 bit by bit, follows a linked list, multiplies, divides |
| `chain` | 128 instructions in a row, each needs the result of the one before |
| `calls` | sorts a list through a function pointer, multiplies small matrices, a state machine on text, CRC-16 |

You need Python 3.10, clang with RISC-V, lld, athrill3 [built with the JIT](../../README.md#faster-a-block-jit), the
ROM `esp32c3_rev3_rom.elf` and a flash image with AtomVM and `hello_world`
([where to get them](../../README.md#running-an-esp-idf-or-atomvm-image)).

```sh
bench/esp32c3/run.py --athrill <build>/athrill3 --board ../athrill-device/boards/esp32c3/esp32c3.dtb \
  --rom esp32c3_rev3_rom.elf --atomvm esp32c3-atomvm-flash.bin \
  --esp-emu <directory>/esp-emu --esp32sim <directory>/esp32sim-c3 \
  --version "esp-emulator 1.7.0" --version "esp32sim d2f515c"
```

- The time is the CPU time of the emulator's process.
- Each program runs at two lengths. The difference in time divided by the difference in clocks leaves out the start
  and the end of the process. These programs take one clock per instruction in all of these emulators.
- The emulators run in turn, five rounds after one that does not count. The tables show the median and, in
  parentheses, the least.
- All emulators must print the same clocks and the same result, or the script stops.
- It refuses to start while the load average is above 2.
- Athrill with and without the JIT is the same program with another setting. A build without the JIT interprets
  about 10% faster.

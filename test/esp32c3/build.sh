#!/bin/sh
#
# Build an ESP32-C3 test program, uart_test.c or another. The compiler has to know RV32IMC:
#   test/esp32c3/build.sh OUTPUT.elf [SOURCE.c]         (riscv64-unknown-elf-gcc)
#   CC="clang --target=riscv32-unknown-elf" LD=ld.lld test/esp32c3/build.sh OUTPUT.elf [SOURCE.c]
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
	echo "usage: $0 OUTPUT.elf [SOURCE.c]" >&2
	exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
cc=${CC:-riscv64-unknown-elf-gcc}
ld=${LD:-riscv64-unknown-elf-ld}
flags="-march=rv32imc_zicsr_zifencei -mabi=ilp32 -mno-relax -O2 -ffreestanding -fno-builtin -Wall -Wextra"
if [ "${2:-}" = bluetooth_test.c ]; then
	flags="$flags ${BLUETOOTH_FLAGS:-}"
fi
if [ "${2:-}" = reset_test.c ]; then
	flags="$flags -DRESET_TEST"
fi

# $cc and $flags are several words each.
$cc $flags -c "$here/start.S" -o "$1.start.o"
$cc $flags -c "$here/${2:-uart_test.c}" -o "$1.main.o"
$ld -m elf32lriscv -static -T "$here/link.ld" "$1.start.o" "$1.main.o" -o "$1"
rm "$1.start.o" "$1.main.o"

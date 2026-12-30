#!/bin/sh
#
# Build the test programs of this folder again. Needs clang and ld.lld that know RISC-V, and dtc:
#   CC=clang LD=ld.lld DTC=dtc test/prebuilt/build.sh [OUTPUT_DIR]
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
output=$(cd "${1:-$here}" && pwd)
cc=${CC:-clang}
ld=${LD:-ld.lld}
dtc=${DTC:-dtc}

esp32c3() {	# NAME SOURCE
	CC="$cc --target=riscv32-unknown-elf" LD="$ld" "$root/esp32c3/build.sh" "$output/$1.elf" "$2"
}

rv64() {	# NAME DIRECTORY ARCHITECTURE [OPTION]
	flags="--target=riscv64-unknown-elf -march=$3 -mabi=lp64 -mcmodel=medany -mno-relax -O2 -ffreestanding ${4:-}"
	# $flags is several words.
	(cd "$root/$2" && $cc $flags -c start.S -o "$output/$1.start.o" \
		&& $cc $flags -c selftest.c -o "$output/$1.main.o")
	$ld -static -T "$root/$2/link.ld" "$output/$1.start.o" "$output/$1.main.o" -o "$output/$1.elf"
	rm "$output/$1.start.o" "$output/$1.main.o"
}

esp32c3 esp32c3-uart-test uart_test.c
esp32c3 esp32c3-interrupt-test interrupt_test.c
esp32c3 esp32c3-batch-test batch_test.c
esp32c3 esp32c3-reset-test reset_test.c
esp32c3 esp32c3-clock-test clock_test.c
esp32c3 esp32c3-echo-test echo_test.c
esp32c3 esp32c3-snapshot ../snapshot/guest.S
$dtc -I dts -O dtb -o "$output/esp32c3-snapshot.dtb" "$root/snapshot/board.dts"
# With M: a division then needs no function of the compiler's library.
rv64 rv64i-selftest rv64i rv64im_zicsr_zifencei
rv64 rv64f-selftest-erbium rv64f rv64imf_zicsr -DERBIUM_MODE=1

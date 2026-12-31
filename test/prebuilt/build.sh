#!/bin/sh
#
# Build the test programs of this folder again. Needs clang and ld.lld that know RISC-V, dtc, and
# a checkout of athrill-device for its board, by default next to this one:
#   CC=clang LD=ld.lld DTC=dtc ATHRILL_DEVICE=../athrill-device test/prebuilt/build.sh [OUTPUT_DIR]
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
output=$(cd "${1:-$here}" && pwd)
cc=${CC:-clang}
ld=${LD:-ld.lld}
dtc=${DTC:-dtc}
device=${ATHRILL_DEVICE:-$root/../../athrill-device}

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

board() {	# NAME SOURCE
	$cc -E -P -nostdinc -undef -x assembler-with-cpp -I "$device/boards/esp32c3" "$2" -o "$output/$1.dts"
	$dtc -I dts -O dtb -o "$output/$1.dtb" "$output/$1.dts"
	rm "$output/$1.dts"
}

esp32c3 esp32c3-uart-test uart_test.c
esp32c3 esp32c3-interrupt-test interrupt_test.c
esp32c3 esp32c3-batch-test batch_test.c
esp32c3 esp32c3-reset-test reset_test.c
esp32c3 esp32c3-clock-test clock_test.c
esp32c3 esp32c3-poll-test poll_test.c
esp32c3 esp32c3-echo-test echo_test.c
esp32c3 esp32c3-bluetooth-test bluetooth_test.c
BLUETOOTH_FLAGS=-DRESTART esp32c3 esp32c3-bluetooth-restart bluetooth_test.c
BLUETOOTH_FLAGS=-DADVERTISE esp32c3 esp32c3-bluetooth-advertise bluetooth_test.c
BLUETOOTH_FLAGS=-DSCAN esp32c3 esp32c3-bluetooth-scan bluetooth_test.c
BLUETOOTH_FLAGS=-DREMAP esp32c3 esp32c3-bluetooth-remap bluetooth_test.c
board esp32c3-bluetooth "$root/esp32c3/bluetooth-board.dts"
board esp32c3-bluetooth-bus "$root/esp32c3/bluetooth-bus.dts"
esp32c3 esp32c3-io-test io_test.c
esp32c3 esp32c3-snapshot ../snapshot/guest.S
$dtc -I dts -O dtb -o "$output/esp32c3-snapshot.dtb" "$root/snapshot/board.dts"
board esp32c3-io "$root/esp32c3/io/board.dts"
board esp32c3-io-log "$root/esp32c3/io/board-log.dts"
# With M: a division then needs no function of the compiler's library.
rv64 rv64i-selftest rv64i rv64im_zicsr_zifencei
rv64 rv64f-selftest-erbium rv64f rv64imf_zicsr -DERBIUM_MODE=1

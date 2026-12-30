#!/bin/sh
#
# Compile wifi.erl into test/prebuilt again: for the network of the model, for another name and with a password.
# Needs erlc of Erlang/OTP 27 or later:
#   test/esp32c3/build-wifi.sh [OUTPUT_DIR]
set -eu

here=$(cd "$(dirname "$0")" && pwd)
output=$(cd "${1:-$here/../prebuilt}" && pwd)

wifi() {	# NAME SSID PASSWORD
	erlc +r27 "-DSSID=\"$2\"" "-DPSK=\"$3\"" -o "$output" "$here/wifi.erl"
	"$here/../../tools/avm_pack.py" "$output/$1.avm" "$output/wifi.beam"
	rm "$output/wifi.beam"
}

wifi wifi myssid ""
wifi wifi-other-name other ""
wifi wifi-password myssid "a password"

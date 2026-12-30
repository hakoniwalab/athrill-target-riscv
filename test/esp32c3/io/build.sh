#!/bin/sh
#
# Compile the AtomVM programs of this folder into test/prebuilt again. Needs erlc of Erlang/OTP 27 or later:
#   test/esp32c3/io/build.sh [OUTPUT_DIR]
set -eu

here=$(cd "$(dirname "$0")" && pwd)
output=$(cd "${1:-$here/../../prebuilt}" && pwd)
for source in "$here"/*.erl; do
	name=$(basename "$source" .erl)
	erlc +r27 -o "$output" "$source"
	"$here/../../../tools/avm_pack.py" "$output/$name.avm" "$output/$name.beam"
	rm "$output/$name.beam"
done

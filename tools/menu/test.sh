#!/bin/bash
# Host check of the in-game menu's pure logic; tools/menu/test.sh -v also prints the beam menu's texts
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -g -Wall -Werror -Wno-unused-variable -fno-strict-aliasing -fsanitize=undefined,address -fno-sanitize-recover=all \
    -I../../ee/ee_core/include -idirafter ../../ee/mini/include menutest.c -o "$T/menutest"
"$T/menutest" "$@"

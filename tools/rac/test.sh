#!/bin/bash
# Host check of racc.c + rac.c against rcheevos: tools/rac/test.sh <rcheevos checkout> <folder of set .txt> [frames]
# (a set: one MemAddr a line, from the user's own RetroAchievements download; never committed). Seeds run in parallel
set -e
cd "$(dirname "$0")"
RC=$1 SETS=$2 N=${3:-20000} T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -O2 -Wall -Wno-unused-function -DRC_DISABLE_LUA -DRACC_TEST -I. -I../../ee/ee_core/include -I"$RC/include" -I"$RC/src/runtime" -I"$RC/src" \
    ractest.c ../../ee/ee_core/src/rac.c "$RC"/src/runtime/*.c "$RC"/src/util/*.c -lm -o "$T/ractest"
fail=0
for s in 1 2 3; do for f in "$SETS"/*.txt; do echo "$f $N $s"; done; done |
    xargs -P "$(( $(nproc) / 2 + 1 ))" -L 1 "$T/ractest" || fail=1
[ $fail = 0 ] && echo "all sets agree with rcheevos"
exit $fail

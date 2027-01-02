#!/bin/sh
# Builds tools/host/c64test on the Linux PC from the same core sources as
# the firmware: cpu.cpp, vic.cpp, cia2.cpp and pla.cpp patched by
# rp/src/c64/patch_mcume.cmake as in the firmware build, with the event
# trace on for every VIC register (C64_EVENT_TRACE=2). For the test only, the ROMs are MCUME's arrays
# from the submodule; they never go into the firmware.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CORE=$ROOT/third_party/MCUME/MCUME_pico/pico64
C64=$ROOT/rp/src/c64
OUT=$ROOT/tools/host
B=$OUT/build
mkdir -p "$B"
for f in cpu.cpp vic.cpp cia2.cpp pla.cpp; do
  cmake -DMCUME_SOURCE="$CORE/$f" -DMCUME_PATCHED="$B/$f" -P "$C64/patch_mcume.cmake"
done
FLAGS="-O2 -w -fno-pie -DC64_EVENT_TRACE=2 -DPROGMEM= -I$OUT/stub -I$C64 -I$CORE"
CXX=${CXX:-g++}
CC=${CC:-gcc}
for f in "$B/cpu.cpp" "$B/vic.cpp" "$B/cia2.cpp" "$B/pla.cpp" "$CORE/cia1.cpp" \
         "$CORE/roms.cpp" "$CORE/timerutil.cpp" "$C64/c64machine.cpp" "$C64/c64cia.cpp" "$C64/c64mouse.cpp" "$OUT/c64test.cpp"; do
  $CXX $FLAGS -c "$f" -o "$B/$(basename "$f" .cpp).o"
done
$CC $FLAGS -c "$C64/c64cart.c" -o "$B/c64cart.o"
# c64cia.cpp names the ARM build's symbols, where uint32_t is unsigned long
# ('m'); here it is unsigned int ('j').
objcopy \
  --redefine-sym __wrap__Z9cia1_readm=__wrap__Z9cia1_readj \
  --redefine-sym __wrap__Z9cia2_readm=__wrap__Z9cia2_readj \
  --redefine-sym __wrap__Z10cia1_writemh=__wrap__Z10cia1_writejh \
  --redefine-sym __wrap__Z10cia2_writemh=__wrap__Z10cia2_writejh \
  --redefine-sym __real__Z9cia1_readm=__real__Z9cia1_readj \
  --redefine-sym __real__Z9cia2_readm=__real__Z9cia2_readj \
  --redefine-sym __real__Z10cia1_writemh=__real__Z10cia1_writejh \
  --redefine-sym __real__Z10cia2_writemh=__real__Z10cia2_writejh \
  "$B/c64cia.o"
WRAP=""
for s in _Z10cia1_clocki _Z10cia2_clocki _Z9cia1_readj _Z9cia2_readj \
         _Z10cia1_writejh _Z10cia2_writejh _Z9resetCia1v _Z9resetCia2v; do
  WRAP="$WRAP -Wl,--wrap=$s"
done
$CXX -no-pie -o "$OUT/c64test" "$B"/*.o $WRAP
echo "Built $OUT/c64test"

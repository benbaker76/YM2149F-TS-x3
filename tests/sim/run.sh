#!/bin/sh
# Builds the simavr runner and the test firmware, runs it and checks the log.
#   SIMAVR=<simavr source tree, built with "make build-simavr">  (required)
#   PIO=<platformio executable>                                 (default: pio)
#   BUILD=<scratch directory>                                   (default: ./build)
set -e
here=$(cd "$(dirname "$0")" && pwd)
: "${SIMAVR:?set SIMAVR to a simavr source tree built with make build-simavr}"
PIO=${PIO:-pio}
BUILD=${BUILD:-$here/build}
mkdir -p "$BUILD"
obj=$(ls -d "$SIMAVR"/simavr/obj-* | head -1)
cc -O2 -Wall -o "$BUILD/runner" "$here/runner.c" -I"$SIMAVR/simavr/sim" -I"$SIMAVR/simavr/cores" \
    -I"$obj" "$obj/libsimavr.a" -lelf -lpthread -lrt -lm
PLATFORMIO_BUILD_DIR="$BUILD/pio" "$PIO" run -d "$here" -s
"$BUILD/runner" "$BUILD/pio/sim/firmware.elf" > "$BUILD/log.txt"
python3 -I "$here/check.py" "$BUILD/log.txt" "$here/../../Ym2149Synth/DigiDrum.cpp"

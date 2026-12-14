#!/bin/sh
# Builds the offline renderer against OwlProgram's LibSource (clone it to $OWL).
OWL=${OWL:-/tmp/src/owlprogram}
HERE=$(cd "$(dirname "$0")" && pwd)
INC="-include stddef.h -I$HERE/.. -I$HERE -I$OWL/LibSource -I$OWL/Source -I$OWL/Libraries/CMSIS/DSP/Include -I$OWL/Libraries"
set -e
cd "${BUILD:-/tmp/protobuild}" 2>/dev/null || { mkdir -p "${BUILD:-/tmp/protobuild}"; cd "${BUILD:-/tmp/protobuild}"; }
g++ -std=gnu++17 -O2 -D__PROGRAM_START=1 $INC -c "$HERE/render.cpp" -o render.o
gcc -x c -O2 $INC -c $OWL/LibSource/basicmaths.c -o bm.o
gcc -O2 $INC -c $OWL/LibSource/fastpow.c -o fp.o
gcc -O2 $INC -c $OWL/LibSource/fastlog.c -o fl.o
g++ -std=gnu++17 -O2 $INC -c $OWL/LibSource/FloatArray.cpp -o fa.o
g++ render.o bm.o fp.o fl.o fa.o -o render -lm
echo built $(pwd)/render

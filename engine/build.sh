#!/bin/sh
# Builds dromo.wasm from engine/. Needs Docker (or emcc: EMCC=emcc ./engine/build.sh). OUT: another file name.
set -e
cd "$(dirname "$0")/.."
if [ -z "$EMCC" ]; then EMCC="docker run --rm -v $PWD:/src -w /src emscripten/emsdk:latest emcc"; fi
M=${MOONO:-engine/moono}
# (the host header's layout check is for the Move's 64-bit ABI; wasm's pointers are 32-bit)
$EMCC -O3 -std=gnu11 -I $M/src -I $M/dsp '-D_Static_assert(...)=' \
  engine/web.c $M/src/plugin.c $M/dsp/moono_spring.c $M/dsp/moono_dsp.c $M/dsp/moono_cc.c $M/dsp/moono_delay.c $M/dsp/dfam.c \
  --no-entry -sSTANDALONE_WASM -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 \
  -sEXPORTED_FUNCTIONS=_web_init,_web_set,_web_get,_web_render,_web_kill,_web_beat,_web_seek,_web_key,_web_val,_web_got,_web_out \
  -o "${OUT:-dromo.wasm}"

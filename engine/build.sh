#!/bin/sh
# Builds dromo.wasm from seque's synth source (SEQUE: its folder, ../seque unless said). Needs Docker.
set -e
cd "$(dirname "$0")/.."
SEQUE=$(cd "${SEQUE:-../seque}" && pwd)
# (the host header's layout check is for the Move's 64-bit ABI; wasm's pointers are 32-bit)
docker run --rm -v "$SEQUE/moono":/src/moono:ro -v "$PWD":/src/web -w /src emscripten/emsdk:latest emcc \
  -O3 -std=gnu11 -I moono/src -I moono/dsp '-D_Static_assert(...)=' \
  web/engine/web.c moono/src/plugin.c moono/dsp/moono_spring.c moono/dsp/moono_dsp.c moono/dsp/moono_cc.c \
  moono/dsp/moono_delay.c moono/dsp/dfam.c \
  --no-entry -sSTANDALONE_WASM -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 \
  -sEXPORTED_FUNCTIONS=_web_init,_web_set,_web_get,_web_render,_web_key,_web_val,_web_got,_web_out \
  -o web/dromo.wasm
ls -l dromo.wasm

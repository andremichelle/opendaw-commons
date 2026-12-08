#!/usr/bin/env bash
# Builds the OTT bundle into $OUT: module.wasm and the plugin's page. The CI provides emcc and the CLAP headers in $CLAP_INCLUDE.
set -euo pipefail
cd "$(dirname "$0")"
emcc ott.cpp -O2 -std=c++17 -fno-exceptions -fno-rtti -I"$CLAP_INCLUDE" -o "$OUT/module.wasm" \
    -sSTANDALONE_WASM=1 --no-entry \
    -sEXPORTED_FUNCTIONS=_malloc,_free -Wl,--export=clap_entry \
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=4MB -sSTACK_SIZE=256KB -sALLOW_TABLE_GROWTH=1 \
    -sERROR_ON_UNDEFINED_SYMBOLS=1
cp index.html LICENSE "$OUT/"

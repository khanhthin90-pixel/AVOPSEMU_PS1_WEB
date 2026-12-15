#!/usr/bin/env bash
# Builds web/public/avopsemu.js + avopsemu.wasm with Emscripten (emsdk). Run from anywhere.
#   SIMD=1 ./build_web.sh   -> also enables WebAssembly SIMD and the SSE2 rasterizer path (faster; needs a recent browser)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
# AVOPS_ROOT (optional) = V77 project folder containing src/. Unset or empty: the parent of web/.
# Under Git Bash a Windows path such as E:\Projects\AVOPSEMU_PS1-master is converted with cygpath.
if [ -n "${AVOPS_ROOT:-}" ]; then
  root_in="$AVOPS_ROOT"
  if command -v cygpath >/dev/null; then root_in="$(cygpath -u "$root_in")"; fi
  ROOT="$(cd "$root_in" && pwd)"
else
  ROOT="$(cd "$HERE/.." && pwd)"
fi
[ -f "$ROOT/src/core.cpp" ] || { echo "src/core.cpp not found under ROOT=$ROOT (check AVOPS_ROOT)"; exit 1; }
echo "ROOT=$ROOT"
command -v emcc >/dev/null || { echo "emcc not found. Install emsdk (https://emscripten.org) and run: source emsdk_env.sh"; exit 1; }
CORE=(audio_playback audio_resampler audio_stretcher boot_io cdrom core diagnostic_capture disc_boot disc_image dma exe gpu gpu_lines gpu_render gpu_submit gpu_video gte iso9660 mdec sio spu spu_audio spu_demo spu_reverb timers xa_audio)
# src/jit.hpp is x86-64 only. core.cpp includes it with quotes, which searches core.cpp's own directory first,
# so compile an unmodified copy of core.cpp that sits next to the WASM stub. Nothing under src/ is written.
GEN="$HERE/build_wasm"
rm -rf "$GEN"; mkdir -p "$GEN"
cp "$ROOT/src/core.cpp" "$GEN/core.cpp"
cp "$HERE/wasm_jit_stub/jit.hpp" "$GEN/jit.hpp"
src_hash="$(sha256sum < "$ROOT/src/core.cpp")"; gen_hash="$(sha256sum < "$GEN/core.cpp")"
[ "$src_hash" = "$gen_hash" ] || { echo "core.cpp copy differs from src/core.cpp; aborting"; exit 1; }
echo "core.cpp SHA-256 (original = build copy): ${src_hash%% *}"
SRCS=(); for f in "${CORE[@]}"; do
  if [ "$f" = core ]; then SRCS+=("$GEN/core.cpp"); else SRCS+=("$ROOT/src/$f.cpp"); fi
done
# Native wasm exceptions avoid the JavaScript invoke_* wrappers around calls inside try blocks. -flto inlines across files.
# If your toolchain cannot build this, use: EXCEPT=-fexceptions LTO=0 web/build_web.sh
FLAGS=(-O3 -std=c++17 "${EXCEPT:--fwasm-exceptions}" -DNDEBUG)
[ "${LTO:-1}" = "1" ] && FLAGS+=(-flto)
[ "${SIMD:-0}" = "1" ] && FLAGS+=(-msimd128 -msse2)
EXPORTS='["_avw_error","_avw_is_running","_avw_set_force_licensed","_avw_set_fast_run","_avw_boot","_avw_reset","_avw_eject","_avw_insert","_avw_run","_avw_video_update","_avw_video_data","_avw_video_width","_avw_video_height","_avw_audio_pull","_avw_audio_data","_avw_set_pad","_avw_clocks","_avw_instructions","_avw_vblanks","_avw_spu_generated","_avw_spu_dropped","_avw_spu_voices","_avw_pc","_malloc","_free"]'
emcc "${FLAGS[@]}" -I"$ROOT/src" "${SRCS[@]}" "$HERE/src/web_api.cpp" -o "$HERE/public/avopsemu.js" \
  -sDEFAULT_TO_CXX=1 -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createAvopsemu -sENVIRONMENT=web \
  -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sMAXIMUM_MEMORY=2147483648 -sSTACK_SIZE=1048576 \
  -sFORCE_FILESYSTEM=1 -sEXPORTED_FUNCTIONS="$EXPORTS" -sEXPORTED_RUNTIME_METHODS='["FS","cwrap","HEAPU8"]'
echo "Built $HERE/public/avopsemu.js and avopsemu.wasm. Start the server: python3 $HERE/serve.py"

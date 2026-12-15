@echo off
rem Build AVOPSEMU web on Windows. Run emsdk_env.bat in this window first.
setlocal
set "HERE=%~dp0"
set "ROOT=%HERE%.."
set "GEN=%HERE%build_wasm"
where emcc >nul 2>nul || (echo Khong thay emcc. Hay chay emsdk_env.bat truoc. & exit /b 1)
if not exist "%ROOT%\src\core.cpp" (echo Khong thay src\core.cpp. Thu muc web phai nam canh src. & exit /b 1)
if not exist "%GEN%" mkdir "%GEN%"
copy /y "%ROOT%\src\core.cpp" "%GEN%\core.cpp" >nul
copy /y "%HERE%wasm_jit_stub\jit.hpp" "%GEN%\jit.hpp" >nul
if exist "%HERE%public\avopsemu.wasm" if not exist "%HERE%public\avopsemu.wasm.bak" (
  copy "%HERE%public\avopsemu.wasm" "%HERE%public\avopsemu.wasm.bak" >nul
  copy "%HERE%public\avopsemu.js" "%HERE%public\avopsemu.js.bak" >nul
)
echo Dang build, co the mat vai phut...
call emcc -O3 -flto -std=c++17 -fwasm-exceptions -DNDEBUG -I"%ROOT%\src" "%ROOT%\src\audio_playback.cpp" "%ROOT%\src\audio_resampler.cpp" "%ROOT%\src\audio_stretcher.cpp" "%ROOT%\src\boot_io.cpp" "%ROOT%\src\cdrom.cpp" "%%GEN%%\core.cpp" "%ROOT%\src\diagnostic_capture.cpp" "%ROOT%\src\disc_boot.cpp" "%ROOT%\src\disc_image.cpp" "%ROOT%\src\dma.cpp" "%ROOT%\src\exe.cpp" "%ROOT%\src\gpu.cpp" "%ROOT%\src\gpu_lines.cpp" "%ROOT%\src\gpu_render.cpp" "%ROOT%\src\gpu_submit.cpp" "%ROOT%\src\gpu_video.cpp" "%ROOT%\src\gte.cpp" "%ROOT%\src\iso9660.cpp" "%ROOT%\src\mdec.cpp" "%ROOT%\src\sio.cpp" "%ROOT%\src\spu.cpp" "%ROOT%\src\spu_audio.cpp" "%ROOT%\src\spu_demo.cpp" "%ROOT%\src\spu_reverb.cpp" "%ROOT%\src\timers.cpp" "%ROOT%\src\xa_audio.cpp" "%HERE%src\web_api.cpp" -o "%HERE%public\avopsemu.js" -sDEFAULT_TO_CXX=1 -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createAvopsemu -sENVIRONMENT=web -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sMAXIMUM_MEMORY=2147483648 -sSTACK_SIZE=1048576 -sFORCE_FILESYSTEM=1 "-sEXPORTED_FUNCTIONS=_avw_error,_avw_is_running,_avw_set_force_licensed,_avw_set_fast_run,_avw_boot,_avw_reset,_avw_run,_avw_video_update,_avw_video_data,_avw_video_width,_avw_video_height,_avw_audio_pull,_avw_audio_data,_avw_set_pad,_avw_clocks,_avw_instructions,_avw_vblanks,_avw_spu_generated,_avw_spu_dropped,_avw_spu_voices,_avw_pc,_malloc,_free" "-sEXPORTED_RUNTIME_METHODS=FS,cwrap,HEAPU8"
if errorlevel 1 (echo BUILD LOI. & exit /b 1)
echo BUILD XONG. Chay: python "%HERE%serve.py"  roi bam Ctrl+F5.

@echo off
rem MEQUAVAMP build script (double-click or run from cmd)
setlocal
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
cd /d "%~dp0"
windres res\app.rc -O coff -o res\app_res.o || goto :fail
set "ORT=J:\AceStep\ort\onnxruntime-win-x64-gpu_cuda12-1.32.0"
g++ -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3 -Isrc -I%ORT%\include src\main.cpp src\ace.cpp src\web.cpp src\dl.cpp src\acecpp.cpp src\dropviz.cpp src\decoders.cpp src\engine.cpp src\tags.cpp src\eq.cpp src\art.cpp src\kernel\chain.cpp src\kernel\ort_session.cpp src\kernel\tokenizer.cpp res\app_res.o -o mequavamp.exe -mwindows -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9 -lgdiplus -luuid -lws2_32 -lwinhttp -ld3d11 -ldxgi -ld3dcompiler -L%ORT%\lib -lonnxruntime
if errorlevel 1 goto :fail
copy /Y %ORT%\lib\onnxruntime.dll . >nul
copy /Y %ORT%\lib\onnxruntime_providers_cuda.dll . >nul
copy /Y %ORT%\lib\onnxruntime_providers_shared.dll . >nul
echo BUILD OK: mequavamp.exe
exit /b 0
:fail
echo BUILD FAILED
exit /b 1

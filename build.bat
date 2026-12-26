@echo off
rem MEQUAVAMP build script (double-click or run from cmd)
setlocal
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
cd /d "%~dp0"
windres res\app.rc -O coff -o res\app_res.o || goto :fail
g++ -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3 src\main.cpp src\ace.cpp src\web.cpp src\dl.cpp src\acecpp.cpp src\dropviz.cpp src\decoders.cpp src\engine.cpp src\tags.cpp src\eq.cpp src\art.cpp res\app_res.o -o mequavamp.exe -mwindows -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9 -lgdiplus -luuid -lws2_32 -lwinhttp -ld3d11 -ldxgi -ld3dcompiler
if errorlevel 1 goto :fail
echo BUILD OK: mequavamp.exe
exit /b 0
:fail
echo BUILD FAILED
exit /b 1

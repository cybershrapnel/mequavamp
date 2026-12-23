@echo off
rem MEQUAVAMP build script (double-click or run from cmd)
setlocal
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
cd /d "%~dp0"
g++ -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3 src/main.cpp src/decoders.cpp src/engine.cpp src/tags.cpp -o mequavamp.exe -mwindows -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
echo BUILD OK: mequavamp.exe

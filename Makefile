# MEQUAVAMP build (MSYS2 ucrt64 / MinGW-w64)
CXX ?= g++
WINDRES ?= windres
# ONNX Runtime for the internal C++ engine.  Override:  make ORT=/path/to/onnxruntime-win-x64-1.32.0
ORT ?= J:/AceStep/ort/onnxruntime-win-x64-gpu_cuda12-1.32.0
CXXFLAGS = -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3 -Isrc -I$(ORT)/include
SRC = src/main.cpp src/ace.cpp src/web.cpp src/dl.cpp src/acecpp.cpp src/dropviz.cpp src/decoders.cpp src/engine.cpp src/tags.cpp src/eq.cpp src/art.cpp src/kernel/chain.cpp src/kernel/ort_session.cpp src/kernel/tokenizer.cpp
LIBS = -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9 -lgdiplus -luuid -lws2_32 -lwinhttp -ld3d11 -ldxgi -ld3dcompiler -L$(ORT)/lib -lonnxruntime

res/app_res.o: res/app.rc res/app.ico
	$(WINDRES) res/app.rc -O coff -o res/app_res.o

mequavamp.exe: $(SRC) res/app_res.o $(wildcard src/*.h) $(wildcard src/kernel/*.h) minimp3/minimp3.h
	$(CXX) $(CXXFLAGS) $(SRC) res/app_res.o -o $@ $(LIBS) -mwindows
	@echo BUILD OK: mequavamp.exe  (copy the 3 MinGW runtime DLLs beside it if absent)

clean:
	rm -f mequavamp.exe res/app_res.o

.PHONY: clean

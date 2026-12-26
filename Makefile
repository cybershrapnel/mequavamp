# MEQUAVAMP build (MSYS2 ucrt64 / MinGW-w64)
CXX ?= g++
WINDRES ?= windres
CXXFLAGS = -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3
SRC = src/main.cpp src/ace.cpp src/web.cpp src/dl.cpp src/acecpp.cpp src/dropviz.cpp src/decoders.cpp src/engine.cpp src/tags.cpp src/eq.cpp src/art.cpp
LIBS = -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9 -lgdiplus -luuid -lws2_32 -lwinhttp -ld3d11 -ldxgi -ld3dcompiler

res/app_res.o: res/app.rc res/app.ico
	$(WINDRES) res/app.rc -O coff -o res/app_res.o

mequavamp.exe: $(SRC) res/app_res.o src/common.h src/engine.h src/decoders.h src/tags.h src/fft.h src/eq.h src/art.h src/ace.h src/web.h src/web_ui.h src/dl.h src/acecpp.h src/dropviz.h src/kernel/chain.h src/kernel/ort_session.h src/kernel/tokenizer.h minimp3/minimp3.h
	$(CXX) $(CXXFLAGS) $(SRC) res/app_res.o -o $@ $(LIBS) -mwindows

clean:
	rm -f mequavamp.exe res/app_res.o

.PHONY: clean

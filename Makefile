# MEQUAVAMP build (MSYS2 ucrt64 / MinGW-w64)
CXX ?= g++
CXXFLAGS = -std=gnu++17 -O2 -Wall -DUNICODE -D_UNICODE -municode -Iminimp3
SRC = src/main.cpp src/decoders.cpp src/engine.cpp src/tags.cpp
LIBS = -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -lxaudio2_9

mequavamp.exe: $(SRC) src/common.h src/engine.h src/decoders.h src/tags.h src/fft.h minimp3/minimp3.h
	$(CXX) $(CXXFLAGS) $(SRC) -o $@ $(LIBS) -mwindows

clean:
	rm -f mequavamp.exe

.PHONY: clean

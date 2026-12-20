# ПОХМЕЛЬЕ · сборка C++/SDL3
#   make linux      — тестовая сборка (Linux, SDL3 из source)
#   make win        — целевая сборка (Windows x64, llvm-mingw + SDL3-devel-mingw)
#   make setup-win  — установщик Setup.exe (Win32, пейлоад склеивает dist-скрипт)
#   make setup-test — linux-тест распаковки установщика (--extract)

LLVM   := /home/user/toolchains/llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64/bin
WINCXX := $(LLVM)/x86_64-w64-mingw32-clang++
WINCC  := $(LLVM)/x86_64-w64-mingw32-clang
SDLLIB := /home/user/toolchains/SDL3-3.4.22/x86_64-w64-mingw32
LINSDL := /home/user/toolchains/sdl3-linux

CXXFLAGS := -std=c++17 -O2 -Wall -Wno-unused-function -Isrc -Ithird_party -D_REENTRANT
SRCS_CPP := main core net runtimes game ui sett
MINIZ_C  := miniz miniz_tdef miniz_tinfl miniz_zip

# динамическая линковка: рядом лежат SDL3.dll + libc++.dll + libunwind.dll
WIN_LIBS := -L$(SDLLIB)/lib -lSDL3 \
  -lwinhttp -lshell32 -lole32 -luuid -lgdi32 -luser32 -lwinmm -limm32 \
  -loleaut32 -lversion -lsetupapi -lhid -lcfgmgr32 -lws2_32 -lntdll -ldxgi -ld3d12 -ladvapi32

.PHONY: all win linux clean

all: win

# ---------- Windows x64 (llvm-mingw) ----------
win: samogon-ot-bati.exe

build-win/miniz_%.o: third_party/miniz_%.c
	@mkdir -p build-win
	$(WINCC) -O2 -Ithird_party -c $< -o $@

build-win/miniz.o: third_party/miniz.c
	@mkdir -p build-win
	$(WINCC) -O2 -Ithird_party -c $< -o $@

build-win/sett.o: src/sett_catalog.inc
build-win/%.o: src/%.cpp
	@mkdir -p build-win
	$(WINCXX) $(CXXFLAGS) -I$(SDLLIB)/include -c $< -o $@

build-win/resources.o: resources.rc icon.ico
	@mkdir -p build-win
	$(LLVM)/llvm-windres resources.rc -O coff -o $@

WIN_CPP_OBJS := $(addprefix build-win/,$(addsuffix .o,$(SRCS_CPP)))
WIN_MINIZ_OBJS := $(addprefix build-win/,$(addsuffix .o,$(MINIZ_C)))

samogon-ot-bati.exe: $(WIN_CPP_OBJS) $(WIN_MINIZ_OBJS) build-win/resources.o
	$(WINCXX) -o $@ $(WIN_CPP_OBJS) $(WIN_MINIZ_OBJS) build-win/resources.o $(WIN_LIBS)

# ---------- Linux (тесты) ----------
linux: samogon-native

build-lin/miniz_%.o: third_party/miniz_%.c
	@mkdir -p build-lin
	gcc -O2 -Ithird_party -c $< -o $@

build-lin/miniz.o: third_party/miniz.c
	@mkdir -p build-lin
	gcc -O2 -Ithird_party -c $< -o $@

build-lin/sett.o: src/sett_catalog.inc
build-lin/%.o: src/%.cpp
	@mkdir -p build-lin
	g++ $(CXXFLAGS) -I$(LINSDL)/include -c $< -o $@

LIN_OBJS := $(addprefix build-lin/,$(addsuffix .o,$(SRCS_CPP))) \
            build-lin/miniz.o build-lin/miniz_tdef.o build-lin/miniz_tinfl.o build-lin/miniz_zip.o

samogon-native: $(LIN_OBJS)
	g++ -o $@ $(LIN_OBJS) -L$(LINSDL)/lib -Wl,-rpath,$(LINSDL)/lib -lSDL3 -lpthread

# ---------- Установщик (свой, Win32 GUI + miniz) ----------
setup-win: Setup.exe

build-setup/%.o: third_party/%.c
	@mkdir -p build-setup
	$(WINCC) -O2 -Ithird_party -c $< -o $@

build-setup/setup.o: installer/setup.cpp
	@mkdir -p build-setup
	$(WINCXX) -std=c++17 -O2 -Wall -Ithird_party -mwindows -c $< -o $@

build-setup/miniz.o: third_party/miniz.c
	@mkdir -p build-setup
	$(WINCC) -O2 -Ithird_party -c $< -o $@

SETUP_WIN_OBJS := build-setup/setup.o build-setup/miniz.o build-setup/miniz_tdef.o \
	build-setup/miniz_tinfl.o build-setup/miniz_zip.o

Setup.exe: $(SETUP_WIN_OBJS)
	$(WINCXX) -mwindows -static -o $@ $(SETUP_WIN_OBJS) \
	  -lole32 -lshell32 -lshlwapi -lcomctl32 -luuid -lgdi32 -luser32

# linux-тест распаковки: ./setup-test --extract <zip> <dst>
setup-test: build-st/setup.o build-st/miniz.o build-st/miniz_tdef.o build-st/miniz_tinfl.o build-st/miniz_zip.o
	g++ -o $@ $^ -pthread

build-st/%.o: third_party/%.c
	@mkdir -p build-st
	gcc -O2 -Ithird_party -c $< -o $@

build-st/miniz.o: third_party/miniz.c
	@mkdir -p build-st
	gcc -O2 -Ithird_party -c $< -o $@

build-st/setup.o: installer/setup.cpp
	@mkdir -p build-st
	g++ -std=c++17 -O2 -Wall -Ithird_party -c $< -o $@

clean:
	rm -rf build-win build-lin build-setup build-st samogon-native samogon-ot-bati.exe \
	  setup-test Setup.exe

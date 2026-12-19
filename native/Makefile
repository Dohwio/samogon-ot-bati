# САМОГОН ОТ БАТИ · сборка C++/SDL3
#   make linux  — тестовая сборка (Linux, SDL3 из source)
#   make win    — целевая сборка (Windows x64, llvm-mingw + SDL3-devel-mingw)

LLVM   := /home/user/toolchains/llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64/bin
WINCXX := $(LLVM)/x86_64-w64-mingw32-clang++
WINCC  := $(LLVM)/x86_64-w64-mingw32-clang
SDLLIB := /home/user/toolchains/SDL3-3.4.22/x86_64-w64-mingw32
LINSDL := /home/user/toolchains/sdl3-linux

CXXFLAGS := -std=c++17 -O2 -Wall -Wno-unused-function -Isrc -Ithird_party -D_REENTRANT
SRCS_CPP := main core net runtimes game ui
MINIZ_C  := miniz miniz_tdef miniz_tinfl miniz_zip

# динамическая линковка: рядом лежат SDL3.dll + libc++.dll + libunwind.dll
WIN_LIBS := -L$(SDLLIB)/lib -lSDL3 \
  -lwinhttp -lshell32 -lole32 -luuid -lgdi32 -luser32 -lwinmm -limm32 \
  -loleaut32 -lversion -lsetupapi -lhid -lcfgmgr32 -lws2_32 -lntdll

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

build-lin/%.o: src/%.cpp
	@mkdir -p build-lin
	g++ $(CXXFLAGS) -I$(LINSDL)/include -c $< -o $@

LIN_OBJS := $(addprefix build-lin/,$(addsuffix .o,$(SRCS_CPP))) \
            build-lin/miniz.o build-lin/miniz_tdef.o build-lin/miniz_tinfl.o build-lin/miniz_zip.o

samogon-native: $(LIN_OBJS)
	g++ -o $@ $(LIN_OBJS) -L$(LINSDL)/lib -Wl,-rpath,$(LINSDL)/lib -lSDL3 -lpthread

clean:
	rm -rf build-win build-lin samogon-native samogon-ot-bati.exe

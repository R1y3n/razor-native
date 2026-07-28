# Native 32-bit Linux runtime for Shadow Force: Razor Unit.
# The original Razor.exe is executed directly: no Wine, no emulation.

CC      := gcc
CFLAGS  := -m32 -O2 -g -Wall -Wno-unused-parameter -fPIC -fno-stack-protector \
           -mstackrealign -Iinclude $(shell pkg-config --cflags sdl2 2>/dev/null)
LDFLAGS := -m32 -Wl,-z,relro
LDLIBS  := -lpthread -ldl -lm $(shell pkg-config --libs sdl2 2>/dev/null) -lGL

SRC := src/loader.c src/rtl.c src/registry.c src/kernel32.c src/user32.c \
       src/gdi32.c src/advapi32.c src/ole32.c src/winmm.c src/ws2_32.c \
       src/ddraw.c src/d3d8.c src/dinput8.c src/dsound.c

TARGET := razor-native

all: $(TARGET)

$(TARGET): $(SRC) include/shim.h src/d3d8_vtable.inc
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean

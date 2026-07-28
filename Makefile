# Native 32-bit Linux runtime for Shadow Force: Razor Unit.
# The original Razor.exe is executed directly: no Wine, no emulation.

CC      := gcc
CFLAGS  := -m32 -O2 -g -Wall -Wno-unused-parameter -fPIC -fno-stack-protector \
           -mstackrealign -Iinclude $(shell pkg-config --cflags sdl2 2>/dev/null)
LDFLAGS := -m32 -Wl,-z,relro
LDLIBS  := -lpthread -ldl -lm $(shell pkg-config --libs sdl2 2>/dev/null) -lGL


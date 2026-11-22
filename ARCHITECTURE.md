# Architecture

The executable maps `Bin/Razor.exe` into memory as a 32-bit Linux process, fixes
up its import address table, then transfers control to the original entry
point. Every Windows API the game imports is implemented as a native shim.

## Startup path


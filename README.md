# Razor Native (Linux x86)

Native 32-bit Linux runtime for **Shadow Force: Razor Unit** (`Bin/Razor.exe`).

This project loads the original Windows PE directly, rewrites its imports to
native shims, and runs the original x86 machine code on Linux. There is no Wine,

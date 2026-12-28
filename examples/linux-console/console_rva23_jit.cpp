// RVA23U64 + S-mode JIT variant of the interactive Linux console.
// Same guest profile and host I/O as console_rva23.cpp; only the execution
// front end differs (jit_vm wrapping the interpreter instead of the bare vm).
#define CVM_CONSOLE_RVA23
#define CVM_CONSOLE_JIT
#include "console.cpp"

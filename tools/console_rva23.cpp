// RVA23U64 + S-mode variant of the interactive Linux console.
// Keep the UART, disk, network, and timing paths identical to console.cpp;
// only the compile-time ISA profile differs.
#define CVM_CONSOLE_RVA23
#include "console.cpp"

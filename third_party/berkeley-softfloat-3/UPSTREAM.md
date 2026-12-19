# Vendored dependency: Berkeley SoftFloat Release 3e

- Upstream: https://github.com/ucb-bar/berkeley-softfloat-3
- Source checkout: `c7108fe3ed4138751b141840b1cc359af0f1d445` (`c7108fe`)
- License: `COPYING.txt` (three-clause BSD license)
- Imported footprint: upstream `source/` (476 files, 1,793,863 bytes) and `COPYING.txt`.

`CMakeLists.txt` mirrors the exact object lists in the pinned
`build/Linux-RISCV64-GCC/Makefile`: 304 generic objects and only the 20
RISC-V specialization objects in `source/RISCV/`. Other architecture
specializations are not compiled. `config/platform.h` is cvm's portable host
configuration. It intentionally does not use the GCC-specific `platform.h`
from an upstream target build directory.

To reproduce the source import, check out the pinned commit and copy its
`source/` directory and `COPYING.txt` into this directory. Keep the commit
identifier above in sync with any dependency update.

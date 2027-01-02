#!/bin/sh
set -eu
script_dir=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
cc=${CC:-cc}
out=${1:-"$script_dir/cvm-serial-pty"}
case "$out" in /*) ;; *) out="$(pwd)/$out" ;; esac
cd "$script_dir"
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -D_FORTIFY_SOURCE=2 \
    -fstack-protector-strong -Wl,-z,relro,-z,now \
    cvm-serial-pty.c -o "$out"
sha256sum "$out"

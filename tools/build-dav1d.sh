#!/bin/sh
# Builds dav1d as a static AV1 decoder library for the PS4.
#
#   tools/build-dav1d.sh [toolchain-dir]
#
# toolchain-dir defaults to ../PS4-Toolchain and must contain
#   OpenOrbis/PS4Toolchain      the unpacked OpenOrbis release
# and will receive
#   dav1d-src/  dav1d-ps4/  dav1d-ps4-build/
#
# Needs: clang, ld.lld, llvm-ar, nasm, meson, ninja, curl, tar.
set -eu

DAV1D_VERSION=1.4.3
ROOT=$(cd "${1:-$(dirname "$0")/../../PS4-Toolchain}" && pwd)
TC="$ROOT/OpenOrbis/PS4Toolchain"
[ -f "$TC/link.x" ] || { echo "OpenOrbis toolchain not found in $TC" >&2; exit 1; }

PREFIX="$ROOT/dav1d-ps4"
if [ -f "$PREFIX/lib/libdav1d.a" ]; then
    echo "dav1d $DAV1D_VERSION already installed in $PREFIX"
    exit 0
fi

find_tool() {                     # first existing candidate wins
    for t in "$@"; do
        if command -v "$t" >/dev/null 2>&1; then command -v "$t"; return; fi
        if [ -x "$t" ]; then echo "$t"; return; fi
    done
    echo "missing tool: $1" >&2; exit 1
}
CC=$(find_tool clang)
LLD=$(find_tool ld.lld "$ROOT/lld/usr/lib/llvm-18/bin/ld.lld")
NASM=$(find_tool nasm "$ROOT/nasm/usr/bin/nasm")
AR=$(find_tool llvm-ar llvm-ar-18 llvm-ar-19 llvm-ar-17)
MESON=$(find_tool meson)
NINJA=$(find_tool ninja ninja-build)
JOBS=$(nproc 2>/dev/null || echo 4)

SRC="$ROOT/dav1d-src/dav1d-$DAV1D_VERSION"
if [ ! -f "$SRC/meson.build" ]; then
    mkdir -p "$ROOT/dav1d-src"
    echo "Downloading dav1d $DAV1D_VERSION..."
    curl -fL --retry 3 -o "$ROOT/dav1d-src/dav1d.tar.gz" \
        "https://github.com/videolan/dav1d/archive/refs/tags/$DAV1D_VERSION.tar.gz"
    tar -xzf "$ROOT/dav1d-src/dav1d.tar.gz" -C "$ROOT/dav1d-src"
fi

BUILD="$ROOT/dav1d-ps4-build"
rm -rf "$BUILD" "$PREFIX"
mkdir -p "$BUILD"
CROSS="$BUILD/cross.ini"

# The OpenOrbis headers are musl-based: _GNU_SOURCE exposes clock_gettime and
# friends. The clang target triple still predefines __FreeBSD__, which makes
# dav1d include FreeBSD-only pthread_np.h/prctl paths the SDK does not have,
# so it is undefined for the preprocessor (meson's host_machine stays freebsd).
cat > "$CROSS" <<EOF
# Meson cross file for the OpenOrbis PS4 toolchain (x86_64 FreeBSD 12 ABI).
[binaries]
c = '$CC'
ar = '$AR'
strip = 'true'
nasm = '$NASM'
pkg-config = 'false'
cmake = 'false'

[built-in options]
c_args = ['--target=x86_64-pc-freebsd12-elf', '-U__FreeBSD__', '-D_GNU_SOURCE', '-fPIC', '-funwind-tables', '-march=btver2', '-isysroot', '$TC', '-isystem', '$TC/include']
c_link_args = ['--target=x86_64-pc-freebsd12-elf', '-nostdlib', '--ld-path=$LLD', '-pie', '-Wl,-m,elf_x86_64', '-Wl,--script=$TC/link.x', '-Wl,--eh-frame-hdr', '-L$TC/lib', '-lc', '-lkernel', '$TC/lib/crt1.o']

[host_machine]
system = 'freebsd'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[properties]
needs_exe_wrapper = true
EOF

echo "Configuring dav1d $DAV1D_VERSION for the PS4..."
"$MESON" setup "$BUILD" "$SRC" \
    --cross-file "$CROSS" \
    --prefix "$PREFIX" \
    --libdir lib \
    --buildtype release \
    --default-library static \
    -Dbitdepths=8,16 \
    -Denable_asm=true \
    -Denable_tools=false \
    -Denable_tests=false \
    -Denable_examples=false \
    -Denable_docs=false \
    -Dlogging=true \
    -Dxxhash_muxer=disabled

echo "Building dav1d $DAV1D_VERSION..."
"$NINJA" -C "$BUILD" -j "$JOBS"
"$MESON" install -C "$BUILD"

test -f "$PREFIX/lib/libdav1d.a"
echo "dav1d $DAV1D_VERSION installed to $PREFIX"

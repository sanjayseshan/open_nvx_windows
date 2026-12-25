#!/usr/bin/env bash
# Native (host) NVK + Zink build probe.  Proves the Mesa 25.1.x NVK/NAK/Zink
# toolchain works on this Debian 12 host; it does not build anything for
# Windows.  Everything is exported/built under $OUT (default: build/cache/nvk-probe);
# the Mesa submodule is never modified.  See docs/NVK_ZINK_PORT.md.
#
# One-time host setup (user-local, no sudo besides apt):
#   apt: clang-15 libclang-15-dev llvm-15-dev lld-15 libclc-15-dev
#        libllvmspirvlib-15-dev llvm-spirv-15 spirv-tools glslang-tools
#   rustup (minimal, stable + rustfmt) into ~/.local/{rustup,cargo};
#   cargo install --locked bindgen-cli cbindgen
#   SPIRV-Tools >= 2024.1 (Debian has 2023.1): v2024.4 built into ~/.local/spirv
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-$ROOT/build/cache/nvk-probe}"
export RUSTUP_HOME="${RUSTUP_HOME:-$HOME/.local/rustup}" CARGO_HOME="${CARGO_HOME:-$HOME/.local/cargo}"
export PATH="$CARGO_HOME/bin:$HOME/.local/spirv/bin:$PATH"
export PKG_CONFIG_PATH="$HOME/.local/spirv/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
# Several libclang versions are installed; pin 15 and give it its builtin headers.
export LIBCLANG_PATH=/usr/lib/llvm-15/lib
export BINDGEN_EXTRA_CLANG_ARGS="-resource-dir /usr/lib/llvm-15/lib/clang/15.0.6"

SRC="$OUT/src"; B="$OUT/build"
if [ ! -d "$SRC" ]; then
    mkdir -p "$SRC"
    git -C "$ROOT/submodules/x64/mesa" archive HEAD | tar -x -C "$SRC"
fi
[ -d "$B" ] || (cd "$SRC" && meson setup "$B" \
    -Dvulkan-drivers=nouveau -Dgallium-drivers=zink -Dglx=disabled -Degl=disabled \
    -Dplatforms= -Dgbm=disabled -Dllvm=enabled -Dvideo-codecs= -Dtools= \
    -Dmesa-clc-bundle-headers=enabled)
ninja -C "$B" src/nouveau/vulkan/libvulkan_nouveau.so
echo "built: $B/src/nouveau/vulkan/libvulkan_nouveau.so"

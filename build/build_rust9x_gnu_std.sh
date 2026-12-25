#!/usr/bin/env bash
# Build the Rust standard library for the rust9x *mingw* targets
# (i586/i686/x86_64-rust9x-windows-gnu) and install it into the rust9x sysroot,
# so Mesa's meson (which calls rustc directly) can cross-compile NAK for
# legacy Windows with the project's existing mingw-w64 toolchain.
# The rust9x prebuilt release only ships the MSVC targets; the compiler knows
# the GNU ones, only their std is missing.  See docs/NVK_ZINK_PORT.md.
#
# Host layout (user-local): R9X=~/.local/rust9x/<release> (prebuilt toolchain,
# patchelf'd on Debian 12), source=~/.local/rust9x-src/rust (sparse clone of the
# matching release tag: library/ + library/backtrace submodule), host cargo from
# rustup in ~/.local/{rustup,cargo} (rust9x's own cargo does not run on Debian 12).
set -euo pipefail
R9X="${R9X:-$(echo "$HOME"/.local/rust9x/rust9x-*-linux-gnu)}"
SRC="${R9X_SRC:-$HOME/.local/rust9x-src/rust}"
TARGETS="${TARGETS:-x86_64-rust9x-windows-gnu i686-rust9x-windows-gnu i586-rust9x-windows-gnu}"
export RUSTUP_HOME="${RUSTUP_HOME:-$HOME/.local/rustup}" CARGO_HOME="${CARGO_HOME:-$HOME/.local/cargo}"
export PATH="$CARGO_HOME/bin:$PATH" RUSTC="$R9X/bin/rustc" RUSTC_BOOTSTRAP=1
mkdir -p "$R9X/lib/rustlib/src/rust"
ln -sfn "$SRC/library" "$R9X/lib/rustlib/src/rust/library"

W="${WORK:-$(cd "$(dirname "$0")/.." && pwd)/build/cache/rust9x-std-work}"
mkdir -p "$W/src" "$W/.cargo"
cat > "$W/Cargo.toml" <<'EOT'
[package]
name = "stdstub"
version = "0.1.0"
edition = "2021"
[profile.release]
panic = "abort"
opt-level = 2
EOT
echo 'fn main(){}' > "$W/src/main.rs"
cat > "$W/.cargo/config.toml" <<'EOT'
[target.x86_64-rust9x-windows-gnu]
linker = "x86_64-w64-mingw32-gcc"
[target.i686-rust9x-windows-gnu]
linker = "i686-w64-mingw32-gcc"
[target.i586-rust9x-windows-gnu]
linker = "i686-w64-mingw32-gcc"
EOT
for t in $TARGETS; do
    D="$R9X/lib/rustlib/$t/lib"; mkdir -p "$D"
    case "$t" in i?86-*) # 32-bit GNU needs the rtstartup objects build-std skips
        for f in rsbegin rsend; do
            "$R9X/bin/rustc" --target "$t" --crate-type=rlib --emit=obj -Copt-level=3 \
                -Cpanic=abort -Zforce-unstable-if-unmarked -Ccodegen-units=1 \
                "$SRC/library/rtstartup/$f.rs" -o "$D/$f.o"
        done;; esac
    (cd "$W" && RUSTFLAGS="-Zunicows=no" cargo build --release \
        -Zbuild-std=std,panic_abort --target "$t")
    # Newer cargo keeps per-crate outputs in build/<crate>/<hash>/out/ (older: deps/).
    find "$W/target/$t/release" \( -path '*/build/*/out/*' -o -path '*/deps/*' \) \
        \( -name '*.rlib' -o -name '*.rmeta' \) ! -name 'libstdstub*' \
        -exec cp {} "$D/" \;
    echo "installed std for $t -> $D"
done

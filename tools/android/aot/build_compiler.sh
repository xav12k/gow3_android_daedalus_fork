#!/usr/bin/env bash
# The program that translates the game's code on the phone: ducvd89's bb-recomp 1.3.0 (GPL-3.0-or-later, commit 6ebb33b) with the changes in
# compiler-patches/, built from its source with its own scripts. The parts that the unmodified 1.3.0 finished on a phone stay valid.
# usage: build_compiler.sh <folder>    -> <folder>/{libbbrecomp.so,bundle/,licenses/,VERSION}
# A finished one is kept in out/aot-compiler (the workflow caches it). It needs about 25 GB, the network, cmake, ninja, zstd, and most of an hour.
set -Eeuo pipefail
trap 'printf "Compiler build failed at line %s: %s\n" "$LINENO" "$BASH_COMMAND" >&2' ERR
to=$(realpath -m "${1:?folder}")
cd -- "$(dirname -- "$0")/../../.."
root=$PWD; kept=$root/out/aot-compiler
version=$(cat tools/android/aot/build_compiler.sh tools/android/aot/compiler-patches/*.patch | sha256sum | cut -d' ' -f1)
if [[ $(cat "$kept/.version" 2>/dev/null) != "$version" ]]; then
    commit=6ebb33b0c729 llvm=23.1.3
    work=${GOW3_COMPILER_WORK:-$root/.local-deps/android/aot-compiler}
    get() { [[ -f $1 ]] || { mkdir -p "$(dirname "$1")"; curl -fsSL --retry 5 --retry-all-errors -o "$1.part" "$2"; mv "$1.part" "$1"; }; }
    if [[ ! -d $work/.git ]]; then git clone -q https://github.com/ducvd89/Bloodborne-android-rebuild-tool "$work"; fi
    cd "$work"
    git checkout -q -f "$commit"
    for patch in "$root"/tools/android/aot/compiler-patches/*.patch; do git apply "$patch"; done
    deps=$work/.local-deps
    base=https://github.com/llvm/llvm-project/releases/download/llvmorg-$llvm
    if [[ ! -x $deps/llvm/x/LLVM-$llvm-Linux-X64/bin/clang ]]; then
        get "$deps/llvm/dl/x64.tar.zst" "$base/LLVM-$llvm-Linux-X64.tar.zst"
        mkdir -p "$deps/llvm/x"
        # Only its programs are used here.
        zstd -d --long=31 -c "$deps/llvm/dl/x64.tar.zst" | tar -x -C "$deps/llvm/x" --exclude='*.a' --exclude='*/share/*'
        rm "$deps/llvm/dl/x64.tar.zst"
    fi
    get "$deps/llvm/LICENSE.TXT" "https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-$llvm/llvm/LICENSE.TXT"
    if [[ ! -d $deps/llvm/src/llvm-project-$llvm.src/llvm ]]; then
        get "$deps/llvm/dl/src.tar.xz" "$base/llvm-project-$llvm.src.tar.xz"
        mkdir -p "$deps/llvm/src" && tar -xf "$deps/llvm/dl/src.tar.xz" -C "$deps/llvm/src"
        rm "$deps/llvm/dl/src.tar.xz"
    fi
    get "$deps/deps/dl/zlib-1.3.1.tar.xz" https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.xz
    get "$deps/deps/dl/zstd-1.5.7.tar.gz" https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
    if [[ ! -d $deps/mimalloc/mimalloc-3.6.0 ]]; then
        get "$deps/mimalloc/mimalloc.tar.gz" https://github.com/microsoft/mimalloc/archive/refs/tags/v3.6.0.tar.gz
        tar -xf "$deps/mimalloc/mimalloc.tar.gz" -C "$deps/mimalloc"
    fi
    bash fetch-fex.sh
    export BB_X86_DEPS=$deps BB_FEX_TREE=$work/out/recomp-fex
    export BB_JOBS=${GOW3_JOBS_COMPILER:-$(nproc)} BB_RECOMP_VERSION=1.3.0-wwe2k23.1
    if [[ -n ${GOW3_NDK:-} ]]; then export BB_NDK=$GOW3_NDK; else bash fetch-ndk.sh; fi
    bash arm64/package-android.sh || { tail -n 40 out/*.log; exit 1; }
    # Marked as another version than the original (section 7 of its licence).
    echo "modified for WWE 2K19 for Android: tools/android/aot/compiler-patches, not an official release" >> out/android/VERSION
    rm -rf "$kept" && mkdir -p "$kept"
    cp -r out/android/{libbbrecomp.so,bundle,licenses,VERSION} "$kept/"
    cp "$root"/tools/android/aot/compiler-patches/*.patch "$kept/licenses/"
    echo "$version" > "$kept/.version"
fi
mkdir -p "$to"
rm -rf "$to/libbbrecomp.so" "$to/bundle" "$to/licenses" "$to/VERSION"
cp -r "$kept"/{libbbrecomp.so,bundle,licenses,VERSION} "$to/"
cat "$to/VERSION"

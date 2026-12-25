#!/usr/bin/env bash
# The processor part for code that was translated ahead of time (cpu/aot), as another libgow3cpu.so than the one with FEX, and
# libbbcpu.so, the name under which a translated library looks for its helpers. Needs only the NDK.
# usage: build_aot.sh <folder>     -> <folder>/lib/{libgow3cpu.so,libbbcpu.so}, <folder>/{compiler,bundle,licenses,VERSION,catalog.txt}
set -Eeuo pipefail
trap 'printf "AOT build failed at line %s: %s\n" "$LINENO" "$BASH_COMMAND" >&2' ERR
out=$(realpath -m "${1:?folder}")
cd -- "$(dirname -- "$0")/../../.."
ndk=${GOW3_NDK:-${ANDROID_NDK_HOME:-}}
: "${ndk:?Set GOW3_NDK or ANDROID_NDK_HOME}"
llvm=$ndk/toolchains/llvm/prebuilt/linux-x86_64
target=--target=aarch64-linux-android${GOW3_BIONIC_API:-30}
bash tools/android/aot/fetch_compiler.sh "$out"
python3 tools/android/aot/make_catalog.py "$out/catalog.txt"
mkdir -p "$out/lib" "$out/objects"
flags=("$target" -O2 -g -fPIC -pthread -march=armv8.2-a -fno-strict-aliasing -Wall -Wextra -Werror -Isrc -Icpu/aot)
for source in guest_cpu_aot guest_cpu_native; do
    "$llvm/bin/clang++" "${flags[@]}" -std=c++20 -c "cpu/aot/$source.cpp" -o "$out/objects/$source.o"
done
"$llvm/bin/clang" "$target" -c cpu/host_call_arm64.S -o "$out/objects/host_call.o"
# A crash report walks the frames of the unwinder: no -Bsymbolic, no hidden names, as with the library of FEX.
"$llvm/bin/clang++" "$target" -shared -pthread "$out"/objects/*.o -Wl,-soname,libgow3cpu.so -Wl,-z,max-page-size=16384 -Wl,--no-undefined \
    -ldl -llog -o "$out/lib/libgow3cpu.so"
echo 'static int alias __attribute__((unused));' > "$out/objects/alias.c"
"$llvm/bin/clang" "$target" -shared -fPIC -nostdlib "$out/objects/alias.c" -L"$out/lib" -Wl,--no-as-needed -lgow3cpu -Wl,-soname,libbbcpu.so \
    -Wl,-z,max-page-size=16384 -o "$out/lib/libbbcpu.so"
rm -rf "$out/objects"
"$llvm/bin/llvm-readelf" -d "$out/lib/libgow3cpu.so" "$out/lib/libbbcpu.so" | grep -E 'NEEDED|SONAME'
# The helpers that translated code asks for at run time (tools/recomp of bb-recomp 1.3.0, lower_*.cpp).
"$llvm/bin/llvm-nm" -D --defined-only --format=just-symbols "$out/lib/libgow3cpu.so" > "$out/lib/.has"
for helper in cpuid dirty_entry dispatch dispatch_tail get_rounding pop_rounding processor_id push_rounding rdtsc set_rounding syscall trap unwound xgetbv; do
    grep -qx "bbr_$helper" "$out/lib/.has" || { echo "Missing helper for translated code: bbr_$helper" >&2; exit 1; }
done
rm -f "$out/lib/.has"
echo "AOT: $(head -n 1 "$out/VERSION"), $(grep -c ^hook "$out/catalog.txt") places, helpers complete"

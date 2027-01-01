#!/bin/bash
# Builds the CPU core test and runs it on the test device.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; SDK=/opt/homebrew/share/android-commandlinetools
B="$(echo $SDK/ndk/28*/toolchains/llvm/prebuilt/darwin-x86_64/bin)"; O="$ROOT/build/test"; mkdir -p "$O"; D="$ROOT/third_party/dynarmic"
"$B/clang" --target=armv7a-linux-androideabi21 -mthumb -mfloat-abi=softfp -mfpu=neon -O2 -ffreestanding -fno-stack-protector -fno-unwind-tables -nostdlib -fPIE -pie -Wl,-e,_start -o "$O/core.elf" "$ROOT/tests/guest/core.c" -lgcc 2>/dev/null || "$B/clang" --target=armv7a-linux-androideabi21 -mthumb -mfloat-abi=softfp -mfpu=neon -O2 -ffreestanding -fno-stack-protector -nostdlib -fPIE -pie -Wl,-e,_start -o "$O/core.elf" "$ROOT/tests/guest/core.c"
"$B/clang++" --target=aarch64-linux-android29 -std=c++20 -O2 -Wall -I"$D/src" -I"$D/externals/mcl/include" -I"$D/externals/fmt/include" -I"$ROOT/build/boost" \
  "$ROOT/tests/core_test.cpp" "$ROOT"/native/src/{space,cpu,elf}.cpp -static-libstdc++ \
  "$ROOT/build/dynarmic/src/dynarmic/libdynarmic.a" "$ROOT/build/dynarmic/externals/fmt/libfmt.a" "$ROOT/build/dynarmic/externals/mcl/src/libmcl.a" -llog -o "$O/core_test"
ADB="$SDK/platform-tools/adb -s emulator-5580"
$ADB wait-for-device; $ADB push "$O/core.elf" "$O/core_test" /data/local/tmp/ >/dev/null
$ADB shell 'cd /data/local/tmp && chmod 755 core_test && ./core_test core.elf'

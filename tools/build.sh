#!/bin/bash
# Builds dynarmic and the runtime (and its command-line tester) for arm64 Android; only changed files are recompiled.
set -e; ROOT="$(cd "$(dirname "$0")/.." && pwd)"; . "$ROOT/tools/flags.sh"; D="$ROOT/third_party/dynarmic"; mkdir -p "$O" "$DB"
if [ "$(cat "$DB/flags" 2>/dev/null)" != "$STAMP" ]; then
  F="${OPT[*]}"; F="${F//"$P"/\"$P\"}"    # the project folder has spaces in its name
  cmake -G Ninja -S "$D" -B "$DB" -DCMAKE_TOOLCHAIN_FILE="$N/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 \
    -DCMAKE_BUILD_TYPE=Release -DDYNARMIC_TESTS=OFF -DDYNARMIC_FRONTENDS=A32 -DBoost_NO_BOOST_CMAKE=ON -DBoost_INCLUDE_DIR="$ROOT/build/boost" -DCMAKE_CXX_FLAGS="$F" >/dev/null
  ninja -C "$DB" -t clean >/dev/null; rm -f "$O"/*.o; echo "$STAMP" > "$DB/flags"
fi
ninja -C "$DB" dynarmic >/dev/null
CXX=("$B/clang++" --target=aarch64-linux-android29 -std=gnu++20 "${OPT[@]}" -g1 -Wall -Wno-misleading-indentation -fPIC "-I$D/src" "-I$D/externals/mcl/include" "-I$D/externals/fmt/include" "-I$ROOT/build/boost")
pids=(); for f in "$ROOT"/native/src/{space,cpu,elf,kernel,system,gpu,audio,input,bb10}.cpp "$ROOT/tests/boot.cpp"; do o="$O/$(basename "$f" .cpp).o"; if [ ! -f "$o" ] || [ -n "$(find "$f" "$ROOT"/native/src/*.h "$ROOT"/native/src/*.inc "$ROOT"/native/gen/*.inc -newer "$o" 2>/dev/null)" ]; then "${CXX[@]}" -c "$f" -o "$o" & pids+=($!); fi; done
for p in "${pids[@]}"; do wait $p || exit 1; done
"${CXX[@]}" "$O"/{space,cpu,elf,kernel,system,gpu,audio,input,bb10,boot}.o -static-libstdc++ "$DB/src/dynarmic/libdynarmic.a" "$DB/externals/fmt/libfmt.a" "$DB/externals/mcl/src/libmcl.a" -llog -lEGL -lGLESv3 -landroid -lnativewindow -laaudio -o "$O/boot"
[ -n "$NOPUSH" ] || "$SDK/platform-tools/adb" -s emulator-5580 push "$O/boot" /data/local/tmp/ >/dev/null
echo built

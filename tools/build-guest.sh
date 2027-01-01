#!/bin/bash
# Builds the small ARM libraries that connect BB10 programs to the phone's GPU. They link against stand-ins for the QNX libraries.
set -e; ROOT="$(cd "$(dirname "$0")/.." && pwd)"; G="$ROOT/guest"; O="$ROOT/build/guest"; B="$(echo /opt/homebrew/share/android-commandlinetools/ndk/28*/toolchains/llvm/prebuilt/darwin-x86_64)"; mkdir -p "$O/gpu"
python3 "$ROOT/tools/gen_gl.py" "$ROOT/.firmware/os/usr/lib/libGLESv2.so.1" "$B/sysroot/usr/include" "$G/gen_gles2.S" "$G/gen_names.h" "$ROOT/native/gen/gles.inc.new"; cmp -s "$ROOT/native/gen/gles.inc.new" "$ROOT/native/gen/gles.inc" && rm "$ROOT/native/gen/gles.inc.new" || mv "$ROOT/native/gen/gles.inc.new" "$ROOT/native/gen/gles.inc"
CC=("$B/bin/clang" --target=armv7a-none-eabi -march=armv7-a -mfloat-abi=softfp -mfpu=neon -O2 -fPIC -fvisibility=hidden -ffreestanding -fno-builtin -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-unused-variable -Wno-incompatible-library-redeclaration)
LD=("$B/bin/ld.lld" -shared --hash-style=sysv -z max-page-size=4096 -z norelro -z nognustack --no-rosegment --no-eh-frame-hdr -Bsymbolic)
lib() { local so=$1; shift; local objs=(); for f in "$@"; do "${CC[@]}" -c "$G/$f" -o "$O/${f%.*}.o"; objs+=("$O/${f%.*}.o"); done; "${LD[@]}" --unresolved-symbols=ignore-all "${objs[@]}" "$O/libc.so.3" -soname "$so" -o "$O/gpu/$so"; }
"${CC[@]}" -x c -c /dev/null -o "$O/empty.o"; "${LD[@]}" "$O/empty.o" -soname libc.so.3 -o "$O/libc.so.3"
# Some programs link to OpenGL ES 1 without drawing with it. A stand-in with the same names, all doing nothing, lets them load.
python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); from fun import Elf
n = sorted(x for x in Elf(sys.argv[2]).syms if x.startswith("gl") and x.isalnum())
open(sys.argv[3], "w").write(".syntax unified\n.arm\n.text\n" + "".join(f".globl {x}\n.type {x},%function\n{x}:\n" for x in n) + " mov r0,#0\n bx lr\n")' "$ROOT/tools" "$ROOT/.firmware/os/usr/lib/libGLESv1_CM.so.1" "$O/gles1.S"
"${CC[@]}" -c "$O/gles1.S" -o "$O/gles1.o"; "${LD[@]}" "$O/gles1.o" "$O/libc.so.3" -soname libGLESv1_CM.so.1 -o "$O/gpu/libGLESv1_CM.so.1"
lib libopenwfd-bb.so openwfd.c; lib screen-gpu.so blit.c; lib libEGL.so.1 egl.c; lib libGLESv2.so.1 gen_gles2.S; lib libbb-input.so input.c; lib libnohid.so nohid.c
# Sound: BlackBerry's library replaced by ours. Every name it exports that we do not implement says there is no such device.
"${CC[@]}" -c "$G/asound.c" -o "$O/asound.o"
python3 -c 'import sys,subprocess
def names(*a): return {l.split()[-1] for l in subprocess.run([sys.argv[1],*a],capture_output=True,text=True).stdout.splitlines() if " T " in l}
n = sorted(x for x in names("-D","--defined-only",sys.argv[2]) - names("--defined-only",sys.argv[3]) if x.startswith("snd_"))
def value(x): return "#1024" if x.endswith("_sizeof") else "#0" if x.endswith(("_free","_free_hint")) else "#-19"
open(sys.argv[4],"w").write(".syntax unified\n.arm\n.text\n" + "".join(f".globl {x}\n.type {x},%function\n{x}:\n mvn r0,#18\n bx lr\n" if value(x)=="#-19" else f".globl {x}\n.type {x},%function\n{x}:\n mov r0,{value(x)}\n bx lr\n" for x in n))' "$B/bin/llvm-nm" "$ROOT/.firmware/os/lib/libasound.so.2" "$O/asound.o" "$O/asound-rest.S"
"${CC[@]}" -c "$O/asound-rest.S" -o "$O/asound-rest.o"; "${LD[@]}" --unresolved-symbols=ignore-all "$O/asound.o" "$O/asound-rest.o" "$O/libc.so.3" -soname libasound.so.2 -o "$O/gpu/libasound.so.2"
cat > "$O/gpu/graphics.conf" <<'C'
begin khronos
  begin egl display 1
    egl-dlls = libEGL.so.1
    glesv2-dlls = libGLESv2.so.1
  end egl display
  begin wfd device 1
    wfd-dlls = libopenwfd-bb.so
  end wfd device
end khronos
begin winmgr
  begin globals
    blit-config = gpu
    blits-logsize = 4096
    input-logsize = 8192
    requests-logsize = 65536
    queue-start-size = 100
    idle-timeout = 200
    shortcuts = .alt
  end globals
  begin display internal
    formats = rgb565 rgba8888 rgbx8888
    cursor = none
  end display
  begin class framebuffer
    display = internal
    pipeline = 1
    format = rgba8888
    usage = gles2
  end class
end winmgr
C
cp "$G"/*.sh "$O/gpu/"; A="/opt/homebrew/share/android-commandlinetools/platform-tools/adb"; [ -n "$NOPUSH" ] || "$A" -s emulator-5580 push "$O/gpu" /data/local/tmp/bb/ >/dev/null; echo guest-built

#!/bin/bash
# Creates (once) and boots the project-local Android test device, headless with GPU.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; T="$ROOT/.toolchain"; SDK="$T/sdk"
export ANDROID_AVD_HOME="$T/avd" ANDROID_SDK_ROOT="$SDK" ANDROID_HOME="$SDK"
A="$ANDROID_AVD_HOME/bb10.avd"
mkdir -p "$SDK/platforms" "$SDK/platform-tools"
if [ ! -f "$A/config.ini" ]; then
  mkdir -p "$A"
  printf 'avd.ini.encoding=UTF-8\npath=%s\ntarget=android-34\n' "$A" > "$ANDROID_AVD_HOME/bb10.ini"
  cat > "$A/config.ini" <<C
AvdId=bb10
PlayStore.enabled=false
abi.type=arm64-v8a
avd.ini.encoding=UTF-8
hw.cpu.arch=arm64
hw.cpu.ncore=4
hw.ramSize=3072
hw.gpu.enabled=yes
hw.gpu.mode=host
hw.keyboard=yes
hw.lcd.density=420
hw.lcd.height=2400
hw.lcd.width=1080
hw.mainKeys=no
image.sysdir.1=system-images/android-34/google_apis/arm64-v8a/
tag.id=google_apis
disk.dataPartition.size=6G
C
fi
exec "$SDK/emulator/emulator" -avd bb10 -no-window -no-audio -no-boot-anim -no-snapshot -gpu host -port 5580

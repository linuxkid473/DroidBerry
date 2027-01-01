#!/bin/bash
# run.sh [-t] [-s SECONDS] PROGRAM [ARGS]: runs a BB10 program on the test device.
A=/opt/homebrew/share/android-commandlinetools/platform-tools/adb; T=""; S=20; while :; do case "$1" in -t) T=-t; shift;; -s) S=$2; shift 2;; *) break;; esac; done
q=""; for x in "$@"; do q="$q '${x//\'/\'\\\'\'}'"; done
exec "$A" -s emulator-5580 shell "cd /data/local/tmp && LD_DEBUG='$LD_DEBUG' $ENVS timeout $S ./boot $T bb $q 2>&1; echo \"[exit \$?]\""

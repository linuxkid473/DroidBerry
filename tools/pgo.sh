#!/bin/bash
# Records native/pgo.profdata: an instrumented app boots BB10 on the test device and opens File Manager, and the
# compiler later optimises for the paths taken. Run it again after large changes to the translator.
set -e; ROOT="$(cd "$(dirname "$0")/.." && pwd)"; . "$ROOT/tools/flags.sh"; A=("$SDK/platform-tools/adb" -s emulator-5580); a() { "${A[@]}" "$@" </dev/null; }
PGO=gen DEBUG=1 bash "$ROOT/tools/build-app.sh" install >/dev/null
a shell am force-stop bb10.passport; a shell 'run-as bb10.passport rm -f files/bb10/pgo.profraw'; a logcat -c; a shell am start -n bb10.passport/.MainActivity >/dev/null
for i in $(seq 1 120); do a logcat -d -s bb10k | grep -q 'BB10 is up' && break; sleep 2; done; sleep 20
# two pages to the right, then File Manager (positions on the 1080x2400 test device)
a shell 'input swipe 850 1000 200 1000 200; sleep 5; input swipe 850 1000 200 1000 200; sleep 8; input tap 540 720; sleep 25'
a shell 'echo profile > /data/local/tmp/pgocmd; chmod 644 /data/local/tmp/pgocmd; run-as bb10.passport cp /data/local/tmp/pgocmd files/bb10/cmd; sleep 5'
a exec-out 'run-as bb10.passport cat files/bb10/pgo.profraw' > "$ROOT/build/pgo.profraw"
"$B/llvm-profdata" merge --sparse -o "$ROOT/native/pgo.profdata" "$ROOT/build/pgo.profraw"
ls -l "$ROOT/native/pgo.profdata"

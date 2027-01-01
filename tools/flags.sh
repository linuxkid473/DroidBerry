# Compiler setup shared by the builds. PGO=gen makes an instrumented app that records which paths BB10 really takes
# (tools/pgo.sh); the normal build lets the compiler use that record.
SDK=/opt/homebrew/share/android-commandlinetools; N="$(echo $SDK/ndk/28*)"; B="$(echo $N/toolchains/llvm/prebuilt/darwin-x86_64/bin)"
OPT=(-O3 -flto=thin -fno-semantic-interposition -mllvm -static-func-full-module-prefix=false); P="$ROOT/native/pgo.profdata"; V=""
if [ "$PGO" = gen ]; then OPT+=(-fprofile-generate -DPGO); V=-gen
elif [ -f "$P" ]; then OPT+=("-fprofile-use=$P" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin); fi
O="$ROOT/build/rt$V"; DB="$ROOT/build/dynarmic$V"
# a new flag or a new profile means everything is compiled again
STAMP="${OPT[*]}"; if [ -z "$V" ] && [ -f "$P" ]; then STAMP="$STAMP $(cksum < "$P")"; fi

# Building and debugging

Built on an Apple Silicon Mac. The scripts contain the paths of that set-up: Homebrew's `android-commandlinetools` with NDK
28.2, platform 36 and build-tools 36.0.0, plus cmake, ninja, Python 3 and Docker. Java tools run in the
`eclipse-temurin:21-jdk` container because JVMs crash on the macOS beta in use.

## Once: dynarmic

```bash
git clone --recursive https://github.com/azahar-emu/dynarmic.git third_party/dynarmic
git -C third_party/dynarmic checkout a46601580d5512d324104f985b5f0209dc980ddc
git -C third_party/dynarmic submodule update --init --recursive
git -C third_party/dynarmic apply ../../patches/dynarmic.patch
```

Put the Boost headers (1.92 was used) in `build/boost/boost`; `tools/build.sh` configures and builds dynarmic itself.

After changing dynarmic, save it: `git -C third_party/dynarmic diff > patches/dynarmic.patch`.

## Firmware for development

`tools/build-guest.sh` reads the list of GL functions from the image's `libGLESv2.so.1`, so an unpacked image is needed in
`.firmware/` (never committed): `os/`, `user/`, `boot/`, `os.meta` and `user.meta`, the folders the app's importer makes.
`tools/fwx.cpp` lists and extracts partitions on the Mac:

```bash
mkdir -p build/host && clang++ -std=c++20 -O2 tools/fwx.cpp native/src/fwimage.cpp -o build/host/fwx
build/host/fwx IMAGE.exe list
```

The test device keeps the same folders in `/data/local/tmp/bb`. Run `tools/prune-apps.py` on `user/` if apps were left out.

## Scripts

| Script | What it does |
|---|---|
| `tools/build-app.sh [install]` | builds `build/app/bb10.apk`; `DEBUG=1` allows `run-as`; `install` targets the emulator |
| `tools/avd.sh` | creates and starts the test device (emulator-5580) |
| `tools/build.sh`, `tools/build-guest.sh` | the command-line runtime and the guest parts, pushed to the test device |
| `tools/run.sh [-t] [-s SECONDS] PROGRAM ARGS` | runs one BB10 program; `-t` traces kernel calls |
| `tools/core-test.sh` | CPU tests |
| `tools/pgo.sh` | records `native/pgo.profdata`, which later builds optimise for (run after large translator changes) |
| `tools/fun.py`, `tools/xref.py`, `tools/syms.py`, `tools/need.py` | disassembly, references, symbols, library lists |

## Finding out what BB10 is doing

Pass these to `run.sh` as `ENVS="NAME=value"`:

- `TRACE=program`: kernel calls of programs whose path contains this
- `SNAP=file`: picture of the display at exit, plus `file.sheet` with every window buffer (raw: width, height, RGBA)
- `GLTRACE=program`, `GLERR=1`, `TEXDUMP=file,id,w,h`: a frame's GL calls, failing GL calls, one texture
- `INPUT=file`: test input, such as `tap 700 700`, `swipe 1200 700 250 700 180`, `snap FILE`
- `MEMINFO=1`: heap use by allocation size

Inside BB10, `slog2info` prints the programs' own logs (the navigator's are very detailed), `pidin` lists threads, and
`/dev/screen` shows every window's state.

In a debug build of the app, create `files/bb10/debug` with `run-as`. Then `files/bb10/cmd` takes the same input commands and
`report`, which writes all threads to `report.txt`, `sh COMMAND`, which runs a BB10 command with its output in
`rw/var/tmp/out`, and `trace PROGRAM`, `trace PROGRAM#THREAD` or `trace off`. The same text in `files/bb10/trace` traces from the
next start. The log also shows frame rates, pauses between frames and long holds of the kernel lock.

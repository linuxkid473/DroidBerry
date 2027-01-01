# How it works

```
 Android app        PhoneView (body, keyboard)      MainActivity (display surface, setup)
                              |  jni.cpp                       |
 Runtime            kernel.cpp / system.cpp / procfs.inc    net.inc    gpu.cpp    input.cpp
 (libbb10.so)       cpu.cpp + dynarmic: ARMv7 -> ARM64        |
 -----------------------------------------------------------------------------------------
 BB10 programs      libc, pps, screen, authman, launcher, navigator, apps   (BlackBerry's, unchanged)
 our guest parts    libEGL, libGLESv2, libopenwfd-bb, screen-gpu, libbb-input, boot.sh
```

Everything above the line is one Android process. A BB10 process is a 4 GiB window of that process's address space; a BB10
thread is an Android thread.

## CPU: `cpu.cpp`, `space.cpp`, dynarmic

[dynarmic](https://github.com/azahar-emu/dynarmic) recompiles guest code. Guest memory is reached directly (base plus
address), so ordinary loads and stores cost one instruction. `patches/dynarmic.patch` changes it in these ways:

- **Shared code.** All threads of a program use one translation. Per-thread data comes from the state register, links
  between blocks are patched atomically, and dropping code makes every thread leave and forget remembered addresses.
- **Jump table.** Indirect jumps are first looked up in a small per-thread table, without a lock.
- **Compact records.** What is known about blocks sits in plain arrays. It used to take over a gigabyte.
- **Exclusive accesses** (`ldrex`/`strex`) become compare-and-swap, without a global monitor.
- Unknown coprocessor instructions raise "undefined instruction", as programs probing for features expect.

The runtime and dynarmic are built with link-time and profile-guided optimisation (`tools/flags.sh`). Several threads of a
starting app translate at once: blocks are decoded outside the lock, and a thread waits awake for it briefly, since sleeping
and waking cost more than the wait.

## Kernel: `kernel.cpp`

Replaces the QNX Neutrino kernel calls (`svc #0x51`, number in r12): messages, channels, connections, pulses, signals,
timers, mutexes, condition variables, semaphores, threads. Message passing is a copy between two windows. One lock guards
all kernel state and is never held while guest code runs.

Timed waits on a condition variable last at least a millisecond, one tick of a QNX clock.

## Process manager: `system.cpp`, `procfs.inc`

What `procnto` does besides messaging: spawn, fork, exec, memory mapping, the path space, built-in devices, shared memory,
`/proc/<pid>/as`.

Files come from layers, first match wins: `rw/` (writable), `gpu/` (ours), then the unpacked `user/`, `boot/` and `os/`. Only
`rw/` changes. `rw.log` records deletions, owners, modes and access lists, since an app cannot chown files itself. Deleting
`rw/` resets the phone.

Files on a phone are tagged with encryption domains. Ours are not encrypted, so every domain answers "open", and the tags are
kept in `rw.log` with the other details.

A program that ends gives its 4 GiB window back at once. Android has room for only about 125 of them.

## Events

Servers keep the id of a request that asked to be told about something (`select()`, `ionotify()`) and answer long after the
reply. Each request id is therefore unique per connection and remembers its thread, because the event must wake exactly that
thread. Signals 57 to 64, which `select()` uses, are always queued, and waiting for a signal works while it is blocked.

## Network: `net.inc`

BB10's socket library opens `/dev/socket/<family>` and sends numbered requests to it; `net.inc` answers them.

- Internet sockets are sockets of the phone.
- Connections between BB10 programs (127.0.0.1) are private socket files in the app's folder. BlackBerry's mail and calendar
  service is a web server on port 8888, and no other app on the phone can reach it.
- Name lookups go to 127.0.0.1:53, where Android's own resolver answers, so VPNs and private DNS apply.
- One thread polls for all waiting guest threads and for programs that asked for an event.

## Graphics: `gpu.cpp`, `guest/`

BlackBerry's window server, `/sbin/screen`, runs untouched on our display driver.

1. `openwfd.c` is the driver. It allocates window buffers, each with a guest shared-memory side and an Android hardware
   buffer, and passes finished frames to the host.
2. `egl.c` and the generated `libGLESv2` turn each GL call into one trap to the phone's own GLES driver.
3. A program draws into a private texture. At the end of a frame the GPU copies it into the window's buffer the right way up:
   GL stores rows from the bottom, BB10 expects them from the top.
4. `screen` composites the windows with GLES, and the runtime presents the result on the app's surface.

The compositor fences every buffer it samples, and a program waits for that fence before drawing its next frame into it, so
the display never shows a buffer half redrawn.

Frames never queue up: a newer frame replaces one that is still waiting, and a program draws at most once per display refresh.

BB10 uses B,G,R,A colours. `bgraWorks()` tries whether the phone's driver really handles them and converts if not.

## Sound: `audio.cpp`, `guest/asound.c`

Every BB10 program plays through `libasound.so.2`, directly or through OpenAL, SDL or the media player. That library
is replaced (`/gpu` is first on the library path): the playback calls hand samples to the runtime, each stream is an
AAudio stream, and the write blocks until there is room, which is what paces the program. Recording and the mixer
answer "no such device"; all other names the original exports are there and answer the same. Nothing plays while the
app is off screen.

## Input: `input.cpp`, `guest/input.c`

A helper inside BB10 waits for events and hands them to the window server with `screen_inject_event()`. The strip below the
display (y from 1440) is where swiping up begins. On a Passport those touches come from the touch keyboard, so the navigator's
config leaves the strip off; `boot.sh` writes a copy with `input_bezel_bottom_enabled=1`.

The same helper publishes the phone's battery and connection, which Android reports to the app, in the objects where BB10's
status bar and apps look for them.

## The Z10 and full-screen touch

BB10 is told it runs on a Z10: a 768x1280 display, the `kingna` device properties, hardware ID `0x8700240a` (BB10 looks up a
phone's keys by it; with the Passport's ID no on-screen keyboard appears and Phone crashes), the full-touch navigator layout
and `nav_phone.conf`. Four things make the on-screen keyboard work:

- `keyboard-imf` serves the object apps use to raise it. It quits without a USB input server, so `nohid.c` stands in for one.
- The input language must be stored as a list of layouts.
- The keyboard waits for BlackBerry's installer to verify the language package. No installer runs, so `boot.sh` answers.
- `screen_inject_event()` gives touches to the focused program, not to the keyboard over it. `input.c` reads whether the
  keyboard is up and how high, and sends touches that start on it to its process with `screen_send_event()`.

## Bringing files in: `Import.java`

Picked files are written into `rw/accounts/1000/shared/`, by type. The folders' owners and permissions come from the image's
metadata, so BB10 sees them like any other file there.

## Start-up: `guest/boot.sh`

Starts BlackBerry's own programs directly instead of through `startup.sh`, whose hardware checks do not apply here:
slogger2, pipe, mq, pps, powerman, screen, authman, coreServices2, the certificate services, launcher; the launcher starts the
navigator. `perimeter_mgr` needs the
phone's encryption hardware, so the script publishes what it would report for a phone with no password and no work space,
and keeps its `authentication/control` object open. The navigator waits for both.

`coreServices2` must run, and the device properties must be complete, before the navigator starts: without `defaultTheme` every
Cascades program crashes. Settings waits for the certificate services. Text input is two programs, `input_service` (languages,
spelling) and `imfwk` (what apps connect to); they come before the launcher, because it loads Search in advance. After the
launcher come the PIM service (Python 3.2) for Contacts, Calendar and the Hub, then the share menu. `bslauncher` starts further
services (phone, places, search, accessibility) when a program first asks for them.

Two things BB10's installer does at start-up happen in `bb10.cpp` instead. Every language package has a list of links
(`assets/links`); they become path links. And the time zones come from Android: its single `tzdata` file is unpacked, and each zone
is rewritten in the old 32-bit form, with all changes up to 2037 spelled out, because BB10's libc reads nothing newer.

## Importer: `importer.cpp`, `fwimage.cpp`

Reads the autoloader: the boot image (IFS), the system (RCFS) and the user partition (QNX6). It leaves out the Android
runtime, voice data and shop demos, then removes missing apps from the app lists, because the navigator crashes on them at
its first start. Links are stored as text and never followed while unpacking.

## App: `app/`

The package is still `bb10.passport`, so that installing DroidBerry keeps an unpacked system.

- `PhoneView` draws the body and keyboard and turns keys into BB10 key codes. All positions are shares of the body's width, taken
  from a straightened photograph of a black Q10 and a front view of a white one: 1 : 1.80, display 86.8 % of the width. On taller
  phones the rest stays black. The strip between display and keys, including the first metal fret, belongs to the swipe up.
  Holding a letter types a capital; double-tapping alt or shift locks it.
- `Logo` draws the seven seeds and the name. Slate, the lettering of the real keys, is loaded from the user's unpacked image;
  before that Android's own typeface stands in.
- `Welcome` is the introduction: colour, software, gestures, keyboard. It lies over the phone, so BB10 can start underneath.
- `MainActivity` joins them, unpacks the image, and shows the start picture, whose bar fills in the time the last start took.

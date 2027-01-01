# How it came together

The goal was a BlackBerry 10 "emulator" for Android with a BlackBerry layout, vibrating keys, GPU rendering and no root. It
was to avoid emulating a kernel, following [PocketNT](https://github.com/everettjf/PocketNT) and
[WinDroid](https://github.com/WindySha/WinDroid): load the original binaries and answer their system calls inside an
ordinary app. A look-alike was ruled out early; the real Passport system had to boot.

## Order of work

1. Readers for the autoloader and its three file systems.
2. ARMv7 on ARM64 with dynarmic, then the ELF loader and enough kernel for BlackBerry's libc.
3. The shell, fork and exec, pipes, message queues, logging, PPS.
4. The window server on our display driver, then EGL and GLES.
5. authman, launcher and navigator, up to the home screen with touch.
6. The Android app: Q10 body after a photo, white and black, keyboard, importer.
7. Speed: memory from 1.98 to 0.53 GB, idle load from 31% to under 1% of a core, start-up from about 15 to 12-13 s.

QNX behaviour was worked out from public NDK headers, the firmware's scripts and logs, and disassembly of the shipped
binaries. No leaked QNX source was used.

## Bugs worth remembering

| Symptom | Cause |
|---|---|
| Random hangs opening pipes | A connection number was reused before the server had released it |
| PPS refused to start | Renaming a folder from the read-only image left the old name visible |
| Navigator never started its core | Events must reach a client after its request was answered, so request ids carry the connection |
| Threads stuck on a lock nobody held | `pthread_cond_wait` leaves the mutex hold count for the kernel to clear and restore |
| Handlers set with `signal()` had no effect | libc passes one buffer for the new and the old action; the old was written first |
| 16 s to start an app | authman makes about 2,000 short threads, each of which got a new translator |
| Navigator slept at once | It asks the power manager for the mode; without `powerman` that reads as "off" |
| Icons and text missing | The emulator's GL driver silently ignores partial BGRA texture updates |
| Everything upside down | GL rows start at the bottom, BB10 window buffers at the top |
| Works from the shell, not in the app | Apps may not reopen a memfd by path, and app files are mode 0600 |
| Browser: collector ran off the stack | WebKit asks `/proc/self` itself for its stack bounds, not only `/proc/self/as` |
| Browser: JavaScript stopped itself | libc flushes caches without a kernel call, so stale translations ran; `_cache_control_r` is redirected |
| Animations seconds late, X on an app froze | The compositor queued every frame, up to 550 of them; now only the newest waits |
| Settings black | It waits for the certificate service, which needs answers about encryption domains |
| A service crashed reading its environment | The first thread's stack was freed when that thread ended; arguments and environment live there |
| Contacts and Calendar never loaded | A thread waiting for a signal it had blocked was never woken |
| The app died after 45 minutes | Ended programs kept their 4 GiB window until their parent asked about them |
| Apps went deaf after a while | When the window server let a spare thread go, all requests that thread had taken were failed |
| Accessibility service never answered | A message woke a thread that only takes pulses, and stayed in the queue |
| `bslauncher` waited for itself | A server does not get requests for its own names unless it asks to |
| Swiping up worked only in some apps | BB10's sensor below the display is off on a Passport, whose touch keyboard covers that area |
| Crash in translated code after an hour | Other threads could jump into a new block before the instruction cache had been cleaned for it |
| Calendar a day behind | Today's zone files leave the part empty that BB10's libc reads |
| No typing in any app | `imfwk` was never started, and `input_service` waited for the language packages' links |
| Search stayed blank | Its settings object was made by `bslauncher` as root, so the search service could not open it, and Search waited for ever |
| Settings black again | `wireless_manager` is registered for an object it never offers; whoever asked `bslauncher` for it waited for ever |
| Services started but never handed over | One that offers only PPS objects attaches no path, so `bslauncher` was never told to look again |
| Tutorials crashed | No input language was active; on a phone the set-up chooses the first |
| Contacts and Remember black on a phone | PIM sets Python's thread switch interval to 10 µs; with no 1 ms clock tick its threads only passed their lock around and it never finished starting |
| No on-screen keyboard as a Z10 | BB10 still had the Passport's hardware ID, and `keyboard-imf` was not running |
| "Loading Language" for ever | The keyboard waits for the installer to verify the language package |
| Taps went through the on-screen keyboard | Injected touches go to the focused program |
| Apps slow to open | Every launch translates afresh: now optimised builds, and threads translate side by side |

## Next

The camera and microphone, newer certificates for the Browser, and trying real accounts in the Hub.

<p align="center"><img src="docs/media/banner.svg" alt="DroidBerry: the real BlackBerry 10, on your Android phone" width="100%"></p>

<p align="center">
  <a href="https://github.com/linuxkid473/DroidBerry/releases/latest"><img alt="Download the APK" src="https://img.shields.io/badge/Download-APK-5B2A86?style=for-the-badge&logo=android&logoColor=white"></a>
</p>

**Not a skin. Not a launcher theme.** DroidBerry runs BlackBerry 10 itself, from a BlackBerry Passport system image, inside an
ordinary Android app. BlackBerry's own programs run on a replacement for the QNX kernel written for this project, their ARMv7
code is recompiled to your phone's ARM64, and their graphics go straight to your GPU. No root. No virtual machine.

<p align="center">
  <img src="docs/media/screen-q10.png" width="31%" alt="Q10 mode">
  <img src="docs/media/screen-z10.png" width="31%" alt="Z10 mode">
  <img src="docs/media/screen-full.png" width="31%" alt="Full-screen touch mode">
</p>

## What you get

- **The real thing:** the Hub, Contacts, Calendar, Remember, File Manager, Settings, Clock, Weather, the gestures.
- **Three phones:** a Q10 with its keyboard, a Z10, or plain full-screen touch.
- **Typing that feels right:** vibrating keys, and BlackBerry 10's own touch keyboard.
- **Your files:** bring photos, music and documents across from your phone.
- **Sideloading:** install native BlackBerry 10 `.bar` apps and games, development builds included.

## Install in 3 steps

1. **Download** `DroidBerry.apk` from the [latest release](https://github.com/linuxkid473/DroidBerry/releases/latest) and open it.
   Android asks you to allow installs from your browser or file app.
2. **Get your Passport autoloader** into your phone's Downloads folder. DroidBerry needs the BlackBerry Passport autoloader
   (`.exe`) for BlackBerry 10.3.3; it was developed with `10.3.3.3216`.
3. **Open DroidBerry**, pick a colour, choose that file. It is unpacked on the phone, and BlackBerry 10 starts.

**You need:** a 64-bit Android phone (Android 10 or newer) and about 3 GB of free space while unpacking.
It has been used on a Pixel 7 Pro and an Android 14 emulator. Other phones are untested, so reports are welcome.

> **DroidBerry contains no BlackBerry software.** You supply your own copy. Please do not ask for, or post, download links here.

## Using it

| To do this | Do this |
|---|---|
| Go home / minimise an app | Swipe up from below the screen |
| Open the DroidBerry menu | Tap the gear, bottom right |
| Change phone (Q10, Z10, full screen) | Menu → **Phone** |
| Add photos, music, documents | Menu → **Add files to BlackBerry 10** |
| Install a `.bar` app | Menu → **Sideload an app (.bar)** |
| Bring back word suggestions | BlackBerry 10 Settings (they start off) |

## Honest limits

- **Dead services stay dead.** BBM and BlackBerry World open but cannot connect.
- **Old certificates** mean many of today's web sites are refused.
- **Sound is new.** Games and apps can play through the phone's speaker or headphones. Recording does not work, and
  the volume keys set the Android media volume, not BlackBerry's.
- **No calls, SMS, camera, microphone, sensors, Bluetooth or GPS.**
- **Android apps (APK) do not run**, including Android apps packed as `.bar`. BlackBerry's Android runtime is not used yet.
- Sideloaded apps cannot be removed from inside BlackBerry 10 yet.
- Mail and calendar accounts have not been tried.

## How it works

- [How it works](docs/how-it-works.md): the kernel, the recompiler, graphics and input
- [Building it](docs/building.md)
- [The story and the best bugs](docs/history.md)

## Credits and licence

DroidBerry's code is under the [MIT licence](LICENSE). The recompiler is [dynarmic](https://github.com/azahar-emu/dynarmic), under its
own licence; see [third-party notices](THIRD_PARTY_NOTICES.md). The licence covers this project's code only, not BlackBerry's
software or trademarks.

DroidBerry is an unofficial hobby project. It is not affiliated with or endorsed by BlackBerry Limited. BlackBerry, BlackBerry 10,
BBM and the BlackBerry logo are trademarks of their owners.

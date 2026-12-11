# PokeBonk VR

PokeBonk on a big curved screen in VR, for the Meta Quest (Quest 2, Pro, 3 and 3S), running standalone on the headset.

**Game by CHARCHER** (pokebonk.com) Â· **VR port by NICEGUY**

This is only the VR viewer. It contains none of the game: the game is the real PokeBonk website shown in a locked-down
browser (only PokeBonk's own sites and the few pages its links and sign-in need can be opened). The pictures and models
used for the room around the screen are downloaded from pokebonk.com on first use and cached on the headset; nothing from
the game is stored in this repository or inside the APK.

## What it does

- A large curved screen (wide presets up to 32:9) showing the game, with a soft glow in the colours of the picture.
- The Touch controllers reach the game as a gamepad (the site only reads controllers in its desktop mode, so the viewer
  tells the page a gamepad is connected). Reach a hand into the Poké Ball on your right to grab it: that is pointer mode, with a red laser that works as a mouse. Put it back to play with the controllers. A VR keyboard (letters and symbols) is in the menu on your right for logging in.
- A room around the screen that follows the game: one themed room per zone (sky, mountains, ground and path from the game's
  own art, scenery, items, PokÃ©mon and the zone's landmark buildings as simple 3D models) and a main-menu room.
- Settings panel: resolution, game sharpness, interface size, theme, volume, glow, brightness, contrast, room, room light, and "screen has no obstructions" (untick it to see your hands over the screen).
- "Check for updates" button in the menu: fetches the latest build from the project's download site and installs it (Android asks you to confirm).
- Left hand is a PokÃ© Ball, right hand is a Great Ball.

## Install

Download the APK, then sideload it (Meta Quest Developer Hub, SideQuest, or `adb install PokeBonkVR-1.1.1.apk`).
It appears in the library under *Unknown sources*; opening it goes straight into VR.

## Build

Windows, no Gradle. Needs a JDK, the Android SDK with build-tools 36.0.0 and platform android-36, and NDK 27.2.12479018.

```
set ANDROID_HOME=D:\Android\Sdk
build-release.cmd
```

The APK is written to `build-release\PokeBonkVR-1.1.1.apk`. It is signed with `keys\release.jks` if you have created one
(`keytool -genkeypair -keystore keys\release.jks -alias pokebonkvr ...`, password in `keys\release-pass.txt`), otherwise
with the standard Android debug key, which is fine for trying it out.

## Layout

| Path | What |
| --- | --- |
| `src/android/java/local/pokebonkvr/VrActivity.java` | the app: WebView, input, settings, rooms |
| `.../Panels.java` | keyboard, wrist panel and settings panel drawn as pictures |
| `.../Rooms.java`, `Glb.java` | downloads zone art, builds the sprite atlas, reads the landmark `.glb` models |
| `src/android/assets/shim.js` | page script: gamepad, scrolling, game-state signal |
| `src/native/xr.c` | OpenXR + OpenGL ES renderer: curved screen, room, props, hands |
| `vendor/openxr/` | Khronos OpenXR loader (Apache-2.0) |

## License

The VR port's code is released under the [MIT License](LICENSE), Copyright (c) 2026 NICEGUY. This covers only the code in
this repository. It does not cover PokeBonk (CHARCHER) or anything from PokÃ©mon (Nintendo, Creatures, Game Freak). The
OpenXR loader in `vendor/` is Apache-2.0 and keeps its own license.

## Credits and notes

PokeBonk is by CHARCHER. PokÃ©mon and the PokÃ© Ball design belong to Nintendo, Creatures and Game Freak; this project is an
unofficial fan viewer and is not affiliated with any of them.


## Third-party assets

The controller models in `vendor/controllers` (Quest 2 `oculus-touch-v3`, Quest 3 `meta-quest-touch-plus`) come from the
[WebXR input-profiles](https://github.com/immersive-web/webxr-input-profiles) project, MIT licensed (see
`vendor/controllers/LICENSE-assets-MIT.txt`). `tools/bake-controllers.js` turns them into the files in
`src/android/assets/ctl`. The Poké Ball paint is added by the app's shader. The models depict the manufacturer's controllers;
that licence does not grant any right to the device makers' trademarks.

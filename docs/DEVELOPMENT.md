# Development notes

How PokeBonk VR works, what was tried along the way, and what to know before changing it. Written for anyone picking the
project up (including CHARCHER). Tested on a Meta Quest 3S; the other supported headsets are untested.

## How it works

**The screen.** A normal Android `WebView` loads `https://pokebonk.com/`. Each frame it is drawn with
`Surface.lockHardwareCanvas()` into a `SurfaceTexture`. The native side (`src/native/xr.c`, OpenXR + OpenGL ES 3) copies
that texture into a swapchain and shows it as an OpenXR **cylinder layer**, so the compositor handles the curve and the
headset's lens correction. The swapchain is allocated once at 3840x1620; only the top-left part is used for the chosen
resolution. The screen's height is fixed (2.025 m) and its width follows the aspect ratio, so ultrawide presets are wider
and more curved, not taller.

**The whole browser renders at a smaller size than it is shown.** "Game sharpness: Auto" caps the browser at about 1.8
million pixels (same shape as the picture) and stretches it when drawing. On the big ultrawide presets it is the page, not
only the game canvas, that is expensive to draw. Touch and pointer coordinates use the browser size, not the picture size.

**Controllers as a gamepad.** Android WebView exposes no gamepad to the page on the Quest, and the game only reads
controllers in its desktop mode. `src/android/assets/shim.js` is injected on every page start and fakes
`navigator.getGamepads()` with a standard-mapping pad fed every frame from the native side. The game turns gamepad mode on
at a button-press edge only if there was no trusted keyboard/mouse/wheel/pointer input in the last ~700 ms, and any trusted
mouse or key input turns it off again.

- **Game mode:** controllers are the pad. The right grip is the game's "peek map" (held Tab, so you can walk with the map
  open) while playing, and RB in menus.
- **Pointer mode:** the right controller is a mouse. Clicks (A or trigger) are sent as finger **touch taps**, because the
  Cloudflare check ignored synthetic mouse presses. Both thumbstick clicks together toggle the mode.
- **Scrolling** in pointer mode uses the right stick through `window.__qscroll` in the shim, which finds the scrollable
  element under the pointer. Plain wheel events did not scroll the long relic list.

**Real browser identity.** An earlier build spoofed a desktop user agent; Cloudflare Turnstile then rejected the human check.
The app keeps the real WebView user agent and tells the game `touch=0` (URL parameter plus the game's own localStorage
switch) to get the desktop layout. Only PokeBonk's own sites, plus the few pages its links and sign-in use (Discord, Ko-fi,
X, GitHub, Cloudflare challenge), can be opened. There is no address bar.

**Panels.** The keyboard (letters and symbols pages), wrist panel (Keyboard, Pointer/Game mode, Settings, Home, Recenter,
Reload) and settings panel are bitmaps drawn in `Panels.java` and uploaded as OpenXR quad layers. Symbols are typed as a
key code with Shift held. Settings are kept in `SharedPreferences`.

**The room.** `Rooms.java` downloads the game's own art from `https://pokebonk.com/assets/` on first use and caches it in the
app's private files. Nothing from the game is in this repository or in the APK. For the current zone:

- one full-screen shader pass per eye draws a sky, two rings of mountain panorama (`pano_far`, `pano_near`), and a tiled
  floor with a path leading to the screen. It is lit by the screen's average colours (left, middle, right) from a 32x18
  blurred copy of the picture and fogged into the horizon;
- 100 billboard sprites (trees, bushes, items, animated PokÃ©mon) from one combined atlas, placed procedurally in the vertex
  shader and kept off the path;
- 1 to 3 landmark buildings per room (Bill's PC and the dojo in the main-menu room), loaded from the game's `.glb` models by
  `Glb.java` and drawn as flat-shaded, texture-coloured triangles;
- PokÃ© Ball (left) and Great Ball (right) hands.

**Which room.** The `WebViewClient.onLoadResource` hook notices which zone's art the game requests (`/assets/env/<zone>/`)
and Auto follows the last one, ignoring requests in the first 8 s after a page start (the sign-in backdrop loads several
zones). The shim reports `QVRPLAY 1/0/-1` (playing / menu / unknown) from the `pad-menu` class the game toggles; a known menu
shown for 2.5 s switches Auto to the main-menu room. Rooms can also be chosen by hand in Settings. Auto changes room while
browsing the zone pickers, which is intended.

## Version history

| Version | Notes |
| --- | --- |
| 0.1 | Curved WebView screen, controllers as gamepad, wrist panel, VR keyboard, glow around the screen. |
| 0.2 | Symbols keyboard page; smoother glow (reads a blurred, time-averaged copy). |
| 0.3 | Pointer-mode clicks as finger taps (A or trigger), minimum press time, frozen pointer until a 45 px drag. |
| 0.4 | Real user agent kept (fixes "failed verification"); `touch=0`. |
| 0.5 | Fixed a shim crash that stopped the fake gamepad installing; every part of the shim isolated. |
| 0.6 | Right grip = peek map; glow fades exactly to zero at the edge; dark theme by default. |
| 0.7 | Wide-screen presets and the VR settings panel. |
| 0.8-0.9 | Ultrawide smoothness (whole-browser downscale, Auto sharpness); right-stick scrolling. |
| 1.0 | Themed rooms from the game's art. |
| 1.1 | Props, main-menu room, ball hands. |
| 1.2 | Auto room fix (the pad class is absent in pointer mode, so "playing" cannot be inferred from it). |
| 1.3 | Real landmark models per room. |
| **Release 1.0** | Clean public build: launches straight into VR, credits splash, PokÃ© Ball icon, no test tooling. |
| **Release 1.1** | Poke Ball pointer stations, right-side menu, display settings (brightness, contrast), updater. |
| **Release 1.1.1** | Real Quest 2 / Quest 3 controller models (immersive-web/webxr-input-profiles, MIT) with a Poke Ball plate. |
| **Release 1.2** | Hands, ball and laser drawn over menus and the game; the Poke Ball zone over the right shoulder; draggable settings/menu panels (hold the trigger on the bar); setup guide with a controls map; pointer ball skins unlocked by hours in the app (15 balls, Master Ball at 60 h); controllers animate button, stick, trigger and grip presses; round Poke Ball plate paint and a round laser; in-page drop-down lists (the browser's own popup is not visible in the headset view); audio wake-up tap after load. |

## Known gaps and ideas

- In pointer mode the main menu cannot be told apart from a run by the pad class alone. A real in-run signal (a DOM element
  visible only during a run) has not been identified; the shim could report which top-level elements are visible.
- Landmarks are rendered flat-shaded with colours sampled from their textures, not with full materials.
- The room costs a full-screen pass per eye; if frame rate drops, set Room to Off in Settings.
- The app targets arm64 (Quest) only.

## Building

See `README.md`. `build-release.cmd` is the whole build (javac, d8, NDK clang, aapt2, apksigner). Bump `versionCode` and
`versionName` in `src/android/AndroidManifest.xml`, and the APK file name in the script, for each release.



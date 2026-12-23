# Android

The port runs on Android 8.0 (API 26) and later, on ARM64 phones, tablets, handhelds and TV
boxes, and on x86-64 (the emulator, some Chromebooks). As everywhere else, you bring your own
game files: the APK holds none.

## Playing

1. Install the APK. Android asks to allow installs from wherever you opened it.
2. Start it, tap the screen and pick your game: `offroad.zip`, a `.sfc`, a `.nes` or a zip of
   one. Hold a file to pick several. A split arcade set needs `offroad.zip` picked with it.
3. The files are copied into the app's own folder, so you can move or delete the ones you picked.

**Touch.** The left thumb steers, wherever it comes down on the left side. Gas, nitro, coin
(Start on the consoles), rewind (`<<`), view and menu have buttons. A thumb between gas and
nitro holds both. Menus are tapped, and Android's back goes a page back or opens the pause menu.

**Controllers.** Press a button on a USB or Bluetooth controller and the touch controls go
away; touch the screen and they come back. They stand for player 1.

**Tilt.** Options > Controls > Steering: Gyro steers by turning the phone like a wheel, if it
has a gyroscope. Invert and sensitivity are beside it.

**Rumble** uses the phone's motor.

## Your files

Everything is in `Android/data/com.offroadrecomp.android/files`, which a computer sees over USB
(Android's own file managers mostly hide it):

| Folder | What goes there |
|---|---|
| `roms` | Game files. Copy them in here instead of picking them, if you like |
| `recompdata` | Settings, saves, best times, ghosts, and `logs` |
| `recompdata/mods`, `recompdata/hd-packs`, `recompdata/tracks` | As on a computer |

Uninstalling deletes it all, unless you say yes when Android offers to keep the app's data.

## Differences from the desktop

- No slang shaders, and no Shader line in the menu: librashader isn't included. The CRT look, scanlines and filters are.
- No Add Mods or Open Mods Folder in the menu. Copy mods over USB.
- No RecompLauncher, so no Recomp Achievements or shared leaderboards. RetroAchievements works.
- Android stops the game while another app is in front. An online game is lost if you leave it.

## Building

With Android Studio, open the `android` folder and run the **release** variant (debug builds
run the emulation unoptimised). From a terminal, with a JDK 17 or later and the Android SDK:

```
cd android
./gradlew assembleRelease
adb install -r app/build/outputs/apk/release/app-release.apk
```

The SDK needs platform 35, NDK 28.2.13676358 and CMake 3.31.6; Gradle fetches them if you have
accepted the licenses. Set `ANDROID_HOME`, or `sdk.dir` in `android/local.properties`. It is
signed with your debug key unless `OFFROAD_KEYSTORE`, `OFFROAD_KEYSTORE_PASSWORD` and
`OFFROAD_KEY_ALIAS` name another. `.github/workflows/android.yml` builds the same APK on GitHub.

## How it is put together

- `android/`: the Gradle project. It builds the root `CMakeLists.txt` into `libmain.so`,
  `libSDL3.so` and `libtcc.so`. `org/libsdl/app` is SDL's Java half, unchanged; CMake stops if
  it isn't from the same release as the C half.
- `OffroadActivity.java` and `src/platform/android.cpp`: the file picker, whose files arrive as
  if dropped on the window, and HTTPS, as Android has no libcurl for apps.
- `src/input/touch_controls.*`: the fingers work a virtual SDL gamepad, so bindings, seats,
  rumble and the menus needed no changes. To try it on a desktop, set `OFFROAD_TOUCH=1`.
- `third_party/tinycc/run_in_pages.h`: compiled code gets pages of its own that are never
  writable and executable at once. TinyCC's sources are unmodified.

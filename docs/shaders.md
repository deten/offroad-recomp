# Slang shaders

The game can draw its picture through a slang shader preset (`.slangp`), the format RetroArch's shaders use: CRT and LCD looks, scalers like xBRZ and ScaleFX, and thousands of others. Shaders are drawn in the Enhanced view only; Original View (F1 or L1) always shows the plain picture. They work in both versions and with every romset.

## What you need

**librashader**, which runs the shaders:

- **Windows:** included in the release (`librashader.dll`, next to the game).
- **Linux and the Steam Deck:** not included yet. Put `librashader.so` (or `librashader.so.2`) next to `offroad-recomp`, or install librashader where the system finds libraries. The librashader project (https://github.com/SnowflakePowered/librashader) says where to get builds. The game needs librashader 0.5.0 or later (its C ABI version 2); it was tested with 0.12.0.

Without librashader, everything else works as before, and choosing a shader in Options says what's missing.

**Shaders.** The game includes none. The usual collection is libretro's slang-shaders (https://github.com/libretro/slang-shaders): download it and put it, or any part of it, in the `shaders` folder of your data folder. The data folder is the one RecompLauncher gives the game, the one given with `--data`, or `recompdata` next to the executable. Presets are found anywhere under `shaders`, at any depth. Keep a collection's folders as they are: presets find their files by paths relative to themselves.

## Choosing one

In Options, Display:

- **Shader** picks a folder: Off, then each folder under `shaders` that holds presets. Changing it loads the folder's first preset.
- **Shader Preset** picks a preset within that folder.

The choice is remembered. A big preset can take a moment to load, and the picture waits meanwhile. If a preset won't load, the menu says so, and the log says why: usually a missing file or a shader that doesn't compile.

To change a shader's settings, its parameters, make your own preset that refers to it and sets them, as in RetroArch. The parameter names are in the shader files' `#pragma parameter` lines:

```
#reference "crt/some-preset.slangp"
SOME_PARAMETER = "0.5"
```

## What changes with a shader on

The shader draws the picture at the size it's shown on screen, so Scale still decides that size and the border still fills the bars. What goes into the shader is the game's picture with your colour settings and HD tile pack applied. The CRT Look, Scanlines, Pixel Filter and Frame Blending settings are left out: the shader does that work its own way.

## Graphics drivers

Shaders use the graphics API the game draws with: Direct3D 11 on Windows and OpenGL 3.3 or later on Linux, the defaults. With another renderer (chosen with SDL's `SDL_RENDER_DRIVER`), there are no shaders and the menu says so.

## How it works

`src/present/shader_chain.cpp` loads librashader at run time and looks up the calls it uses; the program never links to it. The header in `third_party/librashader` is librashader's own. Each frame the presenter hands the chain the picture it would have drawn and a target the size of the shown picture. The chain draws with the renderer's own device: SDL's Direct3D 11 device or its OpenGL context. Around the chain's work, the state SDL relies on is saved and put back, so SDL's drawing (the border, the menus) carries on unchanged.

It was checked with a two-pass test preset, a lookup picture and a `#reference` preset. Direct3D 11 and OpenGL gave the same picture, pixel for pixel. A missing preset, a shader that doesn't compile and a missing librashader each left the plain picture with a message. Presets from libretro's collection haven't been tried with this build yet.

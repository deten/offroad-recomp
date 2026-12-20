# Steam Deck and Steam Machine

Offroad Recomp is a Linux program, so it runs natively on SteamOS: no Proton. The usual way to play is through RecompLauncher, which installs and starts it; it can also be installed by hand from a release.

## What the game does in Gaming Mode

- **Fullscreen.** When Steam's Gaming Mode or Big Picture starts it (Steam sets `SteamTenfoot`), or RecompLauncher starts it in its own Big Picture mode, the game opens fullscreen.
- **Everything works from the controller.** Start opens the pause menu: save states, Options and Exit. The menus never need a keyboard or mouse.
- **Mods from a USB stick or SD card.** Gaming Mode has no file manager, so the Mods page there offers **Add Mods...** in place of Open Mods Folder: it lists the mods on a USB stick, the SD card or in Downloads, and copies the one you pick into the game. See [mods.md](mods.md).
- **Buttons can be changed.** Options > Controls > Controller Buttons sets gas, nitro, coin, rewind and the view button; back paddles work too on controllers that report them. Steam Input can also map the Deck's back grips to any of these buttons.
- **Readable menus.** Text is at least 24 pixels tall at 1080p, as Valve recommends, and the Deck's 1280×800 screen gets the same proportion. Options > Display > Menu Size makes it bigger. A menu that wouldn't fit the screen shrinks to fit.
- **Button names match the controller.** Menu hints say A and B, or Cross and Circle, for whichever controller was used last.
- **Pauses in the background.** Opening the Steam overlay or the Quick Access menu, or putting the Deck to sleep, opens the pause menu, so a race doesn't carry on unseen. Turn this off under Options > Gameplay > Pause in Background.
- **Exit returns you to where you started.** Exit saves high scores and settings, then closes, which brings back RecompLauncher (or Steam, if Steam started the game directly).

## Controls and Steam Input

When RecompLauncher is added to Steam as a non-Steam game, Steam Input is on for it and for the game it starts. The game then sees a standard controller.

| Control | Default |
|---|---|
| Insert a coin and start (the SNES's Start) | View (the button with two squares) |
| Steer | Left stick |
| Gas | Right trigger (R2) |
| Nitro | A |
| Rewind (hold) | Left trigger (L2) |
| Original / Enhanced view | Left bumper (L1) |
| Pause menu | Menu (the button with three lines) |
| Start a game from the main menu | A (Play is picked when the menu appears), or View |
| Main menu (Time Trial, Online Play, How to Play, Options, Mods, the other version, Exit) | D-pad Up/Down to move, A to choose, B to go back to it |
| Add a mod from a USB stick, SD card or Downloads | Mods, Add Mods..., then A on the mod |

On a Steam Deck or Steam Controller the hints at the bottom of the screen name the buttons as they're printed: View, Menu, L1, R2 and so on.

In the [track builder](track-builder.md) the right trackpad points, as a laptop's does, and pressing it down is A. With Steam Input on, set the right trackpad to act as a mouse instead.

That works with Steam's default gamepad layout and needs no setup.

**Gyro or trackpad steering.** Steam Input doesn't pass the gyro and trackpads through to games. Pick one of these:

1. **Keep Steam Input and let it turn motion into a stick.** In the controller settings for the shortcut, set the gyro to output "As Joystick" on the left stick, or the left trackpad to "Joystick". Leave the game's Steering setting on Stick.
2. **Turn Steam Input off for the shortcut.** In the shortcut's controller settings, disable Steam Input. The game then reads the gyro and trackpads itself: choose Options > Controls > Steering > Gyro or Trackpad, and Options > Controls > Controller Test shows what arrives.

**More players.** Up to three controllers play at once, four on the NES version and two on the SNES version. Options > Players shows who is which player. Select a player and press any button on the controller that should be that player, or use Left and Right to swap seats.

**Rumble** follows each player's own truck: nitro, landings, wall hits, bumps, laps and wins. Set its strength in Options > Controls.

## Performance

The game is light: two Z80s run as recompiled native code, the sound board's 80186 is interpreted, and the picture is 320×240 scaled up. The CRT look is drawn on the processor at 960×720, once per game frame. The game runs at the arcade's 65.96 frames a second whatever the screen's rate; Frame Blending smooths motion on 60 Hz screens, and with VRR it isn't needed. It hasn't been measured on a Deck yet.

For battery life, set Options > Display > Frame Limit to Game Rate: the game then draws each of its frames once, 66 a second, and nothing more. On a Deck OLED or a VRR screen this is also the smoothest choice. Options > Display > Border > Blurred fills the bars beside the 4:3 picture on the Deck's 16:10 screen.

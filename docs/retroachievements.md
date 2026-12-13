# RetroAchievements

Powered by RetroAchievements (retroachievements.org).

The SNES version can earn the achievements RetroAchievements has for *Super Off Road* on the SNES, with your RetroAchievements account. It's optional and off until you turn it on. It's separate from Recomp Achievements, RecompLauncher's own list: RetroAchievements unlocks don't count there, and RecompLauncher never sees your RetroAchievements account.

- **Casual (softcore) only.** RetroAchievements lets recompiled games use a game's existing set in casual mode; there's no hardcore. Save states, rewind and speed changes don't stop it.
- **SNES version only.** RetroAchievements' rules read the SNES's memory as an emulator shows it, and this game's SNES version runs on an emulated SNES, so they apply as written. The arcade version runs on different hardware with its own memory, so while it's on screen the rules wait.
- **Your own dump.** RetroAchievements recognises a game by a hash of the ROM. If it doesn't know your dump, the page says so and nothing else changes.

## Turning it on

1. In Options, RetroAchievements, set **RetroAchievements** to On.
2. Restart the game. It's decided at start, because it changes what the game tells the achievements library.
3. On the same page, type your RetroAchievements **User Name** and **Password**, each ended with Enter, and choose **Sign In**.

The password is sent once, to retroachievements.org, and then cleared. What's kept is the token RetroAchievements sends back, in `retroachievements.json` in your data folder, so the next start signs in by itself. **Sign Out** forgets it.

Unlocks and messages appear at the top of the screen, starting with "RetroAchievements:". The page shows who's signed in, and how many of the set's achievements were unlocked when it loaded.

## When the rules wait

The rules expect the SNES game as it was released, so they pause:

- while the arcade version is on screen, and
- while a mod changes the SNES version (see [mods.md](mods.md)).

The game's hash is always taken from your dump as it is, before mods.

## How it works

The game uses the RetroAchievements part of the Recomp Achievements library (`third_party/rl-achievements`, with rcheevos from RetroAchievements). It talks to retroachievements.org itself, naming itself `OffroadRecomp/<version>` in each request. With RetroAchievements on, the library is started with the SNES as its console and a reader of the SNES's 128 KB of work RAM, at RetroAchievements' addresses 0 to 0x1FFFF. The reader works whenever a dump is loaded: the library checks each address when a set loads, and turns off any achievement whose memory it can't read.

It was checked against a stand-in server on this computer, never the real one:

- signing in with a password, then with the kept token after a restart;
- a wrong password;
- the dump's hash (`0c1cc5369a31c988858a087598bab9c3`, the MD5 of the 512 KB ROM);
- a one-achievement test set on a work RAM byte, unlocked in casual mode;
- with the arcade version on screen, nothing unlocked, and after switching to the SNES version it unlocked.

Not yet tried: the real retroachievements.org, and its set for this game ([game 3808](https://retroachievements.org/game/3808)).

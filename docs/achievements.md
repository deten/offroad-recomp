# Recomp Achievements: draft list

A draft for RecompLauncher's List Builder, to be reviewed by the RecompLauncher team before it goes live. It is an **events** list: the port watches the game's RAM (see [ram-map.md](ram-map.md)) and fires the named events below. All text here is original to this project. The same list, in the list format, is [packaging/achievements.json](../packaging/achievements.json).

RetroAchievements is a different thing: the SNES version can earn RetroAchievements' own set with the player's RetroAchievements account (see [retroachievements.md](retroachievements.md)). Those unlocks aren't part of this list.

The list leaves out `console`: the format has no arcade value yet, and an events list doesn't read console memory. The `game` id is a placeholder until the game is claimed in RecompLauncher.

## Events the port fires

| Event | When |
|---|---|
| `race_finished` | A player's truck gets a finishing place |
| `race_won` | A player finishes 1st |
| `race_won_no_nitro` | A player finishes 1st without using a nitro in that race |
| `race_won_multiplayer` | A player finishes 1st with two or more players racing |
| `race_won_three_players` | A player finishes 1st with three players racing |
| `race_won_fandango`, `race_won_huevos_grande`, `race_won_sidewinder`, `race_won_big_dukes`, `race_won_blaster`, `race_won_hurricane_gulch`, `race_won_cliffhanger` | A player finishes 1st on that track |

The SNES version fires the same events with `snes_` in front (`snes_race_finished`, `snes_race_won`, `snes_race_won_no_nitro`, `snes_race_won_multiplayer` for two players) and `snes_race_won_reverse` for a win on a track run backwards. It fires `snes_race_won_<track>` for each of its 16 tracks, named as in [snes-ram-map.md](snes-ram-map.md) (`snes_race_won_leapin_lizards`, `snes_race_won_redoubt_about`). A win in one version never unlocks the other's achievements.

## Draft achievements

| Title | Description | Event | Points |
|---|---|---|---|
| Green Flag | Finish your first race. | `race_finished` | 5 |
| Top Step | Win a race. | `race_won` | 10 |
| No Boost Needed | Win a race without using a single nitro. | `race_won_no_nitro` | 25 |
| Bragging Rights | Win a race against another player. | `race_won_multiplayer` | 10 |
| Full Cabinet | Win a race with all three seats filled. | `race_won_three_players` | 25 |
| Fandango Victor | Win on Fandango. | `race_won_fandango` | 10 |
| Huevos Grande Victor | Win on Huevos Grande. | `race_won_huevos_grande` | 10 |
| Sidewinder Victor | Win on Sidewinder. | `race_won_sidewinder` | 10 |
| Big Dukes Victor | Win on Big Dukes. | `race_won_big_dukes` | 10 |
| Blaster Victor | Win on Blaster. | `race_won_blaster` | 10 |
| Hurricane Gulch Victor | Win on Hurricane Gulch. | `race_won_hurricane_gulch` | 10 |
| Cliffhanger Victor | Win on Cliffhanger. | `race_won_cliffhanger` | 25 |

### SNES version

All bonus achievements, so a player without the cartridge can still master the game. The seven tracks it shares with the arcade have no SNES achievements of their own; the nine new ones do.

| Title | Description | Event | Points |
|---|---|---|---|
| Console Debut | Finish a race in the SNES version. | `snes_race_finished` | 5 |
| Living Room Victory | Win a race in the SNES version. | `snes_race_won` | 10 |
| Running on Empty | Win an SNES race without using a single nitro. | `snes_race_won_no_nitro` | 25 |
| Couch Rivalry | Win an SNES race against a second player. | `snes_race_won_multiplayer` | 10 |
| Wrong Way Winner | Win an SNES race on a track run in reverse. | `snes_race_won_reverse` | 10 |
| Wipeout Victor | Win on Wipeout in the SNES version. | `snes_race_won_wipeout` | 10 |
| Cutoff Pass Victor | Win on Cutoff Pass in the SNES version. | `snes_race_won_cutoff_pass` | 10 |
| Boulder Hill Victor | Win on Boulder Hill in the SNES version. | `snes_race_won_boulder_hill` | 10 |
| Redoubt-about Victor | Win on Redoubt-about in the SNES version. | `snes_race_won_redoubt_about` | 10 |
| Rio Trio Victor | Win on Rio Trio in the SNES version. | `snes_race_won_rio_trio` | 10 |
| Leapin' Lizards Victor | Win on Leapin' Lizards in the SNES version. | `snes_race_won_leapin_lizards` | 10 |
| Shortcut Victor | Win on Shortcut in the SNES version. | `snes_race_won_shortcut` | 10 |
| Pig Bog Victor | Win on Pig Bog in the SNES version. | `snes_race_won_pig_bog` | 10 |
| Volcano Valley Victor | Win on Volcano Valley in the SNES version. | `snes_race_won_volcano_valley` | 25 |

Green Flag is a progression achievement and Top Step the win, so a player has **Beaten** the game after both. Bragging Rights and Full Cabinet need other players, so they are bonus achievements and don't count towards **Mastered**.

## Leaderboards

| Board | Value | Shown as |
|---|---|---|
| 1 | A player's money after each race, in dollars | Score, higher is better |
| 2 | The same in the SNES version | Score, higher is better |

## Rich presence

Sent when it changes, for example: "On the title screen", "In the Speed Shop", "Fandango, lap 2 of 4, 1st place", "Blaster, lap 4 of 4, 3rd place (2 players)". The SNES version says "Between races" off the track and marks reversed tracks: "Pig Bog (reverse), lap 1 of 4, 2nd place".

## Casual

Unlocks become Casual for the rest of the session after a save state is loaded, rewind is used, online play starts, a mod is on, or the game speed is anything but 100%. Display options, run-ahead and Original View don't affect it.

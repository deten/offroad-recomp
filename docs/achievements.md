# Recomp Achievements: draft list

A draft for RecompLauncher's List Builder, to be reviewed by the RecompLauncher team before it goes live. It is an **events** list: the port watches the game's RAM (see [ram-map.md](ram-map.md)) and fires the named events below. All text here is original to this project. The same list, in the list format, is [packaging/achievements.json](../packaging/achievements.json).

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

Green Flag is a progression achievement and Top Step the win, so a player has **Beaten** the game after both. Bragging Rights and Full Cabinet need other players, so they are bonus achievements and don't count towards **Mastered**.

## Leaderboards

| Board | Value | Shown as |
|---|---|---|
| 1 | A player's money after each race, in dollars | Score, higher is better |

## Rich presence

Sent when it changes, for example: "On the title screen", "In the Speed Shop", "Fandango, lap 2 of 4, 1st place", "Blaster, lap 4 of 4, 3rd place (2 players)".

## Casual

Unlocks become Casual for the rest of the session after a save state is loaded, rewind is used, or the game speed is anything but 100%. Display options, run-ahead and Original View don't affect it.

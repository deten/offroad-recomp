# Online play

Two people race each other over the internet or a home network, each on their own computer with their own copy of the game files. It works for both the arcade version and the SNES version.

## Playing

Both players need the same version of the game: the same edition (arcade or SNES), and for the arcade, the same romset revision. Each player uses their own romset or SNES dump; nothing from the game files is sent.

**To host:** open Options, Online Play, and pick **Host a Game**. The page shows your address on the local network. For a friend over the internet, give them your public address and forward UDP port 47800 (or the port you chose) on your router to your computer. The game waits for a player.

**To join:** open Options, Online Play, pick **Address to Join** and type the host's address (paste works with Ctrl+V), then press Enter and pick **Join**. An address can be a name or a number, with a port after a colon if the host changed it: `192.168.1.20`, `friend.example.net:47801`, `[2001:db8::1]:47800`.

From the command line, `--host` (or `--host 47801`) hosts at once, and `--join <address>` joins at once.

When the guest joins, the host's game is sent to the guest and both start from there, at the same moment of the same game. The host is player 1 and the guest is player 2. Each puts in their own coins and drives their own truck with their usual controls.

Pick **Leave** on the same page to stop. The host keeps playing alone. The guest goes back to their own game as it was before joining.

## What changes while online

- The game can't pause: the other player plays on. The menu still opens, with the race running behind it.
- Save states, rewind, run-ahead, game speed, the version switch and the revision switch are off.
- The guest's high scores and settings aren't saved: the game being played is the host's.
- Achievements earned online count as Casual.

## How it works

Online play uses rollback, the method fighting games use. Each frame, both computers run the game with their own player's controls at once and a guess at the other player's: what that player was last pressing. When the real controls arrive and differ from the guess, the game goes back to that frame and replays up to the present with them, within the same screen refresh. Without that, a slow connection would make the game wait for every frame.

Each press is also held back by a short **input delay**, 2 frames (30 ms) unless the host changes it under Input Delay. That gives the other player's controls time to arrive, so fewer replays are needed. A longer delay means fewer replays and a less immediate feel.

The two copies check each other once a second: each sends a fingerprint of its game's memory for an agreed frame. If they ever differ, the session stops with a message rather than going on with two different races. Both copies must run the same game exactly, which is why both must play the same version and revision.

If one computer runs a little faster than the other, the faster one waits a frame now and then to stay in step. Sound comes only from frames as first played, not from replays.

## Troubleshooting

- **"No answer from the host"**: check the address and port, that the host picked Host a Game first, and for the internet, the port forward. Some home networks can't take a connection from outside at all; a VPN that puts both computers on one network gets around that.
- **"The host is playing another game or version"**: both must play the same edition and the same arcade revision.
- **"The two games differ"**: the two copies stopped agreeing. Both need the same release of this port. Please report it if it happens with the same release.
- **"Port 47800 is in use"**: another program has the port. Pick another port with `--host <port>`, and have the guest add it to the address.

# Online play

Friends race each other over the internet or a home network, each on their own computer with their own copy of the game files: up to three players on the arcade version, four on the NES version and two on the SNES version.

## Playing

All players need the same version of the game: the same edition (arcade, SNES or NES), and for the arcade, the same romset revision. They need the same release of this port, too. Each player uses their own romset or dump; nothing from the game files is sent.

**To host:** open Options, Online Play, and pick **Host a Game**. The page shows your address on the local network. For friends over the internet, give them your public address and forward UDP port 47800 (or the port you chose) on your router to your computer. Only the host needs this. The game waits for the first player to join, then starts.

**To join:** open Options, Online Play, pick **Address to Join** and type the host's address (paste works with Ctrl+V), then press Enter and pick **Join**. An address can be a name or a number, with a port after a colon if the host changed it: `192.168.1.20`, `friend.example.net:47801`, `[2001:db8::1]:47800`.

From the command line, `--host` (or `--host 47801`) hosts at once, and `--join <address>` joins at once.

When a guest joins, the host's game is sent to them and everyone starts from there, at the same moment of the same game. The host is player 1, the first guest player 2, and the next ones players 3 and 4. Each puts in their own coins (on the consoles, the number of players is picked at the start) and drives their own truck with their usual controls.

On the arcade and NES versions more players can join at any time, even during a race. The game stops for a moment while everyone gets the host's copy of it, and goes on. While there's a free seat, the host's Online Play page goes on showing the address. The page also lists the players and their pings.

Pick **Leave** on the same page to stop. A guest goes back to their own game as it was before joining. If other guests are still there, the race goes on without the one who left: their truck stands still, and someone can take the seat. When a player's connection drops, the others wait up to 6 seconds for it before going on. When the last guest leaves, the host keeps playing alone. When the host leaves, it's over for everyone.

## What changes while online

- The game can't pause: the others play on. The menu still opens, with the race running behind it.
- Save states, rewind, run-ahead, game speed, the version switch and the revision switch are off.
- A guest's high scores and settings aren't saved: the game being played is the host's.
- Rumble and achievements follow your own truck only.
- Achievements earned online count as Casual.

## How it works

Online play uses rollback, the method fighting games use. Each frame, every computer runs the game with its own player's controls at once and a guess at the others': what each was last pressing. When the real controls arrive and differ from the guess, the game goes back to that frame and replays up to the present with them, within the same screen refresh. Without that, a slow connection would make the game wait for every frame.

Each press is also held back by a short **input delay**, 2 frames (30 ms) unless the host changes it under Input Delay. That gives the others' controls time to arrive, so fewer replays are needed. A longer delay means fewer replays and a less immediate feel.

With more than two players, the guests talk only to the host, which passes each one's controls on to the others. That's why only the host needs a forwarded port, and why guests are further from each other than from the host. In tests on a made-up network, three players play smoothly up to a ping of about 150 ms between each guest and the host, and two up to nearly 300 ms. Beyond that the game has to wait at times, and slows down. A longer input delay helps. The player nearest the others makes the best host.

The copies check each other once a second: each guest and the host compare a fingerprint of the game's memory for an agreed frame. If a guest's ever differs, that guest's session stops with a message rather than going on with a different race. All copies must run the same game exactly, which is why everyone must play the same version and revision.

If one computer runs a little faster than another, the faster one waits a frame now and then to stay in step. Sound comes only from frames as first played, not from replays.

## Troubleshooting

- **"No answer from the host"**: check the address and port, that the host picked Host a Game first, and for the internet, the port forward. Some home networks can't take a connection from outside at all; a VPN that puts both computers on one network gets around that.
- **"The host is playing another game or version"**: everyone must play the same edition and the same arcade revision.
- **"The host's game is full"**: every seat is taken. If yours was just lost to a dropped connection, try again after a few seconds.
- **"The two games differ"**: the two copies stopped agreeing. Everyone needs the same release of this port. Please report it if it happens with the same release.
- **"Port 47800 is in use"**: another program has the port. Pick another port with `--host <port>`, and have the guests add it to the address.

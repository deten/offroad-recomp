# Online play

Friends race each other over the internet or a home network, each on their own computer with their own copy of the game files: up to three players on the arcade version, four on the NES version and two on the SNES version.

## Playing

All players need the same version of the game: the same edition (arcade, SNES or NES), and for the arcade, the same romset revision. They need the same release of this port, too. Each player uses their own romset or dump; nothing from the game files is sent.

**To host:** open Options, Online Play, and pick **Host a Game**. After a few seconds the page shows **Your Code**, such as `SC07-2190-450F`. Read it out to your friends, or choose it to copy it and send it to them. The game waits for the first player to join, then starts.

**To join:** open Options, Online Play, pick **Code or Address**, type the host's code (capitals and dashes don't matter, and a mistyped letter is noticed), then pick **Join**. With a controller, a keyboard comes up on the screen. The same code works on a home network and over the internet.

**If it doesn't connect,** the page of the player who is joining shows a code too. Read it to the host, who picks **Enter a Friend's Code** and types it. That lets the friend through the host's router. The friend can simply go on waiting meanwhile.

Most home networks need nothing set up. [When it won't connect](#when-it-wont-connect) says what to do about the others.

The code holds your internet address, so give it to friends only: anyone with it, and the same game, can take a free seat. It changes when your address does.

In place of a code you can type an address, a name or a number, with a port after a colon if it isn't 47800: `192.168.1.20`, `friend.example.net:47801`, `[2001:db8::1]:47800`. From the command line, `--host` (or `--host 47801`) hosts at once, and `--join <code or address>` joins at once.

When a guest joins, the host's game is sent to them and everyone starts from there, at the same moment of the same game. The host is player 1, the first guest player 2, and the next ones players 3 and 4. Each puts in their own coins (on the consoles, the number of players is picked at the start) and drives their own truck with their usual controls.

On the arcade and NES versions more players can join at any time, even during a race. The game stops for a moment while everyone gets the host's copy of it, and goes on. While there's a free seat, the host's Online Play page goes on showing the code. The page also lists the players and their pings.

Pick **Leave** on the same page to stop. A guest goes back to their own game as it was before joining. If other guests are still there, the race goes on without the one who left: their truck stands still, and someone can take the seat. When a player's connection drops, the others wait up to 6 seconds for it before going on. If two or more were left playing, that player can join again and gets the same seat back. When the last guest leaves, the host keeps playing alone. When the host leaves, it's over for everyone.

## What changes while online

- The game can't pause: the others play on. The menu still opens, with the race running behind it.
- Save states, rewind, run-ahead, game speed, the version switch and the revision switch are off.
- A guest's high scores and settings aren't saved: the game being played is the host's.
- Rumble and achievements follow your own truck only.
- Achievements earned online count as Casual.

## How it works

Online play uses rollback, the method fighting games use. Each frame, every computer runs the game with its own player's controls at once and a guess at the others': what each was last pressing. When the real controls arrive and differ from the guess, the game goes back to that frame and replays up to the present with them, within the same screen refresh. Without that, a slow connection would make the game wait for every frame.

Each press is also held back by a short **input delay**, 2 frames (30 ms) unless the host changes it under Input Delay. That gives the others' controls time to arrive, so fewer replays are needed. A longer delay means fewer replays and a less immediate feel.

With more than two players, the guests talk only to the host, which passes each one's controls on to the others. That's why only the host has to be reachable, and why guests are further from each other than from the host. In tests on a made-up network, three players play smoothly up to a ping of about 150 ms between each guest and the host, and two up to nearly 300 ms. Beyond that the game has to wait at times, and slows down. A longer input delay helps. The player nearest the others makes the best host.

The copies check each other once a second: each guest and the host compare a fingerprint of the game's memory for an agreed frame. If a guest's ever differs, that guest's session stops with a message rather than going on with a different race. All copies must run the same game exactly, which is why everyone must play the same version and revision.

If one computer runs a little faster than another, the faster one waits a frame now and then to stay in step. Sound comes only from frames as first played, not from replays.

## How friends find the way in

A home router lets nothing in that wasn't asked for. The game gets past it in two ways, and tries both by itself:

- **It asks the router.** Many home routers let a program open a port for a while (UPnP, NAT-PMP or PCP). The host's game opens its own, UDP 47800, renews it while you host, and closes it when you stop.
- **Both sides call at once.** When the host has a friend's code and the friend has the host's, each router sees its own player calling out and lets the answer in.

To know the address to put in a code, the game asks up to three public servers (Google's, Cloudflare's or Nextcloud's) "what address do you see me at?", as video calls do. They see your internet address and a random number, nothing about the game or you, and only while you host or join. The race itself goes straight between the players. Nobody else carries it, and it isn't encrypted.

## When it won't connect

The host's page says how things look:

| It says | What it means |
|---|---|
| Friends can join with this code | The router opened the port |
| Friends can join with this code. If one can't, enter the code on their screen | The router didn't, but calling at once works from most homes |
| Your network may keep friends out | Your network changes its port for each connection: some mobile, office and shared connections do. Let someone else host |
| The internet doesn't answer | Only friends on your home network can join |

If both of you are on networks like the third one, neither code will do. Then one of you can forward UDP port 47800 to their computer in the router's settings, or use a VPN that puts both computers on one network.

## Troubleshooting

- **"No answer from the host"**: check the code, and that the host picked Host a Game first. Then see [above](#when-it-wont-connect).
- **"That code has a mistake in it"**: a letter is wrong or missing. Codes have no I, L, O or U.
- **"The host is playing another game or version"**: everyone must play the same edition and the same arcade revision.
- **"The host's game is full"**: every seat is taken. 
- **"The two games differ"**: the two copies stopped agreeing. Everyone needs the same release of this port. Please report it if it happens with the same release.
- **"Port 47800 is in use"**: another program has the port. Pick another port with `--host <port>`, and have the guests add it to the address.

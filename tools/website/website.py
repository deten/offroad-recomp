#!/usr/bin/env python3
"""Project page: docs/versions.tsv + docs/features.tsv + CHANGELOG.md + the roadmap in docs/phase0-research.md -> site/index.html.

The page is built from the same records as the README and the docs, so its status can't drift from them;
site/style.css, site/plain.css and site/site.js are hand-written. plain.html (same sections, no script) is
written next to index.html. The page loads nothing from anywhere but itself: no fonts, trackers or embeds.

    python3 tools/website/website.py           # rebuild site/index.html and site/plain.html
    python3 tools/website/website.py --check   # exit 1 when a page is stale, a screenshot or record is missing,
                                               # or a page would load a script or resource from elsewhere
    python3 tools/website/website.py --release REL.json --stamp TEXT --out DIR
                                               # the Pages build: the newest GitHub release (JSON from the API)
                                               # fills in version, date and downloads; the committed page is the
                                               # same without them

Every section updates itself from the records: Your Game from docs/versions.tsv, Status and Features from docs/features.tsv, Progress from the
roadmap and CHANGELOG.md, Screens from site/screens/screens.tsv, Install and Home from the newest release.
"""
import argparse
import datetime
import html
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT_DIR = "site"
FEATURES = "docs/features.tsv"
VERSIONS = "docs/versions.tsv"   # the versions of the game it plays, by console
CHANGELOG = "CHANGELOG.md"
RESEARCH = "docs/phase0-research.md"
README = "README.md"

NAME = "Offroad Recomp"
REPO = "https://github.com/deten/offroad-recomp"
PAGE_URL = "https://deten.github.io/offroad-recomp/"
LAUNCHER = "https://recomplauncher.com"
TAGLINE = "Arcade, SNES or NES: bring yours and race"
DESC = ("Super Off-Road, reborn on Windows, Linux and SteamOS. Bring the arcade, SNES or NES version you own: "
        "any one gets you racing.")
GAME = ("Super Off-Road is Leland Corporation's 1989 arcade racer: up to three players race off-road trucks around "
        "dirt tracks full of jumps, hills and water hazards, grab money bags and nitro, and spend their winnings in "
        "Ironman's Speed Shop on nitro, tires, shocks, acceleration and top speed.")
WHAT = ("Offroad Recomp rebuilds the game from your own copy, on your own computer. Load more than one version and "
        "switch between them from the main menu: each keeps its own saves, and they share your settings.")
# The headline additions, on the home page: title, text.
HIGHLIGHTS = (
    ("Your buttons, on screen", "Menus and hints show your own controller: Xbox, PlayStation, Switch or Steam Deck. Pick up the keyboard and they turn into keys."),
    ("Chase your own ghost", "Time Trial puts you alone on any track. Your best run drives beside you, and your five best times are kept for every track."),
    ("Build your own tracks", "Drag a road into shape, put jumps, water and rocks on it, and drive it a second later. Widescreen too. For arcade revision 4."),
    ("Race friends online", "Two on the SNES, three on the arcade, four on the NES. Read out a short code and they are in, even mid-race: most homes need no router settings."),
    ("Four trucks, one couch", "The NES version seats four players with any controllers. The arcade takes three, the SNES two."),
    ("Missed the jump? Rewind", "Hold a button to run the last 18 seconds backwards. Four save slots when you need more."),
    ("Any picture you like", "CRT look, scanlines, shaders, sharp pixels or the original picture, changed at any moment."),
    ("Feel every landing", "Rumble for nitros, laps and wins, plus jumps, walls and bumps on the arcade and NES. Each player feels only their own truck."),
    ("Make it yours", "Mods for all three versions, HD tile packs, rebindable controls and colour-blind filters."),
    ("Couch or Deck", "Full screen with a controller from start to finish, with builds for Windows, Linux and SteamOS."),
)
# The big picture on the home page: an image, its description, a heading and what it says.
FEATURE = ("hd.png", "Wipeout on the arcade version: the left half is the 1989 picture, the right half the same track in HD",
           "1989 to HD, on one button",
           ("The arcade, SNES and NES versions can now wear whole HD tracks, with 3D trucks driven by the original's own physics. "
            "Flip back to 1989 in the middle of a race: it is the same game, the same jump, the same bad landing."),
           ("The HD art covers every track of the arcade, the Track-Pak included, the SNES and the NES, and the trucks. All three offer it when you press Play: "
            "a separate download of about 980 MB that comes while you race. The format is open, too: "))
CONTROLS = ("controls.png", "The menu's hints on a keyboard and on Xbox, PlayStation, Switch and Steam Deck controllers")
CONSOLES = (("Arcade", "race.png", "Up to 3 players"), ("SNES", "snes.png", "Up to 2 players"), ("NES", "nes.png", "Up to 4 players"))
VERSION_STATUS = {"tested": ("ok", "Tested"), "ready": ("part", "Try it")}
NUMBERS = ("no", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve")
HEADER = "<!-- Built by tools/website/website.py from docs/features.tsv, CHANGELOG.md and docs/phase0-research.md. Do not edit by hand. -->"

SCREENS = "site/screens/screens.tsv"   # file, title, caption: one row per screenshot, in page order
# Status words: css class, short tag shown in the block beside a row.
GAME_STATUS = {"works": ("ok", "OK"), "partial": ("part", "WIP"), "not yet": ("no", "NO")}
PORT_STATUS = {"available": ("ok", "Available"), "planned": ("plan", "Planned")}
CHANGELOG_N = 8


def esc(s):
    return html.escape(s, quote=True)


def inline(text):
    """Markdown cell text -> HTML: `code`, **bold** and [links](url) (relative links point at the repository)."""
    out, pos = [], 0
    for m in re.finditer(r"\[([^\]]+)\]\(([^)\s]+)\)", text):
        out.append(esc(text[pos:m.start()]))
        url = m.group(2)
        if not re.match(r"(https?:|mailto:|#)", url):
            url = f"{REPO}/blob/main/{url.lstrip('./')}"
        out.append(f'<a href="{esc(url)}">{esc(m.group(1))}</a>')
        pos = m.end()
    out.append(esc(text[pos:]))
    s = "".join(out)
    s = re.sub(r"`([^`]+)`", r"<code>\1</code>", s)
    s = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", s)
    return re.sub(r"§\s?[\d.–-]+", "", s).replace(" ()", "").replace("( ", "(")


def read_features(root, problems):
    p = root / FEATURES
    if not p.exists():
        problems.append(f"{FEATURES} missing")
        return []
    lines = p.read_text(encoding="utf-8").splitlines()
    head = lines[0].split("\t")
    rows = []
    for n, line in enumerate(lines[1:], 2):
        if not line.strip():
            continue
        cells = line.split("\t")
        if len(cells) != len(head):
            problems.append(f"{FEATURES}:{n}: {len(cells)} cells, expected {len(head)}")
            continue
        r = dict(zip(head, cells))
        allowed = GAME_STATUS if r["kind"] == "game" else PORT_STATUS
        if r["status"] not in allowed:
            problems.append(f"{FEATURES}:{n}: status '{r['status']}' not one of {', '.join(allowed)}")
            continue
        rows.append(r)
    return rows


def read_versions(root, problems):
    """[{console, release, file, rate, status, note}] from docs/versions.tsv."""
    p = root / VERSIONS
    if not p.exists():
        problems.append(f"{VERSIONS} missing")
        return []
    lines = p.read_text(encoding="utf-8").splitlines()
    head = lines[0].split("\t")
    rows = []
    for n, line in enumerate(lines[1:], 2):
        cells = line.split("\t")
        r = dict(zip(head, cells))
        if len(cells) != len(head) or r["status"] not in VERSION_STATUS or r["console"] not in [c[0] for c in CONSOLES]:
            problems.append(f"{VERSIONS}:{n}: wrong number of cells, or an unknown console or status")
            continue
        rows.append(r)
    return rows


CHART_MARKS = {"✅": ("yes", "Works"), "🧪": ("try", "Not tested yet"), "🚧": ("soon", "In the works"),
               "–": ("no", "Not in this version"), "❓": ("what", "?")}


def read_chart(root, problems):
    """(column heads, rows) of the README's feature chart; a row is (name, cells)."""
    m = re.search(r"^## Feature chart$(.*?)^## ", (root / README).read_text(encoding="utf-8"), re.S | re.M)
    lines = [[c.strip() for c in ln.strip()[1:-1].split("|")] for ln in (m.group(1) if m else "").splitlines() if ln.startswith("|")]
    if len(lines) < 3 or any(len(ln) != len(lines[0]) for ln in lines):
        problems.append(f"{README}: no feature chart, or a row of it has the wrong number of cells")
        return [], []
    return [h.split("<br>") for h in lines[0][1:]], [(ln[0], ln[1:]) for ln in lines[2:]]


def chart(root, problems):
    heads, rows = read_chart(root, problems)
    groups = []
    for console, _ in heads:
        if groups and groups[-1][0] == console:
            groups[-1][1] += 1
        else:
            groups.append([console, 1])
    first = {sum(n for _, n in groups[:i]) for i in range(len(groups))}  # where each console's columns start
    edge = [' class="ed"' if i in first else "" for i in range(len(heads))]
    w = ['<p class="key">'
         + "".join(f'<span><i class="m m-{c}" aria-hidden="true">{k}</i> {esc(t)}</span> ' for k, (c, t) in CHART_MARKS.items() if c != "what") + "</p>\n"
         '<div class="tw"><table class="ch">\n<thead><tr><td rowspan="2"></td>'
         + "".join(f'<th class="ed" colspan="{n}" scope="colgroup">{esc(c)}</th>' for c, n in groups) + "</tr>\n<tr>"
         + "".join(f'<th scope="col"{e}>{esc(r)}</th>' for (_, r), e in zip(heads, edge)) + "</tr></thead>\n<tbody>\n"]
    for name, cells in rows:
        if not any(cells):
            w.append(f'<tr class="part"><th colspan="{len(cells) + 1}" scope="colgroup">{inline(name)}</th></tr>\n')
            continue
        w.append(f'<tr><th scope="row">{inline(name)}</th>')
        for c, e in zip(cells, edge):
            if c in CHART_MARKS and c != "❓":
                cls, text = CHART_MARKS[c]
                w.append(f'<td{e}><i class="m m-{cls}" role="img" aria-label="{text}" title="{text}">{c}</i></td>')
            else:
                w.append(f'<td{e}>{"???" if c == "❓" else esc(c)}</td>')
        w.append("</tr>\n")
    w.append('</tbody></table></div>\n<p class="small">Leaderboards are for arcade revision 4 and the USA cartridges, because the others '
             'race at another pace; every version keeps its own best times. RetroAchievements has a set for the SNES game.</p>\n')
    return "".join(w)


def number(n):
    return NUMBERS[n] if n < len(NUMBERS) else str(n)


def read_screens(root, problems):
    """[(src, title, caption)] from site/screens/screens.tsv; every image there must be listed, every row must exist."""
    p = root / SCREENS
    if not p.exists():
        problems.append(f"{SCREENS} missing")
        return []
    out, listed = [], set()
    for n, line in enumerate(p.read_text(encoding="utf-8").splitlines()[1:], 2):
        if not line.strip():
            continue
        cells = line.split("\t")
        if len(cells) != 3:
            problems.append(f"{SCREENS}:{n}: expected file, title and caption")
            continue
        f, title, caption = cells
        listed.add(f)
        if not (p.parent / f).is_file():
            problems.append(f"{SCREENS}:{n}: {f} missing")
            continue
        out.append((f"screens/{f}", title, caption))
    for img in sorted(p.parent.glob("*.png")):
        if img.name not in listed:
            problems.append(f"{OUT_DIR}/screens/{img.name} is not listed in {SCREENS}")
    return out


def release_info(root, rel_json):
    """The newest release: {tag, date, pre, assets [(label, name, size, url)]}. From the GitHub API's JSON when the
    Pages build passes it (one release object, or a list whose first item is the newest), else the newest dated
    version in the changelog, with no date or downloads."""
    if rel_json:
        r = json.loads(pathlib.Path(rel_json).read_text(encoding="utf-8"))
        if isinstance(r, list):
            r = r[0] if r else None
        if r and r.get("tag_name"):
            assets = []
            for a in r.get("assets", []):
                name = a.get("name", "")
                label = "Windows" if "Windows" in name else "Linux" if "Linux" in name else name
                url = a.get("browser_download_url", "")
                if url.startswith("https://github.com/") and not name.endswith(".txt"):  # the checksums aren't a download to offer
                    assets.append((label, name, int(a.get("size", 0)), url))
            assets.sort(key=lambda x: ("Windows", "Linux").index(x[0]) if x[0] in ("Windows", "Linux") else 2)
            day = (r.get("published_at") or "")[:10]
            return {"tag": r["tag_name"], "date": day, "pre": bool(r.get("prerelease")), "assets": assets}
    ver = latest_release(root)
    return {"tag": "v" + ver, "date": "", "pre": "-" in ver, "assets": []} if ver else None


def nice_date(day):
    try:
        d = datetime.date.fromisoformat(day)
    except ValueError:
        return day
    return f"{d.day} {d.strftime('%b')} {d.year}"


def read_changelog(root, n=CHANGELOG_N):
    """Newest-first [(version, date or '', text)] from the '- item' lines under each '## [version]' heading."""
    p = root / CHANGELOG
    if not p.exists():
        return []
    out, ver, day = [], None, ""
    for line in p.read_text(encoding="utf-8").splitlines():
        m = re.match(r"##\s+\[([^\]]+)\](?:\s+-\s+(\d{4}-\d\d-\d\d))?", line)
        if m:
            ver, day = m.group(1), m.group(2) or ""
        elif ver and line.startswith("- "):
            out.append((ver, day, line[2:].strip()))
            if len(out) == n:
                break
    return out


def latest_release(root):
    """The newest dated version in the changelog that isn't 0.0.0."""
    for ver, day, _ in read_changelog(root, 1000):
        if day and ver != "0.0.0":
            return ver
    return None


def read_roadmap(root, problems):
    """[(phase, deliverable, extras)] from the roadmap table in the research doc."""
    p = root / RESEARCH
    text = p.read_text(encoding="utf-8") if p.exists() else ""
    m = re.search(r"^## \d+\. Roadmap.*?$(.*?)(?=^## |\Z)", text, re.M | re.S)
    if not m:
        problems.append(f"{RESEARCH}: roadmap section not found")
        return []
    rows = []
    for line in m.group(1).splitlines():
        if not line.startswith("|") or set(line) <= set("|-: "):
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if cells[0] == "Phase" or len(cells) < 3:
            continue
        rows.append(tuple(cells[:3]))
    return rows


def current_phase(root, problems):
    """The roadmap's own line on where it stands: '**Phase 3 is in progress.**' or
    '**Phase 3 is done.**'. Returns its number and which of the two it is."""
    p = root / RESEARCH
    m = re.search(r"\*\*Phase (\d+) is (in progress|done)\.\*\*", p.read_text(encoding="utf-8") if p.exists() else "")
    if not m:
        problems.append(f"{RESEARCH}: no '**Phase N is in progress.**' line")
        return 0, ""
    return int(m.group(1)), m.group(2)


def more(href, label):
    return f'<p class="more"><a href="{esc(href)}">{esc(label)}<span aria-hidden="true"> &gt;</span></a></p>\n'


def divider(label):
    return f'<p class="divider" aria-hidden="true"><span>{esc(label)}</span></p>\n'


def garage(versions):
    """The three machines side by side, each with its releases."""
    w = ['<ul class="garage">\n']
    for name, shot, seats in CONSOLES:
        rel = [v["release"].split(" (")[0] for v in versions if v["console"] == name]
        w.append(f'<li><a href="#games"><img src="screens/{shot}" alt="A race on the {name} version" width="320" height="240">'
                 f'<b>{name}</b><span class="gr">{esc(" · ".join(rel))}</span><span class="gs">{seats}</span></a></li>\n')
    return "".join(w) + "</ul>\n"


def games(versions):
    w = ['<p class="shout">Got a copy? Bring it.</p>\n<p class="what">You don\'t need a particular one, or all of them. '
         'Start with whichever you own, and add others later: every version you add turns up in the main menu.</p>\n'
         '<p class="what">Every tested version has Time Trial with ghosts, online play, rewind, '
         'recompiled code and achievements. The HD art is for arcade revisions 4 and 3, the Track-Pak and the SNES and NES cartridges.</p>\n<h3>The versions</h3>\n<div class="tw"><table class="vt">\n<thead><tr><th>Version</th><th>Your file</th>'
         '<th>Frames a second</th><th></th></tr></thead>\n<tbody>\n']
    for v in versions:
        cls, tag = VERSION_STATUS[v["status"]]
        note = f'<span class="blurb">{inline(v["note"])}</span>' if v["note"] else ""
        w.append(f'<tr><td>{esc(v["console"])} <b>{esc(v["release"])}</b></td><td>{inline(v["file"])}{note}</td>'
                 f'<td>{esc(v["rate"])}</td><td><span class="tag t-{cls}">{tag}</span></td></tr>\n')
    w.append('</tbody></table></div>\n'
             '<p><b>Tested</b> versions have been through the port\'s own checks, start to finish line. A <b>Try it</b> version is built '
             'in from the records of the machine, but nobody has brought a real copy yet. If '
             f'you have one, you may be the first to race it here: <a href="{REPO}/issues">say how it went</a>.</p>\n'
             '<h3>How to bring it</h3>\n<ol class="steps">\n'
             '<li>Use your own copy, dumped from a cartridge or board you own. This project doesn\'t supply games or link to them.</li>\n'
             '<li>Zipped or not, under any file name: the port looks inside to see which version it is. Arcade sets stay '
             'zipped as MAME keeps them.</li>\n'
             '<li>Pick it in RecompLauncher, or drop it on the window. Got several? Drop the whole folder, and change between them under Options, Gameplay.</li>\n</ol>\n'
             '<h3>One port, not nine</h3>\n<p>Releases of the same game usually share most of their code. The port knows the '
             'pieces that matter by their fingerprints, and looks for them in your copy when it loads. Rumble, '
             'Time Trial, achievements and the rest work on a European or Japanese cartridge as they do on the American one, and '
             'on revision 3 and the Track-Pak as on revision 4. In a copy it doesn\'t know, those switch off and the game itself still plays. '
             'Online, everyone needs the same version.</p>\n'
             '<p>Every version keeps its own best times and ghosts. The shared leaderboards are for arcade revision 4 and the USA '
             'cartridges: a game at 50 frames a second isn\'t the same race as one at 60.</p>\n'
             '<h3>What it doesn\'t play</h3>\n<p>The sequel, <i>Super Off Road: The Baja</i>, and the versions for other '
             'consoles and home computers.</p>\n')
    return "".join(w)


def sections(root, problems, rel_json=None):
    """The page's content, once, for both pages: [(id, menu label, detail line, inner html)]."""
    rows = read_features(root, problems)
    game = [r for r in rows if r["kind"] == "game"]
    port = [r for r in rows if r["kind"] == "port"]
    phase, stage = current_phase(root, problems)
    rel = release_info(root, rel_json)
    works = sum(1 for r in game if r["status"] == "works")
    shots = read_screens(root, problems)
    versions = read_versions(root, problems)
    count = number(len(versions))
    tested = sum(v["status"] == "tested" for v in versions)
    secs = []
    if rel:
        rel_url = f"{REPO}/releases/tag/{rel['tag']}"
        rel_line = (f'<a href="{esc(rel_url)}">{esc(rel["tag"])}</a>' + (" (pre-release)" if rel["pre"] else "")
                    + (f", {nice_date(rel['date'])}" if rel["date"] else ""))

    # Home.
    dl = f'<a class="btn alt" href="{esc(rel_url)}">Download {esc(rel["tag"])}</a>' if rel else ""
    secs.append(("top", "Home", esc(DESC),
                 f'<p class="shout">{esc(count.capitalize())} versions of the game, {number(sum(v["status"] == "tested" for v in versions))} tested from real copies. Any one gets you racing.</p>\n'
                 + garage(versions)
                 + f'<p class="btns"><a class="btn" href="{LAUNCHER}">Get it on RecompLauncher</a>{dl}'
                 '<a class="btn alt" href="#games">Will my copy work?</a></p>\n'
                 f'<p class="what">{esc(WHAT)}</p>\n'
                 + f'<h3>{esc(FEATURE[2])}</h3>\n<figure class="big"><a class="shot" href="screens/{FEATURE[0]}" data-title="{esc(FEATURE[2])}" '
                 f'data-caption="{esc(FEATURE[1])}"><img src="screens/{FEATURE[0]}" alt="{esc(FEATURE[1])}" width="1200" height="900"></a></figure>\n'
                 f'<p class="what">{esc(FEATURE[3])}</p>\n<p class="what">{esc(FEATURE[4])}'
                 f'<a href="{REPO}/blob/main/docs/hd-packs.md">make your own</a>.</p>\n'
                 + '<h3>What the port adds</h3>\n<figure class="big strip">'
                 f'<img src="screens/{CONTROLS[0]}" alt="{esc(CONTROLS[1])}" width="1124" height="140" loading="lazy"></figure>\n<ul class="hi">\n'
                 + "".join(f'<li><b>{esc(t)}</b><span>{esc(x)}</span></li>\n' for t, x in HIGHLIGHTS)
                 + f'</ul>\n<h3>The game</h3>\n<p class="what">{esc(GAME)}</p>\n'
                 f'<p class="headline">Status: <strong>{number(tested)} of {number(len(versions))} versions play from start to finish</strong>'
                 + (f' · latest release {rel_line}' if rel else "") + '</p>\n'
                 '<p class="note">Bring your own files. This project ships no game code, graphics, sound or data: '
                 'you need your own copy of any one of these versions.</p>\n'))

    # Your game: every version it plays, and how to bring it.
    secs.append(("games", "Your Game", f"{count.capitalize()} versions, three machines. Bring any one you own.", games(versions)))

    secs.append(("chart", "Feature Chart", "Every version the port knows and what works in it. The last rows are the roadmap.", chart(root, problems)))

    # Screens.
    g = ['<div class="gallery">\n']
    for i, (src, title, caption) in enumerate(shots):
        g.append(f'<figure class="tile" id="shot-{i + 1}"><a class="shot" href="{esc(src)}" data-title="{esc(title)}" '
                 f'data-caption="{esc(caption)}"><img src="{esc(src)}" alt="{esc(caption)}" width="320" height="240" '
                 f'loading="lazy"></a><figcaption><b>{esc(title)}</b> {esc(caption)}</figcaption></figure>\n')
    g.append('</div>\n<p class="small">Screenshots of the port running the developer\'s own copies of the game. The game content in them belongs to its rights holders.</p>\n')
    secs.append(("screens", "Screens", f"{len(shots)} screenshots of the port: menus, arcade, SNES and NES.", "".join(g)))

    # Status.
    w = ['<p>From the repository\'s own records (<a href="' + REPO + '/blob/main/docs/features.tsv">features.tsv</a>). '
         '<em>Works</em> means it has been seen working in the port.</p>\n<ul class="rows">\n']
    for r in game:
        cls, tag = GAME_STATUS[r["status"]]
        note = f'<span class="blurb">{inline(r["note"])}</span>' if r["note"] else ""
        w.append(f'<li class="row"><span class="tag t-{cls}">{tag}</span><div class="rt"><b>{esc(r["feature"])}</b>'
                 f'{note}</div></li>\n')
    w.append("</ul>\n")
    secs.append(("status", "Status", f"{works} of {len(game)} parts of the arcade game work.", "".join(w)))

    # Features the port adds.
    avail = [r for r in port if r["status"] == "available"]
    planned = [r for r in port if r["status"] == "planned"]
    to_come = f", {len(planned)} planned" if planned else ""
    w = [f'<p>{len(avail)} available now{to_come}. Everything that changes how the game looks or sounds '
         'can be switched off in one press with the Original View button.</p>\n<ul class="rows">\n']
    for r in avail + planned:
        cls, tag = PORT_STATUS[r["status"]]
        note = f'<span class="blurb">{inline(r["note"])}</span>' if r["note"] else ""
        w.append(f'<li class="row"><span class="tag t-{cls}">{tag}</span><div class="rt"><b>{esc(r["feature"])}</b>'
                 f'{note}</div><span class="area">{esc(r["area"])}</span></li>\n')
    w.append("</ul>\n")
    secs.append(("features", "Features", f"What the port adds: {len(avail)} available{to_come}.", "".join(w)))

    # Install.
    if rel and rel["assets"]:
        get = (f'<p>Latest release: <strong>{rel_line}</strong>.</p>\n<ul class="dl">\n'
               + "".join(f'<li><a class="btn alt" href="{esc(u)}">{esc(lab)}</a> <code>{esc(nm)}</code> '
                         f'<span class="small">{sz / 1048576:.1f} MB</span></li>\n' for lab, nm, sz, u in rel["assets"])
               + f'</ul>\n<p>Older versions and release notes: the <a href="{REPO}/releases">releases page</a>. ')
    elif rel:
        get = (f'<p>Latest release: <strong>{rel_line}</strong>. Download the Windows zip or the Linux tarball from the '
               f'<a href="{REPO}/releases">releases page</a>. ')
    else:
        get = f'<p>Download the Windows zip or the Linux tarball from the <a href="{REPO}/releases">releases page</a>. '
    secs.append(("install", "Install", "RecompLauncher sets it up for you, or download it yourself.",
        '<h3>With RecompLauncher</h3>\n<ol class="steps">\n'
        f'<li>Install <a href="{LAUNCHER}">RecompLauncher</a> and add Offroad Recomp.</li>\n'
        '<li>Easy Setup asks for your game: pick <a href="#games">any version you own</a>, zipped or not, or a folder '
        'with several in it.</li>\n'
        '<li>Press Play. Settings, saves and logs are on the game\'s page in the launcher.</li>\n</ol>\n'
        '<h3>By hand</h3>\n' + get + 'Unpack it '
        'and start it, then drop your game, or a whole folder of them, onto the window. Or run '
        '<code>offroad-recomp --game path/to/your-game</code>. It works out which version it is from what is inside, '
        'not from its name.</p>\n'
        '<h3>What you need</h3>\n<div class="tw"><table>\n<thead><tr><th></th><th>Needed</th></tr></thead>\n<tbody>\n'
        '<tr><td>Your game</td><td>Any one of the <a href="#games">versions it plays</a></td></tr>\n'
        '<tr><td>Windows</td><td>Windows 10 or 11, 64-bit</td></tr>\n'
        '<tr><td>Linux</td><td>64-bit, glibc 2.31 or newer (Ubuntu 20.04 and later), as an AppImage or a tarball</td></tr>\n'
        '<tr><td>Controls</td><td>Keyboard, or up to three controllers (four on the NES version); the Steam Controller\'s gyro and trackpads work for steering, and so do steering wheels with pedals</td></tr>\n'
        '</tbody></table></div>\n'
        '<h3>What goes online</h3>\n<p>Nothing unless you choose it. There is no update check and no telemetry. The HD art downloads from GitHub when you ask for it. Online Play connects to the '
        'players you race, directly. To find the way through home routers it asks yours to open a port, and a public server which address it sees you at. The optional RetroAchievements sign-in talks to retroachievements.org. '
        'This page loads nothing from other sites.</p>\n'))

    # Progress: roadmap and changelog.
    w = ['<ol class="road">\n']
    for ph, deliverable, extras in read_roadmap(root, problems):
        try:
            n = int(re.match(r"\d+", ph).group(0))
        except AttributeError:
            n = 99
        state = "done" if n < phase or (n == phase and stage == "done") else "now" if n == phase else "next"
        label = {"done": "Done", "now": "Now", "next": "Planned"}[state]
        w.append(f'<li class="ph ph-{state}"><span class="pn">{esc(ph)}</span><div><b>{inline(deliverable)}</b>'
                 f'<span class="blurb">{inline(extras)}</span></div><span class="ps">{label}</span></li>\n')
    w.append("</ol>\n" + more(f"{REPO}/blob/main/docs/phase0-research.md", "The full plan and hardware reference")
             + '<h3>Changelog</h3>\n<ul class="clog">\n')
    log = read_changelog(root)
    for ver, day, text in log:
        w.append(f'<li><span class="ver">{esc(ver)}</span><span>{inline(text)}</span></li>\n')
    if not log:
        w.append("<li>No entries yet.</li>\n")
    w.append("</ul>\n" + more(f"{REPO}/blob/main/CHANGELOG.md", "The full changelog"))
    secs.append(("progress", "Progress", "The roadmap, step by step, and the newest changes.", "".join(w)))

    # About.
    secs.append(("about", "About", "How it works: an exact model of each machine, then static recompilation.",
        '<p>All three versions work the same way: an exact model of the machine, then the game\'s own code recompiled for '
        'your computer. The arcade board has two Z80 CPUs for the game and an 80186 for sound. Offroad Recomp models the board '
        'exactly: both Z80s run in true instruction order, and video, sound, the EEPROM and battery RAM are built to '
        'match the hardware. The SNES and NES get the same treatment, each with its own processor, picture and sound '
        'chips. The game\'s timing comes from its machine, not your monitor, so it plays at the same '
        'speed on any display.</p>\n'
        '<p>The game code is statically recompiled: when you play, the code in your own copy is translated to C '
        'and compiled on your own machine, so no translated game code is ever shipped. The interpreter stays as a '
        'fallback, and the two are checked against each other frame by frame.</p>\n'
        '<p>Every enhancement works on the finished picture and sound, never inside the game, so none of them '
        'can change how it plays, and the Original View button turns them all off at once.</p>\n'
        + more(f"{REPO}#readme", "The README")))

    # Links.
    secs.append(("links", "Links", "Source, releases, problem reports and RecompLauncher.",
        '<ul class="links">\n'
        f'<li><a href="{REPO}">Source on GitHub</a></li>\n<li><a href="{REPO}/releases">Releases</a></li>\n'
        f'<li><a href="{REPO}/issues">Report a problem</a></li>\n<li><a href="{LAUNCHER}">RecompLauncher</a></li>\n'
        '</ul>\n'))

    # Legal.
    secs.append(("legal", "Legal", "No game content is distributed.",
        '<p>Ironman Ivan Stewart\'s Super Off-Road and its names belong to their respective owners. This project is '
        'not affiliated with or endorsed by them; the names are used only to say which game it runs. No game content '
        'is distributed: no ROMs, no game code (original or translated), no graphics and no sound. Players supply '
        'their own copy.</p>\n'
        f'<p>Third-party components and credits: <a href="{REPO}/blob/main/THIRD_PARTY_NOTICES.md">THIRD_PARTY_NOTICES.md</a>.</p>\n'))
    order = ("top", "games", "chart", "screens", "features", "install", "status", "progress", "about", "links", "legal")
    secs.sort(key=lambda s: order.index(s[0]))
    return secs, phase


def head(title_extra, css, script):
    return ("<!DOCTYPE html>\n" + HEADER + '\n<html lang="en">\n<head>\n<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            '<meta name="color-scheme" content="dark">\n'
            '<meta http-equiv="Content-Security-Policy" content="default-src \'self\'; script-src \'self\'; '
            'style-src \'self\'; img-src \'self\' data:">\n'
            f"<title>{esc(NAME)}{title_extra}</title>\n"
            f'<meta name="description" content="{esc(DESC)} Bring your own files.">\n'
            f'<meta property="og:title" content="{esc(NAME)}">\n<meta property="og:description" content="{esc(DESC)}">\n'
            f'<meta property="og:image" content="{PAGE_URL}screens/menu.png">\n<meta property="og:url" content="{PAGE_URL}">\n'
            '<link rel="icon" href="favicon.svg" type="image/svg+xml">\n'
            f'<link rel="stylesheet" href="{css}">\n'
            + "".join(f'<script src="{x}" defer></script>\n' for x in (script or ())) + "</head>\n")


UTIL = (("GitHub", REPO), ("Releases", REPO + "/releases"), ("RecompLauncher", LAUNCHER))


def wordmark():
    return ('<div class="logo"><span class="flag" aria-hidden="true"></span><div class="wm">'
            f'<p class="tag">{esc(TAGLINE)}</p><h1>Offroad<span>Recomp</span></h1></div>'
            '<span class="sticker">WIP</span></div>\n')


def render(root, problems, rel_json=None, stamp=None):
    """index.html: a front-end menu. Without script every section shows in one column under the list of links;
    site.js (optional) turns the list into a menu showing one section at a time, with a screenshot viewer and
    arrow-key and controller navigation."""
    secs, _ = sections(root, problems, rel_json)
    w = [head("", "style.css", ("site.js", "hero.js")),
         '<body>\n<a class="skip" href="#panel">Skip to the content</a>\n<div id="app">\n<header id="head">\n'
         + wordmark() + '<ul class="util">'
         + "".join(f'<li><a href="{esc(h)}">{t}</a></li>' for t, h in UTIL)
         + '<li><a href="plain.html">Plain page</a></li></ul>\n</header>\n'
         + '<div class="hero" aria-hidden="true"><canvas id="replay"></canvas>'
           '<p class="hero-note">A race replay drawn live in text glyphs: an illustration, not game footage</p></div>\n'
         + divider("Start your engines") + '<div class="frontend">\n<nav id="menu" aria-label="Sections">\n<ol>\n']
    for i, (sid, label, detail, _b) in enumerate(secs):
        w.append(f'<li><a href="#{sid}" data-detail="{esc(detail)}"><span class="mi-n">{i + 1:02d}</span>'
                 f'<span class="mi-l">{esc(label)}</span></a></li>\n')
    w.append('</ol>\n<div id="detail" class="detail" aria-live="polite"></div>\n</nav>\n<main id="panel" tabindex="-1">\n')
    for sid, label, detail, body in secs:
        w.append(f'<section id="{sid}" class="sec" aria-labelledby="h-{sid}">\n<h2 id="h-{sid}">{esc(label)}</h2>\n'
                 f'<p class="lede">{detail}</p>\n{body}</section>\n')
    w.append('</main>\n</div>\n<footer id="foot">\n'
             '<p class="legend" aria-hidden="true"><span><kbd>&uarr;</kbd><kbd>&darr;</kbd> select</span>'
             '<span><kbd>Enter</kbd> open</span><span><kbd>Esc</kbd> back</span></p>\n'
             f'<p class="fl"><a href="#legal">Legal</a> <a href="{REPO}/blob/main/THIRD_PARTY_NOTICES.md">Credits</a> '
             '<a href="plain.html">Plain page</a></p>\n'
             + (f'<p class="stamp">Page updated {esc(stamp)}</p>\n' if stamp else "")
             + '</footer>\n</div>\n</body>\n</html>\n')
    return "".join(w)


def render_plain(root, problems, rel_json=None, stamp=None):
    """plain.html: the same sections as one simple document (plain.css, no script)."""
    secs, _ = sections(root, problems, rel_json)
    w = [head(" (plain page)", "plain.css", None),
         f'<body>\n<header id="head">\n<h1>{esc(NAME)}</h1>\n<p>{esc(TAGLINE)}. This is the plain page: the same '
         'content as the <a href="index.html">main page</a>, with no menu and no script.</p>\n<p><a href="index.html">'
         'Main page</a> · ' + " · ".join(f'<a href="{esc(h)}">{t}</a>' for t, h in UTIL)
         + '</p>\n<nav aria-label="Sections"><ul>\n']
    for sid, label, _d, _b in secs:
        w.append(f'<li><a href="#{sid}">{esc(label)}</a></li>\n')
    w.append("</ul></nav>\n</header>\n<main>\n")
    for sid, label, detail, body in secs:
        w.append(f'<section id="{sid}" class="sec" aria-labelledby="h-{sid}">\n<h2 id="h-{sid}">{esc(label)}</h2>\n'
                 f'<p class="lede">{detail}</p>\n{body}</section>\n')
    w.append('</main>\n<footer><p><a href="index.html">Back to the main page</a> · <a href="#head">Top</a></p>'
             + (f'<p>Page updated {esc(stamp)}</p>' if stamp else "") + '</footer>\n'
             "</body>\n</html>\n")
    return "".join(w)


def lint(page):
    """What a page would load: only same-origin files, no inline script or handlers, no local paths."""
    problems = []
    if re.search(r"\bon\w+\s*=\s*\"|javascript:", page, re.I):
        problems.append("inline event handler or javascript: URL")
    for m in re.finditer(r"<script\b([^>]*)>(.*?)</script>", page, re.I | re.S):
        src = re.search(r'\bsrc="([^"]+)"', m.group(1))
        if not src or re.match(r"[a-z]+:|//", src.group(1), re.I) or m.group(2).strip():
            problems.append("inline script, or a script that is not a same-origin file")
    for m in re.finditer(r'<(link|img|iframe|source|video|audio|embed|object)\b[^>]*?\b(?:href|src)="([^"]+)"', page, re.I):
        if re.match(r"[a-z]+:|//", m.group(2), re.I):
            problems.append(f"<{m.group(1)}> loads {m.group(2)} (only the page's own files are allowed)")
    if re.search(r"(?<![\w/])[A-Za-z]:[\\/](?!/)|/home/|/Users/|file:", page):
        problems.append("page contains a local path")
    return problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--check", action="store_true", help="verify instead of writing; exit 1 on any problem")
    ap.add_argument("--root", default=str(ROOT), help="repository root")
    ap.add_argument("--release", help="newest release as JSON from the GitHub API (the Pages build)")
    ap.add_argument("--stamp", help="'Page updated ...' line for the footer (the Pages build)")
    ap.add_argument("--out", help="write the pages into this folder instead of site/ (needs no --check)")
    a = ap.parse_args(argv)
    root = pathlib.Path(a.root)
    problems = []
    if a.check and (a.release or a.stamp or a.out):
        print("website: --check compares the committed page; it takes no --release, --stamp or --out", file=sys.stderr)
        return 1
    page = render(root, problems, a.release, a.stamp)
    plain = render_plain(root, [], a.release, a.stamp)
    problems += lint(page) + ["plain.html: " + p for p in lint(plain)]
    out = root / OUT_DIR
    for extra in ("style.css", "plain.css", "site.js", "hero.js", "favicon.svg"):
        if not (out / extra).exists():
            problems.append(f"{OUT_DIR}/{extra} missing")
    if a.check:
        for name, text in (("index.html", page), ("plain.html", plain)):
            f = out / name
            if not f.exists():
                problems.append(f"{OUT_DIR}/{name} missing (run tools/website/website.py)")
            elif f.read_text(encoding="utf-8") != text:
                problems.append(f"{OUT_DIR}/{name} is stale (run tools/website/website.py)")
    if problems:
        print("website: problems:", file=sys.stderr)
        for p in problems:
            print("  - " + p, file=sys.stderr)
        return 1
    if not a.check:
        dest = pathlib.Path(a.out) if a.out else out
        dest.mkdir(parents=True, exist_ok=True)
        (dest / "index.html").write_text(page, encoding="utf-8", newline="\n")
        (dest / "plain.html").write_text(plain, encoding="utf-8", newline="\n")
    print(f"website: {'OK' if a.check else 'written'} (index.html {len(page)} bytes, plain.html {len(plain)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

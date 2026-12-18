# CAIRN

Compatdata, Archives, Installs & Restore Navigator.

*A cairn is the stack of stones explorers left to mark a trail, and where they
left notes and supplies for whoever came next.*

A map of what Steam keeps where on Linux: game files, Proton prefixes, shader
caches, workshop content and unfinished downloads, across every library, disk
and filesystem. Scanning only reads; anything that writes asks first and goes
to a log.

It opens on an overview that says what needs doing, each with its button:
leftovers that can go (the safe ones in one click, to the trash by default),
games with saves never backed up, games set to a Proton that is not
installed, and free space per disk. The map, table, restore points, variants,
telemetry and log are one click away under "Show all tools".

The **Library** opens with the games you played lately as banners ("Continue
playing"), then every game as a cover. A chosen game shows two pages on the
side: **Play** (its artwork, a Play button, size, how it runs, its saves and its
last recorded run) and **Manage** (where its files are, sizes, Proton, restore
points and the rest). Steam games and non-Steam shortcuts start through Steam
(`steam://rungameid`); games added by hand start from the Saves page, natively
or through umu-run or Wine.

The **Game logs** page gathers what explains a game that does not start or
crashes: Proton's logs (turned on per game with `PROTON_LOG=1 %command%`, or for
every game with one switch), DXVK's and VKD3D's logs next to the game, Steam's
own logs (which Proton it picked, downloads, shader pre-caching) and the
output of CAIRN's services. Errors are coloured and can be shown alone; for a
Proton log the likely problems come first: missing DLLs, crashes, Vulkan and
DXVK errors, the most frequent other errors.

It backs up game saves on its own, apart from Steam Cloud: for Steam games
(found in each game's Proton prefix and in Steam's local Cloud folder),
non-Steam shortcuts, and games added by hand with their save folders. Backups
skip unchanged saves, can go to another disk, and restoring first backs up
what is there now. Any game can back up its saves by itself when it closes,
and the newest backup goes back with one click. With the background service
on (a systemd or OpenRC user service, `cairn --watch`) that also happens
while the window is closed. Exact save locations of over 20 000 games can be
downloaded on request from the Ludusavi manifest (built from PCGamingWiki);
without it, save folders are guessed from the prefix and the game's name.

Telemetry follows the theme (the Ember theme gives it, and the whole app, a
dark look with a red accent) and has two pages. **Performance** shows what the computer does
right now as cards with a value and a small graph, and the chosen one large:
FPS, frame time and 1% low of a game being recorded, GPU utilization, clock,
temperature, power, VRAM and fan for each GPU (AMD and Intel from sysfs,
NVIDIA through NVML), CPU utilization, busiest core, clock and temperature,
and RAM. It can record every sample to a CSV. A laptop's discrete GPU that is
asleep is not woken to be read. **Games** lists the games with their covers,
sorted by playtime, recent play, last played, average FPS or recorded runs, and narrowed to installed, Linux native, Proton, recorded or recently
played games; each recorded run shows its frame times with the average and
1% low, an FPS histogram, and the GPU and CPU during it. Games Steam's files
no longer name can be looked up on Steam's store, when you ask (only their
AppIDs are sent).

With the game monitor on, every game you start is recorded: Steam
games (found by the SteamAppId Steam gives them) and games added by hand with
their program. CAIRN records frame times itself with a small Vulkan layer:
for games with `CAIRN_FRAMES=1 %command%` in their Steam Launch Options, or
for every game Steam starts when Settings say so. That setting is a file the
layer reads (`~/.config/cairn/frames-every-game`), so it works in every
desktop session (KDE Plasma, GNOME, labwc, Hyprland, Wayfire, Niri, …); other
Vulkan programs pass through the layer untouched. It keeps every frame, so the lows are exact.
While such a game runs, CAIRN (the window, or the background service)
records CPU and GPU metrics next to it.
It covers Vulkan games and Proton games (DXVK, VKD3D-Proton), 64-bit and
32-bit; OpenGL games are not covered. No MangoHud needed.

It can save a Proton prefix as a restore point and put it back later. On
Btrfs, XFS, bcachefs and ZFS 2.2+ the copy is a reflink: instant, and it takes
no extra space until the prefix changes. Restoring is refused while the game
runs, and the state it replaces is saved first. Every change goes to a log.

For each game it shows the Proton version Steam is set to use (and warns when
that version is not installed), lets you change it while Steam is closed,
and shows Steam's local playtime. ProtonDB summaries are off by default and
fetched only when you ask.

It can keep named variants of a game's install folder (say, Original and
Modded) and switch between them by swapping two folders in one rename, so
Steam always sees a plain folder. A prefix browser shows a prefix with Windows
paths and quick links to saves and settings.

The Library page shows the games as a grid of covers, taken from Steam's own
cache; missing covers can be downloaded from Steam's image server on request.
Games are marked Linux native or Windows (Proton), with a filter for each.
Themes: Native follows the desktop; the others are the same palettes as
B.LAIR_QT, and a B.LAIR_QT theme.json works as a custom theme. The interface
font and the font for paths can be changed under More → Font.

It can move a game to another Steam library (another disk) together with
what Steam's own move leaves behind: the Proton prefix with the saves, the
shader cache and the workshop content. On one filesystem it renames; across
disks it copies first and switches only when everything is in place, and a
move that stops half-way is finished on the next start.

For each recorded run, CAIRN notes which Proton ran the game, so Telemetry →
Games can compare them: average FPS and 1% low per Proton version, and any
two runs side by side (FPS, lows, frame time, GPU and CPU load, temperature,
power) with the difference in percent.

Recorded runs take room after long sessions (a frame log is a few MB per
hour). Telemetry → Games shows how much they take; **Clean up…** deletes
runs older than a number of days, every run of one game, or everything, and
**Delete this run** removes a single one. Both ask first; the files are
deleted for good. **Keep runs** deletes old ones on its own (after 7 days
to a year, or never): the game monitor service does it hourly.

When a game's last run is clearly slower than the runs before it (average
FPS down 15 % or more, or the 1% low down 25 %, against up to 5 earlier runs
of 2 minutes or more), Telemetry marks it and the game monitor shows a
notification, naming the Proton version if that changed.

The Play page has a game's **Launch options** as switches: CAIRN's frame
recorder, the Proton log, GameMode, native Wayland, HDR and WineD3D, plus
the whole line to edit. CAIRN writes them into the Steam account's
`localconfig.vdf`, touching nothing else there, only while Steam is closed
(Steam rewrites the file when it exits) and after keeping a copy.

Problems that do not matter to you can be dismissed from the Problems list
(Dismiss, or the Delete key, after a confirmation). They stay away after a
rescan until you bring them back; nothing on disk changes.

It also finds leftovers: prefixes and caches of uninstalled games, data left
in the old library after a game moved, folders in `common/` that no manifest
claims, and second copies of a manifest that Steam no longer points to.

## License

MPL-2.0.

## Build

Needs Qt 6.10+ (Core, Sql with the SQLite driver, Widgets, Concurrent, Network, Test), the Vulkan
headers (for the frame time layer; `-DCAIRN_FRAME_LAYER=OFF` leaves it out), CMake and a C++20 compiler.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build
ctest --test-dir build
```

## Arch / CachyOS package

```
./packaging/arch/build.sh
sudo pacman -U packaging/arch/cairn-*.pkg.tar.zst
```

## Translations

English, Danish, German, Polish and Russian; the language follows the desktop
unless set in Settings. After changing strings in the code:

```
/usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts \
    translations/cairn_de.ts translations/cairn_ru.ts translations/cairn_da.ts
python3 translations/fill.py --list   # renumbers strings.txt; new strings show up per language
python3 translations/fill.py          # writes pl.py and de/ru/da.txt into the .ts files
# English plural forms ("1 game", "2 games"):
/usr/lib/qt6/bin/lupdate -no-obsolete -locations none -pluralonly -source-language en \
    -target-language en src -ts translations/cairn_en.ts
python3 translations/en_plurals.py
```

## Use

```
cairn                 # window
cairn --report        # text report
cairn --json          # JSON report
cairn --steam-root /path/to/Steam
cairn --list-restore-points
cairn --create-restore-point 1145360 --label "before mods"
cairn --list-saves    # every game and the save folders CAIRN would back up
cairn --watch         # no window: back up saves when games close (the cairn-watch service)
cairn --monitor       # no window: record every game run (the cairn-monitor service)
```

Two background services, each with an on/off switch on the Overview (and in
More → Settings, and Saves → Backup options):

- **Save backups** (`cairn-watch`, `cairn --watch`): backs up the saves of
  games set to back up automatically when they close.
- **Game monitor** (`cairn-monitor`, `cairn --monitor`): records every game
  you start, how long it ran, CPU, GPU, and FPS when frame times are on.

By hand:

```
systemctl --user enable --now cairn-watch.service cairn-monitor.service     # systemd
rc-update --user add cairn-watch default; rc-update --user add cairn-monitor default   # OpenRC 0.60+
```

Frame times: put `CAIRN_FRAMES=1 %command%` in a game's Launch Options in
Steam. Logs go to `~/.local/state/cairn/frames`, metrics recorded with them
and by the Record button to `~/.local/state/cairn/metrics`.

Restoring is done in the window, where it shows what will change and asks first.

Sizes are blocks in use. On Btrfs, XFS and ZFS, blocks shared between copies
(reflinks, snapshots) are counted in each copy.

Design notes and what each version does are in
[docs/SPEC.md](docs/SPEC.md).

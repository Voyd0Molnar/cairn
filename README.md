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

It backs up game saves on its own, apart from Steam Cloud: for Steam games
(found in each game's Proton prefix and in Steam's local Cloud folder),
non-Steam shortcuts, and games added by hand with their save folders. Backups
skip unchanged saves, can go to another disk, and restoring first backs up
what is there now. Any game can back up its saves by itself when it closes,
and the newest backup goes back with one click.

Telemetry is drawn as charts: most played games with their covers, when
each was last played, and for MangoHud sessions the frametime over time with
the average and 1% low, plus an FPS histogram.

It can save a Proton prefix as a restore point and put it back later. On
Btrfs, XFS, bcachefs and ZFS 2.2+ the copy is a reflink: instant, and it takes
no extra space until the prefix changes. Restoring is refused while the game
runs, and the state it replaces is saved first. Every change goes to a log.

For each game it shows the Proton version Steam is set to use (and warns when
that version is not installed), lets you change it while Steam is closed,
shows Steam's local playtime, and reads MangoHud logs for frametime and 1%
lows. ProtonDB summaries are off by default and fetched only when you ask.

It can keep named variants of a game's install folder (say, Original and
Modded) and switch between them by swapping two folders in one rename, so
Steam always sees a plain folder. A prefix browser shows a prefix with Windows
paths and quick links to saves and settings.

The Library tab shows the games as a grid of covers, taken from Steam's own
cache; missing covers can be downloaded from Steam's image server on request.
Games are marked Linux native or Windows (Proton), with a filter for each.
Themes: Native follows the desktop; the others are the same palettes as
B.LAIR_QT, and a B.LAIR_QT theme.json works as a custom theme. The interface
font and the font for paths can be changed under More → Font.

It also finds leftovers: prefixes and caches of uninstalled games, data left
in the old library after a game moved, folders in `common/` that no manifest
claims, and second copies of a manifest that Steam no longer points to.

## License

MPL-2.0.

## Build

Needs Qt 6.10+ (Core, Sql with the SQLite driver, Widgets, Concurrent, Test), CMake and a C++20 compiler.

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

English and Polish; the language follows the desktop unless set in Settings.
After changing strings in the code:

```
/usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts
python3 translations/fill.py   # writes translations/pl.py into the .ts
```

## Use

```
cairn                 # window
cairn --report        # text report
cairn --json          # JSON report
cairn --steam-root /path/to/Steam
cairn --list-restore-points
cairn --create-restore-point 1145360 --label "before mods"
```

Restoring is done in the window, where it shows what will change and asks first.

Sizes are blocks in use. On Btrfs, XFS and ZFS, blocks shared between copies
(reflinks, snapshots) are counted in each copy.

Design notes and what each version does are in
[docs/SPEC.md](docs/SPEC.md).

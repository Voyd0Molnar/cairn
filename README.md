# CAIRN

**C**ompatdata, **A**rchives, **I**nstalls & **R**estore **N**avigator.

> A cairn is a stack of stones explorers left to mark a trail, and where they left notes and supplies for whoever came next.

CAIRN maps what Steam keeps where on Linux: game files, Proton prefixes, shader caches, Workshop content, and unfinished downloads across every library, disk, and filesystem. Around that map it adds save backups independent of Steam Cloud, Proton prefix restore points, frame-time telemetry (w linux) without MangoHud, and unified game logs that explain why a game failed to start.

* **Read-only scanning.** Anything that writes asks first and is logged.
* **Offline by default.** Nothing is sent over the network unless you ask (see [Network](#network)).
* **Native Qt 6 / C++20.** Follows your desktop theme.
* **Languages:** English, Danish, German, Polish, and Russian.

![Picking a game in the library: how it runs, its saves, its launch options](docs/library.gif)

[Install](#install) · [What it does](#what-it-does) · [Use](#use) · [Network](#network) · [Releases](https://github.com/Voyd0Molnar/cairn/releases)

---

## Why this exists

Steam often wipes a game's Proton prefix (`compatdata/<appid>/`) on uninstall, taking local saves and configs with it for anything without Steam Cloud. I also wanted proper save versioning for older games — after having to restart *Alice: Madness Returns* (and a few others) from scratch three times, I stopped trusting fragile local folders. Since saves, backups, and Proton versions naturally live alongside how a game is actually launched, adding a launcher and basic telemetry in one place just made sense instead of juggling a dozen separate tools for something others bundle together.

---

## What it does

| | |
|---|---|
| **Library** | Every game with its cover, marked Linux or Proton: play it, see where it lives and what it takes. |
| **Saves** | Versioned backups apart from Steam Cloud, also made when a game closes. |
| **Restore points** | A Proton prefix saved and put back later; instant on Btrfs and XFS. |
| **Launch options** | Switches instead of a command line. |
| **Telemetry** | FPS, frame times and 1% lows of each run, compared between Proton versions. |
| **Game logs** | Proton, DXVK and Steam logs in one place, likely causes first. |
| **Moves and variants** | Games moved with their prefix and Workshop content; an original and a modded copy side by side. |
| **Leftovers** | What uninstalled and moved games left behind, removed when you say so. |

### Launch options without the command line

![Switching on gamescope and upscaling for a game](docs/launch-options.gif)

Gamescope is set up for your screen: its real resolution, refresh rate and VRR. DLSS, FSR 4, XeSS and
OptiScaler can be switched on when the game's Proton knows them. Native Linux games have their own
switches, such as running without the Steam Runtime. Change them while Steam runs and they are saved
once it closes.

### How a game really ran

![Comparing two recorded runs of a game](docs/telemetry.gif)

A small Vulkan layer times every frame, without MangoHud. Compare two runs or two Proton versions,
and get a notification when a game runs clearly worse than before.

### What needs doing

![The overview](docs/screenshot-overview.webp)

*Pictures in the Ember theme.*

<details>
<summary><b>Everything it does, in detail</b></summary>

* **Overview** — Actionable summary with one button per task: leftovers that can be removed (safe ones in one click, moved to the trash by default), games whose saves were never backed up, games set to a Proton version that is not installed, free space per disk, and toggles for the two background services. The full set of tools (map, table, restore points, variants, problems, history) is one click away.
* **Library** — Recently played games as banners, followed by your library as covers marked **Linux** native or **Proton**. Selecting a game opens two side pages:
  * **Play:** artwork, Play button, runtime info, saves status, last recorded run, and launch options.
  * **Manage:** file paths, disk usage breakdown, Proton version, and restore points.
  * Manually added games launch natively or via `umu-run` or Wine.
* **Launch options as switches** — Toggle CAIRN's frame recorder, Proton log, GameMode, native Wayland, HDR, WineD3D, gamescope (set up for your screen), and upscaling (DLSS, FSR 4, XeSS, OptiScaler with GE-Proton or proton-cachyos). Native Linux games can run without the Steam Runtime, among others. Or edit the full command line directly. Written into the Steam account's `localconfig.vdf`, touching nothing else, after keeping a backup copy. Steam overwrites that file when it exits, so what you change while Steam runs is saved once it closes.
* **Saves** — Backups CAIRN keeps itself, independent of Steam Cloud, for Steam games, non-Steam shortcuts, and manually added games. Unchanged saves are skipped, backups can go to another disk, and restoring backs up what is there now first. A game can back up its saves when it closes, even with the window closed (the `cairn-watch` user service). Exact save locations for over 20,000 games come from the Ludusavi manifest once downloaded; without it, save folders are guessed.
* **Telemetry** —
  * **Performance:** live view of the computer right now — FPS, frame time, and 1% low of a recorded game; GPU load, clock, temperature, power, VRAM, and fan (AMD and Intel from `sysfs`, NVIDIA through NVML); CPU and RAM. A sleeping laptop GPU is not woken up to be read.
  * **Games:** lists what you played, with each recorded run's FPS over time, average, and 1% low (details: frame times, FPS histogram, CPU and GPU during the run). Runs are compared per Proton version and any two side by side. When a game's last run is clearly slower than the runs before it, Telemetry flags it and the game monitor sends a notification.
* **Frame times without MangoHud** — A lightweight Vulkan implicit layer records every frame so the lows are exact: for games with `CAIRN_FRAMES=1 %command%` in their launch options, or for every game Steam starts when enabled in Settings (works in any desktop session). Supports 64- and 32-bit Vulkan and Proton games (DXVK, VKD3D-Proton); not OpenGL. With the game monitor on (`cairn-monitor`), every game you start is recorded with its CPU and GPU metrics. Old runs are cleaned up on request or automatically after a chosen number of days.
* **Game logs** — Proton logs (per game, or globally with one switch), DXVK and VKD3D logs, Steam's own logs, and CAIRN's services in one place. Errors are highlighted and can be filtered; for a Proton log, the likely causes come first (missing DLLs, crashes, Vulkan and DXVK errors).
* **Proton** — The version each game is set to, a warning when it is not installed, and switching while Steam is closed. ProtonDB summaries only when you ask.
* **Restore points** — A Proton prefix saved and put back later. On Btrfs, XFS, bcachefs, and ZFS 2.2+ the copy is a reflink: instant, no extra space until the prefix changes. Refused while the game runs; the state it replaces is saved first. Free space is checked before anything is copied, and the number of automatic restore points kept per game can be limited.
* **Variants and moves** — Named copies of a game's install folder (say, *Original* and *Modded*), switched by swapping two folders so Steam always sees a plain folder. Moving a game to another library takes along what Steam's own move leaves behind: the prefix with its saves, the shader cache, and the Workshop content. A move that stops halfway finishes on the next start.
* **Leftovers** — Prefixes and caches of uninstalled games, data left in the old library after a move, folders in `common/` no manifest claims, and second copies of a manifest Steam no longer points to. Problems that do not matter to you can be dismissed and stay away after a rescan.

</details>

## Install

Packages are on the [releases page](https://github.com/Voyd0Molnar/cairn/releases), one per
distribution release (each is built against that release's Qt). Each file has a `.sig`, a
detached GPG signature.

| Distribution | File | Install |
|---|---|---|
| Arch, CachyOS | `cairn-<version>-1-x86_64.pkg.tar.zst` | `sudo pacman -U cairn-*.pkg.tar.zst` |
| Fedora 43, Nobara 43 | `cairn-<version>-1.fc43.x86_64.rpm` | `sudo dnf install ./cairn-*.fc43.x86_64.rpm` |
| Fedora 44, Nobara 44 | `cairn-<version>-1.fc44.x86_64.rpm` | `sudo dnf install ./cairn-*.fc44.x86_64.rpm` |
| Bazzite (Fedora 43/44 based) | the `.rpm` of its Fedora release | `rpm-ostree install ./cairn-*.rpm`, then reboot |
| Ubuntu 24.04, Linux Mint 22 | `cairn_<version>-ubuntu24.04_amd64.deb` | `sudo apt install ./cairn_*-ubuntu24.04_amd64.deb` |
| Ubuntu 26.04, Linux Mint 23 | `cairn_<version>-ubuntu26.04_amd64.deb` | `sudo apt install ./cairn_*-ubuntu26.04_amd64.deb` |

`cat /etc/os-release` shows which Fedora or Ubuntu release yours is based on.

From a checkout: `./packaging/arch/build.sh` makes the Arch package;
`packaging/linux/build-in-container.sh fedora 44` (or `arch latest`, `ubuntu 24.04`) makes any of them in a
podman container, runs the tests there and installs the result into a fresh container.

The two background services can be switched on from the Overview, or by hand:

```
systemctl --user enable --now cairn-watch.service cairn-monitor.service                 # systemd
rc-update --user add cairn-watch default; rc-update --user add cairn-monitor default   # OpenRC 0.60+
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
cairn --watch         # no window: back up saves when games close (cairn-watch)
cairn --monitor       # no window: record every game run (cairn-monitor)
```

Frame logs go to `~/.local/state/cairn/frames`, metrics to
`~/.local/state/cairn/metrics`. Restoring is done in the window, where it shows
what will change and asks first. Sizes are blocks in use; on Btrfs, XFS and ZFS,
blocks shared between copies (reflinks, snapshots) count in each copy.

## Network

CAIRN works offline. It goes online only for what you ask, one button each:

- covers missing from Steam's cache, from Steam's image server;
- names of games Steam's files no longer list, from Steam's store (only AppIDs
  are sent);
- ProtonDB summaries, per game or for all installed games;
- the Ludusavi manifest of save locations, from GitHub.

## Working on it

<details>
<summary><b>Build</b></summary>

Needs Qt 6.4+ (Core, Sql with the SQLite driver, Widgets, Concurrent, Network,
Test), the Vulkan headers (for the frame time layer; `-DCAIRN_FRAME_LAYER=OFF`
leaves it out), CMake and a C++20 compiler.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build
ctest --test-dir build
```

</details>

<details>
<summary><b>Translations</b></summary>

The language follows the desktop unless set in Settings. After changing
strings in the code:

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

Design notes and what each version changed: [docs/SPEC.md](docs/SPEC.md) (in Polish).

</details>

## Related

Themes are shared with [B.LAIR_QT](https://github.com/Voyd0Molnar/Booruqt/): its
`theme.json` works as a CAIRN custom theme. Same family as
[HOARD](https://github.com/Voyd0Molnar/hoard) and
[TALLY](https://github.com/Voyd0Molnar/tally).

## Support

Cat name is Tail Touch.

[buymeacoffee.com/voyd0molnar](https://buymeacoffee.com/voyd0molnar)

## License

[MPL-2.0](LICENSE). Not affiliated with Valve; Steam and Proton are Valve's
trademarks. Game covers and artwork, those in the pictures above included, come
from Steam and belong to their owners.

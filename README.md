# Steam Library Cartographer

A map of what Steam keeps where on Linux: game files, Proton prefixes, shader
caches, workshop content and unfinished downloads, across every library, disk
and filesystem. It reads Steam's files and changes nothing.

It also finds leftovers: prefixes and caches of uninstalled games, data left
in the old library after a game moved, folders in `common/` that no manifest
claims, and second copies of a manifest that Steam no longer points to.

## Build

Needs Qt 6.10+ (Core, Widgets, Concurrent, Test), CMake and a C++20 compiler.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build
ctest --test-dir build
```

## Use

```
steam-cartographer                 # window
steam-cartographer --report        # text report
steam-cartographer --json          # JSON report
steam-cartographer --steam-root /path/to/Steam
```

Sizes are blocks in use. On Btrfs, XFS and ZFS, blocks shared between copies
(reflinks, snapshots) are counted in each copy.

Plans for prefix restore points, Proton info and game variants are in
[docs/SPEC.md](docs/SPEC.md).

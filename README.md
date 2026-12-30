# ViceMenu for Linux

The mod menu for GTA VI on Linux. This is a native Linux build of ViceMenu, the menu that comes with
[ViceHook](https://github.com/0x000NULL/vicehook) 0.38.0, as a plugin of ViceHook for Linux, which runs under PengVIn.

`ViceMenu.so` has every page of the Windows menu that ViceHook for Linux can back: player, weapons, vehicles,
spawning, the garage, teleports, time, weather, world, keys, hotkeys, profiles and 13 languages. It also runs Lua mods
with their menu pages, and installs, switches off and removes mods without leaving the game. The guide is in
[docs/vicemenu.md](docs/vicemenu.md).

## Requirements

- x86-64 Linux, with PengVIn and ViceHook for Linux 0.38.0 installed
- To build: CMake 3.21+, a C++20 compiler (GCC 12+ or Clang 16+), and Ninja or Make
- The [ViceLua for Linux](../ViceLua) source tree, which ViceMenu shares its Lua host with. By default the build
  looks for it at `../ViceLua`
- The ViceHook for Linux SDK. By default the build looks for it at `../ViceHook/dist/sdk`, where
  `cmake --install build --prefix dist` in ViceHook puts it
- Optional, at run time:
  - `curl`, for the Mods page's version check
  - `bsdtar` (libarchive), for zips ViceMenu's own reader can't read (ZIP64, other packing methods)
  - `wl-copy` (wl-clipboard) on Wayland, or `xclip` or `xsel` on X11, for the clipboard

## Building

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
cmake --install build --prefix dist
```

Pass `-DVICELUA_SOURCE=/path/to/ViceLua` or `-DVICEHOOK_SDK=/path/to/sdk` when either is somewhere else, and
`-DVICEMENU_TESTS=OFF` to skip the tests. `dist/plugins/` holds `ViceMenu.so`, an empty `scripts/` folder and a
`ViceMenu/` folder with this README, the licence and the guide.

## Installing

Copy the contents of `dist/plugins/` into the `plugins/` folder of ViceHook's package (for example
`.../game/mods/ViceHook/plugins/`). Start the game: a message says which key opens the menu, **F4** unless you changed
it. **Insert** reloads every plugin.

ViceLua can stay installed. With `ViceMenu.so` loaded it stands aside, and ViceMenu runs the Lua mods with their pages.

## What differs from Windows

- The plugin is `ViceMenu.so`, and its files (`ViceMenu.ini`, `ViceMenu.theme`, `scripts/`, saved props) sit beside
  it in `plugins/`.
- Rows that rest on ViceHook exports that are still stubs on Linux are hidden or say so: gravity, the story tools,
  the cash cheat, save backups and the update check. The garage keeps a vehicle's looks but not the parts only
  ViceHook's part catalogue can read. See ViceHook's `docs/STATUS.md`.
- The Mods page installs Lua mod zips and packages whose `asi/` folder holds `.so` plugins. It refuses a package with
  Windows plugins (`.asi`, `.dll`) or with game data, which ViceHook for Linux can't rebuild. Removed mods go to the
  desktop's trash.
- **Automatic** language follows `LANGUAGE`, `LC_ALL`, `LC_MESSAGES` or `LANG`.
- Without a clipboard tool, **Copy for bug report** saves `ViceMenu-report.txt` beside `ViceMenu.so` instead.
- The mouse has not been tried in game under PengVIn yet.

## Layout

| Path | What it holds |
| --- | --- |
| `src/menu/` | The menu: `menu.cpp` and its pages, the look and the exported entry |
| `src/model/` | Pure helpers the pages use, tested offline |
| `src/system/` | The Linux parts: programs, threads, folders, the trash, the clipboard, hashes, the zip inflater |
| `src/data/` | Tables made from the game's files |
| `lang/` | The translations, built into `ViceMenu.so` |
| `mods/time/` | The Lua mod built into the menu (Main > Time) |
| `tests/` | Offline tests, mirroring `src/` |
| `docs/` | The guide |

## Licence

MIT, like ViceHook itself: see [LICENSE](LICENSE). Lua and the native names have their own licences: see
[NOTICE.md](NOTICE.md).

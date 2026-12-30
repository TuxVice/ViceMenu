# ViceMenu guide

How to use ViceMenu for Linux. Each page works as on Windows, so the
[ViceMenu wiki](https://github.com/0x000NULL/vicehook/blob/main/docs/wiki/vicemenu.md) covers what every row does.
This guide covers the parts that are the same everywhere, and those that differ on Linux.

## Open it and move around

| Action | Keyboard | Controller |
| --- | --- | --- |
| Open or close | F4 | RB + d-pad right |
| Up and down | Num 8 and Num 2, or the arrow keys | D-pad |
| Change a value | Num 4 and Num 6, or the arrow keys | D-pad left and right |
| Select | Num 5 or Enter | A |
| Back | Num 0 or Backspace | B |
| Add a favourite | Num * or End | |
| Set a hotkey | Num / or Home | |

The number pad keys need NumLock on, and the menu shows a hint while it is off. ViceMenu reads NumLock from the
keyboards' lights in `/sys/class/leds` when it starts (without such a light it takes NumLock as on), then follows the
keys you press.

**Main > Keys** changes every key, sets hotkeys for any row, and sets ViceHook's own two keys: the console key and the
plugin reload key (**Insert** by default). Those two are kept in `ViceHook.ini`, in ViceHook's folder.

## Files

Everything ViceMenu keeps sits beside `ViceMenu.so`, in ViceHook's `plugins/` folder:

| File | What it holds |
| --- | --- |
| `ViceMenu.ini` | Settings, keys, hotkeys, favourites, saved places, the garage and profiles |
| `ViceMenu.theme` | The look, when you want one other than Misc's choices (optional) |
| `themes/` | More `.theme` files to pick from (optional) |
| `ViceMenu props/` | Prop sets saved by the prop editor |
| `scripts/<mod>/` | Lua mods, each with a `main.lua` |
| `ViceHook-mods/` | A record of each package installed from the Mods page |

ViceMenu writes `ViceMenu.ini` as you change things. A value it can't read is skipped, and the log says how many.

A few values last until the game closes, even across a plugin reload: whether you changed model, and your answer to
the model warning. They are kept in a small file in `$XDG_RUNTIME_DIR` (or `/tmp`) named after the game's process,
removed once that process has ended.

## Lua mods

ViceMenu runs every `scripts/<mod>/main.lua` beside it, with ViceHook's `vh` API (see ViceLua's
[lua-api.md](../../ViceLua/docs/lua-api.md)). A mod's pages show under **Main > Lua mods**, and `vh.settings` pages
under each mod. **Reload Lua mods** on that page starts them again. Saving a mod's file while the game runs reloads it
too.

ViceLua can stay installed: with ViceMenu loaded it stands aside, so no mod runs twice.

## The Mods page

**Main > Mods** lists every Lua mod and plugin with its own page: switch it off or on, see its version, its time per
frame and its last error, and remove it. A removed mod goes to the desktop's trash (`~/.local/share/Trash`), so you
can restore it from your file manager. A plugin switched off is renamed to `<name>.so.off`.

### Install from a zip

The page lists the newest 15 zips in your Downloads folder (as `xdg-user-dirs` names it) and beside `ViceMenu.so`.
ViceMenu installs:

- a Lua mod zip: every file under `scripts/<id>/`, with a `scripts/<id>/main.lua`
- a mod package: a `vicemod.json` on top (with an `id`, a `name` and a `version`), plugins in `asi/` and a Lua part
  in `scripts/<id>/`

On Linux the plugins in a package's `asi/` folder are `.so` files. ViceMenu refuses a package that has Windows
plugins (`.asi` or `.dll`) or game data (`data/`), since ViceHook for Linux can't rebuild the game's files. A plugin
an update replaces is backed up in `ViceHook-backup/`, and the plugins reload once it is in place.

ViceMenu reads most zips itself. For the rest (ZIP64, other packing methods) it runs `bsdtar` from libarchive, if it
is installed.

### Check for newer versions

For a Lua mod whose `manifest.ini` has a `repo = owner/name` line, **Check for a newer version** on its page (or
**Check for newer versions** for all of them) asks GitHub for the latest release, once per press, with the system's
`curl`. Nothing is sent otherwise.

## Language

**Misc > Language** picks one of 13 languages. **Automatic** follows the desktop's language, from the first of
`LANGUAGE`, `LC_ALL`, `LC_MESSAGES` and `LANG` that is set. A few texts that changed for Linux are shown in English
until they are translated again.

## About and bug reports

**Main > About** shows ViceHook's build, the game build, the native and pattern counts and the log's path.
**Copy for bug report** copies that text with your user name left out. It needs `wl-copy` (wl-clipboard) on Wayland,
or `xclip` or `xsel` on X11. Without one, it saves the text as `ViceMenu-report.txt` beside `ViceMenu.so`. Add
`ViceHook.log`, from ViceHook's folder, to any report.

## Not on Linux yet

These rest on ViceHook exports that are still stubs in ViceHook for Linux, so ViceMenu hides them or says why they
are missing:

- gravity (World)
- the story tools (Story)
- the cash cheat (Player)
- save backups and the hold on the game's saves while you are another model; ViceMenu asks before your first model
  change instead
- ViceHook's own update check
- vehicle parts only ViceHook's part catalogue can read, so the garage keeps a vehicle's looks but not those parts

The mouse (clicks, the wheel and the pointer) has not been tried in game under PengVIn yet.

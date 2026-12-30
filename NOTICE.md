# Third-party material

ViceMenu for Linux is MIT licensed ([LICENSE](LICENSE)). It is a port of the mod menu of
[ViceHook](https://github.com/0x000NULL/vicehook) 0.38.0 by Ethan Aldrich (MIT): most of its code is ViceHook's own,
adapted to Linux. `ViceMenu.so` also contains the material below, each under its own licence. Ship this file with
`LICENSE` wherever you ship the binary.

## ViceLua for Linux (MIT)

The Lua host, the settings and file helpers, the spawn and weapon tables and the native table come from
[ViceLua for Linux](../ViceLua), which is ViceHook's own code under the same MIT licence. They are compiled into
`ViceMenu.so` from ViceLua's source tree.

## GTA VI NativeDB (CC BY 4.0)

ViceLua's `src/game/natives.h` (the names and signatures Lua mods can call) is ViceHook's `menu/luanatives.h`,
unchanged. ViceHook made it with `tools/luanatives.py` from its `sdk/inc/natives.h`, which comes from the GTA VI
NativeDB of ScriptHook VI (`github.com/modpapi/scripthook-vi`, `nativedb/db/1794606036/native_table_full.json`),
licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Names, ids, argument types and confidence
come from that database. The licence covers only the rights its contributors hold in the database. It grants nothing
over GTA VI or other Rockstar Games / Take-Two material or trademarks.

## Lua 5.4.7 (MIT)

`ViceMenu.so` contains [Lua](https://www.lua.org) 5.4.7, from ViceLua's `third_party/lua/`, unchanged and compiled
as C++. Its licence is in ViceLua's [NOTICE.md](../ViceLua/NOTICE.md) and in `third_party/lua/` there:
Copyright (C) 1994-2024 Lua.org, PUC-Rio, under the MIT licence.

## Zip reader

`src/system/inflate.cpp` is the zlib inflate of ViceHook 0.38.0's `src/ttpf.cpp`, unchanged but for its namespace.
ViceHook credits that file to [Kerosene](https://github.com/ACDevkit/Kerosene/tree/v0.13.0-alpha/src) by ACDevkit.

## Game

ViceMenu contains no game code or assets. The tables in `src/data/` list names, hashes and positions that ViceHook's
tools read from the game's files (animation clips, interiors, scenarios, weather, map places, mission starts and
vehicle part slots), so the menu can offer them. GTA VI is a trademark of Take-Two Interactive. This project is not
affiliated with Rockstar Games, Take-Two, or the authors of PengVIn.

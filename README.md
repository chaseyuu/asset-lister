# Asset Lister

A FiveM client plugin (`.asi`) that lists the server-streamed files used by the local player:

- clothing and hair;
- props (hats, glasses, ears, watches, bracelets);
- tattoos, with their body zone;
- weapons, with attached components and their `_hi` / `+hi` files.

Each entry lists the file name, the collection and the path expected by blanco's
[texoverride](https://github.com/blancodagoat/texoverride). Output is plain text; there is no
window or overlay.

## Installation

Download `assetlister.asi` from [Releases](https://github.com/chaseyuu/asset-lister/releases) and
place it in:

```
%LOCALAPPDATA%\FiveM\FiveM.app\plugins\assetlister.asi
```

`plugins\assetlister\assetlister.ini` is created on first start. Not supported on servers with
pure mode enabled.

## Keys

| Key | Action |
|-----|--------|
| `F10` | Snapshot of clothing, hair, props and tattoos |
| `Ctrl+F10` | Rescan of the outfit location |

Weapons are logged automatically when taken in hand.

## Output

Files are written to `%LOCALAPPDATA%\FiveM\FiveM.app\plugins\assetlister\`, one set per session:

| File | Contents |
|------|----------|
| `Outfits\<date>-Outfits.txt` | `F10` snapshots, appended |
| `Weapons\<date>-Weapons.txt` | weapons taken in hand, with files and components |
| `Logs\<date>-Session.txt` | outfit, prop, tattoo and weapon changes |
| `Diagnostics\assetlister.log` | technical log |

Snapshot entry:

```
  Pants (lowr)           lowr_089_u.ydd
                           texture      lowr_diff_089_e_uni.ytd
                           collection   mp_f_freemode_01_mp_f_mypack1
                           texoverride  tex_overrides/mp_f_freemode_01_mp_f_mypack1/lowr_089_u.ydd
                                        tex_overrides/mp_f_freemode_01_mp_f_mypack1/lowr_diff_089_e_uni.ytd
```

Folder names inside a server's `stream/` directory are not sent to the client and cannot be
shown. texoverride resolves files by collection and file name only.

## Settings

`plugins\assetlister\assetlister.ini`. Switches accept `yes` or `no`.

```ini
[General]
Enabled = yes       ; no: installed but inactive

[Tracking]
Outfit = yes        ; clothing, hair, props and tattoos of the local player
Weapon = yes        ; the weapon in hand
BaseGame = yes      ; name base-game items as well

[Keys]
Snapshot = F10      ; F1-F24, A-Z, 0-9, Numpad0-9, Insert, Delete, Home, End,
Rescan = Ctrl+F10   ; PageUp, PageDown, Pause, ScrollLock, with Ctrl/Shift/Alt
```

## Implementation

- **Server files:** a hook on the function that registers streamed files, together with FiveM's
  raw streamer tables, maps each streaming index or hash to a file name, collection and resource.
- **Weapons and tattoos:** read with the patterns and offsets used by FiveM's weapon and
  decoration natives.
- **Clothing and props:** the layout is undocumented and located at runtime. A location is used
  only after slot order and model/texture pairing confirm it.
- **texoverride paths:** follow texoverride's folder rules. Files it does not load are marked
  "not replaceable".

## Safety and ban risk

Asset Lister is a modding tool. It is not a cheat or malware and provides no gameplay advantage.

The only modification to game code is a single inline hook of about five bytes on the function
that registers streamed files, plus MinHook's trampoline page. No game data is written.

All other access is read-only and limited to the local player: the clothing, props, tattoos and
weapon of the local ped. The server's file list is held in memory to resolve names and is never
written to disk. Other players are not read. No natives are called, nothing is drawn on screen
and no files are copied.

The risk is not zero:
- A code-integrity scan may flag the hook regardless of its purpose.
- FiveM's tolerance of game-module hooks is established practice, not a written guarantee.

Use only on servers that permit client plugins.

## Building

Requires Visual Studio Build Tools 2022 with "Desktop development with C++". Run `build.bat`.

## Credits

Thanks to **blanco** for [texoverride](https://github.com/blancodagoat/texoverride). Asset Lister
was built around it: its streaming hook, store lookups and folder rules are the base this tool
stands on.

## License

MIT, see [LICENSE](LICENSE). Includes code adapted from blanco's texoverride (MIT) and MinHook
(BSD-2-Clause); see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

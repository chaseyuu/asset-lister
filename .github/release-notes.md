A FiveM client plugin that lists the server-streamed files used by the local player, each with its path.

- **Clothing, hair and props.** All 12 component slots and 11 prop anchors. Each entry lists the model `.ydd`, the texture `.ytd` and the collection. Props with embedded textures are supported.
- **Tattoos.** Read from the ped decoration list used by FiveM's natives. Each entry lists the `.ytd` and its body zone.
- **Weapons.** The weapon in hand is logged to `Weapons\` automatically, with its model, attached components and `_hi` / `+hi` files.
- **Scope.** Reads the local ped only. Pointer traversal rejects other ped instances. The server's file list is held in memory to resolve names and is never written to disk.

### Installation
Place `assetlister.asi` in `%LOCALAPPDATA%\FiveM\FiveM.app\plugins\`. Settings are written to `plugins\assetlister\assetlister.ini` on first start. Not supported on servers with pure mode enabled. See [Safety and ban risk](https://github.com/chaseyuu/asset-lister#safety-and-ban-risk).

### Verification

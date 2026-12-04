# ReShade presets (`system/reshade-presets`)

A system mod, always on and required: ReLink's own ReShade FX presets, in the layout any mod's `reshade/` folder has
([ReShade presets](../../../docs/modding/reshade.md)). It has no code: the game's build embeds `reshade/` in the
program, and the game hands the files to the renderer from memory.

| Folder | Holds |
|---|---|
| `reshade/presets/` | one INI a preset: its name in the menu (`ReLinkName`), its place in the list (`ReLinkOrder`) |
| `reshade/shaders/` | the FX shaders and `ReLinkColor.fxh`, the helper that grades a native HDR scene in its SDR range |

A preset's id is `system/reshade-presets:<file name without .ini>`: the player's choice is saved by it, so a file keeps
its name. The Clarity looks come from the Cemu graphic packs' Breath of the Wild Clarity settings (CC0), adapted to this
game; the shaders are ReLink's (GPL-3.0-or-later).

## API and permissions

No code and no permission.

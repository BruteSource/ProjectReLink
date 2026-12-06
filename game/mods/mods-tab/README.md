# Mods tab (`system/mods-tab`)

ReLink's Mods tab as a system mod: the list of mods, each mod's page, the lines across mods, the cheats folders bring
and the permission prompt, from the loader (`relink/mods-host`), drawn with the mods' UI in the menu's Mods tab (the
slot `mods` of `system/menu`). docs/dev/reference/settings-declarations.md, The Mods tab system mod. The menu's search
leads here by the event `system/menu:goto` (the same page, The menu's search).

- `src/main.tsx`: the drawing (`relink/ui` and its kit); `src/view.ts`: the texts and rules it draws by (pure), its
  own words in the menu's language through `relink/i18n`'s `t`.
- `test/`: its tests, `ReLink.exe mod test game/mods/mods-tab` (also run by `cargo test -p modtool`).
- `types/`: the API's types, written by `ReLink.exe mod types` (not committed).

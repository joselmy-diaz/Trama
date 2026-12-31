# {{title}}

A Kintsugi project.

```sh
kintsugictl main.pz               # run the app
kintsugictl -d main.pz            # also show where each name comes from
kintsugictl tools/list_data.pz    # a terminal tool
```

| Path | What goes there |
|---|---|
| `main.pz` | Entry point: an app with a window |
| `project.pz` | Name and icon of the app in the menu (`!# name`, `!# icon`) and the files it needs installed (`!# files`); `!# connect` and `!# permission` shared by every `.pz` |
| `lib/` | Helper functions: `!# import "./lib/format.pz" in fmt` |
| `components/` | Trama components: `!# import "./components/cards.pz" in ui` |
{{module}}| `modules/` | Daemon modules (data shared between programs): `!# connect "./modules/notes.pz" in notes` |
| `data/` | JSON and text: `!# charget` (when compiling) or `fs.json` (when running) |
| `assets/` | Images: `<image src="assets/logo.svg"/>` |
| `tools/` | Terminal scripts |

Paths written in a `.pz` are relative to that file.

## Style and theme

Styles are written like Tailwind CSS, as attributes without a value:
`<row p-4 gap-2 bg-surface rounded-lg items-center>` (`p-4` is a padding of 16).
Colors are names of the theme (`primary`, `surface`, `muted`...), so the app
follows the theme of whoever uses it:

```sh
kintsugictl theme                        # your theme and the presets
kintsugictl theme set light              # open windows change at once
kintsugictl theme set primary "#ff8800"
```

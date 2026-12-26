# ATEX configuration

ATEX keeps its configuration in a single plain-text file:

```
$XDG_CONFIG_HOME/atex/atex.conf
```

`$XDG_CONFIG_HOME` defaults to `~/.config`, so the usual path is
`~/.config/atex/atex.conf`. An XDG variable is accepted only when it starts
with `/`; otherwise ATEX falls back to the directory under your home folder.

The file is optional: if it is missing, defaults are used silently. Settings
changed in the UI (More > Settings) are written atomically when the Settings
dialog closes.

## Format

- One `key=value` pair per line.
- Leading/trailing whitespace is trimmed; blank lines are ignored.
- `#` and `;` start comments.
- A value may be wrapped in single or double quotes; the quotes are stripped.
- Keys are case-insensitive and unknown keys are ignored.
- The file must be a regular file of at most 1 MiB (`ATX_CONFIG_LIMIT`);
  larger or non-regular files are rejected.
- Writes use a temporary file and atomic rename. The saved file begins with
  `# atex configuration` and lists keys in the order shown below.

## Keys

| Key | Type | Default | Range / accepted values | Notes |
| --- | --- | --- | --- | --- |
| `show_hidden` | boolean | `false` | `true`, `1`, `yes`, `on` / `false`, `0`, `no`, `off` | Show hidden files in the file view. |
| `sort` | enum | `name` | `name`, `size`, `type`, `modified` / `mtime` | Sort key. `modified` and `mtime` are equivalent. |
| `sort_descending` | boolean | `false` | boolean | Reverse sort order. Alias: `sort_desc`. |
| `view` | enum | `grid` | `details`, `list` / `compact`, `grid` / `icons` | Startup view. The aliases `compact` and `icons` map to `list` and `grid`. |
| `icon_size` | integer | `88` | 48–128, clamped | Grid icon size in pixels. Aliases: `small` (64), `medium` (88), `large` (112). |
| `density` | enum | `normal` | `compact` / `dense`, `normal` / `regular`, `comfortable` / `spacious` | Row density. |
| `sidebar_width` | integer | `214` | 160–400, clamped | Sidebar width in pixels. |
| `theme` | string | `system` | `system`, `black`, `black-blue`, `black-gold`, `black-rose`, `white`, `white-blue`, `white-gold`, `white-rose`, `light`, `dark`, `midnight`, `nord`, `forest`, `rose`, `custom` | Unknown values fall back to `system`. |
| `color_bg` … `color_field` | colour | empty | `#rrggbb` or `rrggbb` | 16 palette keys; see below. Invalid values are cleared. |
| `header_transparency` | integer | `0` | 0–80, clamped | Header bar transparency percentage; a trailing `%` is accepted. |
| `header_blur` | boolean | `false` | boolean | Ask the compositor to blur behind the header bars. |
| `sidebar_transparency` | integer | `0` | 0–80, clamped | Sidebar transparency percentage; a trailing `%` is accepted. |
| `sidebar_blur` | boolean | `false` | boolean | Ask the compositor to blur behind the sidebar. |
| `confirm_delete` | boolean | `true` | boolean | Ask before moving to Trash or deleting permanently from the UI. |
| `follow_symlinks` | boolean | `false` | boolean | Follow symlinks during copies (loop detection applies). |
| `durable_copies` | boolean | `false` | boolean | `fsync` copied files and destination directories. |
| `watch` | boolean | `true` | boolean | Use the on-demand inotify watch for UI refresh. |
| `thumbnails` | boolean | `false` | boolean | Parsed and saved only; thumbnails have no UI consumer in this release. |
| `terminal` | boolean | `false` | boolean | Show the embedded terminal panel when libvterm is available. Alias: `show_terminal`. |
| `editor` | string | `ask` | `ask` or an installed editor app id | Text-file open preference. `ask` shows the editor picker once when Lyra (`atlas-edit`) is installed and remembers the chosen id; any other value is an app id such as `atlas-edit`, `nano`, `vim` or `cosmic-edit`. ATEX discovers installed editors from desktop entries (TextEditor category) and PATH fallbacks; unknown or missing ids fall back to the system handler. Alias: `text_editor`. Legacy `lyra` maps to `atlas-edit`; legacy `system`/`default` and `lyra_suggest`/`suggest_lyra` map to `ask`. |
| `terminal_app` | string | `atlas` | `atlas`, `embedded`, or an installed terminal app id | Open in Terminal preference. `atlas` prefers `atlas-terminal` when installed, then the embedded panel (when built with libvterm), then any discovered terminal. `embedded` forces the panel; any other value selects a terminal id such as `atlas-terminal`, `kitty`, `xfce4-terminal` or `cosmic-term`. Installed terminals are discovered from desktop entries (TerminalEmulator category), PATH fallbacks and `$TERMINAL`; missing choices fall back gracefully. Alias: `open_terminal`. Legacy `system`/`default` map to `embedded`. |

Boolean keys accept the spellings listed above. Out-of-range numbers are
clamped to the nearest valid bound. Empty or malformed values fall back to the
default. `show_terminal` is read as an alias for `terminal`; `sort_desc` is
read as an alias for `sort_descending`; `text_editor` is read as an alias for
`editor`; `open_terminal` is read as an alias for `terminal_app`; legacy
`lyra`/`system` editor values and `lyra_suggest`/`suggest_lyra` are still
accepted. App ids are limited to letters, digits, `+`, `-`, `_`, `.` and
`@` (at most 63 characters); invalid ids are ignored.

### Saved key order

The UI writes keys in this order:

`show_hidden`, `sort`, `sort_descending`, `view`, `icon_size`, `density`,
`sidebar_width`, `theme`, the sixteen `color_*` keys, `header_transparency`,
`header_blur`, `sidebar_transparency`, `sidebar_blur`, `confirm_delete`,
`follow_symlinks`, `durable_copies`, `watch`, `thumbnails`, `terminal`,
`editor`, `terminal_app`.

### Palette keys

The sixteen colour keys, in order:

| Key | Settings label |
| --- | --- |
| `color_bg` | Window background |
| `color_surface` | Content background |
| `color_sidebar` | Sidebar background |
| `color_header` | Header / toolbar |
| `color_text` | Text |
| `color_accent` | Accent / selection |
| `color_selection_text` | Selection text |
| `color_border` | Borders |
| `color_hover` | Hover / highlight |
| `color_selection` | Selected item |
| `color_text_dim` | Secondary text |
| `color_menu` | Menus / popups |
| `color_tab` | Tab / title tab |
| `color_status` | Status bar |
| `color_scrollbar` | Scrollbar |
| `color_field` | Field / button |

Colours also apply to dialogs and the ATEX file picker. Values are normalised
to lowercase `#rrggbb`; an unparsable value clears that key.

## Theme presets

The Theme tab offers System (follows the GTK theme), fourteen built-in palettes
(including the eight ATLAS Black/White family presets) and Custom. Selecting a preset writes its full 16-colour palette into the
`color_*` keys; `theme=system` clears the custom colours. For `theme=custom`,
any missing colour is filled from the Light preset. Unknown theme names fall
back to `system`.

Values below are listed in palette-key order:
`bg`, `surface`, `sidebar`, `header`, `text`, `accent`, `selection_text`,
`border`, `hover`, `selection`, `text_dim`, `menu`, `tab`, `status`,
`scrollbar`, `field`.

| Preset | `bg` | `surface` | `sidebar` | `header` | `text` | `accent` | `selection_text` | `border` | `hover` | `selection` | `text_dim` | `menu` | `tab` | `status` | `scrollbar` | `field` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Black | `#050505` | `#0d0d0d` | `#0a0a0a` | `#141414` | `#f5f5f5` | `#ffffff` | `#050505` | `#2a2a2a` | `#1c1c1c` | `#ffffff` | `#8c8c8c` | `#141414` | `#0d0d0d` | `#141414` | `#6a6a6a` | `#141414` |
| Black · Blue | `#050505` | `#0d0d0d` | `#0a0a0a` | `#141414` | `#f5f5f5` | `#60a5fa` | `#050505` | `#2a2a2a` | `#1c2430` | `#60a5fa` | `#8c8c8c` | `#141414` | `#0d0d0d` | `#141414` | `#6a6a6a` | `#141414` |
| Black · Gold | `#050505` | `#0d0d0d` | `#0a0a0a` | `#141414` | `#f5f5f5` | `#fbbf24` | `#050505` | `#2a2a2a` | `#262014` | `#fbbf24` | `#8c8c8c` | `#141414` | `#0d0d0d` | `#141414` | `#6a6a6a` | `#141414` |
| Black · Rose | `#050505` | `#0d0d0d` | `#0a0a0a` | `#141414` | `#f5f5f5` | `#f472b6` | `#050505` | `#2a2a2a` | `#281c24` | `#f472b6` | `#8c8c8c` | `#141414` | `#0d0d0d` | `#141414` | `#6a6a6a` | `#141414` |
| White | `#f0f0f0` | `#ffffff` | `#f7f7f7` | `#ffffff` | `#101010` | `#101010` | `#ffffff` | `#d4d4d4` | `#e8e8e8` | `#101010` | `#6a6a6a` | `#ffffff` | `#ffffff` | `#f0f0f0` | `#9a9a9a` | `#ffffff` |
| White · Blue | `#f0f0f0` | `#ffffff` | `#f7f7f7` | `#ffffff` | `#101010` | `#2563eb` | `#ffffff` | `#d4d4d4` | `#e3ecfb` | `#2563eb` | `#6a6a6a` | `#ffffff` | `#ffffff` | `#f0f0f0` | `#9a9a9a` | `#ffffff` |
| White · Gold | `#f0f0f0` | `#ffffff` | `#f7f7f7` | `#ffffff` | `#101010` | `#b45309` | `#ffffff` | `#d4d4d4` | `#f5eee1` | `#b45309` | `#6a6a6a` | `#ffffff` | `#ffffff` | `#f0f0f0` | `#9a9a9a` | `#ffffff` |
| White · Rose | `#f0f0f0` | `#ffffff` | `#f7f7f7` | `#ffffff` | `#101010` | `#db2777` | `#ffffff` | `#d4d4d4` | `#f9e5ee` | `#db2777` | `#6a6a6a` | `#ffffff` | `#ffffff` | `#f0f0f0` | `#9a9a9a` | `#ffffff` |
| Light | `#eef1f5` | `#ffffff` | `#e2e7ee` | `#e6eaf0` | `#1b2230` | `#2563eb` | `#ffffff` | `#c4ccd8` | `#dbe5f5` | `#2563eb` | `#5c6677` | `#ffffff` | `#ffffff` | `#e6eaf0` | `#9aa6b8` | `#ffffff` |
| Dark | `#20242c` | `#2a2f39` | `#191c22` | `#232831` | `#e8ebf2` | `#4c8dff` | `#ffffff` | `#3c4350` | `#343b47` | `#4c8dff` | `#a9b1c3` | `#2a2f39` | `#2a2f39` | `#232831` | `#7b8496` | `#2a2f39` |
| Midnight | `#0f172a` | `#172136` | `#0c1324` | `#121c30` | `#dbe6ff` | `#38bdf8` | `#04121e` | `#263551` | `#22304d` | `#38bdf8` | `#93a6c9` | `#172136` | `#172136` | `#121c30` | `#64769a` | `#172136` |
| Nord | `#2e3440` | `#3b4252` | `#272c36` | `#2b303b` | `#eceff4` | `#88c0d0` | `#1e2430` | `#4c566a` | `#434c5e` | `#88c0d0` | `#a7b1c4` | `#3b4252` | `#3b4252` | `#2b303b` | `#7f8a9e` | `#3b4252` |
| Forest | `#1d2a22` | `#24362b` | `#16221b` | `#1a2820` | `#e6f2e9` | `#4ade80` | `#0a1f12` | `#355443` | `#2d4738` | `#4ade80` | `#9fb8a8` | `#24362b` | `#24362b` | `#1a2820` | `#6b8475` | `#24362b` |
| Rose | `#f7edf1` | `#fff8fa` | `#efe1e7` | `#f2e5ea` | `#3a2430` | `#d9467a` | `#ffffff` | `#d9bfc9` | `#f6dfe7` | `#d9467a` | `#7a5c68` | `#fff8fa` | `#fff8fa` | `#f2e5ea` | `#b69aa8` | `#fff8fa` |

The eight ATLAS presets keep their canvas, border and text colours identical
inside each Black/White family; the accent variants only change `accent`,
`selection` and `hover` (selection, hover glow and focus details), never the
window, content or primary text colour.

Panel glass controls (`header_transparency`, `header_blur`,
`sidebar_transparency`, `sidebar_blur`) are separate from the palette and
affect only the title/tab bar, address/name bar, command bar and sidebar. The
file view, preview, terminal, status bar, menus and dialogs stay solid. See
[UI](UI.md#settings-and-themes).

## Data files

All user data lives under `$XDG_DATA_HOME/atex/` (default
`~/.local/share/atex/`). The files are tab-separated, written atomically, and
limited in size:

| File | Contents | Read limit | Enforced maximum |
| --- | --- | --- | --- |
| `sidebar.tsv` | Sidebar arrangement, category placement and hidden sidebar entries. | 256 KiB | 512 entries |
| `pins.tsv` | Quick access pinned folders (defaults added on first run: Desktop, Downloads, Documents, Pictures, Music, Videos when present). | 256 KiB | 256 pins |
| `favorites.tsv` | Favorites list (Add to Favorites). | 256 KiB | 64 entries |
| `recent.tsv` | Recently opened files, newest first, updated when ATEX opens a file. | 256 KiB | 16 entries |
| `descriptions.tsv` | Item descriptions, up to 160 characters each; follow UI renames, moves and deletes. | 4 MiB | 160 characters per description |

Missing or malformed data files are skipped rather than failing startup; More
> Reset Sidebar restores the default sidebar arrangement, and the Favorites and
Recent context menus can remove entries or clear Recent.

## Cache and status

`<cache>/atex/status.json` is written atomically (best effort) by the CLI and
while the UI runs. The cache directory is chosen in this order:

1. `$ATLAS_CACHE_DIR`
2. `$XDG_CACHE_HOME` (only when absolute)
3. `~/.cache`

The status file is described in [Diagnostics](DIAGNOSTICS.md) and
[CONTRACT.md](CONTRACT.md).

## Environment variables

| Variable | Used for |
| --- | --- |
| `HOME` | Base for default config/data/state/cache directories; must be absolute, otherwise the password database home is used. |
| `XDG_CONFIG_HOME` | Config directory (`atex/atex.conf`), if absolute. |
| `XDG_DATA_HOME` | Data directory (`atex/*.tsv`), if absolute. |
| `XDG_STATE_HOME` | State directory, resolved for the core; defaults to `~/.local/state`. |
| `XDG_CACHE_HOME` | Cache directory, if absolute. |
| `XDG_RUNTIME_DIR` | gvfs mount discovery (`$XDG_RUNTIME_DIR/gvfs`) in the sidebar. |
| `ATLAS_CACHE_DIR` | Highest-priority cache directory; also used for the default atfind index location. |
| `ATFIND_INDEX`, `ATLAS_FIND_INDEX` | Override the atfind index path used by recursive search. |
| `DISPLAY`, `WAYLAND_DISPLAY` | GTK display selection for `atex-ui`. |
| `DBUS_SESSION_BUS_ADDRESS` | Session bus used by the optional XDG portal backend. |
| `SHELL` | Shell started by the embedded terminal (fallback `/bin/sh`). |

## Example

```ini
# atex configuration
show_hidden=false
sort=name
sort_descending=false
view=grid
icon_size=88
density=normal
sidebar_width=214
theme=custom
color_bg=#14171c
color_surface=#1b1f26
color_sidebar=#111419
color_header=#171b21
color_text=#e6e9ef
color_accent=#4c8dff
color_selection_text=#ffffff
color_border=#2d333d
color_hover=#252c37
color_selection=#4c8dff
color_text_dim=#98a2b3
color_menu=#1b1f26
color_tab=#1b1f26
color_status=#171b21
color_scrollbar=#5b6475
color_field=#1b1f26
header_transparency=45
header_blur=true
sidebar_transparency=30
sidebar_blur=true
confirm_delete=true
follow_symlinks=false
durable_copies=false
watch=true
thumbnails=false
terminal=false
```

`theme=system` clears the custom colours; `theme=custom` keeps them and fills
any missing keys from the Light preset.

Config errors never crash ATEX; invalid keys or values fall back to defaults
and the UI shows a warning if saving fails when Settings closes.

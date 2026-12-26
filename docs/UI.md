# ATEX desktop UI

`atex-ui` is the optional GTK3 + Cairo desktop file manager built directly on
the headless ATEX core. It is a single process with no daemon, background
service, polling loop or network access.

```sh
atex-ui [PATH]            # open a folder (default: home)
atex-ui --debug [PATH]    # also log runtime events to stderr
atex-ui --portal          # run the XDG portal file chooser backend
```

The main window opens at 1160×740 and its title is `<name> - ATEX` (the home
folder is shown as `Home - ATEX`). See [Diagnostics](DIAGNOSTICS.md) for the
`--debug` log and the constellation status file.

## Window layout

From top to bottom:

1. **Tab bar / header** — a window tab showing the current folder with a close
   button (`Close window`) and tooltip `Edit location (Ctrl+L)`, plus a New
   window button. Tabs and the title bar use the header glass styling described
   below; individual tabs stay solid.
2. **Navigation row** — Back, Forward, Up and Refresh icon buttons, the rounded
   breadcrumb address bar, and the search entry.
3. **Command bar** — New, Cut, Copy, Paste, Rename, Delete, Empty Trash when
   inside Trash, Extract, Sort, View, Filter, a Hidden toggle, the Terminal
   toggle, More, and the Details button.
4. **Content area** — the sidebar on the left, the virtualised Cairo file view
   in the middle, and an optional preview panel on the right.
5. **Embedded terminal panel** (optional) — slides up below the content area.
6. **Status bar** — loading/search spinner, item or selection summary,
   constellation indicator, and a dim secondary label on the right.

Only the title/tab bar, the navigation/address bar, the command bar and the
sidebar take the optional glass effect. The file view, preview, terminal,
status bar, menus and dialogs always stay solid.

## Navigation

- **Back / Forward / Up** walk the bounded folder history, parent folders, and
  the places sidebar. Tooltips show the shortcuts `Alt+Left`, `Alt+Right` and
  `Alt+Up`; Refresh shows `F5`.
- **Breadcrumb address bar** — click a blank part of the bar or press `Ctrl+L`
  to turn it into a path entry. The entry offers directory suggestions beneath
  it: `Tab` completes, `Up`/`Down` select a suggestion and `Enter` opens it.
  Submitting a typed path navigates directly. The small edit button has tooltip
  `Edit location (Ctrl+L)`.
- **Search box** — placeholder `Search <folder>` (for example `Search Home`);
  its tooltip explains that typing filters the current folder and `Enter` runs
  a recursive search. See [Search](SEARCH.md).
- **Folder picker navigation** — the same breadcrumb/entry pattern is used in
  the ATEX file picker; see [File picker and portal](PICKER.md).
- **Open as Administrator** — available from the sidebar, item/empty-space
  context menus and More. It launches a new ATEX window for a directory through
  `pkexec` using explicit argument vectors (never a shell string).

## Toolbar and command bar

The command bar buttons and menus:

| Control | Action |
| --- | --- |
| New | New folder (`Ctrl+Shift+N`) or New file (`Ctrl+Alt+N`). |
| Cut / Copy / Paste | File clipboard operations (`Ctrl+X`, `Ctrl+C`, `Ctrl+V`). |
| Rename | Inline rename of the selected item (`F2`). |
| Delete | Move to Trash (`Delete`); permanent delete is in the item menu (`Shift+Delete`). |
| Empty Trash | Shown only while viewing Trash: permanently deletes everything under `Trash/files` and removes the matching `Trash/info/*.trashinfo` records after confirmation (default No). |
| Extract | Enabled when a supported archive is selected: Extract Here, `Extract to "<stem>/"`, Extract to… |
| Sort | Name, Date modified, Type, Size. Choosing a new key sorts ascending; clicking the active key toggles descending. |
| View | Details, List, Grid. |
| Filter | Show hidden files, Clear filter. |
| Hidden toggle | Toggles hidden files; same state as Filter > Show hidden files. |
| Terminal toggle | Shows or hides the embedded terminal; tooltip `Show/hide embedded terminal (Ctrl+Shift+T)`. |
| More | Edit location, Refresh, Reset Sidebar, New window, Open as Administrator, Properties, Show terminal panel (check item, disabled without libvterm), Settings, About ATEX. |
| Details button | Switches to Details view; tooltip `Details view`. |

Menu buttons that open submenus (such as New and Extract) expand on hover after
a short 240 ms delay. The hover timer exists only while the pointer is over the
button — there are no idle timers.

Searching does not replace the toolbar: while a folder is shown, the search
entry sits at the end of the navigation row.

## File view

The file view is a custom virtualised Cairo widget available in three modes:

- **Grid** (default) — large icons sized by the `icon_size` setting (48–128 px,
  default 88), with an optional short description under each name.
- **List** — a compact single-column list.
- **Details** — Explorer-style columns: Name, Date modified, Type and Size
  (column widths 138, 120, 92 px). Column headers can be clicked to sort.

Shared behavior:

- **Sizes** are shown adaptively in B, KB, MB, GB, TB and PB using 1024
  thresholds. Selection totals and Properties show exact byte counts as well.
- **Sorting** is natural, numeric-aware, case-insensitive with a raw-byte
  tie-break, and directories-first. Sort keys are Name, Date modified, Type and
  Size; the sort order and direction persist in the config.
- **Type labels** come from the file kind and extension (for example
  `File folder`, `Image`, `Archive`, `File` when unknown); Type is also shown in
  Properties.
- **Icons** use the colourful Adwaita icon theme so folders stay blue regardless
  of the desktop theme, with built-in Cairo fallback glyphs when an icon is
  missing. Dedicated folder icons are assigned by exact name (case-insensitive):

  | Folder names (and aliases) | Icon |
  | --- | --- |
  | Desktop | `user-desktop` |
  | Documents, Document | `folder-documents` |
  | Downloads, Download | `folder-download` |
  | Music | `folder-music` |
  | Pictures, Picture, Photos | `folder-pictures` |
  | Videos, Video, Movies | `folder-videos` |
  | Projects, Project | `folder-projects` |
  | Public | `folder-publicshare` |
  | Templates, Template | `folder-templates` |
  | Home | `user-home` |
  | Trash, .Trash | `user-trash` |
  | Bookmarks | `user-bookmarks` |

  Sidebar rows, section headers, tabs and the window title use colourful
  Adwaita theme icons where available, falling back to the matching
  `-symbolic` variants. Other folders keep the standard folder icon.

- **Selection and activation** — click selects, `Ctrl+click` toggles,
  `Shift+click` extends a range, clicking empty space clears the selection,
  double-click or `Enter` activates, and `Shift+arrow` extends the selection.
  Right-clicking an item selects it if it was not already selected.
- **Drag and drop** — drag any selection onto a folder tile/row, a folder
  favorite in Quick access, empty space in the file view (the current folder),
  or a sidebar folder (including Trash) to copy or move it there. Drops inside
  ATEX move by default; hold `Ctrl` while dropping to copy. Drags from other
  applications (`text/uri-list` or plain-text paths) copy by default. Dropping
  onto Trash uses the freedesktop trash so the item gets a `.trashinfo`
  record; dropping onto another application offers `text/uri-list` and plain
  paths. Moving a folder into itself or a subfolder and no-op moves inside the
  destination are skipped, and the view highlights the active drop target with
  `Drop to copy here` or `Move here`.
- **Inline rename** — `F2` edits the selected name in place; `Enter` or moving
  focus away commits and `Esc` cancels. Renames that would collide fail rather
  than overwrite, and an invalid name reports `Invalid file name.`.
- **Type-ahead** — typing selects the next matching name in the current folder.
  Matching is case-insensitive, cycles from the current item and wraps; the
  buffer resets after 800 ms.
- **Mouse** — the wheel scrolls three rows; in Grid, `Up`/`Down` move by a row
  and `Left`/`Right` by one item.
- **Quick access / Home view** — Home (the Main Menu entry) is a fixed Grid
  view that ignores layout changes; see Quick access below.

## Sidebar

The sidebar is grouped by category:

- **Main Menu** — Home plus XDG user folders and GTK bookmarks.
- **This PC** — root, local mounts, Trash, and Home. Home in This PC opens the
  full home folder listing rather than the fixed Quick access view.
- **External storage**, **Other devices** and **Network** — gvfs mounts when
  present. Local-device gvfs backends (`mtp`, `gphoto2`, `afc`, `ipod`,
  `kindle`, `android`, `cdda`, `burn`, `computer`) go to Other devices; remote
  backends (`sftp`, `smb`, `dav`, `ftp`, `afp`, `nfs`, `network`, `webdav`,
  `google-drive`, `owncloud`, `nextcloud`, `gdrive`, `onedrive`, `dropbox`,
  `box`, `sharepoint`, and unknown backends) go to Network. Empty categories
  show `No external devices`, `No devices` or `No network locations`.

Trash is opened as its `files/` subdirectory when present so the items appear
directly; while viewing it the command bar shows an **Empty Trash** button that
permanently removes every trashed item and its metadata after confirmation. Unmounted local partitions with a local filesystem are discovered
from udev metadata without polling and listed in place. They show the tooltip
`Unmounted <dev> (<fstype>) — click to mount`; clicking (or choosing
`Mount <device>` from their context menu) mounts them through
`udisksctl`/`pkexec` with an argument vector. `Copy Mount Path` copies the
intended mount point.

Sidebar interactions:

- The active row follows the folder currently shown.
- Rows can be dragged to reorder them. Dropping between rows or onto a category
  header moves the entry into that category. Dropping files or folders dragged
  from the file view (or from another application) onto a sidebar folder row
  copies or moves them into that folder; dropping onto the Trash row moves them
  to Trash.
- Context menu for a normal entry: Open, Copy Path, Pin/Unpin from Quick
  access (home subfolders), Open as Administrator (folders other than Trash),
  Add/Remove Favorites, Add/Edit Description…, Remove Description, Remove from
  Sidebar.
- **Persistence** — the arrangement and hidden entries are stored in
  `$XDG_DATA_HOME/atex/sidebar.tsv` (read limit 256 KiB, at most 512 entries).
  More > Reset Sidebar restores the default layout.

## Quick access (Home)

Selecting Home in **Main Menu** opens the Quick access view, always in Grid
mode:

- **Pinned tiles** — a horizontal section of pinned folders with the
  description as a subtitle (when set) and a rose-tinted pin chip underneath
  it (under the name when no description is set). Defaults are Desktop,
  Downloads, Documents, Pictures, Music and Videos, added on first run when
  those folders exist. Clicking a tile's pin chip unpins it; right-click a
  home folder or a sidebar entry for `Pin/Unpin from Quick access`. Pins live
  in `$XDG_DATA_HOME/atex/pins.tsv` (limit 256 KiB, at most 256 pins).
- **Favorites** — a collapsible section listing files and folders marked with
  Add to Favorites from any item context menu. Stored in
  `$XDG_DATA_HOME/atex/favorites.tsv` (limit 256 KiB, at most 64 entries).
- **Recent** — a collapsible section listing files opened in ATEX, with name,
  modified time and location. Stored in
  `$XDG_DATA_HOME/atex/recent.tsv` (limit 256 KiB, at most 16 entries), updated
  whenever ATEX successfully opens a file (double-click, Open, Open With, or
  accepting the Lyra suggestion).

Both Favorites and Recent collapse via their header chevrons. Double-click
opens an entry. Their context menus offer Open, Copy Path, Add/Edit
Description…, Remove Description, and Remove from Favorites or Remove from
Recent / Clear Recent.

**Descriptions** are optional short notes for any item, edited from item,
sidebar and Favorites/Recent context menus. Names are limited to 160 characters
and stored in `$XDG_DATA_HOME/atex/descriptions.tsv` (limit 4 MiB). Descriptions
follow renames, moves and deletes performed in the UI. Remove Description is
only enabled when a description exists.

## Context menus

**Empty space in the file view:** View submenu (disabled on Home/Quick access),
Sort by (Name, Date modified, Type, Size), New (Folder, File), Paste, Select
All, Copy Folder Path, Open in Terminal, Open as Administrator, Show Hidden
Files (check item), Refresh, Properties.

**Item:** Open, Open With… (non-directories; records the file in Recent on
success), Extract submenu for supported archives, Open as Administrator
(directories), Cut, Copy, Rename, Copy Path, Pin/Unpin from Quick access (home
subfolders), Add/Remove Favorites, Add/Edit Description…, Remove Description
(enabled only when one exists), Properties, Delete (Trash), Delete Permanently.

The Extract submenu appears only when the selected file is a supported archive
and contains Extract Here, `Extract to "<stem>/"` and Extract to…. The default
target name is the archive name with a recognised suffix removed (`.tar.gz`,
`.tar.bz2`, `.tar.xz`, `.tgz`, `.tbz2`, `.txz`, `.zip`, `.tar`,
case-insensitive), or `<name> extracted` if nothing matches.

**Opening text files:** double-clicking, pressing Enter or choosing Open on a
regular text-like file (determined by its content type) opens the first-open
editor picker when `editor=ask` (the default) and Lyra (`atlas-edit`) is
installed. The dialog lists every available text editor discovered on the
system, with Lyra selected by default, plus **Open** and **Cancel**. Choosing
**Open** remembers the selected app id in `editor` so future text files open
directly in it; **Cancel** leaves the setting unchanged. Change or reset the
choice any time under Settings > Layout > Default applications > Text files,
which lists **Ask once (suggest Lyra)** followed by every discovered editor
(terminal editors are marked `(in terminal)` and are launched inside the
chosen terminal). If the configured editor is missing, ATEX reports it in the
status bar and falls back to the system handler. Images still open in the
built-in preview and other files are unaffected.

**Open in Terminal** uses the configured terminal. With `terminal_app=atlas`
(the default), ATLAS Terminal is preferred when installed and launched in the
current folder as `atlas-terminal -d <folder>`; failing that ATEX opens the
embedded terminal panel when libvterm is available, and otherwise uses any
discovered terminal emulator (`$TERMINAL`, desktop TerminalEmulator entries
and PATH fallbacks). If the configured app is missing or fails to spawn, ATEX
falls back to the embedded panel and then another discovered terminal; if none
is available the status bar reports `No terminal emulator found`. Settings >
Layout > Default applications > Open in Terminal lists every discovered
terminal plus **Embedded terminal panel** when available.

## Image preview

Pressing `Enter` on an image file (recognised by its extension) opens a preview
panel on the right side of the file view:

- The panel is 360 px wide and slides in with a fade animation. Images are
  decoded asynchronously, fitted to the panel (requested at 340×270, decoded up
  to a 900×900 box), and fade in when ready. Files over 64 MiB are refused with
  `Image is too large to preview`; decoding failures show
  `Cannot preview image…`.
- Hovering the image reveals a **Fullscreen** button; double-clicking the image
  also opens the fullscreen view. The panel header shows the file's basename,
  a close button with tooltip `Close preview (Esc)`, and the full path as a
  tooltip over the panel.
- Under a separator, metadata rows show: Name, Type, Format, Dimensions
  (`W × H (X.X MP)` or `Unknown`), Colour (`RGBA`, `RGB`, `Grayscale + alpha`
  or `Grayscale`, followed by an N-bit depth where N is channels×8), Size
  (human-readable plus exact bytes), Modified and Accessed times
  (`%Y-%m-%d %H:%M:%S`), and Location (the containing folder).
- `Esc` closes the preview first, before stopping an active search.

The **fullscreen image view** is an in-app window titled `ATEX Image Preview`.
It decodes asynchronously for the screen size, exits with `Esc`, `q`, `Q`,
`F11` or its `Exit fullscreen (Esc)` button, and does not take over the
desktop or use a compositor overlay.

## Properties

The Properties dialog (More > Properties, empty-space menu, item menu) is titled
`Properties — <name>`, 500 px wide, with a Close button. Values are selectable
and wrap. It shows Name, Location, Type, Size (human-readable plus exact
`N,NNN bytes` for files, `—` for folders), Size on disk (allocated blocks × 512
bytes, `—` for folders), Contents (`N item(s)` for folders), Modified,
Permissions (9-character `rwx` string) and Full path.

## Open With

For a non-directory, **Open With…** opens a 440×400 dialog titled `Open With`
with Cancel and Open buttons (Open is the default). It detects the file's
content type (sniffing extensionless files too) and lists all available
applications in a single chooser list instead of only the default handler. A
successful open records the file in Recent; failures show
`Cannot open <name>: <reason>`.

## Settings and themes

More > Settings opens a non-modal dialog titled `ATEX Settings` (600×620) with
Close, three tabs and a live preview. Changes apply immediately; settings are
saved when the dialog closes, and a save failure shows a warning.

### Theme tab

- **Theme preset** — System (follows the GTK theme); the ATLAS Black and White
  families (Black, Black · Blue, Black · Gold, Black · Rose, White, White ·
  Blue, White · Gold, White · Rose); Light, Dark, Midnight, Nord, Forest, Rose;
  or Custom. The ATLAS presets keep pure black or white canvases and change
  only the accent colour (selection, hover glow, focus details).
- **Sixteen colour pickers** — Window background, Content background, Sidebar
  background, Header / toolbar, Text, Accent / selection, Selection text,
  Borders, Hover / highlight, Selected item, Secondary text, Menus / popups,
  Tab / title tab, Status bar, Scrollbar, and Field / button. These colours
  also apply to dialogs. Picking any colour switches to custom mode; the hint
  reads `Pick any color to start a custom palette. Every part of ATEX follows
  these colors.`
- **Panel glass** — Header transparency and Sidebar transparency (0–80% in
  5% steps, showing the percentage), Header blur and Sidebar blur
  (`Blur behind ... (compositor)`), plus Reset to system theme.
- **How glass works** — transparency and blur affect only the title/tab bar,
  the address/name bar, the command bar and the sidebar; the file view,
  preview, terminal, status bar, menus and dialogs remain solid. On a
  compositing window manager the window background becomes transparent and
  those panels become translucent, while the content paints its own opaque
  background; when the compositor supports
  `_KDE_NET_WM_BLUR_BEHIND_REGION` the area behind the enabled panels is
  blurred. Without a compositor ATEX falls back to opaque panels.
- **Preset palettes** — each preset is a complete 16-colour set. The values are
  listed in [Configuration](CONFIGURATION.md#theme-presets). `theme=system`
  clears the custom colours and `theme=custom` fills any missing colour from
  the Light preset.

### Layout tab

- Grid icon size (48–128 px, step 4, default 88; tooltip notes that Home uses
  fixed tiles).
- Row density: Compact, Normal or Comfortable.
- Sidebar width (160–400 px, step 4, default 214).
- Default view: Details, List or Grid.
- Show hidden files in folders.
- Show embedded terminal panel (`Ctrl+Shift+T`); disabled with tooltip
  `Built without libvterm — terminal panel unavailable` in builds without
  libvterm.
- Reset layout defaults.

### Folder icons tab

Lists the dedicated folder names and aliases from the table above and explains
that matching names use colourful theme icons in the file view, sidebar, tabs
and Quick access (falling back to symbolic variants, then to Cairo glyphs).

## File operations

- **New folder / New file** create items in the current folder. New folder
  (`Ctrl+Shift+N`) creates and selects an item for naming; New file
  (`Ctrl+Alt+N`) creates an empty regular file and fails if the name exists.
- **Cut / Copy** place the selected paths on the clipboard as newline-separated
  text and record them as the internal operation source. **Paste** runs an
  asynchronous preflight before touching the destination.
- **Conflict dialog** — titled `File conflict`. When preflight information is
  available it shows:
  - `Preflight found N conflicting item(s) in the destination.`
  - `Copying|Moving N item(s): N file(s), N folder(s), <need>.`
  - `Free space: <available>[ (not enough)]`
  - `Unavailable sources: N missing, N unreadable.` when applicable
  - `Destination: <path>`
  - `Choose how to continue.`

  Buttons are Cancel, Skip, Keep both (default), Replace and, for copies only,
  Merge. Without preflight data it shows
  `The destination already contains an item with this name.` The chosen policy
  maps to `fail`, `skip`, `replace`, `keep-both` and `merge` in the core.
- **Drag and drop** — drops reuse the same asynchronous preflight, conflict
  dialog and status messages as Paste. External drops always copy; internal
  drops move unless `Ctrl` is held. The drop target is the folder under the
  pointer (folder tile/row, folder favorite, sidebar folder) or the current
  folder for empty space; Trash drops use the trash operation instead of a raw
  move.
- **Empty Trash** — the command bar button appears only inside Trash. It counts
  `Trash/files`, asks `Permanently delete N item(s) from Trash? This cannot be
  undone.` when `confirm_delete=true` (dialog `Empty Trash`, default No),
  deletes each entry permanently, removes the matching
  `Trash/info/<name>.trashinfo` files (plus orphaned metadata), reloads, and
  reports `Emptied N item(s) from Trash` or the first error.
- **Delete** — with `confirm_delete=true`, moving to Trash asks
  `Move N item(s) to Trash?` (dialog `Move to Trash`, default Yes) and
  permanent deletion asks `Permanently delete N item(s)? This cannot be
  undone.` (dialog `Delete Permanently`, default No). When deleting several
  items, ATEX continues past failures and shows the first error afterwards.
- **Admin actions** use safe argument vectors, never shell interpolation.
  Mounting uses `udisksctl`/`pkexec`; Open as Administrator starts a new
  `atex-ui` window for the folder via `pkexec`.

## Archive extraction

ATEX extracts archives in process using zlib; no external `unzip`/`tar` is
required. Supported formats are detected by content, not just extension:

- ZIP (signatures `PK\x03\x04`, `PK\x05\x06`, `PK\x07\x08`);
- gzip-compressed tar (`.tar.gz`/`.tgz`);
- plain tar (validated header checksum).

Choosing an Extract action runs the extraction on a worker; when files already
exist in the destination, the `Extract Archive` dialog asks
`Some files already exist in the destination. Replace them?` (Yes/No, default
No) and retries with overwrite only when confirmed. Entry paths are validated:
absolute paths, `..` components and symlink escapes are rejected, and malformed
or unsupported archives fail with a clear error. When the destination is the
current folder or below it, the view reloads; success is reported in the status
bar as `Extraction complete`.

`Extract to…` opens ATEX's own chooser titled `Extract to Folder` with a
`_Select` button, then extracts into the chosen folder.

## Status bar and progress

- A spinner appears while a folder loads or a search runs (tooltip
  `Loading folder`). Its timer stops as soon as the work finishes.
- The left summary shows `N items`, `N of M items`, `N selected (<size>)`,
  `Loading folder…` or the search status. While a search is running it shows
  `Searching for “q”…`; when complete, `N match(es) for “q”   atfind|scan`
  with `(truncated)` when the UI limit is reached.
- The constellation indicator shows `atfind: index` or `atfind: scan` with a
  tooltip describing whether recursive search uses the atfind index or scans
  directly.
- A dim label sits at the far right.

## Responsiveness and light animations

- Folder scans run on a short-lived worker thread; names and `d_type` appear
  first, and size/modified/type metadata is filled on a background worker
  (parallel `fstatat` slices for large folders) and applied only if the view is
  still showing the same scan. Stale results from earlier navigation or
  refresh are discarded by a generation token.
- Drawing never opens directories or calls `stat`; selection totals come from
  cached listing metadata. Image preview and fullscreen decoding run
  asynchronously.
- Animations are lightweight and stop their timers when finished: hover
  highlight fade, view content fade, loading spinner, CSS button/sidebar
  transitions, preview slide-in and the terminal panel slide (140 ms).
- Directory changes use an on-demand inotify watch (`watch=true`); if watching
  is unavailable the UI reports it in the status area and falls back to manual
  or focus refresh without polling. Closing the window stops the watch and
  leaves nothing running.
- **Thumbnails** are off by default (`thumbnails=false`). The config key is
  parsed and saved but has no effect in this release; Grid draws icons, not
  image thumbnails.

## Limits

| Limit | Value |
| --- | --- |
| UI icon size | 48–128 px (default 88) |
| UI sidebar width | 160–400 px |
| Header/sidebar transparency | 0–80% each |
| UI recursive search | depth 32, 500 results |
| Preview file size | 64 MiB |
| Preview decode box | 900×900 (panel request 340×270) |
| Description length | 160 characters |
| Favorites | 64 entries |
| Recent | 16 entries |
| Pins | 256 entries |
| Sidebar entries | 512 |
| TSV data file read limit | 256 KiB (descriptions 4 MiB) |
| Config file read limit | 1 MiB |

## Troubleshooting

- **Panels look opaque** — your window manager is not compositing or does
  not support blur; transparency only applies to the header bars and sidebar
  and falls back to opaque without a compositor.
- **"Terminal support unavailable (built without libvterm)"** — rebuild with
  libvterm development files installed (`make ui`). The terminal controls are
  disabled and "Open in Terminal" falls back to external emulators. See
  [Terminal](TERMINAL.md).
- **"No terminal emulator found"** — no `atlas-terminal`, no libvterm and
  none of the known external terminals were found; install one.
- **"Image is too large to preview"** — the file exceeds the 64 MiB preview
  limit.
- **"Cannot preview image…"** — the image could not be decoded (corrupt or
  unsupported format).
- **Recursive search scans instead of using atfind** — no atfind index was
  found or atfind returned an error/no results; see [Search](SEARCH.md).
- **Settings did not persist** — check the warning shown on close and that
  `$XDG_CONFIG_HOME/atex/` is writable.
- **Watch unavailable** — inotify is unavailable or refused; refresh manually
  with `F5` or navigation. ATEX does not poll.

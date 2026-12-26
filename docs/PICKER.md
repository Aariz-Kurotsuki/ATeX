# File picker and XDG portal

ATEX ships its own file/folder chooser. It is used internally by
`Extract to…` and by the optional XDG desktop portal backend so applications
can use the ATEX picker for Open File and Save File requests.

The chooser and portal are part of `atex-ui` (GTK3) and are built by `make ui`;
they are not part of the headless `atex` binary.

## The ATEX chooser

The chooser is a modal 920×620 dialog styled with the same ATEX theme and
palette as the main window. Its GTK style classes are `atex-dialog` and
`atex-chooser`; its window manager class is `atex-chooser`, and under Wayland
its application id is `atex-chooser` so tiling window managers can float the
picker while keeping the main file manager tiled.

### Layout

- **Navigation row** — Back, Forward, Up and Refresh buttons plus an editable
  path entry. Placeholder: `Type a file or folder path`; tooltip: `Type a path;
  use Tab to complete, Enter to confirm`. While typing, a lightweight
  suggestion popover lists matching folders and files under the entry
  (folders first; Folder mode suggests folders only; hidden entries appear
  when the prefix starts with `.` or Show hidden files is enabled). Use
  `Up`/`Down` to highlight a suggestion, `Tab` to complete it, or click it.
  Pressing `Enter` with a directory navigates to it; with a file in Open File
  mode it confirms that file; in Save mode it opens the parent folder, fills
  the Name entry and confirms. In Folder mode a file path shows
  `Please choose a folder`.
- **Places sidebar** — the ATEX places list (Home, XDG folders, bookmarks,
  root, mounts) with Trash, unmounted mounts and non-directories excluded.
- **File list** — the same `AtxFileView` as the main window, shown in Details
  mode, using the configured sort, hidden-file setting, icon size and density.
  Scans run asynchronously on a worker thread while the dialog stays
  responsive (GTK nested main loop); loading shows `Loading folder…`.
- **Save Name field** — in Save mode a `Name:` entry appears with placeholder
  `File name` and is pre-filled with the suggested name.
- **Footer** — a status/summary label, the Cancel button (`_Cancel`) and the
  accept button (`_Select` by default, or the label supplied by the caller).

### Modes and options

| Mode | Accepts | Default button |
| --- | --- | --- |
| Open File (`ATX_CHOOSER_FILE`) | Selected non-directory. Multiple selection only when `multiple` is enabled. | `_Select` / `_Cancel` |
| Select Folder (`ATX_CHOOSER_FOLDER`) | One selected directory, or the current folder when nothing is selected. | `_Select` / `_Cancel` |
| Save (`ATX_CHOOSER_SAVE`) | A valid file name in the current folder. | `_Select` / `_Cancel` |

Chooser options: `parent`, `dirs`, `cfg`, `title`, `initial_path`, `mode`,
`accept_label`, `suggested_name` and `multiple`. The initial path is resolved
as absolute, relative or `~`-based. In Open File mode a file initial path opens
its parent and selects it; in Save mode it fills the name field. `multiple` is
honoured only in Open File mode. Only one chooser can be active at a time.

### Behavior and status text

- `Ctrl+L` focuses and selects the path entry. `/` pressed while the path entry
  is not focused fills the entry with `/` and focuses it.
- Folders activate on double-click or `Enter`. In Open File mode, activating a
  file accepts the selection; in Save mode activating a file puts its name in
  the Name entry and accepts immediately.
- Pressing `Enter` in the Name entry accepts when the accept button is
  sensitive; Save name validation rejects empty or whitespace-only names,
  `.`, `..`, and names containing `/`.
- Footer while loading: `Loading folder…`. Path errors: `Invalid path`,
  `Path not found`, `Cannot open this folder`, `Not an accessible folder`,
  `No accessible folder`.
- **Save mode** footer: `Save in <folder>  ·  N item(s)`.
- **Folder mode** footer: `Folder: <name>` when a folder is selected,
  `Please choose a folder` when a file is selected, `Please choose one folder`
  when several items are selected, otherwise `N item(s)` (accepting chooses the
  current folder).
- **Open File mode** footer: `File: <name>` for one file, `N files selected`
  when multiple selection is enabled, `Select one file` when several are
  selected without multiple mode, `Folder: <name>` for a selected folder, or
  `N item(s)` when nothing is selected.

## Portal backend

`atex-ui --portal` serves the XDG desktop portal as a GTK application:

- D-Bus name: `org.freedesktop.impl.portal.desktop.atex`
- Object path: `/org/freedesktop/portal/desktop`
- Interface: `org.freedesktop.impl.portal.FileChooser`
- Methods: `OpenFile` and `SaveFile`
  (inputs: request handle `o`, `app_id` `s`, `parent_window` `s`, `title` `s`,
  `options` `a{sv}`; outputs: `response` `u`, `results` `a{sv}`)
- Each request dynamically registers `org.freedesktop.impl.portal.Request`
  with a `Close` method at the request handle path. `Close` cancels the active
  chooser.

### Request handling

- Options read: `accept_label`, `current_name`, `multiple`, `directory`, and
  `current_folder` (NUL-terminated bytes).
- `SaveFile` uses Save mode; `OpenFile` uses Folder mode when `directory` is
  true, otherwise Open File mode. `multiple` is passed through only for Open
  File mode.
- On success the response is `0` with a `uris` (`as`) array of `file://` URIs.
  When cancelled or rejected the response is `1` with empty results.
- If a request arrives while a chooser is already active, it is rejected and
  answered with response `1` (canceled). The debug log records
  `portal: request rejected, chooser already active`.
- Each request reloads `atex.conf` (falling back to defaults on error) and
  re-installs the theme, so changes made in the main ATEX window are picked up
  without restarting the portal process.
- `--portal` runs a standalone GTK main loop owning the bus name
  (`DO_NOT_QUEUE`). It exits with status 1 if the bus name cannot be owned or
  startup fails. When there is no session bus the debug log records
  `portal: no session bus`. The portal can also be attached alongside the main
  explorer; attaching returns success only when the name is owned.

### Installation

`make install-ui` (and `make install-all`) installs:

- `atex-ui` into `$(BINDIR)`;
- `atex-ui.desktop` into `$(DATADIR)/applications`;
- hicolor icons (16 to 512 px) into `$(DATADIR)/icons/hicolor`;
- `atex.portal` into `$(PORTALDIR)/xdg-desktop-portal/portals`, declaring
  `DBusName=org.freedesktop.impl.portal.desktop.atex` and the
  `org.freedesktop.impl.portal.FileChooser` interface;
- a D-Bus activation file
  `$(DBUSSERVICEDIR)/org.freedesktop.impl.portal.desktop.atex.service` with
  `Exec=@BINDIR@/atex-ui --portal` substituted for the install prefix.

The defaults are `DATADIR=$(PREFIX)/share` with `PREFIX=/usr/local`, and
`DESTDIR` is supported for packaged installs.

To make ATEX the file chooser used by portal-aware applications, select it for
`org.freedesktop.impl.portal.FileChooser` in
`xdg-desktop-portal/portals.conf`:

```ini
[preferred]
org.freedesktop.impl.portal.FileChooser=atex
```

Depending on your distribution, this file may live under
`/usr/share/xdg-desktop-portal/` or in a per-user location such as
`~/.config/xdg-desktop-portal/`; consult your distribution's
xdg-desktop-portal packaging. No ATEX daemon needs to be started manually when
the D-Bus service file is installed — the session bus activates it on demand.
The standalone portal process exits if its D-Bus name is lost.

## Troubleshooting

- **Portal pickers don't show ATEX** — confirm `atex.portal` and the D-Bus
  service file are installed under the directories xdg-desktop-portal and the
  session bus read, and that `portals.conf` selects `atex` for
  `org.freedesktop.impl.portal.FileChooser`. Re-login or restart
  xdg-desktop-portal after changing `portals.conf`.
- **Enable diagnostics** — launch with `atex-ui --debug --portal` or check the
  user journal for the D-Bus-activated process; the debug log records each
  request, its result, `Request.Close`, and bus-name events.
- **A request returns canceled immediately** — another chooser was already
  active (only one ATEX chooser can be open at a time), or the active chooser
  was closed through `Request.Close`.
- **"No session bus"** — the portal needs a D-Bus session bus in the user
  environment; it cannot run without one.
- **Save button stays disabled** — the name is empty, `.`, `..`, contains `/`,
  or the current path is not a folder.

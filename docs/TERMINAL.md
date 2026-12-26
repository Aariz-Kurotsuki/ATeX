# Embedded terminal

ATEX can show a terminal panel inside the main window. It is off by default
(`terminal=false`) and requires a build with libvterm (`make ui` with libvterm
development files installed). The panel uses a solid themed surface and never
uses the header glass effect.

## Showing and hiding

Toggle the panel from any of:

- the Terminal toggle button in the command bar (tooltip
  `Show/hide embedded terminal (Ctrl+Shift+T)`);
- More > Show terminal panel (a check item, disabled without libvterm);
- Settings > Layout > Show embedded terminal panel;
- `Ctrl+Shift+T`.

The current `terminal` setting persists to `atex.conf`. If `terminal=true` in
the config at startup and libvterm is available, the panel opens; in builds
without libvterm the config is reset to `false`. The panel slides up when
shown and slides down when hidden with a 140 ms animation, keeps a minimum
height of 230 px, and collapses to leave no reserved space when closed.

The shell is spawned lazily when the panel is first shown, and it starts in the
folder currently open (falling back to the home folder). Hiding the panel,
closing the window or quitting sends `SIGHUP` to the shell's process group and
reaps it asynchronously — no shell is left behind. Hiding and showing again
spawns a fresh shell in the folder shown at that time.

The panel header contains the `Terminal` label, a dim label showing the shell's
starting directory, a **Restart** button (tooltip `Restart shell`) and a
**Hide** button (tooltip `Hide terminal`).

## Shell startup

The panel uses `forkpty` and launches:

- `$SHELL`, or `/bin/sh` when `SHELL` is unset or empty;
- as a login shell (argument 0 is `-<basename>`);
- in the current folder, or the home folder if that directory is not
  available;
- with `TERM=xterm-256color`, `COLORTERM=truecolor` and `TERM_PROGRAM=atex`;
- with `$HOME/.local/bin` prepended to `PATH` (if not already first);
- with `LINES` and `COLUMNS` removed so the emulator dimensions are used;
- after closing file descriptors 3 through 1024;
- falling back to `/bin/sh` if executing the requested shell fails.

If the spawn fails, the status bar reports `Could not start terminal`.

## Terminal behavior

- 256 lines of scrollback, Monospace 10 by default, a 16-colour palette plus
  truecolour, alternate screen support and reflow on resize.
- When the shell exits, the panel remains and shows `Terminal exited`,
  `Terminal exited (N)` for a non-zero exit status, or `Terminal stopped`
  when it was terminated by the panel. Press `Enter` or `Space`, or use
  Restart, to start a new shell in the same folder.
- If the panel is hidden while the shell is running, the process group is
  terminated and the message is `Terminal stopped` if it is seen.

### Keys and mouse

| Input | Action |
| --- | --- |
| Typing | Sent to the shell (or application running in it). |
| `Ctrl+Shift+C` | Copy the current selection. |
| `Ctrl+Shift+V` | Paste from the clipboard. |
| `Shift+PageUp` / `Shift+PageDown` | Scroll the scrollback by one page. |
| `Shift+Home` / `Shift+End` | Scroll to the top / bottom of the scrollback. |
| Mouse wheel | Scroll three lines; if the application enabled mouse reporting, wheel events are sent to it instead. |
| Drag | Select text. |
| Double-click | Select a word. |
| Right-click | Menu: Copy, Paste, Clear Scrollback, Restart Shell. |

`Ctrl+Shift+T` is handled by the main window to toggle the panel. When the
terminal has focus, input is routed to it before the main window's file-view
shortcuts, so unmodified keys (including `Ctrl+C`, `Ctrl+D`, `Tab`, arrows and
Delete) and paste reach the shell instead of the file view.

## Builds without libvterm

Without libvterm development files, `make ui` still builds `atex-ui` with stub
terminal functions. In that build:

- the command bar Terminal toggle and More > Show terminal panel are disabled;
- Settings > Layout disables the checkbox with tooltip
  `Built without libvterm — terminal panel unavailable`;
- the context menu's **Open in Terminal** uses the terminal selected in
  Settings > Layout > Default applications > Open in Terminal (`terminal_app`),
  which lists every discovered terminal emulator. The default `atlas` first
  tries `atlas-terminal` (ATLAS Terminal), launched in the current folder as
  `atlas-terminal -d <folder>`. If it is not installed, or the configured app
  is missing, ATEX falls back to any discovered terminal (desktop
  TerminalEmulator entries, PATH fallbacks and `$TERMINAL`). Each is launched
  in the current folder with an argument vector (no shell string). If none is
  found the status bar says `No terminal emulator found`; launch failures
  report `Cannot open <terminal>: …`.
- If the terminal is somehow requested, the panel reports
  `Terminal support unavailable (built without libvterm)`.

With libvterm available, **Open in Terminal** still prefers `atlas-terminal`
when it is installed, and otherwise opens the embedded panel in the current
folder instead of an external emulator. If `atlas-terminal` cannot be spawned,
ATEX falls through to the embedded panel and then the external fallbacks.

## No polling or daemons

The terminal has no independent process or timer. It is a child of the UI
process, read through the GTK main loop, and is terminated when the panel is
hidden or the window closes. Nothing runs when the panel is not shown.

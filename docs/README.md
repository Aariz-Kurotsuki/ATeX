# ATEX documentation

This directory is the reference documentation for ATEX — the ATLAS file
manager. Start with the [README](../README.md) for the project overview and
build instructions, then follow the topic you need.

## Guides

| Guide | What it covers |
| --- | --- |
| [Desktop UI](UI.md) | Window layout, navigation, sidebar, Quick access, views, preview, command bar, context menus, settings and themes, header glass, extraction, administrator windows, file operations and conflicts, limits and troubleshooting. |
| [Keybindings](KEYBINDINGS.md) | Every keyboard and mouse shortcut for the main window, file view, image preview, terminal and file picker. |
| [Configuration](CONFIGURATION.md) | Configuration file format, every key with defaults and ranges, aliases, theme presets and palette keys, data files and environment variables. |
| [Embedded terminal](TERMINAL.md) | Terminal panel layout, shell startup, scrolling and selection, copy/paste, restart and exit behavior, and builds without libvterm. |
| [Search](SEARCH.md) | Instant folder filter, recursive search, atfind index integration, match syntax, bounds, CLI options and JSON output. |
| [File picker and portal](PICKER.md) | ATEX's own file/folder/save chooser, the XDG desktop portal backend, installation and troubleshooting. |
| [Diagnostics](DIAGNOSTICS.md) | `--debug` logging, the constellation status file and indicator, `--caps`, and common failure messages. |

## Related documents

| Document | What it covers |
| --- | --- |
| [Status / JSON contract](CONTRACT.md) | ATLAS family contract v1: `status.json` fields, CLI JSON shapes and atfind resolution. |
| [Benchmarks](BENCHMARKS.md) | Measurements and method for scans, copies, deletes and preflight. |

## Docs conventions

- `$XDG_CONFIG_HOME` defaults to `~/.config`, `$XDG_DATA_HOME` to
  `~/.local/share`, and `$XDG_CACHE_HOME` to `~/.cache`. ATEX accepts an XDG
  variable only when it is an absolute path and otherwise falls back to the
  default under your home directory.
- Paths shown as `$XDG_.../atex/...` are created on demand; ATEX never writes
  outside its own config, data and cache files.
- UI diagnostics are opt-in: nothing is logged unless `atex-ui` is started with
  `--debug`. See [Diagnostics](DIAGNOSTICS.md).

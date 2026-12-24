# ATEX status / JSON contract

ATEX follows the ATLAS family contract v1 (`~/Projects/atlas-family/CONTRACT.md`).
No daemon, socket, or broker is involved.

## Status file

`<cache>/atex/status.json`

`cache` = `$ATLAS_CACHE_DIR`, else `$XDG_CACHE_HOME`, else `~/.cache`.
The file is written atomically (temp + rename, best effort) by
`atex --status` / `atex --json` and by the future GTK UI while running.
Failure to write never fails ATEX.

## Common fields

| Field | Value |
| --- | --- |
| `node` | `"atex"` |
| `contract` | `1` |
| `version` | ATEX version string |
| `present` | `true` |

## ATEX fields

| Field | Meaning |
| --- | --- |
| `pid` | Process id that published the status |
| `updated` | Unix epoch seconds of the update |
| `cwd` | Current directory (or directory reported by the UI); no file contents |
| `atfind_present` | Whether a valid atfind index file currently exists |
| `atfind_index` | Resolved atfind index path (only when `atfind_present` is true) |

`atex --status` prints the same fields in plain `key: value` form; `atex --json`
prints the exact JSON serialization used for `status.json`.

## atfind index resolution

Search consumes the atfind index when it exists at:

1. `$ATFIND_INDEX`
2. `$ATLAS_FIND_INDEX` (legacy)
3. `<cache>/atfind/index.bin` with the same cache resolution above

If the index or the `atfind` executable is unavailable, or atfind fails before
producing results, search falls back to a bounded, cancellable direct scan.
ATEX never builds, refreshes, or requires another node's index.

## Rules

- Any node missing or corrupt = treat as absent and keep working.
- Add fields freely; bump `contract` only for breaking changes.
- Never publish sensitive file contents or directory listings.
- Never poll or hard-depend on another node.

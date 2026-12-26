# ATEX keybindings

Shortcuts for the main `atex-ui` window, file view, image preview, embedded
terminal and ATEX file picker. Letter shortcuts are listed as their key; on
most keyboards use the unshifted letter with the stated modifiers.

## Main window

| Key | Action |
| --- | --- |
| `Ctrl+L` | Edit the current location in the address bar. Clicking a blank part of the breadcrumb bar does the same. |
| `Ctrl+F` | Focus the search box. |
| `Ctrl+R` or `F5` | Refresh the current folder. |
| `Ctrl+Shift+N` | New folder. |
| `Ctrl+Alt+N` | New file. |
| `F2` | Rename the selected item inline. |
| `Ctrl+Shift+T` | Show or hide the embedded terminal panel (`Ctrl+Alt+T` is not used). |
| `Alt+Left` | Go back in history. |
| `Alt+Right` | Go forward in history. |
| `Alt+Up` | Go to the parent folder. |
| `Esc` | Close the image preview if open; otherwise stop an active search and return to the folder. |

While inline rename is active, the rename entry receives keys first: `Enter`
commits, `Esc` cancels and other global shortcuts do not fire.

### Clipboard and selection

| Key | Action |
| --- | --- |
| `Ctrl+A` | Select all items in the file view (ignored while the search or location entry has focus). |
| `Ctrl+C` or `Insert` | Copy selected items. |
| `Ctrl+X` | Cut selected items. |
| `Ctrl+V` or `Shift+Insert` | Paste into the current folder. |
| `Delete` | Move selected items to Trash (confirmation depends on `confirm_delete`). |
| `Shift+Delete` | Permanently delete selected items. |

`Backspace` is left to the focused widget / parent navigation and is not bound
as Up. `Alt` is passed through to the focused widget.

### Address bar and search entry

| Key | Action |
| --- | --- |
| `Ctrl+L` | Switch the breadcrumb bar to path editing. |
| `Tab` | In the location suggestions, complete the highlighted suggestion. |
| `Up` / `Down` | Move through location suggestions. |
| `Enter` | Open the typed path or highlighted suggestion. |
| `Enter` (search entry) | Run a recursive search from the current folder. |
| `Esc` (search entry) | Stop the search and restore the folder listing. |
| Type in search entry | Filter the current folder immediately. |

### Command bar

Menu buttons (New, Extract and similar) expand their submenus on hover after a
240 ms delay. The hover timer runs only while the pointer is over the button.

## File view

| Key / mouse | Action |
| --- | --- |
| Arrow keys | Move the cursor. Grid: `Left`/`Right` move by one item, `Up`/`Down` by one row; List/Details: `Up`/`Down` move by one row (`Left`/`Right` move by one item in Grid only). |
| `Home` / `End` | First / last item. |
| `PageUp` / `PageDown` | Move by one page (visible rows × columns). |
| `Shift` + arrow | Extend the selection. |
| `Ctrl+A` | Select all. |
| `F2` | Inline rename of the selected item. `Enter` or focus-out commits, `Esc` cancels. |
| Typing text | Type-ahead: case-insensitive, starts from the current item and wraps; the buffer resets after 800 ms. |
| `Enter` | Activate: open a folder, open a file, or preview an image. |
| Double-click | Activate (same as `Enter`). |
| Right-click | Open the item context menu; selects the item first if it was unselected. |
| `Ctrl+click` | Toggle the item in the selection. |
| `Shift+click` | Select a range from the anchor. |
| Click empty space | Clear the selection (empty-space context menu on right-click). |
| Mouse wheel | Scroll three rows. |
| Drag | Drag selected items onto a folder tile/row, folder favorite, empty space (current folder) or a sidebar folder: moves by default, copies with `Ctrl` held; drags from other apps copy. Dropping onto the Trash sidebar row moves items to Trash. |
| Click column header | Sort by that column in Details view. |

Clicking a column header for the active sort key toggles ascending/descending;
clicking a different key sorts ascending.

## Sidebar

| Key / mouse | Action |
| --- | --- |
| Click / `Enter` | Open the place. An unmounted partition mounts on click. |
| Drag row | Reorder entries, or drop on another category header/section to move it there. Dropping file paths (from ATEX or another app) onto a folder row copies/moves them into that folder; onto Trash moves them to Trash. |
| Right-click | Open the sidebar context menu (Open, Copy Path, Pin/Unpin from Quick access, Open as Administrator, Add/Remove Favorites, description actions, Remove from Sidebar). |

## Quick access / Home

| Key / mouse | Action |
| --- | --- |
| Click tile pin button | Unpin the folder. |
| Double-click | Open a pinned, favorite or recent entry. |
| Click section chevron | Collapse or expand Favorites or Recent. |
| Right-click Favorites/Recent entry | Open, Copy Path, description actions, Remove from Favorites / Remove from Recent; Recent entries also offer Clear Recent. |

## Image preview and fullscreen

| Key / mouse | Action |
| --- | --- |
| `Enter` on image in file view | Open the right-side preview. |
| Hover image | Reveal the Fullscreen button. |
| Double-click image | Open fullscreen. |
| `Esc` | Close the preview (takes priority over stopping a search). |
| `Esc`, `q`, `Q`, `F11` | Exit the fullscreen `ATEX Image Preview` window. |
| Fullscreen Exit button | Exit fullscreen (`Exit fullscreen (Esc)`). |

## Embedded terminal

The terminal panel is only available in builds with libvterm. See
[Terminal](TERMINAL.md) for the full behavior.

| Key / mouse | Action |
| --- | --- |
| `Ctrl+Shift+C` | Copy the terminal selection. |
| `Ctrl+Shift+V` | Paste into the terminal. |
| `Shift+PageUp` / `Shift+PageDown` | Scroll the scrollback by a page. |
| `Shift+Home` / `Shift+End` | Scroll to the top / bottom of the scrollback. |
| Mouse wheel | Scroll three lines, or send to the application when mouse reporting is active. |
| Right-click | Menu: Copy, Paste, Clear Scrollback, Restart Shell. |
| Double-click word | Select the word. |
| Drag | Select text. |
| `Enter` / `Space` after the shell exits | Restart the shell. |

Unmodified keys are sent to the running shell (and `Ctrl+Shift+T` toggles the
panel). The header Restart and Hide buttons have tooltips `Restart shell` and
`Hide terminal`.

## File picker / chooser

The ATEX chooser is used by `Extract to…` and by the XDG portal backend. See
[File picker and portal](PICKER.md).

| Key / mouse | Action |
| --- | --- |
| `Ctrl+L` | Focus and select the path entry. |
| `/` (when the path entry is not focused) | Put `/` into the path entry and focus it. |
| `Enter` in path entry | Navigate to the typed folder, confirm a typed file (Open/Save modes), or accept the highlighted suggestion. |
| `Tab` in path entry | Complete the highlighted or first path suggestion. |
| `Up` / `Down` in path entry | Move the suggestion highlight while the suggestion popover is open. |
| `Enter` in name entry (Save mode) | Accept, if the name is valid and the button is sensitive. |
| `Enter` on selection | Accept a selected file (Open/Save modes) or navigate folders. |
| Double-click folder | Navigate into it. |
| Double-click file (Open mode) | Accept that file. |
| Double-click file (Save mode) | Put the file name into the Name entry and accept. |
| `Esc` | Hide the suggestion popover, or cancel the dialog. |
| `Ctrl+click` / `Shift+click` | Multiple selection when the mode allows it (Open File with `multiple`). |

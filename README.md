# How Big Is That Folder

A [Windhawk](https://windhawk.net/) mod that shows folder sizes in Windows File Explorer and sorts folders by size together with files.

## Features

- Folder sizes in the **Size** column of Details view
- Sorting by size mixes files and folders, so the biggest items are easy to find
- Fast lookups through [Everything](https://www.voidtools.com/), with manual calculation as a fallback
- A status bar label showing which method is in use
- No popup when hovering over that status bar line

## Requirements

- 64-bit Windows
- Windhawk 1.6 or newer
- Everything (optional but recommended; the Lite version won't work)

## Installation

1. Install Windhawk.
2. In Windhawk, choose **Create a New Mod**.
3. Replace the template with the contents of `how-big-is-that-folder.wh.cpp`.
4. Click **Compile Mod**.
5. Restart File Explorer and switch to **Details** view.

## Setting up Everything

1. Install [Everything](https://www.voidtools.com/downloads/).
2. Under **Tools > Options > Indexes**, check **Index file size** and **Index folder size**.
3. Under **Tools > Options > General**, turn on **Start Everything on system startup** and **Everything Service**.

To hide the tray icon, go to **Tools > Options > UI**, keep **Run in background** checked and uncheck **Show tray icon**.

## Settings

| Method | Behavior |
|---|---|
| Auto (default) | Uses Everything, and calculates manually if it gives no answer |
| Everything | Uses only Everything |
| Manual | Adds up every file itself. No extra software, but can be slow |

## Status bar label

| Label | Meaning |
|---|---|
| Everything (auto) | Auto mode, using Everything |
| Manual (auto) | Auto mode, calculating manually |
| Everything + Manual (auto) | Some folders needed the manual fallback |
| Everything | Everything selected |
| Everything (not running) | Everything selected, but it's closed |
| Manual | Manual selected |

If the status bar is hidden, turn it on under **Folder Options > View > Show status bar**.

## Troubleshooting

- **Sizes are blank:** check that Everything is running and folder size indexing is on, then press F5.
- **Explorer is slow or freezes:** sizes are probably being calculated manually. Check Everything, or select the Everything method.
- **Network or removable drives are slow or blank:** add them to Everything's indexes.

## Known limitations

- The status bar label only works with English Windows.
- 32-bit programs and Everything's own windows don't show folder sizes.
- Manual mode doesn't follow links or junctions inside a folder.
- Folders with an unknown size sort as 0.
- The mod relies on internal Windows functions, so a Windows update could break it.

## Credits

Based on [Better file sizes in Explorer details](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/explorer-details-better-file-sizes.wh.cpp) by [m417z](https://github.com/m417z). This is a modified version.

Folder size lookups use [Everything](https://www.voidtools.com/) by voidtools.

## License

[GNU General Public License v3.0](https://www.gnu.org/licenses/gpl-3.0.html)

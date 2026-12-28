# QuinZip

**A dark, compact archive manager for Windows, built for programmers.**

QuinZip is an independent fork of [7-Zip 26.06](https://github.com/ip7z/7zip/tree/26.06). The archive formats and compression engine are 7-Zip's, unchanged. The classic Win32 file manager has been replaced with a native WinUI 3 app written in C++/WinRT.

![Syntax-highlighted preview of a Python file](DOC/screenshots/text-preview.png)

## What's different from 7-Zip

### Interface
- Dark, compact WinUI 3 design with tabs, breadcrumbs and a Quick access sidebar
- Optional comfortable row spacing and resizable columns
- Progress, password, overwrite and test-result dialogs inside the app
- A separate Settings window
- Mouse Back and Forward buttons

### Previews
- Read text and source code straight from an archive, with syntax highlighting, line numbers and search (**F3**)
- Docked preview pane (**Alt+P**) for text, images and PDF pages, with a draggable divider
- Pane state and width are remembered between sessions

### Code-friendly file icons
Matching icons for Lua, Python, JavaScript, TypeScript, C++, Rust and other source and config files. They can be switched off independently of the Windows icons.

![Appearance settings with code file icons](DOC/screenshots/settings.png)

### Everyday workflow
- Browse encrypted file names and archives nested inside archives
- Drag a box to select several items, then drag them into File Explorer to extract or copy just those
- Queue several operations and cancel or remove them
- A destination pane for choosing where to extract (**F9**)
- File Explorer opens the destination after extraction
- Right-click commands in Explorer to extract, test or create ZIP and 7z archives

Archive editing, checksums, split and combine, links, alternate data streams and the benchmark carry over from 7-Zip. Browsing split-volume archives is not supported; testing and extracting them from the first volume is.

## Build

There are no prebuilt downloads yet. You need:

- Windows x64
- Visual Studio 2022 or Build Tools with **Desktop development with C++** (MSVC v143), MSBuild and a recent Windows SDK
- Internet access for the first build, which fetches NuGet packages and Scintilla/SciTE

```powershell
git clone https://github.com/919design/quinzip.git
cd quinzip
.\build.cmd
.\build\QuinZip\QuinZip.exe
```

`build.cmd` builds the engine tools if they are missing. Run `build-engine.cmd` after changing engine code. Keep the whole `build\QuinZip` folder together if you move it.

## Windows integration

Both scripts apply to your Windows account only and are copied into the build folder.

| Script | Purpose |
| --- | --- |
| `register-explorer.ps1` | Adds **Show more options → QuinZip** commands. Use `-Remove` to undo. |
| `register-associations.ps1 -AppDirectory <folder>` | Registers QuinZip so you can pick it in Windows Default Apps. |

## Shortcuts

| Keys | Action |
| --- | --- |
| Ctrl+T / Ctrl+W / Ctrl+Tab | Open, close or switch tabs |
| Alt+Left / Alt+Right / Alt+Up | Back, forward, parent folder |
| Ctrl+L / Ctrl+F | Edit address, filter the list |
| Ctrl+N / Ctrl+O / Ctrl+E | New, open, extract |
| F3 / Alt+P | Preview, preview pane |
| F5 / F9 | Refresh, destination pane |

## Command line

The engine folder includes `QuinZipCLI.exe`, which takes the usual 7-Zip commands.

```powershell
.\build\QuinZipEngine\QuinZipCLI.exe a example.7z DOC
.\build\QuinZipEngine\QuinZipCLI.exe x example.7z -oexample
```

## Tests

`test-app.ps1`, `test-app-tools.ps1` and `test-app-selection.ps1` drive the real app, so they need an interactive desktop.

## Credits and licensing

Based on [7-Zip](https://7-zip.org) by Igor Pavlov. QuinZip is not affiliated with or endorsed by the 7-Zip project.

7-Zip is mostly GNU LGPL, with some files under other terms, including the unRAR restriction. See [LICENSE](LICENSE), [License.txt](DOC/License.txt), [copying.txt](DOC/copying.txt) and [unRarLicense.txt](DOC/unRarLicense.txt). Text preview uses [Scintilla and SciTE](https://www.scintilla.org/License.txt).

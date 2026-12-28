<div align="center">

<img src="DOC/screenshots/icon.png" alt="" width="96">

# QuinZip

**A dark, compact archive manager for Windows, built for programmers.**

Read code without extracting it. Powered by the 7-Zip engine.

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)
![Engine](https://img.shields.io/badge/engine-7--Zip%2026.06-2b2b2b)
![UI](https://img.shields.io/badge/UI-WinUI%203-6d4aff)
[![License](https://img.shields.io/badge/license-LGPL%20%2B%20unRAR%20restriction-green)](#license)

[Features](#features) · [Download](#download) · [Build](#building-from-source) · [Shortcuts](#keyboard-shortcuts) · [License](#license)

<img src="DOC/screenshots/main.png" alt="QuinZip browsing a ZIP archive with a syntax-highlighted Python file in the preview pane">

</div>

## Overview

QuinZip is an independent fork of [7-Zip 26.06](https://github.com/ip7z/7zip/tree/26.06). It keeps 7-Zip's archive formats and compression engine and replaces the classic Win32 file manager with a native WinUI 3 app written in C++/WinRT.

## Features

### Preview without extracting

- Syntax-highlighted text and source code, straight from the archive
- A resizable preview pane (**Alt+P**) for text, images and PDF pages, remembered between sessions
- A full viewer (**F3**) with line numbers, search, and language and encoding selection

<div align="center">
<img src="DOC/screenshots/text-preview.png" alt="Full text preview window with line numbers and search" width="720">
</div>

### Made for code

Lua, Python, JavaScript, TypeScript, C++, Rust and other source and config files get their own matching icons. You can turn them off independently of the Windows icons.

<div align="center">
<img src="DOC/screenshots/settings.png" alt="Appearance settings showing the code file icons" width="720">
</div>

### A modern interface

| | |
| --- | --- |
| **Layout** | Dark and compact, with tabs, breadcrumbs, Quick access and resizable columns |
| **Dialogs** | Progress, passwords, overwrite choices and test results stay inside the app |
| **Settings** | A dedicated window, including a comfortable row spacing option |
| **Navigation** | Mouse Back and Forward buttons and full keyboard shortcuts |

### Faster everyday work

| | |
| --- | --- |
| **Partial extraction** | Drag a box around several items and drop them into File Explorer |
| **Deep browsing** | Open archives inside archives and unlock encrypted file names |
| **Job queue** | Line up operations, then cancel or remove them as needed |
| **Destination pane** | Choose where to extract alongside the file list (**F9**) |
| **Explorer menu** | Extract, test, or create ZIP and 7z archives from the right-click menu |

Archive editing, checksums, split and combine, links, alternate data streams and the benchmark carry over from 7-Zip.

> [!NOTE]
> Browsing split-volume archives is not supported. You can still test and extract them from the first volume.

## Download

Get the latest version from [**Releases**](https://github.com/919design/quinzip/releases/latest). Windows 10 version 2004 or later, x64.

| Download | How to use it |
| --- | --- |
| `QuinZip-…-x64-setup.exe` | Run it and click through. Installs for your account only, with no administrator prompt. |
| `QuinZip-…-x64-portable.zip` | Extract anywhere and run `QuinZip\QuinZip.exe`. Nothing to install. |

The portable copy still saves preferences in the registry under `HKEY_CURRENT_USER\Software\QuinZip`.

> [!NOTE]
> The downloads are not code signed, so Windows SmartScreen may warn you. Choose **More info → Run anyway**.

## Building from source

### Requirements

- Windows x64
- Visual Studio 2022 or Build Tools with **Desktop development with C++** (MSVC v143), MSBuild and a recent Windows SDK
- Internet access for the first build, which fetches NuGet packages and Scintilla/SciTE

### Build and run

```powershell
git clone https://github.com/919design/quinzip.git
cd quinzip
.\build.cmd
.\build\QuinZip\QuinZip.exe
```

`package.ps1` turns the build into the portable ZIP and installer ([Inno Setup 6](https://jrsoftware.org/isinfo.php) required). `build.cmd` builds the engine tools if they are missing. Run `build-engine.cmd` after changing engine code. Keep the whole `build\QuinZip` folder together if you move it.

## Windows integration

The installer offers both of these. For a portable copy, run the scripts from its folder. They apply to your Windows account only.

| Script | Purpose |
| --- | --- |
| `register-explorer.ps1` | Adds **Show more options → QuinZip** commands. Use `-Remove` to undo. |
| `register-associations.ps1 -AppDirectory <folder>` | Registers QuinZip so you can pick it in Windows Default Apps. Use `-Remove` to undo. |

## Keyboard shortcuts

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

## Testing

`test-app.ps1`, `test-app-tools.ps1` and `test-app-selection.ps1` drive the real app, so they need an interactive desktop.

## License

QuinZip is based on [7-Zip](https://7-zip.org) by Igor Pavlov. QuinZip is not affiliated with or endorsed by the 7-Zip project.

7-Zip is mostly GNU LGPL, with some files under other terms, including the unRAR restriction. See [LICENSE](LICENSE), [License.txt](DOC/License.txt), [copying.txt](DOC/copying.txt) and [unRarLicense.txt](DOC/unRarLicense.txt). Text preview uses [Scintilla and SciTE](https://www.scintilla.org/License.txt).

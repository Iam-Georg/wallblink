<p align="center">
  <img src="docs/icon.png" width="96" alt="">
</p>

<h1 align="center">Wallblink</h1>

<p align="center">
  Change your Windows wallpaper in the blink of an eye.<br>
  Press a hotkey, pick a picture, done. Inspired by <a href="https://github.com/davatorium/rofi">rofi</a>.
</p>

<p align="center">
  <a href="https://github.com/Iam-Georg/wallblink/releases/latest"><b>Download</b></a> ·
  <a href="#keys">Keys</a> ·
  <a href="#configuration">Configuration</a> ·
  <a href="CHANGELOG.md">What's new</a> ·
  <a href="#build-it-yourself">Build it yourself</a>
</p>

![Press Win+Y, filter by color, type a name, press Enter: the wallpaper changes](docs/demo.gif)

## Features

- **Instant.** The window is on screen about 15 ms after the hotkey.
- **Small.** One .exe of about 1 MB, no installer, no admin rights, no runtime to install.
- **Quiet.** Uses about 9 to 13 MB of memory in the background and no CPU time while idle.
- **Keyboard first.** Type to filter, arrow keys to move, Enter to set.
- **Ready right away.** Comes with 18 starter pictures in 4K until you choose your own folder.
- **Just as good with the mouse.** The highlight follows the mouse, and the borders around it light up softly in the color of the picture. Everything you need has a button, and pointing at it shows the shortcut.
- **See it first.** Hold Space to see the highlighted picture on the full screen.
- **Find it faster.** Subfolders become tabs, color dots show only pictures in that color, and you can sort by name, newest or most used.
- **Your size.** Three to six pictures per row, with the slider or <kbd>Ctrl</kbd> + mouse wheel.
- **Favorites and undo.** Star the pictures you like best and they come first. Ctrl+Z brings back the previous wallpaper.
- **Changes by itself, if you like.** A new picture at every start or every day, or one for the day and one for the night. Never while a game is in full screen.
- **Smooth.** Short animations that never make you wait. They can be switched off.
- **Fits in.** Takes its color from your taskbar, and the window is only as tall as your pictures need.
- **Notices new pictures.** New, changed and deleted pictures show up by themselves.
- **Updates with one click.** When a new version is ready, **Restart to update** appears at the top.
- **Safe with your pictures.** Originals are only ever read, never changed or deleted.
- **Leaves games alone.** The hotkey uses the official `RegisterHotKey` function. No keyboard hooks, and it never touches other programs.

Supports JPG, PNG, BMP and WebP. The interface is in English, or in German on a German Windows.

## Get started

1. Download `Wallblink.exe` from the [latest release](https://github.com/Iam-Georg/wallblink/releases/latest) and put it wherever you like.
2. Start it. It waits in the system tray.
3. Press <kbd>Win</kbd>+<kbd>Y</kbd> and pick one of the starter pictures, or click the folder button at the top right to choose your own wallpaper folder.

The .exe is not code-signed, so Windows SmartScreen may warn you the first time you start it. If you would rather not trust a download, you can [build it yourself](#build-it-yourself). The released file is built from this source code by [GitHub Actions](.github/workflows/build.yml).

To start it with Windows, right-click the tray icon and choose **Start with Windows**.

## Keys

| Key | Action |
| --- | --- |
| <kbd>Win</kbd>+<kbd>Y</kbd> | Open or close (configurable) |
| Type | Filter by name; several words in any order |
| <kbd>←</kbd> <kbd>→</kbd> <kbd>↑</kbd> <kbd>↓</kbd> <kbd>Page Up</kbd> <kbd>Page Down</kbd> <kbd>Home</kbd> <kbd>End</kbd> | Move the highlight |
| <kbd>Enter</kbd> or click | Set the wallpaper and close |
| Hold <kbd>Space</kbd> or the right mouse button | Preview on the full screen; with Space, the arrow keys go through the pictures |
| <kbd>Ctrl</kbd>+<kbd>F</kbd> or click the star | Add to or remove from the favorites, which are listed first |
| <kbd>Ctrl</kbd>+<kbd>Z</kbd> | Back to the previous wallpaper, up to 20 steps |
| <kbd>Ctrl</kbd>+<kbd>R</kbd> | Random wallpaper (while the search is empty) |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>R</kbd> | Random favorite (while the search is empty) |
| <kbd>Tab</kbd> <kbd>Shift</kbd>+<kbd>Tab</kbd> | Next or previous subfolder |
| <kbd>Ctrl</kbd>+<kbd>1</kbd> … <kbd>8</kbd> | Show only pictures in that color; again for all colors |
| <kbd>Ctrl</kbd>+<kbd>S</kbd> | Order: name, newest, most used (favorites always come first) |
| <kbd>Ctrl</kbd>+<kbd>+</kbd> <kbd>-</kbd> <kbd>0</kbd> or mouse wheel | Picture size: larger, smaller, normal |
| <kbd>Ctrl</kbd>+<kbd>N</kbd> | Show or hide the file names |
| <kbd>Ctrl</kbd>+<kbd>O</kbd> | Choose another folder |
| <kbd>Ctrl</kbd>+<kbd>,</kbd> | Settings |
| <kbd>Ctrl</kbd>+<kbd>U</kbd> | Restart to update (only when a new version is ready) |
| <kbd>Esc</kbd> or click outside | Close without changing anything |

A check mark shows the wallpaper that is currently set. While you type a search, Space is a normal space; press an arrow key first to use it for the preview.

### With the mouse

![The Wallblink window: a search bar and a grid of wallpapers](docs/screenshot.png)

- Buttons in the top bar: previous wallpaper, random picture, show or hide the file names, choose a folder, settings.
- Below them: a tab for each subfolder (the wheel switches, too), color dots, order, and a slider for the picture size.
- Buttons on the picture under the mouse: star (favorite) and eye (preview). The preview stays open until you click; the wheel goes through the pictures.

## Configuration

Click the gear at the top right or press <kbd>Ctrl</kbd>+<kbd>,</kbd>. To change the hotkey, click it and press the new keys.

![The settings page](docs/settings.png)

### Automatic change

- **Every start:** a new picture each time Wallblink starts.
- **Daily:** a new picture at midnight, or as soon as Wallblink runs on that day.
- **Day and night:** two pictures of your choice that switch at the times you set.

A picture you pick yourself stays until the next change. While a game or another app is in full screen, Wallblink waits. It has to be running for this, so turn on **Start with Windows**.

### Updates

When it starts, Wallblink looks for a newer version on GitHub, downloads it and compares its checksum. Only then does **Restart to update** appear. A click replaces the .exe and opens the window again. If the new version does not start, the old one stays.

This is the only time Wallblink uses the internet, and it sends no information about you or your pictures. You can turn it off with **Look for updates** in the settings.

### Config file

All settings are also in `%LOCALAPPDATA%\Wallblink\config.ini`. Changes apply as soon as you save the file.

```ini
# Ctrl, Alt, Shift, Win + letter, digit, F1-F24 or Space
hotkey = Win+Y

# Folder with your pictures. Each subfolder becomes a tab.
# Leave it empty to use the starter pictures.
folder = C:\Users\you\Pictures\wallpaper

# File names below the pictures: show or hide (Ctrl+N switches)
names = show

# Order after the favorites: name, newest or used (Ctrl+S switches)
sort = name

# Pictures per row, 3 (large) to 6 (small) (Ctrl+mouse wheel changes it)
columns = 4

# Automatic change: off, start (each time Wallblink starts), daily or daynight
change = off
# Pictures for start and daily: all or favorites
change_from = all
# Pictures and times for daynight
day_picture =
night_picture =
day_start = 07:00
night_start = 19:00

# Look for a new version on GitHub at the start: on or off
updates = on

# Highlight and light around the mouse: color (of the picture) or white
light = color

# Animations: on, off or system (as set in Windows)
animations = system

# software = little memory, leaves the graphics card alone
# gpu      = graphics card, about 50 MB more memory
renderer = software
```

Hidden folders and links to other folders are skipped, and at most 20,000 pictures are listed.

To go back to the starter pictures later, right-click the tray icon and choose **Use starter pictures**.

## Measurements

Measured on one PC: Windows 11, 1920×1080 at 165 Hz, software renderer.

| | |
| --- | --- |
| Hotkey to visible window | 15 ms on average, 38 ms at most (20 openings) |
| Enter to changed desktop | 47–84 ms (16 changes, pictures already prepared) |
| Space to full-screen preview | 8.5 ms on average, 10 ms at most (34 previews, pictures already prepared) |
| Scrolling | 165 frames per second with 2000 pictures |
| Memory while closed | about 9 to 13 MB, 16 MB with 2000 pictures (private working set) |
| CPU while idle | 0 ms in 20 s |

The first time it sees a folder, Wallblink prepares thumbnails and screen-sized copies in the background. Until that is finished, it uses more memory, and setting a large picture can take longer.

Not tested yet: several monitors, display scaling other than 100 %, and Windows 10. Reports are welcome.

## How it works

- Plain C++20 with Win32, Direct2D, DirectWrite and DirectComposition. No frameworks.
- The window is created once and stays ready, so opening it only has to draw one frame.
- The starter pictures are drawn by code the first time they are needed, so they add almost nothing to the size of the .exe.
- Pictures are decoded on background threads. The thread that draws the window never waits for them.
- Looking for updates runs in a small helper process that ends when it is done, so the background process never uses the network.
- Thumbnails and screen-sized copies are cached in `%LOCALAPPDATA%\Wallblink` and cleaned up when a picture disappears.

## Build it yourself

You need [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (`ucrt-x86_64`). Unzip it anywhere, then run:

```powershell
.\build.ps1 -Toolchain C:\path\to\llvm-mingw
```

The result is `build\Wallblink.exe`. The tools used for measuring and stress testing are in [`tests`](tests).

## Uninstall

Turn off **Start with Windows** in the tray menu and choose **Quit**. Then delete `Wallblink.exe` and the folder `%LOCALAPPDATA%\Wallblink`. Your current wallpaper may be a prepared copy from that folder, so set it again in the Windows settings afterwards.

## Roadmap

- Linux version
- A different wallpaper for each monitor

Ideas and bug reports are welcome in the [issues](https://github.com/Iam-Georg/wallblink/issues).

## License

[MIT](LICENSE). The icons are from [Lucide](https://lucide.dev), see [res/licenses.txt](res/licenses.txt).

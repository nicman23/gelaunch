# gelaunch

A simple GUI for the things I used to faff about with in the terminal, or with wine/protontricks.

Steam and the usual wine launchers are a bore to set up for installers or portable installs, and to keep updated.

gelaunch solves this by:

1. Keeping a single GE-Proton: the latest release. Older ones are removed on update.
2. Creating start-menu entries and Steam shortcuts.
3. Sane defaults, mostly for Wayland and HDR.
4. Keeping the Windows UX: open the installer with gelaunch from Dolphin's "Open With" and it does the rest.

Other features:

1. Steam Deck detection: a fixed 1.5× scale, so gamescope doesn't interpolate.
2. Amethyst Mod Manager integration (+2.6.0 needed).
3. ReShade auto-installation.
4. Library location detection.
5. An enhancements menu for OptiScaler, FSR and DLL upgrades.

## Screenshots

Right-click an install for its prefix tools: launch options, enhancements, environment, winetricks, moving the prefix and more.

![Install context menu](screenshots/install-menu.png)

Installs with several Start-menu shortcuts expand into them; each shortcut gets its own launch options and enhancements.

![Shortcut context menu](screenshots/shortcut-menu.png)

The enhancements dialog: overlays, performance tweaks, upscaler upgrades and ReShade, per game.

![Enhancements dialog](screenshots/enhancements.png)

## Install

- **AppImage:** download it from [Releases](https://github.com/nicman23/gelaunch/releases), make it executable and run it. It needs glibc 2.39 or newer: Ubuntu 24.04+, Debian 13+, Fedora 40+, Arch.
- **Arch:** `cd packaging/arch && makepkg -si`
- **From source:** needs Qt 6 and KDE Frameworks 6 (ColorScheme, Config, ConfigWidgets, CoreAddons, I18n, IconThemes, JobWidgets, KIO, WidgetsAddons, XmlGui).
  ```sh
  cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr && cmake --build build && sudo cmake --install build
  ```

## License

[0BSD](LICENSE): do what you want with it, no attribution needed.

# NestrisLTM for OBS

OBS Studio plugin for [NestrisLTM](https://github.com/oe7set/nestris-ltm), the
tournament manager of the Retroverse Tetris event. Windows x64, OBS 31.1 or newer.

- **Source "NestrisLTM"**: choose a scene, the highscore, the bracket or a
  start/break/end screen from a list.
- **Dock "NestrisLTM"**: hearts of the match on air, switch OBS scenes, add
  sources, and *OBS einrichten*, which creates finished scenes.

NestrisLTM must run on the same PC; the plugin finds it by itself.

## Install

The NestrisLTM setup installs it. By hand: unpack the release zip into
`C:\ProgramData\obs-studio\plugins` and restart OBS.

## Build

Visual Studio 2022 (C++), CMake 3.28+. The first configure downloads and
builds the OBS dependencies into `.deps` (a few minutes).

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64
.\package.ps1        # the same plus release\*.zip
```

## Licence

GPL-2.0-or-later (it links libobs). Build files come from
[obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate),
`third_party/obs-browser/browser-panel.hpp` from
[obs-browser](https://github.com/obsproject/obs-browser), both GPL-2.0-or-later.

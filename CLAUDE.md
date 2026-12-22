# CLAUDE.md

Guidance for Claude Code when working in this repository.

OBS plugin for `../nestris-ltm`: a source and a dock, both named "NestrisLTM".
The plugin stays small; lists, pages and logic live in NestrisLTM.

## Commands

```powershell
cmake --preset windows-x64                 # first run builds OBS deps into .deps
cmake --build --preset windows-x64         # -> build_x64\RelWithDebInfo
.\package.ps1                              # release\obs-nestrisltm-<version>-windows-x64.zip
```

There are no unit tests; test in a **portable copy** of OBS, never in the
installed one: copy `C:\Program Files\obs-studio`, add `portable_mode.txt`, put
the DLL into `obs-plugins\64bit` and `data\*` into `data\obs-plugins\obs-nestrisltm`,
start with `--portable --multi`. `NESTRIS_LTM_OBS_BRIDGE` points it at the
`obs-bridge.json` of a test NestrisLTM. Always close OBS at the end and look at
the log: it must exit at once and report `Number of memory leaks: 0`.

## Structure

- `ltm-client`: WebSocket to `/ws/obs` (WinHTTP) on its own thread. `stop()`
  must close the handle the thread blocks on (`active_`); closing only its
  parent leaves the receive hanging and OBS never exits.
- `ltm-source`: wraps a private `browser_source`, created only once NestrisLTM
  answered, so OBS never shows a browser error page.
- `ltm-dock`: browser panel of obs-browser (`third_party/`, unchanged copy).
- `obs-actions`: commands from NestrisLTM and the state sent to it.

## Conventions

- Comments and docs in English; UI texts in `data/locale` (de-DE, en-US, same keys).
- **Commit messages never mention Claude** (no Co-Authored-By trailer).
- OBS frontend calls only on the UI thread (`runOnUi`); no network there.
- The protocol is owned by `../nestris-ltm/src/nestris_ltm/services/obs_bridge.py`;
  a breaking change raises `LTM_PROTOCOL` and `PROTOCOL` together.
- The setup only ever adds scenes. Never delete or overwrite what is in OBS.
- Source settings (`item`, `path`, …) and the id `nestrisltm_source` are stored
  in scene collections: never rename them.
- Built against OBS 31.1.1 on purpose: OBS refuses plugins built for a newer
  version than itself. Version: `buildspec.json`.

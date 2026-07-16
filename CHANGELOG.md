# Changelog

All notable changes to ScreenHider are documented here.
Format based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
this project aims to follow [Semantic Versioning](https://semver.org/).

## [0.1.0] - 2026-07-16

Initial release.

### Added
- Hide any open window from screen capture using `SetWindowDisplayAffinity`
  (`WDA_EXCLUDEFROMCAPTURE`) — the window stays visible on the monitor but is
  excluded from screenshots, recordings, and screen-sharing.
- Cross-process hiding via a small injected DLL (`WH_GETMESSAGE` hook), so any
  app's window can be hidden, not just the tool's own.
- In-process taskbar button hide/restore through `ITaskbarList`, which is
  reliable for modern apps (Chrome, Windows Terminal).
- Self-healing payload: if the app exits or is killed, the DLL restores any
  windows it hid on unload, so nothing is left stranded.
- Multi-select — hide or unhide several windows at once (Ctrl/Shift-click).
- **Reset all** — un-hide everything and remove all injections in one click.
- Minimize to the system tray, with a tray menu (Open / Reset all / Exit).
- The app hides its own window from capture on startup.
- DPI-aware, responsive layout that survives moving between monitors.
- Custom app icon, embedded as a resource.
- Single self-contained `ScreenHider.exe` + `ScreenHiderHook64.dll`, static CRT,
  no installer or runtime dependencies.

### Known limitations
- 64-bit target apps only.
- Does not defeat kernel-level capture, VDI/cloud desktops, or hardware capture.
- Heuristic antivirus may flag the injection behavior as suspicious.

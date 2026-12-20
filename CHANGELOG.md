# Changelog

## Alpha 0.1 — Initial Public Source Release

### Added
- Native Linux ahead-of-time (AOT) recompilation pipeline for *Resistance: Retribution* (`UCES01184` v1.00).
- Native SDL2 / OpenGL ES host runtime with internal rendering scale presets (Original, HD, Ultra HD, up to 8x).
- Optional FXAA, sharpening, anisotropic filtering, and borderless fullscreen / windowed display modes.
- Keyboard & mouse gameplay with configurable mouse sensitivity and `F8` cursor capture.
- Modern controller / gamepad support with twin-stick aiming (FACE layout by default).
- Native `F10` in-game settings overlay and performance overlay.
- Persistent configuration (`$XDG_CONFIG_HOME/resistance-recomp/native-settings.ini`) and PSP Memory Stick savedata (`$XDG_DATA_HOME/resistance-recomp/ms0`).
- Graphical PySide6 STRASHII Recomp Installer (`installer/strashii_installer.py`) with SFO/SHA-256 validation, automated AOT generation, native compilation, portable installation, and KDE `.desktop` integration.
- Automated installer unit tests, CTest framework/renderer regressions, and `--settings-selftest` / `--savedata-selftest` runtime checks.

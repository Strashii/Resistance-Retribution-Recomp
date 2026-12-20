# STRASHII Recomp Installer — Alpha 0.1

Unofficial graphical installer for **Resistance: Retribution — Native PC Edition**, credited to the **Tsukune Recomp Project** and [Strashii](https://github.com/Strashii). It is not affiliated with Sony Interactive Entertainment or Bend Studio.

The installer builds from the user's original image. It does not bundle a disc image, extracted game files, generated game code, proprietary modules or keys.

## Install and run the installer

From this source checkout, install Python 3, PySide6, CMake, Ninja, a C++20 compiler, SDL2, FreeType, EGL/GLES development files and OpenSSL development files. On Arch Linux, the system packages are typically `python`, `pyside6`, `cmake`, `ninja`, `gcc`, `sdl2`, `freetype2`, `mesa` and `openssl`.

```fish
cd /path/to/Resistance-Retribution-Recomp
python3 -m pip install --user -r installer/requirements.txt
./installer/run-installer.sh
```

Select the original ISO and an empty installation directory. The installer checks SFO `DISC_ID` and `DISC_VERSION`, then verifies SHA-256 hashes for `PSP_GAME/USRDIR/RS.PRX` and the included PRX module. It builds the native code-generation tools, generates the AOT corpus from the selected image, builds the SDL Native Release, and assembles a portable application folder. The process runs without calling the WebAssembly build script.

## Regional profiles

- **Europe UCES01184 / 1.00:** enabled and validated for the existing Alpha 0.1 baseline. The profile pins the RS.PRX and RSPVP.PRX SHA-256 hashes in `profiles/resistance.json`.
- **North America UCUS98668:** candidate only, disabled. No USA executable/module hash, generated AOT corpus or native playtest has been validated. The installer rejects it with an explanatory error.

Profiles do not infer support from ISO filenames or region labels. A future profile needs SFO identity/version, executable and module hashes, a generated AOT corpus and actual build/playtest evidence. Existing host compatibility patches are shared runtime changes; the generated game corpus is executable-specific and uses the current `0x08804000` base. Runtime module translation additionally depends on the discovered module disc path and load address recorded by the existing module pipeline.

## Installed files and persistence

The selected directory contains `bin/pspweb_resistance`, `bin/fonts/`, the user's extracted `disc/`, and `launch.sh`. FreeType loads the bundled fonts from beside the executable, independent of checkout paths. The KDE launcher is written to `$XDG_DATA_HOME/applications/strashii-resistance-retribution.desktop` (default `~/.local/share/applications`). A custom pre-existing desktop file is preserved.

Native graphics/control settings continue to use the runtime's existing `native-settings.ini` authority under `$XDG_CONFIG_HOME/resistance-recomp/` (default `~/.config/resistance-recomp/`). European saves use the runtime's established `$XDG_DATA_HOME/resistance-recomp/ms0` directory (default `~/.local/share/resistance-recomp/ms0`) so existing campaign data remains available. Other region profiles use distinct identity directories, for example `resistance-recomp/UCUS98668/ms0`. The installer never copies, removes or replaces existing saves. Runtime-created folders are persistent.

## Rebuild and tests

```fish
python3 -m unittest discover -s installer -p 'test_*.py' -v
cmake -S dev/psp/PSPRecomp -B dev/psp/build/m18-regression-tests -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=web \
  -DPSPWEB_GAME=resistance_uces01184 -DPSPRECOMP_BUILD_TESTS=ON \
  -DPSPRECOMP_BUILD_PROFILE_TESTS=OFF -DPSPWEB_SDL=OFF
cmake --build dev/psp/build/m18-regression-tests --target psprecomp_tests pspweb_renderer_tests -j 4
ctest --test-dir dev/psp/build/m18-regression-tests --output-on-failure
dev/psp/build/native-resistance_uces01184/profiles/web/pspweb_resistance_uces01184 --settings-selftest
dev/psp/build/native-resistance_uces01184/profiles/web/pspweb_resistance_uces01184 --savedata-selftest /tmp/resistance-recomp-save-tests
```

The settings selftest covers configuration persistence and keyboard/controller navigation; CTest runs the framework and renderer regressions. The savedata selftest uses only the supplied temporary path and removes its test data. See `notes/issue-log.md` for unresolved runtime defects. Campaign completion remains uncertified.

## Developer overview

`dev/psp/PSPRecomp` is the PSPRecomp toolchain/runtime. The linked `dev/psp/profile` provides the host runtime and native settings. `dev/psp/scripts/build_tools.sh` builds codegen; `generate.sh` converts the user-supplied `RS.PRX` into game-specific C++; `build_native.sh` links the native release. The installer deliberately invokes these stages directly and does not call `port.sh`, which also builds WebAssembly.

The full native application command is created in `launch.sh`; from the installed directory, `./launch.sh` is sufficient. Optional runtime arguments can be appended. For manual validation, the executable receives the installed `RS.PRX`, disc path, a per-profile Memory Stick path and `--window`.

## Controls and graphics

Keyboard/mouse: WASD move, mouse aim, left click fire, right click grenade, left Shift manual aim, Q switch weapon, R reload, E contextual action, C crouch/roll, Space confirm, Enter pause, Escape back, arrows navigate. F8 captures/releases the cursor; F10 opens native settings. Gamepad: left stick move, right stick aim (FACE by default), A/Cross confirm, B/Circle back/roll, X/Square reload, Y/Triangle weapon switch, left shoulder aim, right shoulder fire, Start pause, D-pad navigation. Guide opens native settings where supported; Back+Start is the fallback shortcut. See the F10 Controls category for the live reference.

Graphics: Original/HD/Ultra HD presets, internal rendering scale, FXAA, sharpening, anisotropic filtering, output mode and supported display controls are available in F10. Options and current defaults are owned by the existing INI configuration system.

## Known defects and contribution opportunities

Known issues remain: robotic/distorted audio, artifacts on some illuminated surfaces, hard-to-read frontend text after mission completion, a previously observed Chrysalis fatal access, and incomplete full-campaign certification. The installer does not claim these are fixed. Contributions can focus on Linux packaging, additional verified game profiles, regression coverage, or fixes for documented issues; do not submit original game data or generated proprietary code.

## Licensing and distribution checklist

- Project source uses the notices and license files shipped with the source tree, including `dev/psp/LICENSE` and `dev/psp/PSPRecomp/LICENSE`.
- Carlito fonts are redistributed under the SIL Open Font License; the installed `fonts/OFL.txt` is included next to the fonts.
- `build-installer.sh` produces an onedir application bundling PySide6/Qt for Python 6.12.1 and PyInstaller 6.21.0. License and notice files are copied to the package's `licenses/` directory. Qt for Python is offered under LGPLv3/GPLv3 or commercial terms; this package uses the LGPLv3 path. Before redistributing the bundled installer, include the corresponding PySide/Qt source or a compliant written offer, preserve replaceable shared Qt libraries and comply with LGPLv3. The exact PySide source release is available from [Qt's 6.12.1 archive](https://download.qt.io/official_releases/QtForPython/pyside6/PySide6-6.12.1-src/); see [Qt for Python licensing](https://doc.qt.io/qtforpython-6/).
- PyInstaller's GPLv2-or-later bootloader exception and Python's PSF license are included in `licenses/`. Review extra shared libraries and Qt plugins picked up on a different build system before redistribution.
- The native executable statically links the ATRAC decoder derived from FFmpeg/PPSSPP code under LGPL-2.1-or-later. Before redistributing a built binary, provide the exact corresponding decoder source, license/notices and sufficient relinkable object files/build scripts (or use a compliant dynamic-link arrangement). `dev/psp/profile/third_party/at3_standalone/COPYING.LGPLv2.1` is the license text. This checkout's install is a user-local build; it is not a permission to distribute copyrighted game data.
- Never distribute an ISO, extracted disc assets, RS.PRX, other proprietary modules or generated game-derived C++ without authorization. Users must supply their own original image.

<p align="center">
  <img src="docs/images/resistance_recomp_banner.webp" alt="Resistance: Retribution — Native PC Recompilation Banner" width="100%">
</p>
<p align="center">
  <sub><em>Fan-made promotional artwork — not gameplay footage.</em></sub>
</p>

# Resistance: Retribution — Native PC Recompilation

**A STRASHII Recomp Project — Alpha 0.1**

An unofficial, experimental native Linux recompilation of *Resistance: Retribution* (2009, PSP), built on top of `PSPRecomp` and `psp-web-recomp` with native SDL2/OpenGL ES rendering, modern PC controls, and a graphical PySide6 installer.

<p align="center">
  <img src="https://img.shields.io/badge/Release-Alpha%200.1-b8860b?style=flat-square" alt="Alpha 0.1">
  <img src="https://img.shields.io/badge/Platform-Linux-333333?style=flat-square&logo=linux&logoColor=white" alt="Linux">
  <img src="https://img.shields.io/badge/Architecture-Native%20Recompilation-4a5568?style=flat-square" alt="Native Recompilation">
  <img src="https://img.shields.io/badge/Input-Keyboard%20%26%20Mouse-4a5568?style=flat-square" alt="Keyboard & Mouse">
  <img src="https://img.shields.io/badge/Input-Controller%20Support-4a5568?style=flat-square" alt="Controller Support">
  <img src="https://img.shields.io/badge/Graphics-HD%20Rendering-4a5568?style=flat-square" alt="HD Rendering">
  <img src="https://img.shields.io/badge/Requirement-Original%20ISO%20Required-8b0000?style=flat-square" alt="Original ISO Required">
</p>

---

## About the Project

**STRASHII Recomp** is an unofficial videogame preservation and engineering project that statically recompiles the original 2009 PSP game *Resistance: Retribution* into native Linux C++ code.

Unlike conventional PSP emulation—which interprets or JIT-compiles MIPS instructions at runtime inside a virtualized console environment—native recompilation translates the game's original MIPS executable ahead-of-time (AOT) into C++ source code, compiles it with a native C++20 compiler, and links it against a lightweight host runtime (SDL2, OpenGL ES, FreeType). This approach enables native-resolution rendering, modern twin-stick and keyboard/mouse input, and direct OS integration while still relying on the host runtime to implement PSP hardware and OS services.

This project is strictly for preservation, experimentation, modern control adaptation, and community-driven engineering.

---

## Features

- **Native Linux Execution:** Ahead-of-time MIPS-to-C++ recompilation compiled into a native Linux binary.
- **Original PSP Game Recompilation:** Generates game-specific C++ directly from a user-provided original ISO.
- **HD Internal Rendering:** Configurable internal rendering resolution presets (Original, HD, Ultra HD) and scaling up to 8x.
- **Post-Processing & Filtering:** Optional FXAA, sharpening, and anisotropic filtering.
- **Display Modes:** Borderless fullscreen and windowed modes.
- **Modern Controller Support:** Full gamepad support with twin-stick aiming (FACE layout by default).
- **Keyboard & Mouse Gameplay:** Native mouse-look aiming, configurable mouse sensitivity, and full keyboard bindings.
- **Native F10 Settings Interface:** In-game overlay menu for graphics, controls, and display options.
- **Performance Overlay:** Built-in frame-time and performance metrics.
- **Persistent Configuration:** Settings saved to `$XDG_CONFIG_HOME/resistance-recomp/native-settings.ini` (default `~/.config/resistance-recomp/`).
- **Savedata Support:** Persistent PSP Memory Stick (`ms0`) savedata stored per profile under `$XDG_DATA_HOME/resistance-recomp/ms0` (default `~/.local/share/resistance-recomp/ms0`).
- **Graphical STRASHII Recomp Installer:** PySide6 GUI that validates the ISO, builds codegen tools, generates AOT C++, compiles the native runtime, and creates a portable installation outside the source repository.
- **KDE Desktop Integration:** Automatically writes a `.desktop` launcher to `$XDG_DATA_HOME/applications/strashii-resistance-retribution.desktop` (preserving any pre-existing custom launcher).

---

## Screenshots

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/hd_gameplay_4x.webp" alt="HD Gameplay (4x Internal Resolution, 16x Anisotropic Filtering)" width="100%"><br>
      <sub><b>HD Gameplay</b> — 4x internal resolution with 16x anisotropic filtering</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/original_vs_hd_4x.webp" alt="Original PSP vs 4x HD Rendering Comparison" width="100%"><br>
      <sub><b>Original vs. 4x HD</b> — Side-by-side rendering comparison</sub>
    </td>
  </tr>
</table>

---

## Supported Game Revisions

Compatibility depends on the exact original executable (`RS.PRX`) and module (`RSPVP.PRX`) revisions and their SHA-256 hashes, not merely the ISO filename.

| Region | `DISC_ID` | `DISC_VERSION` | Status |
| :--- | :--- | :--- | :--- |
| **Europe** | `UCES01184` | `1.00` | **Supported Alpha 0.1 Target** |
| **North America** | `UCUS98668` | — | Unverified / Currently Unsupported |
| **Other Revisions** | — | — | Unsupported unless explicitly validated |

---

## Installation

> **Note:** The initial native compilation builds the codegen tools, generates the AOT C++ corpus, and compiles the native C++20 runtime. This process can take considerable time and CPU resources depending on your hardware.

1. **Obtain an original compatible PSP game ISO** (`UCES01184`, version `1.00`).
2. **Install the required system dependencies** (see [System Requirements](#system-requirements)).
3. **Clone the repository and install Python requirements:**
   ```bash
   git clone https://github.com/Strashii/Resistance-Retribution-Recomp.git
   cd Resistance-Retribution-Recomp
   python3 -m pip install --user -r installer/requirements.txt
   ```
4. **Launch the STRASHII Recomp Installer:**
   ```bash
   ./installer/run-installer.sh
   ```
5. **Select your original ISO** and **select an empty installation directory** outside the repository.
6. **Allow the installer to validate, extract, recompile, and install** the native application.
7. **Launch the game** from your KDE application menu or via `./launch.sh` inside the chosen installation directory.

For manual CLI builds and regression tests, see [BUILD.md](BUILD.md).

---

## System Requirements

- **Operating System:** Linux (x86_64)
- **System Packages:**
  - Python 3
  - PySide6 (`6.12.1` via pip or system package)
  - CMake & Ninja
  - C++20-capable compiler (GCC or Clang)
  - SDL2 development libraries
  - FreeType development libraries
  - EGL / OpenGL ES (Mesa) development libraries
  - OpenSSL development libraries
- **Example (Arch Linux):**
  ```bash
  sudo pacman -S python pyside6 cmake ninja gcc sdl2 freetype2 mesa openssl
  ```
- **Game Data:** A user-provided, legally obtained original *Resistance: Retribution* (`UCES01184` v1.00) PSP ISO.

*Windows, macOS, and Steam Deck compatibility have not been validated for Alpha 0.1.*

---

## Controls

### Keyboard & Mouse

| Action | Binding |
| :--- | :--- |
| Move | `W` `A` `S` `D` |
| Aim | Mouse |
| Fire | Left Click |
| Grenade | Right Click |
| Manual Aim | Left `Shift` |
| Switch Weapon | `Q` |
| Reload | `R` |
| Contextual Action | `E` |
| Crouch / Roll | `C` |
| Confirm | `Space` |
| Pause | `Enter` |
| Back | `Escape` |
| Menu Navigation | Arrow Keys |

### Modern Controllers (Gamepad)

| Action | Binding |
| :--- | :--- |
| Move | Left Stick |
| Aim | Right Stick (FACE layout by default) |
| Confirm | `A` / Cross |
| Back / Roll | `B` / Circle |
| Reload | `X` / Square |
| Switch Weapon | `Y` / Triangle |
| Manual Aim | Left Shoulder (`LB` / `L1`) |
| Fire | Right Shoulder (`RB` / `R1`) |
| Pause | `Start` |
| Menu Navigation | D-Pad |

### Shortcuts & Native Settings Navigation

| Action | Binding |
| :--- | :--- |
| Capture / Release Mouse Cursor | `F8` |
| Open Native Settings Menu | `F10` (Keyboard) / `Guide` or `Back + Start` (Gamepad) |
| Live Control Reference | Available inside the `F10` **Controls** category |

---

## How It Works

The STRASHII Recomp pipeline processes a user-supplied ISO into a standalone native Linux installation without distributing any proprietary game code or assets:

```mermaid
flowchart LR
    A["Original PSP ISO"] --> B["SFO & SHA-256 Validation"]
    B --> C["Resource & PRX Extraction"]
    C --> D["MIPS Recompilation & AOT C++ Generation"]
    D --> E["Native C++20 Runtime Compilation"]
    E --> F["Portable Installation"]
    F --> G["Native PC Execution"]
```

1. **Validation:** The installer inspects `PARAM.SFO` (`DISC_ID` and `DISC_VERSION`) and verifies the SHA-256 hashes of `PSP_GAME/USRDIR/RS.PRX` and `RSPVP.PRX`.
2. **Extraction:** Game assets and executable modules are extracted into the user's target installation directory.
3. **AOT Generation:** Built on `PSPRecomp` and `psp-web-recomp` (originally created by Samir Nuri), the codegen tools translate the MIPS executable into C++ source files.
4. **Native Compilation:** CMake and Ninja compile the generated C++ alongside the SDL2/OpenGL ES host runtime.
5. **Portable Install:** The final binary, bundled Carlito fonts, extracted `disc/` data, and `launch.sh` are assembled into the user's chosen directory.

---

## Current Development Status

**Alpha 0.1** is an experimental release. While the owner has validated playable native PC gameplay, **end-to-end campaign completion is not certified**, and automated test coverage is limited to framework/renderer CTest regressions, settings selftests, and savedata selftests.

Known unresolved issues include:
- Occasional robotic or distorted audio.
- Rendering artifacts on certain illuminated surfaces.
- Frontend text visibility issues after some mission transitions.
- A previously reported fatal memory access during Chrysalis gameplay.
- North American (`UCUS98668`) ISO compatibility is unverified and disabled.
- Multiplayer restoration is not implemented.

See [KNOWN_ISSUES.md](KNOWN_ISSUES.md) for details.

---

## Contributing

Active runtime development by the original owner is **frozen for Alpha 0.1**. Community contributions are welcome in the following areas:

- USA (`UCUS98668`) regional compatibility and validation
- Audio decoder / mixer improvements
- Rendering and illumination artifact fixes
- Full-campaign testing and bug reports
- Input and control refinements
- Performance optimization
- Additional platform support (e.g., Steam Deck, other Linux distributions)
- Multiplayer research
- Installer and packaging improvements

Please read [CONTRIBUTING.md](CONTRIBUTING.md) before submitting pull requests. Never submit original game ISOs, extracted assets, PRX modules, or generated game-derived C++ code.

---

## Credits

- **STRASHII Recomp:** [Strashii](https://github.com/Strashii) — Native PC port, controls, graphics settings, and graphical installer.
- **Upstream Recompilation Framework:** `PSPRecomp` and `psp-web-recomp` by Samir Nuri.
- **Third-Party Libraries:** SDL2, FreeType, Carlito fonts (SIL OFL 1.1), FFmpeg/PPSSPP-derived ATRAC decoder (LGPL-2.1-or-later), PySide6 / Qt for Python (LGPLv3), and PyInstaller. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full license texts and notices.
- **Original Game:** *Resistance: Retribution* developed by Bend Studio and published by Sony Interactive Entertainment.

---

## Disclaimer

This is an **unofficial, fan-made experimental project**. It is not affiliated with, endorsed by, or sponsored by Sony Interactive Entertainment, Bend Studio, or any other original rights holders.

An original, legally obtained compatible game ISO is required to use this software. No original game assets, disc images, or proprietary executable modules are distributed in this repository.


# Third-party notices for Native PC Edition

- **PSPRecomp framework:** MIT License, copyright and terms in `dev/psp/PSPRecomp/LICENSE`.
- **Project host/runtime sources:** see `dev/psp/LICENSE`.
- **Carlito fonts:** SIL Open Font License 1.1; full text at `dev/psp/profile/host/fonts/OFL.txt` and copied into installed `fonts/OFL.txt`.
- **ATRAC decoder:** FFmpeg/PPSSPP-derived code, LGPL-2.1-or-later; full text at `dev/psp/profile/third_party/at3_standalone/COPYING.LGPLv2.1`. The native CMake target statically links this decoder. A distributor of the executable must provide the corresponding decoder source and the means to relink the application with a modified decoder, including suitable object files/build scripts, or use a compliant dynamic-link arrangement.
- **PySide6 / Qt for Python 6.12.1:** the PyInstaller onedir installer bundles Qt for Python bindings and Qt shared libraries. Qt for Python is offered under LGPLv3/GPLv3 or commercial terms; this build relies on LGPLv3. Qt Base license texts/notices are in `licenses/Qt6-Base/`; LGPL-3.0 is included there. PySide's corresponding source release is published at <https://download.qt.io/official_releases/QtForPython/pyside6/PySide6-6.12.1-src/>. Redistribution requires preserving replaceable shared Qt components and meeting LGPLv3 source or written-offer obligations. This checkout does not include the full PySide/Qt source archive.
- **PyInstaller 6.21.0:** bootloader is distributed under GPLv2-or-later with an exception permitting distribution of applications built with PyInstaller; the license is `licenses/PyInstaller-COPYING.txt`.
- **Python 3.14:** license text is `licenses/Python-LICENSE.txt`.

This project is unofficial and unaffiliated with Sony Interactive Entertainment or Bend Studio. Resistance: Retribution and its game data remain the property of their respective rights holders. The installer requires a user-provided original game image and does not authorize redistribution of game content or game-derived AOT output.

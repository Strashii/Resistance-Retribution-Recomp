# Contributing to STRASHII Recomp

Active runtime development by the original owner is **frozen for Alpha 0.1**. Community contributions are welcome!

## Priority Areas

- **USA (`UCUS98668`) Compatibility:** Validating SFO identity/version, `RS.PRX` and `RSPVP.PRX` SHA-256 hashes, AOT generation, and native playtesting.
- **Audio Improvements:** Fixing occasional robotic or distorted audio in the ATRAC/audio pipeline.
- **Rendering Fixes:** Resolving artifacts on illuminated surfaces and post-mission frontend text visibility issues.
- **Campaign Testing:** Full-campaign playtesting and reproducible bug reports (including investigating the previously reported Chrysalis fatal memory access).
- **Input & Platform Support:** Refinements to keyboard/mouse/gamepad controls, Steam Deck support, and packaging for additional Linux distributions.
- **Multiplayer Research:** Investigating PSP ad-hoc/infrastructure multiplayer restoration.

## Rules & Legal Boundaries

- **Never submit proprietary game data:** Do not include ISOs, `EBOOT.BIN`, `RS.PRX`, `RSPVP.PRX`, extracted game assets, or generated game-derived C++ code in pull requests or issues.
- **Preserve Licensing:** Respect all upstream `PSPRecomp` (MIT), `at3_standalone` (LGPL-2.1-or-later), Carlito (SIL OFL 1.1), and PySide6 (LGPLv3) license obligations.
- **Test Your Changes:** Run the installer unit tests and CTest regressions documented in [BUILD.md](BUILD.md) before submitting a pull request.

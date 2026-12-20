# Build & Test Guide

This document covers manual CLI building and automated testing for developers and contributors. For standard end-user installation, use the graphical installer described in [README.md](README.md).

## Prerequisites

Install Python 3, PySide6, CMake, Ninja, a C++20 compiler, SDL2, FreeType, EGL/GLES development files, and OpenSSL development files.

On Arch Linux:
```bash
sudo pacman -S python pyside6 cmake ninja gcc sdl2 freetype2 mesa openssl
```

Install Python dependencies:
```bash
python3 -m pip install --user -r installer/requirements.txt
```

## Graphical Installer

```bash
./installer/run-installer.sh
```

The installer invokes `dev/psp/scripts/build_tools.sh`, `dev/psp/scripts/generate.sh`, and `dev/psp/scripts/build_native.sh` directly without calling `port.sh` (which also builds WebAssembly).

## Automated Tests

### Installer Unit Tests
```bash
python3 -m unittest discover -s installer -p 'test_*.py' -v
```

### Framework & Renderer CTest Regressions
```bash
cmake -S dev/psp/PSPRecomp -B dev/psp/build/m18-regression-tests -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_PROFILE=web \
  -DPSPWEB_GAME=resistance_uces01184 -DPSPRECOMP_BUILD_TESTS=ON \
  -DPSPRECOMP_BUILD_PROFILE_TESTS=OFF -DPSPWEB_SDL=OFF
cmake --build dev/psp/build/m18-regression-tests --target psprecomp_tests pspweb_renderer_tests -j 4
ctest --test-dir dev/psp/build/m18-regression-tests --output-on-failure
```

### Runtime Selftests
After building the native release:
```bash
dev/psp/build/native-resistance_uces01184/profiles/web/pspweb_resistance_uces01184 --settings-selftest
dev/psp/build/native-resistance_uces01184/profiles/web/pspweb_resistance_uces01184 --savedata-selftest /tmp/resistance-recomp-save-tests
```

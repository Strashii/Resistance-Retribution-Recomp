#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/dev/psp/build/strashii-installer"
DIST="$BUILD/dist"
WORK="$BUILD/work"
SPEC="$BUILD/spec"
mkdir -p "$BUILD" "$DIST" "$WORK" "$SPEC"
rm -rf "$DIST/STRASHII Recomp Installer"
python3 -m PyInstaller --noconfirm --clean --windowed --onedir \
  --name 'STRASHII Recomp Installer' \
  --add-data "$ROOT/installer/profiles/resistance.json:profiles" \
  --distpath "$DIST" --workpath "$WORK" --specpath "$SPEC" \
  "$ROOT/installer/strashii_installer.py"
APP="$DIST/STRASHII Recomp Installer"
SOURCE="$APP/recomp-source"
mkdir -p "$SOURCE/dev/psp/scripts"
cp -a "$ROOT/dev/psp/PSPRecomp" "$SOURCE/dev/psp/PSPRecomp"
rm -rf "$SOURCE/dev/psp/PSPRecomp/.git" "$SOURCE/dev/psp/PSPRecomp/profiles/web/generated"
# Preserve the working profile symlink but omit all previously generated game code.
mkdir -p "$SOURCE/dev/psp/profile"
cp -a "$ROOT/dev/psp/profile/." "$SOURCE/dev/psp/profile/"
rm -rf "$SOURCE/dev/psp/profile/generated"
for script in common.sh build_tools.sh generate.sh build_native.sh extract_iso.py; do
  cp "$ROOT/dev/psp/scripts/$script" "$SOURCE/dev/psp/scripts/$script"
done
if [ -e "$SOURCE/dev/psp/PSPRecomp/profiles/web" ]; then
  rm -rf "$SOURCE/dev/psp/PSPRecomp/profiles/web"
fi
ln -s ../../profile "$SOURCE/dev/psp/PSPRecomp/profiles/web"
cp "$ROOT/dev/psp/LICENSE" "$SOURCE/dev/psp/LICENSE"
cp "$ROOT/dev/psp/PSPRecomp/LICENSE" "$SOURCE/dev/psp/PSPRecomp/LICENSE"
mkdir -p "$APP/profiles"
cp "$ROOT/installer/profiles/resistance.json" "$APP/profiles/resistance.json"
cp "$ROOT/installer/THIRD_PARTY_NOTICES.md" "$APP/THIRD_PARTY_NOTICES.md"
cp "$ROOT/installer/README.md" "$APP/README.txt"
cp -a "$ROOT/installer/licenses" "$APP/licenses"
printf 'Built %s\n' "$APP/STRASHII Recomp Installer"

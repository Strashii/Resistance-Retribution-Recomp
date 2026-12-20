#!/usr/bin/env python3
"""STRASHII Recomp Installer for Resistance: Retribution (source checkout build)."""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PySide6.QtCore import QThread, Signal, Qt
from PySide6.QtGui import QFont
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QFileDialog, QFrame, QHBoxLayout, QLabel, QLineEdit,
    QMainWindow, QMessageBox, QProgressBar, QPushButton, QTextEdit, QVBoxLayout,
    QWidget,
)

if getattr(sys, "frozen", False):
    APP_DIR = Path(sys.executable).resolve().parent
    ROOT = APP_DIR / "recomp-source"
    PROFILE_FILE = APP_DIR / "profiles" / "resistance.json"
else:
    APP_DIR = Path(__file__).resolve().parent
    ROOT = APP_DIR.parent
    PROFILE_FILE = APP_DIR / "profiles" / "resistance.json"
PROFILE_DATA = json.loads(PROFILE_FILE.read_text(encoding="utf-8"))
EU_PROFILE = next(p for p in PROFILE_DATA["profiles"] if p["key"] == "resistance_uces01184")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def parse_sfo(path: Path) -> dict[str, str]:
    data = path.read_bytes()
    if len(data) < 20 or data[:4] != b"\x00PSF":
        raise ValueError("PSP_GAME/PARAM.SFO is missing or invalid (expected a PSP SFO header).")
    key_base = int.from_bytes(data[8:12], "little")
    value_base = int.from_bytes(data[12:16], "little")
    count = int.from_bytes(data[16:20], "little")
    result: dict[str, str] = {}
    for index in range(count):
        pos = 20 + index * 16
        if pos + 16 > len(data):
            raise ValueError("PARAM.SFO has a truncated entry table.")
        key_offset = int.from_bytes(data[pos:pos + 2], "little")
        value_len = int.from_bytes(data[pos + 4:pos + 8], "little")
        value_offset = int.from_bytes(data[pos + 12:pos + 16], "little")
        key_pos, value_pos = key_base + key_offset, value_base + value_offset
        if key_pos >= len(data) or value_pos + value_len > len(data):
            raise ValueError("PARAM.SFO contains an invalid key or value offset.")
        key_end = data.find(b"\0", key_pos)
        if key_end < 0:
            raise ValueError("PARAM.SFO contains an unterminated key.")
        key = data[key_pos:key_end].decode("ascii", "replace")
        value = data[value_pos:value_pos + value_len].split(b"\0", 1)[0].decode("utf-8", "replace")
        result[key] = value
    return result


def verify_disc(disc: Path) -> tuple[dict, dict[str, str]]:
    sfo_path = disc / "PSP_GAME" / "PARAM.SFO"
    metadata = parse_sfo(sfo_path)
    disc_id = metadata.get("DISC_ID", "")
    disc_version = metadata.get("DISC_VERSION", "")
    matching = next((p for p in PROFILE_DATA["profiles"] if p["disc_id"] == disc_id), None)
    if matching is None:
        raise ValueError(f"Unsupported game identity: DISC_ID {disc_id or '(missing)'} / DISC_VERSION {disc_version or '(missing)'}. Expected UCES01184.")
    if not matching["enabled"]:
        raise ValueError(f"{matching['label']} is not enabled. {matching.get('reason', 'This executable revision is not verified.')}")
    if disc_version != matching["disc_version"]:
        raise ValueError(f"Unsupported {disc_id} disc version {disc_version or '(missing)'}. Validated profile requires version {matching['disc_version']}.")

    expected = {matching["guest_executable"]: matching["guest_sha256"], **matching["modules"]}
    hashes: dict[str, str] = {}
    for relative in expected:
        target = disc / relative
        if not target.is_file():
            raise ValueError(f"Supported identity found, but required executable/module is missing: {relative}")
        if target.read_bytes()[:4] != b"\x7fELF":
            raise ValueError(f"{relative} is not an unencrypted ELF PRX. This build does not decrypt this revision automatically.")
        actual = sha256(target)
        hashes[relative] = actual
        if actual != expected[relative]:
            raise ValueError(
                f"Unsupported executable revision in {relative}.\n"
                f"Expected SHA-256: {expected[relative]}\nFound: {actual}"
            )
    return matching, hashes


class InstallWorker(QThread):
    log = Signal(str)
    progress = Signal(int, str)
    finished_ok = Signal(str)
    failed = Signal(str)

    def __init__(self, iso: Path, destination: Path):
        super().__init__()
        self.iso = iso
        self.destination = destination
        self.cancel_requested = False
        self.process: subprocess.Popen | None = None

    def cancel(self):
        self.cancel_requested = True
        if self.process and self.process.poll() is None:
            self.process.terminate()

    def run_command(self, args: list[str], cwd: Path, env: dict[str, str] | None = None):
        if self.cancel_requested:
            raise InterruptedError("Installation cancelled.")
        printable = " ".join(subprocess.list2cmdline([arg]) for arg in args)
        self.log.emit(f"$ {printable}")
        self.process = subprocess.Popen(args, cwd=cwd, env=env, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, bufsize=1)
        assert self.process.stdout is not None
        for line in self.process.stdout:
            self.log.emit(line.rstrip())
            if self.cancel_requested and self.process.poll() is None:
                self.process.terminate()
        code = self.process.wait()
        self.process = None
        if self.cancel_requested:
            raise InterruptedError("Installation cancelled.")
        if code:
            raise RuntimeError(f"Command failed with exit code {code}: {args[0]}")

    def run(self):
        try:
            if not self.iso.is_file():
                raise ValueError("Select a readable original ISO, ZIP or 7z image first.")
            if self.destination.exists() and any(self.destination.iterdir()):
                raise ValueError("The selected installation directory is not empty. Choose an empty directory to protect existing files and saves.")
            self.destination.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(prefix="strashii-resistance-") as temp_name:
                work = Path(temp_name)
                disc = work / "disc"
                self.progress.emit(5, "Extracting original disc")
                extractor = ROOT / "dev/psp/scripts/extract_iso.py"
                self.run_command([sys.executable, "-I", str(extractor), str(self.iso), str(disc)], ROOT)
                self.progress.emit(18, "Verifying game identity and executable hashes")
                profile, hashes = verify_disc(disc)
                self.log.emit(f"Verified {profile['disc_id']} / DISC_VERSION {profile['disc_version']}")
                for path, digest in hashes.items():
                    self.log.emit(f"SHA-256 {path}: {digest}")
                self.log.emit("AOT input: PSP_GAME/USRDIR/RS.PRX (generated from this supplied ISO).")

                for cmd in ("cmake", "ninja", "c++"):
                    if shutil.which(cmd) is None:
                        raise RuntimeError(f"Required build dependency is missing: {cmd}. Install CMake, Ninja and a C++20 compiler.")
                if shutil.which("pkg-config"):
                    missing = [name for name in ("sdl2", "freetype2", "egl", "glesv2", "openssl")
                               if subprocess.run(["pkg-config", "--exists", name], check=False).returncode != 0]
                    if missing:
                        raise RuntimeError("Native development libraries are missing: " + ", ".join(missing) +
                                           ". Install the SDL2, FreeType, EGL/GLES and OpenSSL development packages.")
                env = os.environ.copy()
                env.update({"SDL": "ON", "GEN_OPT": "2", "JOBS": str(max(1, min(os.cpu_count() or 2, 8)))})
                scripts = ROOT / "dev/psp/scripts"
                executable = disc / profile["guest_executable"]
                self.progress.emit(22, "Building PSP recompilation tools")
                self.run_command([str(scripts / "build_tools.sh")], ROOT, env)
                self.progress.emit(35, "Generating AOT code from the supplied ISO")
                self.run_command([str(scripts / "generate.sh"), profile["key"], str(executable)], ROOT, env)
                self.progress.emit(48, "Building Native Release")
                self.run_command([str(scripts / "build_native.sh"), profile["key"], profile["aot_guest_path"]], ROOT, env)

                built = ROOT / f"dev/psp/build/native-{profile['key']}/profiles/web/pspweb_{profile['key']}"
                if not built.is_file():
                    raise RuntimeError(f"Native build reported success but executable was not found: {built}")
                self.progress.emit(84, "Assembling portable installation")
                stage = self.destination.parent / f".{self.destination.name}.strashii-staging-{os.getpid()}"
                if stage.exists():
                    shutil.rmtree(stage)
                stage.mkdir(parents=True)
                (stage / "bin").mkdir()
                shutil.copy2(built, stage / "bin" / "pspweb_resistance")
                shutil.copytree(disc, stage / "disc")
                shutil.copytree(ROOT / "dev/psp/profile/host/fonts", stage / "bin" / "fonts",
                                ignore=shutil.ignore_patterns("OFL.txt"))
                (stage / "bin" / "fonts" / "OFL.txt").write_bytes((ROOT / "dev/psp/profile/host/fonts/OFL.txt").read_bytes())
                save_root = f'"${{XDG_DATA_HOME:-$HOME/.local/share}}/{profile["save_relative"]}"'
                launch = stage / "launch.sh"
                launch.write_text(
                    "#!/usr/bin/env bash\nset -euo pipefail\n"
                    'APP_DIR="$(cd "$(dirname "$0")" && pwd)"\n'
                    f"SAVE_DIR={save_root}\nmkdir -p \"$SAVE_DIR\"\n"
                    'exec "$APP_DIR/bin/pspweb_resistance" "$APP_DIR/disc/' + profile["guest_executable"] +
                    '" --disc "$APP_DIR/disc" --ms "$SAVE_DIR" --window "$@"\n', encoding="utf-8")
                launch.chmod(0o755)
                (stage / "README.txt").write_text(
                    "RESISTANCE: RETRIBUTION — Native PC Edition\n"
                    "Tsukune Recomp Project · https://github.com/Strashii\n\n"
                    "Unofficial, unaffiliated project. Game data was installed from the ISO selected by the user.\n"
                    "Launch ./launch.sh. Bundled fonts live under bin/fonts. Settings use the existing native-settings.ini configuration authority.\n"
                    f"Savedata: $XDG_DATA_HOME/{profile['save_relative']}\n",
                    encoding="utf-8")
                self.destination.parent.mkdir(parents=True, exist_ok=True)
                if self.destination.exists():
                    self.destination.rmdir()
                stage.rename(self.destination)
                desktop = self.create_desktop_entry(profile)
                self.progress.emit(100, "Installation complete")
                self.log.emit(f"Installed to {self.destination}")
                self.log.emit(f"KDE application entry: {desktop if desktop else 'not created (an existing custom entry was preserved)'}")
                self.finished_ok.emit(str(self.destination / "launch.sh"))
        except InterruptedError as exc:
            self.failed.emit(str(exc))
        except Exception as exc:
            self.failed.emit(str(exc))

    def create_desktop_entry(self, profile: dict) -> Path | None:
        data_home = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
        applications = data_home / "applications"
        applications.mkdir(parents=True, exist_ok=True)
        entry = applications / "strashii-resistance-retribution.desktop"
        if entry.exists() and "Generated by STRASHII Recomp Installer" not in entry.read_text(encoding="utf-8", errors="replace"):
            return None
        escaped = str(self.destination / "launch.sh").replace("\\", "\\\\").replace('"', '\\"')
        entry.write_text(
            "[Desktop Entry]\nType=Application\nVersion=1.0\n"
            "Name=Resistance: Retribution — Native PC Edition\n"
            "Comment=Unofficial Tsukune Recomp Project\n"
            "GenericName=Native Recompilation\n"
            "Categories=Game;ActionGame;\nTerminal=false\n"
            f'Exec="{escaped}"\n'
            f"Path={self.destination}\n"
            "StartupNotify=true\nX-KDE-StartupNotify=true\n"
            "# Generated by STRASHII Recomp Installer\n", encoding="utf-8")
        entry.chmod(0o644)
        return entry


class InstallerWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("STRASHII Recomp Installer")
        self.setMinimumSize(780, 680)
        self.worker: InstallWorker | None = None
        self.launch_path: Path | None = None
        root = QWidget()
        root.setObjectName("root")
        layout = QVBoxLayout(root)
        layout.setContentsMargins(28, 25, 28, 26)
        layout.setSpacing(14)
        brand = QLabel("STRASHII  /  RECOMP INSTALLER")
        brand.setObjectName("eyebrow")
        title = QLabel("RESISTANCE: RETRIBUTION")
        title.setObjectName("title")
        subtitle = QLabel('Native PC Edition  ·  Tsukune Recomp Project  ·  <a href="https://github.com/Strashii">STRASHII</a>  ·  Unofficial')
        subtitle.setObjectName("sub")
        subtitle.setOpenExternalLinks(True)
        layout.addWidget(brand)
        layout.addWidget(title)
        layout.addWidget(subtitle)
        line = QFrame()
        line.setFrameShape(QFrame.HLine)
        line.setObjectName("divider")
        layout.addWidget(line)

        layout.addWidget(self.heading("01  /  ORIGINAL GAME DISC"))
        self.iso_edit = QLineEdit()
        self.iso_edit.setPlaceholderText("Choose your original Resistance: Retribution ISO, ZIP or 7z")
        browse_iso = QPushButton("Browse…")
        browse_iso.clicked.connect(self.choose_iso)
        iso_row = QHBoxLayout()
        iso_row.addWidget(self.iso_edit, 1)
        iso_row.addWidget(browse_iso)
        layout.addLayout(iso_row)
        profile_notice = QLabel("Europe UCES01184 / 1.00 is validated. North America UCUS98668 is listed as unverified and remains disabled until compiled and tested.")
        profile_notice.setObjectName("notice")
        profile_notice.setWordWrap(True)
        layout.addWidget(profile_notice)

        layout.addWidget(self.heading("02  /  INSTALL LOCATION"))
        self.destination_edit = QLineEdit(str(Path.home() / "Games" / "Resistance Retribution Native"))
        browse_dest = QPushButton("Browse…")
        browse_dest.clicked.connect(self.choose_destination)
        dest_row = QHBoxLayout()
        dest_row.addWidget(self.destination_edit, 1)
        dest_row.addWidget(browse_dest)
        layout.addLayout(dest_row)
        dependencies = QLabel("Builds locally from your ISO. Requires CMake, Ninja, C++20, SDL2, FreeType, EGL/GLES and Python 3.")
        dependencies.setObjectName("muted")
        dependencies.setWordWrap(True)
        layout.addWidget(dependencies)

        layout.addWidget(self.heading("03  /  INSTALLATION LOG"))
        self.progress = QProgressBar()
        self.progress.setRange(0, 100)
        self.progress.setValue(0)
        layout.addWidget(self.progress)
        self.stage_label = QLabel("Ready")
        self.stage_label.setObjectName("muted")
        layout.addWidget(self.stage_label)
        self.output = QTextEdit()
        self.output.setReadOnly(True)
        self.output.setMinimumHeight(205)
        layout.addWidget(self.output, 1)

        footer = QHBoxLayout()
        self.launch_check = QCheckBox("Open game after install")
        footer.addWidget(self.launch_check)
        footer.addStretch(1)
        self.cancel_button = QPushButton("Cancel")
        self.cancel_button.setEnabled(False)
        self.install_button = QPushButton("Build & Install")
        self.install_button.setObjectName("primary")
        self.install_button.clicked.connect(self.begin_install)
        self.cancel_button.clicked.connect(self.cancel_install)
        footer.addWidget(self.cancel_button)
        footer.addWidget(self.install_button)
        self.launch_button = QPushButton("Launch Game")
        self.launch_button.setVisible(False)
        self.launch_button.clicked.connect(self.launch_game)
        footer.addWidget(self.launch_button)
        layout.addLayout(footer)

        self.setCentralWidget(root)
        self.setStyleSheet("""
            QWidget#root { background:#171a1b; color:#e2e2dc; }
            QLabel#eyebrow { color:#c49749; font-weight:700; letter-spacing:2px; }
            QLabel#title { color:#f0eee7; font-size:28px; font-weight:800; letter-spacing:1px; }
            QLabel#sub { color:#9ca09c; font-size:14px; }
            QLabel#notice { color:#d7c39a; background:#282720; border-left:3px solid #b38b42; padding:10px 12px; }
            QLabel#muted { color:#9ca09c; }
            QLabel { font-size:13px; }
            QFrame#divider { color:#363a39; }
            QLineEdit, QTextEdit { background:#202425; color:#e6e6df; border:1px solid #454a48; padding:8px; selection-background-color:#8b6b32; }
            QTextEdit { font-family:monospace; font-size:12px; }
            QPushButton { background:#2b3030; color:#e5e3da; border:1px solid #555a57; padding:9px 16px; font-weight:600; }
            QPushButton:hover { background:#353a39; border-color:#b68e49; }
            QPushButton#primary { background:#82652f; color:#fff; border:1px solid #ba944c; }
            QPushButton#primary:hover { background:#98783a; }
            QPushButton:disabled { color:#727773; background:#222525; border-color:#363a39; }
            QProgressBar { background:#202425; border:1px solid #454a48; height:14px; text-align:center; color:#ddd; }
            QProgressBar::chunk { background:#9a7939; }
            QCheckBox { color:#c9cac4; spacing:8px; }
        """)

    @staticmethod
    def heading(text: str) -> QLabel:
        label = QLabel(text)
        label.setStyleSheet("color:#b28d4c; font-size:12px; font-weight:700; letter-spacing:1px; padding-top:3px")
        return label

    def choose_iso(self):
        path, _ = QFileDialog.getOpenFileName(self, "Select original game image", str(Path.home()), "Game images (*.iso *.zip *.7z);;All files (*)")
        if path:
            self.iso_edit.setText(path)

    def choose_destination(self):
        path = QFileDialog.getExistingDirectory(self, "Select an empty install directory", self.destination_edit.text())
        if path:
            self.destination_edit.setText(path)

    def begin_install(self):
        iso, dest = Path(self.iso_edit.text()).expanduser(), Path(self.destination_edit.text()).expanduser()
        if not self.iso_edit.text().strip():
            QMessageBox.warning(self, "Original ISO required", "Select your original Resistance: Retribution ISO first.")
            return
        try:
            if dest.exists() and any(dest.iterdir()):
                QMessageBox.warning(self, "Choose an empty directory", "The installer will not replace existing files. Choose an empty directory.")
                return
        except OSError as exc:
            QMessageBox.critical(self, "Installation path error", str(exc))
            return
        self.output.clear()
        self.progress.setValue(0)
        self.install_button.setEnabled(False)
        self.cancel_button.setEnabled(True)
        self.launch_button.setVisible(False)
        self.worker = InstallWorker(iso, dest)
        self.worker.log.connect(self.append_log)
        self.worker.progress.connect(self.update_progress)
        self.worker.finished_ok.connect(self.install_succeeded)
        self.worker.failed.connect(self.install_failed)
        self.worker.start()

    def append_log(self, text: str):
        self.output.append(text)

    def update_progress(self, value: int, stage: str):
        self.progress.setValue(value)
        self.stage_label.setText(stage)

    def cancel_install(self):
        if self.worker:
            self.worker.cancel()
            self.stage_label.setText("Stopping current build command…")
            self.cancel_button.setEnabled(False)

    def install_failed(self, error: str):
        self.install_button.setEnabled(True)
        self.cancel_button.setEnabled(False)
        self.stage_label.setText("Cancelled" if "cancelled" in error.lower() else "Installation failed")
        self.append_log(f"ERROR: {error}")
        if "cancelled" not in error.lower():
            QMessageBox.critical(self, "Installation failed", error)

    def install_succeeded(self, launch: str):
        self.launch_path = Path(launch)
        self.cancel_button.setEnabled(False)
        self.stage_label.setText("Installed. Your existing saves and settings were not changed.")
        self.launch_button.setVisible(True)
        self.install_button.setEnabled(True)
        if self.launch_check.isChecked():
            self.launch_game()

    def launch_game(self):
        if self.launch_path and self.launch_path.exists():
            subprocess.Popen([str(self.launch_path)], cwd=self.launch_path.parent)
        else:
            QMessageBox.warning(self, "Launch unavailable", "The installed launcher was not found.")


def main() -> int:
    app = QApplication(sys.argv)
    app.setApplicationName("STRASHII Recomp Installer")
    app.setOrganizationName("Tsukune Recomp Project")
    app.setFont(QFont("Noto Sans", 10))
    window = InstallerWindow()
    window.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())

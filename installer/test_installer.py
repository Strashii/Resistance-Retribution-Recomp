import tempfile
import unittest
import shutil
from pathlib import Path

from strashii_installer import EU_PROFILE, PROFILE_DATA, parse_sfo, verify_disc

ROOT = Path(__file__).resolve().parents[1]
EXTRACTED = ROOT / "dev/psp/games/resistance/root/disc"


def minimal_disc(parent: Path) -> Path:
    disc = parent / "disc"
    required = [EU_PROFILE["guest_executable"], *EU_PROFILE["modules"]]
    for relative in ["PSP_GAME/PARAM.SFO", *required]:
        source, target = EXTRACTED / relative, disc / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    return disc


class InstallerProfileTests(unittest.TestCase):
    def test_european_identity_and_guest_hash_match_validated_profile(self):
        profile, hashes = verify_disc(EXTRACTED)
        self.assertEqual(profile["disc_id"], "UCES01184")
        self.assertEqual(profile["disc_version"], "1.00")
        self.assertEqual(hashes[profile["guest_executable"]], profile["guest_sha256"])
        self.assertIn("PSP_GAME/USRDIR/RS_PVP/RSPVP.PRX", hashes)

    def test_north_american_candidate_is_explicitly_disabled(self):
        candidate = next(p for p in PROFILE_DATA["profiles"] if p["disc_id"] == "UCUS98668")
        self.assertFalse(candidate["enabled"])
        self.assertFalse(candidate["validated"])
        self.assertFalse(candidate["guest_sha256"])

    def test_north_american_iso_is_rejected_with_unverified_notice(self):
        with tempfile.TemporaryDirectory() as temp:
            disc = minimal_disc(Path(temp))
            sfo = disc / "PSP_GAME/PARAM.SFO"
            sfo.write_bytes(sfo.read_bytes().replace(b"UCES01184", b"UCUS98668"))
            with self.assertRaisesRegex(ValueError, "not enabled.*No USA ISO has been compiled and play-tested"):
                verify_disc(disc)

    def test_different_disc_version_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            disc = minimal_disc(Path(temp))
            sfo = disc / "PSP_GAME/PARAM.SFO"
            sfo.write_bytes(sfo.read_bytes().replace(b"1.00", b"1.01"))
            with self.assertRaisesRegex(ValueError, "disc version 1.01"):
                verify_disc(disc)

    def test_modified_module_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            disc = minimal_disc(Path(temp))
            module = disc / "PSP_GAME/USRDIR/RS_PVP/RSPVP.PRX"
            changed = bytearray(module.read_bytes())
            changed[-1] ^= 0x01
            module.write_bytes(changed)
            with self.assertRaisesRegex(ValueError, "Unsupported executable revision.*RSPVP.PRX"):
                verify_disc(disc)

    def test_modified_executable_revision_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            disc = Path(temp) / "disc"
            (disc / "PSP_GAME/USRDIR/RS_PVP").mkdir(parents=True)
            for relative in (EU_PROFILE["guest_executable"], *EU_PROFILE["modules"]):
                target = disc / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                source = EXTRACTED / relative
                target.write_bytes(source.read_bytes())
            target = disc / EU_PROFILE["guest_executable"]
            content = bytearray(target.read_bytes())
            content[-1] ^= 0x01
            target.write_bytes(content)
            (disc / "PSP_GAME/PARAM.SFO").write_bytes((EXTRACTED / "PSP_GAME/PARAM.SFO").read_bytes())
            with self.assertRaisesRegex(ValueError, "Unsupported executable revision"):
                verify_disc(disc)

    def test_sfo_has_revision_metadata(self):
        meta = parse_sfo(EXTRACTED / "PSP_GAME/PARAM.SFO")
        self.assertEqual(meta["DISC_ID"], "UCES01184")
        self.assertEqual(meta["DISC_VERSION"], "1.00")


if __name__ == "__main__":
    unittest.main()

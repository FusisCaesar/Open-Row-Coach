"""Run with python tests/test_sign_oar.py. Keys and app fixtures live only in memory."""

import hashlib
from pathlib import Path
import struct
import sys
import unittest

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import sign_oar


def private_pem(curve):
    return ec.generate_private_key(curve).private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()
    )


class SignOarTest(unittest.TestCase):
    def setUp(self):
        self.key = sign_oar.load_key(private_pem(ec.SECP256R1()))
        self.pin = sign_oar.public_hex(self.key)
        self.image = b"\xe9" + bytes(11) + b"\x09\x00" + bytes(18) + b"\x32\x54\xcd\xab" + bytes(1024)

    def sign(self, version="1.10.2"):
        return sign_oar.sign_header(self.image, version, self.key, self.pin)

    def test_firmware_wire_layout_and_signature(self):
        header = self.sign()
        self.assertEqual(len(header), 132)
        self.assertEqual(header[:8], b"OARP\x01\x01\x01\x01")
        self.assertEqual(int.from_bytes(header[8:12], "little"), len(self.image))
        self.assertEqual(header[12:36], b"1.10.2".ljust(24, b"\0"))
        self.assertEqual(header[36:68], hashlib.sha256(self.image).digest())
        self.assertRegex(self.pin, r"^04[0-9a-f]{128}$")
        pub = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), bytes.fromhex(self.pin))

        def verify(h):
            der = utils.encode_dss_signature(int.from_bytes(h[68:100], "big"), int.from_bytes(h[100:], "big"))
            pub.verify(der, h[:68], ec.ECDSA(hashes.SHA256()))

        verify(header)
        for i in (0, 4, 5, 6, 7, 8, 12, 35, 36, 67, 68, 100):
            with self.subTest(offset=i), self.assertRaises(InvalidSignature):
                verify(header[:i] + bytes([header[i] ^ 1]) + header[i + 1:])

    def test_reject_bad_key(self):
        for pin in ("", "04" + "00" * 64, "not a public key"):
            with self.subTest(pin=pin), self.assertRaises(ValueError):
                sign_oar.sign_header(self.image, "1.0.0", self.key, pin)
        with self.assertRaises(ValueError):
            sign_oar.load_key(private_pem(ec.SECP384R1()))
        with self.assertRaises(ValueError):
            sign_oar.load_key(b"")

    def test_canonical_stable_versions_only(self):
        for version in ("", "dev", "v1.0.0", "1.2", "1.2.3.4", "01.2.3", "1.02.3", "1.2.03",
                        "1.2.3-rc.1", "1.2.3+local", "1.2.3\0", "1.2.3\n", "１.2.3",
                        "4294967296.0.0", "4294967295.4294967295.11"):
            with self.subTest(version=version), self.assertRaises(ValueError):
                self.sign(version)
        self.assertEqual(len(self.sign("4294967295.4294967295.0")), 132)

    def test_wrong_image_type_or_size(self):
        for image in (b"", bytes(128), self.image[:12] + b"\x00\x00" + self.image[14:],
                      self.image[:32] + bytes(32), self.image + bytes(0x330000)):
            with self.subTest(size=len(image)), self.assertRaises(ValueError):
                sign_oar.sign_header(image, "1.0.0", self.key, self.pin)

    def test_standard_layout_only(self):
        def entry(kind, subtype, start, size):
            return struct.pack("<HBBII20x", 0x50AA, kind, subtype, start, size)

        first = entry(1, 2, 0x9000, 0x5000) + entry(0, 0x10, 0x10000, 0x330000)
        sign_oar.check_layout(first + entry(0, 0x11, 0x340000, 0x330000) + b"\xff" * 32)
        for second in (b"", entry(1, 0x40, 0x340000, 0x4B0000), entry(0, 0x11, 0x340000, 0x320000)):
            with self.subTest(second=second), self.assertRaises(ValueError):
                sign_oar.check_layout(first + second)

    def test_platformio_images_when_available(self):
        # Use the staged release in CI before the signing secret is loaded,
        # and the local PlatformIO outputs on a development machine.
        root = Path(__file__).resolve().parents[1]
        folder = root / "web" / "firmware"
        builds = root / "stick" / ".pio" / "build"
        prefix, factory = "sticks3.", "sticks3.factory.bin"
        if not (folder / "sticks3.firmware.bin").exists():
            folder, prefix, factory = builds / "sticks3", "", "firmware.factory.bin"
        app = folder / f"{prefix}firmware.bin"
        if not app.exists():
            self.skipTest("no StickS3 build or staged installer")
        sign_oar.check_layout((folder / f"{prefix}partitions.bin").read_bytes())
        image = app.read_bytes()
        header = sign_oar.sign_header(image, "1.2.3", self.key, self.pin)
        self.assertEqual(header[36:68], hashlib.sha256(image).digest())
        with self.assertRaises(ValueError):
            sign_oar.sign_header((folder / factory).read_bytes(), "1.2.3", self.key, self.pin)

    def test_calibration_factory_image_is_usb_only(self):
        root = Path(__file__).resolve().parents[1]
        staged = root / "web" / "firmware"
        if (staged / "sticks3.firmware.bin").exists():
            factory = staged / "sticks3_cal.factory.bin"
        else:
            factory = root / "stick" / ".pio" / "build" / "sticks3_cal" / "firmware.factory.bin"
            if not factory.exists():
                self.skipTest("no calibration build or staged installer")
        image = factory.read_bytes()
        partitions = image[0x8000:0x9000]
        recorder = struct.pack("<HBBII16s", 0x50AA, 1, 0x40, 0x340000, 0x4B0000, b"oarcal")
        self.assertIn(recorder, partitions)
        self.assertEqual(image[0x10000:0x10001], b"\xe9")
        with self.assertRaises(ValueError):
            sign_oar.check_layout(partitions)


if __name__ == "__main__":
    unittest.main()

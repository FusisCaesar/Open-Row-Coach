"""Sign only the staged standard StickS3 app. See docs/oar-signing.md."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import struct

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils


PREFIX = struct.Struct("<4sBBBBI24s32s")  # oarpkg::Header up to signature
SLOT_SIZE = 0x330000


def load_key(pem):
    key = serialization.load_pem_private_key(pem, password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
        raise ValueError("Expected a P-256 signing key")
    return key


def public_hex(key):
    return key.public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
    ).hex()


def check_layout(partitions):
    """Check both app entries, not just app0 (also present on the calibration build)."""
    apps = []
    for offset in range(0, len(partitions) - 31, 32):
        magic, kind, subtype, start, size = struct.unpack_from("<HBBII", partitions, offset)
        if magic != 0x50AA:
            break
        if kind == 0:
            apps.append((subtype, start, size))
    if apps != [(0x10, 0x10000, SLOT_SIZE), (0x11, 0x340000, SLOT_SIZE)]:
        raise ValueError("Expected the standard StickS3 dual-slot partition table")


def sign_header(image, version, key, pin):
    if not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version) or \
            len(version) > 23 or any(int(n) > 0xFFFFFFFF for n in version.split(".")):
        raise ValueError("Expected a stable major.minor.patch version")
    # ESP image header (chip ID 9 = S3), then segment header and esp_app_desc_t.
    if not (36 <= len(image) <= SLOT_SIZE and image[0] == 0xE9 and image[12:14] == b"\x09\x00"
            and image[32:36] == struct.pack("<I", 0xABCD5432)):
        raise ValueError("Expected an ESP32-S3 application image fitting one OTA slot")
    if pin.strip().lower() != public_hex(key):
        raise ValueError("The signing key does not match OAR_PUBLIC_KEY_HEX")
    prefix = PREFIX.pack(b"OARP", 1, 1, 1, 1, len(image), version.encode("ascii"),
                         hashlib.sha256(image).digest())
    signature = key.sign(prefix, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(signature)
    return prefix + r.to_bytes(32, "big") + s.to_bytes(32, "big")


def publish(folder, tag, pem, pin):
    # Never accept a caller-selected app filename, factory image or calibration build.
    output = folder / "sticks3.ota"
    output.unlink(missing_ok=True)
    check_layout((folder / "sticks3.partitions.bin").read_bytes())
    image = (folder / "sticks3.firmware.bin").read_bytes()
    output.write_bytes(sign_header(image, tag.removeprefix("v"), load_key(pem), pin))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--public-key", action="store_true", help="print only the public pin")
    args = parser.parse_args()
    pem = os.environ["OAR_SIGNING_KEY_PEM"].encode("ascii")
    if args.public_key:
        print(public_hex(load_key(pem)))
    else:
        publish(Path("web/firmware"), os.environ["FW_VERSION"], pem, os.environ["OAR_PUBLIC_KEY_HEX"])

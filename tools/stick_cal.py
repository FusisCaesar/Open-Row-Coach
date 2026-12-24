"""Read one StickS3 calibration log over USB. Downloads never erase the stick.

  python tools/stick_cal.py COM11 --status
  python tools/stick_cal.py COM11
  python tools/stick_cal.py COM11 --erase 4BE3
"""
import argparse
import csv
import os
import struct
import sys
import time
import zlib

# CAL1: stick/src/oar_calibration.h. Time on the stick is not Tab5 session time.
HEADER = struct.Struct("<4sIHHIQ36s")
SAMPLE = struct.Struct("<I9hH")
BLOCK_SIZE = 1024
PER_BLOCK = 40


def request(port, command, timeout=3):
    port.write(b"K" + command.encode("ascii") + b"\n")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        # The normal stick status and battery messages share this port.
        line = port.readline().decode("ascii", "replace").strip()
        if not line.startswith("[cal] "):
            continue
        if line.startswith("[cal] ERR"):
            raise RuntimeError(line)
        return line[6:]
    raise TimeoutError("No calibration reply. Check the USB port and sticks3_cal firmware.")


def status(port):
    reply = request(port, "?").split()
    if len(reply) != 3 or len(reply[0]) != 4 or not reply[2].isdigit():
        raise RuntimeError("Invalid stick status")
    return reply[0], reply[1], int(reply[2])


def erase(port, stick, confirmation):
    if confirmation.upper() != stick:
        raise RuntimeError("Stick ID does not match. Nothing erased.")
    if request(port, "!" + stick, timeout=120) != "READY":
        raise RuntimeError("Could not prepare stick")


def download(port, stick, blocks):
    """Read indexed blocks, retrying a dropped or damaged USB response."""
    if not blocks:
        raise RuntimeError("No saved samples on this stick")
    data = bytearray()
    for i in range(blocks):
        for attempt in range(5):
            if attempt:
                port.reset_input_buffer()
            try:
                if request(port, str(i)) != f"DATA {i}":
                    continue
            except TimeoutError:
                continue
            block = port.read(BLOCK_SIZE)
            if len(block) != BLOCK_SIZE or zlib.crc32(block[:-4]) != int.from_bytes(block[-4:], "little"):
                continue
            magic, index, device, count, imu, start, build = HEADER.unpack_from(block)
            if magic != b"CAL1" or index != i or device != int(stick, 16) or not 1 <= count <= PER_BLOCK:
                raise RuntimeError(f"Unexpected block {i} from stick {stick}")
            if not i:
                metadata = (imu, start, build)
            if (imu, start, build) != metadata or (count < PER_BLOCK and i != blocks - 1):
                raise RuntimeError("Inconsistent recording; not combining different logs")
            data.extend(block[HEADER.size:HEADER.size + count * SAMPLE.size])
            break
        else:
            raise RuntimeError(f"Block {i} incomplete or failed CRC. Log retained on stick.")
        if (i + 1) % 100 == 0:
            print(f"\r{stick}: {i + 1}/{blocks} blocks", end="", flush=True)
    return data, imu, start, build.split(b"\0", 1)[0].decode("ascii")


def write_csv(stream, stick, data, imu, start, build):
    out = csv.writer(stream)
    out.writerow(["stick", "elapsed_s", "stick_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
                  "angle_deg", "feather_deg", "tilt_deg", "stroke_count", "imu_type", "build"])
    for us, ax, ay, az, gx, gy, gz, angle, feather, tilt, strokes in SAMPLE.iter_unpack(data):
        angles = ["" if v == -32768 else v / 10 for v in (angle, feather, tilt)]
        out.writerow([stick, f"{us / 1e6:.6f}", start + us, ax / 2048, ay / 2048, az / 2048,
                      gx / 16, gy / 16, gz / 16, *angles, strokes, imu, build])


def main():
    from tab5serial import open_port

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--out", default="recordings/calibration", help="CSV output directory")
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--status", action="store_true", help="only show stick ID and log state")
    options.add_argument("--erase", metavar="ID", help="permanently erase this stick's calibration log")
    args = parser.parse_args()
    with open_port(args.port, timeout=1) as port:
        stick, state, blocks = status(port)
        print(f"{stick}: {state}, {blocks} saved blocks")
        if args.status:
            return
        if args.erase:
            erase(port, stick, args.erase)
            print(f"{stick}: erased and READY")
            return
        if state in ("PARTIAL", "ERROR"):
            print("Warning: incomplete log; downloading verified blocks only.")
        recording = download(port, stick, blocks)
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, f"stick_{stick}_{time.strftime('%Y%m%d_%H%M%S')}.csv")
    with open(path, "x", encoding="utf-8", newline="") as stream:
        write_csv(stream, stick, *recording)
    print(f"\r{path}: {len(recording[0]) // SAMPLE.size} samples. Log retained on stick.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as exc:
        sys.exit(f"[cal] {exc}")

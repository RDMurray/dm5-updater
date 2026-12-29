"""Command-line entry point for the Olympus DM-5 firmware stage."""

import argparse
import hashlib
import sys
import time
from contextlib import ExitStack, nullcontext
from dataclasses import dataclass
from pathlib import Path

from dm5_linux import FAT_TYPES, Linux, StagingError
from dm5_scsi import PREPARE, Recorder, SgTransport, UncertainCompletion, UpdateError

# Device profiles: E0 0B DeviceID is the detection key (LS-100 USB PID
# unknown; any Olympus MSC volume is probed and gated by DeviceID).
DEVICES = {
    "dm5": {
        "label": "Olympus DM-5", "device_id": 21,
        "filename": "t2020_firm.bin", "part1_max_bytes": 137086 * 512,
        "images": {
            (14242828, "1a47a53e0913efe23b78a89a48d5458b2b98b2b1455f266c55449b5c786410e9"): "1.30",
            (14619660, "d61c30b2bd1973f9ae43f72286cad16d26bb79fbfaa09bf3d64e9306ebcd640b"): "1.51",
        },
    },
    "ls100": {
        "label": "Olympus LS-100", "device_id": 29,
        "filename": "t4018_firm.bin", "part1_max_bytes": 130945 * 512,
        "images": {
            (16438284, "8be8db7e95d83dd65db5b75323a2a1165bfe4de945bfc69aa646fecd1700baa3"): "1.40",
        },
    },
}
DEVICE_BY_ID = {profile["device_id"]: name for name, profile in DEVICES.items()}
IMAGES = DEVICES["dm5"]["images"]
PART1_MAX_BYTES = DEVICES["dm5"]["part1_max_bytes"]
SDRAM_RESET_VECTOR = b"\x18\xf0\x9f\xe5"  # ldr pc, [pc, #0x18]


@dataclass(frozen=True)
class Firmware:
    version: str
    digest: str
    data: bytes
    device: str = "dm5"

    @property
    def filename(self):
        return DEVICES[self.device]["filename"]


def validate_custom_firmware(data, device="dm5"):
    cap = DEVICES[device]["part1_max_bytes"]
    if len(data) <= 0x1004 or len(data) > cap:
        raise UpdateError(
            f"custom firmware size ({len(data)} bytes) must be between 4,101 and "
            f"{cap} bytes (Partition 1 capacity)"
        )
    if data[3] != 0xEB:
        raise UpdateError("custom firmware failed sanity check: missing ARM Stage-1 branch at offset 0x0")
    if data[0x1000:0x1004] != SDRAM_RESET_VECTOR:
        raise UpdateError("custom firmware failed sanity check: missing ARM SDRAM reset vector at offset 0x1000")


def read_firmware(path, allow_custom=False, device=None):
    # Read enough to recognise any model's stock image, so a conflicting
    # --device is reported as such instead of falling back to custom.
    max_read = max(size for profile in DEVICES.values()
                   for size, _ in profile["images"])
    if allow_custom:
        caps = [DEVICES[device]["part1_max_bytes"]] if device else [
            profile["part1_max_bytes"] for profile in DEVICES.values()]
        max_read = max(max_read, max(caps))
    try:
        with path.open("rb") as stream:
            data = stream.read(max_read + 1)
    except OSError as exc:
        raise UpdateError(f"reading firmware {path}: {exc}") from exc
    digest = hashlib.sha256(data).hexdigest()
    for name, profile in DEVICES.items():
        version = profile["images"].get((len(data), digest))
        if version is not None:
            if device is not None and device != name:
                raise UpdateError(
                    f"firmware is the known {profile['label']} {version} image "
                    f"but --device {device} was selected; refusing to stage")
            return Firmware(version, digest, data, device=name)
    if not allow_custom:
        known = ", ".join(f"{profile['label']} "
                          + "/".join(sorted(profile['images'].values()))
                          for profile in DEVICES.values())
        raise UpdateError(f"firmware size or SHA-256 does not match a known image ({known})")
    # Unknown image: the target model must be explicit. The shared header
    # checks cannot tell a DM-5 image from an LS-100 one, and the two
    # models have different Partition 1 capacities.
    if device is None:
        raise UpdateError(
            "custom firmware requires an explicit target model: "
            "pass --device dm5 or --device ls100")
    validate_custom_firmware(data, device=device)
    print(f"dm5-update: WARNING: using custom unverified firmware image "
          f"({len(data)} bytes, SHA-256 {digest})", file=sys.stderr)
    return Firmware("custom", digest, data, device=device)


def discover(linux, transport, stack, requested, writable):
    candidates = sorted(linux.mounts(), key=lambda m: (
        tuple(map(int, m.device.split(":"))), m.path,
    ))
    recorders = {}
    eligible = []
    diagnostics = []
    for mount in candidates:
        if mount.filesystem not in FAT_TYPES or mount.root != "/":
            continue
        if requested is not None and mount.path != requested:
            continue
        try:
            volume = linux.volume(mount)
            if volume is None:
                continue
            # Open and identify each LUN once. Keep the successful handle open.
            key = (volume.usb, volume.sg_node, volume.sg_rdev)
            if key not in recorders:
                with ExitStack() as handle_stack:
                    recorders[key] = None
                    handle = handle_stack.enter_context(transport.open(volume, writable))
                    recorder = Recorder(transport, handle)
                    device_id = recorder.identify()
                    if device_id not in DEVICE_BY_ID:
                        raise UpdateError(
                            f"E0 0B model ID: unsupported Olympus device "
                            f"{device_id} (expected DM-5=21 or LS-100=29)")
                    recorder.device = DEVICE_BY_ID[device_id]
                    stack.enter_context(handle_stack.pop_all())
                    recorders[key] = recorder
            if recorders[key] is not None:
                eligible.append((volume, recorders[key]))
        except (OSError, UpdateError) as exc:
            diagnostics.append(f"{mount.path}: {exc}")
    if not eligible:
        target = f" at {requested}" if requested is not None else ""
        details = f" ({'; '.join(diagnostics)})" if diagnostics else ""
        raise UpdateError(f"no matching mounted Olympus DM-5/LS-100 FAT volume{target}{details}")
    if len({volume.usb for volume, _ in eligible}) > 1:
        raise UpdateError("multiple Olympus recorders match; select one volume with --mount")
    return eligible


def choose_staging_volumes(eligible, firmware):
    if firmware.version == "1.30":
        return eligible[:1]
    # Multiple mountpoints of one partition still count as a single volume.
    by_device = {}
    for volume, recorder in sorted(eligible, key=lambda entry: entry[0].start_bytes):
        by_device.setdefault(volume.mount.device, (volume, recorder))
    return list(by_device.values())[:2]


def update(linux, eligible, firmware, sleep):
    for volume, recorder in eligible:
        if getattr(recorder, "device", "dm5") != firmware.device:
            raise UpdateError(
                f"firmware is for {DEVICES[firmware.device]['label']} but "
                f"recorder at {volume.mount.path} is "
                f"{DEVICES[recorder.device]['label']}; refusing to stage")
    staging_volumes = choose_staging_volumes(eligible, firmware)
    previous_recorder = None
    for index, (volume, recorder) in enumerate(staging_volumes):
        if recorder is not previous_recorder:
            recorder.preflight()
            previous_recorder = recorder
        try:
            linux.stage(volume, firmware)
        except StagingError as exc:
            if index + 1 == len(staging_volumes):
                raise
            print(f"dm5-update: {exc}. Trying the next volume.", file=sys.stderr)
        else:
            break

    usb = volume.usb
    known_devices = {volume.mount.device}
    known_devices.update(mount.device for mount in linux.recorder_mounts(usb, known_devices))
    block_size = volume.block_size
    read_cdb = recorder.baseline_read(volume.read_cdb, block_size)
    linux.unmount(volume, known_devices)
    sleep(2.2)
    sleep(0.2)
    linux.require_unmounted(usb, known_devices)

    recorder.require_good("E4 00 prepare", PREPARE, 256)
    recorder.wait_for_not_ready(read_cdb, block_size)
    sleep(2)
    linux.require_unmounted(usb, known_devices)
    try:
        recorder.start(sleep)
        print(f"Recorder accepted E4 03 for firmware {firmware.version}. "
              "Confirm the installed version on the recorder after reboot.", flush=True)
    finally:
        sleep(2)


def main(argv=None, *, linux=None, transport=None, sleep=time.sleep):
    parser = argparse.ArgumentParser(prog="dm5-update", description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    probe = commands.add_parser("probe", help="identify mounted DM-5 volumes")
    install = commands.add_parser("update", help="stage and submit a verified firmware image")
    install.add_argument("--firmware", type=Path, required=True, metavar="FILE")
    install.add_argument("--device", choices=sorted(DEVICES), default=None,
                         help="target device (required for custom images; "
                              "stock images are recognised by SHA-256)")
    install.add_argument("--allow-custom-image", action="store_true",
                         help="allow flashing a custom/dual-boot firmware image (enforces Partition 1 bounds & header checks)")
    for command in (probe, install):
        command.add_argument("--mount", type=Path, metavar="PATH",
                             help="select a single mounted FAT volume root")
    args = parser.parse_args(argv)
    linux = Linux() if linux is None else linux
    transport = SgTransport() if transport is None else transport
    updating = args.command == "update"
    try:
        with (linux.lock() if updating else nullcontext()), ExitStack() as stack:
            firmware = read_firmware(args.firmware, allow_custom=args.allow_custom_image, device=args.device) if updating else None
            requested = args.mount.resolve() if args.mount is not None else None
            eligible = discover(linux, transport, stack, requested, updating)
            if updating:
                update(linux, eligible, firmware, sleep)
            else:
                for volume, recorder in eligible:
                    label = DEVICES[getattr(recorder, "device", "dm5")]["label"]
                    print(f"{label} at {volume.mount.path} ({volume.sg_node}, "
                          f"partition offset {volume.start_bytes} bytes)")
    except UncertainCompletion as exc:
        print(f"dm5-update: {exc}. Check the recorder before attempting another update.",
              file=sys.stderr)
        return 2
    except (OSError, UpdateError) as exc:
        print(f"dm5-update: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("dm5-update: interrupted", file=sys.stderr)
        return 130
    return 0

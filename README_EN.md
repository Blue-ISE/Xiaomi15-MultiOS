# Xiaomi15-MultiOS

[简体中文](README.md) · [Architecture and dependencies](ARCHITECTURE.md) · [Development history](DEVELOPMENT.md) · [Test evidence](VERIFICATION.md) · [Roadmap](ROADMAP.md)

Two Android installations on a single Xiaomi 15 can draw space from one physical pool while keeping their filesystems and credentials separate. The original experiment used **one** China-market Xiaomi 15 (dada, SM8750, ARM64, 512 GB).

**Source release for research.** The repository contains selected components and patches. It cannot produce a flashable phone image on its own. Pool exhaustion can cause I/O and filesystem checkpoint errors. Do not install the switch module on an unprepared phone or use a phone containing irreplaceable data for experiments.

## What runs where

| Layer | Original test setup |
| --- | --- |
| Slot A | NexusHyper 4.1.2, HyperOS 4, OS4.0.0.22.XOCCNXM, Android 17 |
| Slot B | PixelOS 17.0, dada build 20261023-0709 |
| Storage | One 440 GiB dm-thin data pool, 1 GiB of mapping metadata, 1 MiB chunks. Each logical volume exposes 440 GiB. |
| Filesystems | Separate F2FS volumes, file-based encryption and separate Android metadata locations |
| Kernel | Android Common Kernel 6.6.118, 4 KiB pages, device-specific patches and Clang r510928 |
| Switching | KernelSU WebUI module 1.0.2, vendor BootControl and a readback check |

Only one Android installation runs at a time. The two logical sizes do not add up to 880 GiB of physical space. The design assumes trusted low-level software on both sides. It does not establish isolation against an adversarial privileged OS.

## What was observed

**Both directions failed on actual hardware during development.** After running B, A failed to boot. A later attempt reached storage activation but failed during metadata key handling. The initial global key cleanup path was a risk. No trace established that B had executed that operation on first boot.

In the other direction, A's inactive-slot reuse map covered ten B partition ranges. Three B boot components matched all-zero content. The evidence does not support a symmetric ten-partition claim for A. During recovery and credential work, each installation's data environment was rebuilt separately. The project has no demonstrated in-place migration for existing credentials.

On November 9, 2026, separate B → A → B samples showed credential-encrypted storage unlocked and the expected per-system markers intact. The operator also confirmed switching both ways in the WebUI and reaching a usable desktop with each system's password. A late check aimed at B found A already active and was excluded.

On November 10, after each user had unlocked the phone, the FUSE and storage service readings agreed within each session. Available space was approximately 258.50 GB on A and 258.45 GB on B at different times. A separate offline experiment showed physical pool usage changing across writes, deletion, trim and refill. These results cover reporting. They do not guarantee that every accepted write can finish under pressure.

## Reproduce the host checks

Use Python 3.11+, Node.js 22+, Bash and GCC from the repository root. The Windows shell tests expect Git for Windows in its default location. The WebUI test uses an experimental Node flag. No connected phone is needed.

```sh
python -B -X utf8 -m unittest discover -s Tests/host -p "test_*.py"
node --experimental-vm-modules Tests/host/test_ksu_switch_webui.cjs
```

The switch tests substitute the BootControl and reboot boundaries. Some tests require Linux, additional build dependencies or externally supplied fixtures. Review skipped cases before making a claim about coverage. To package the module locally without installing it, run the following command.

```sh
python -B -X utf8 MultiOS/slot_manager/build_ksu_module.py
```

The output goes to `out/ksu/`. The SDK and AIDL pins live in [sources.json](MultiOS/slot_manager/ksu/third_party/sources.json). See [host dependencies](docs/testing.md) and [source revisions and input hashes](ARCHITECTURE.md). Firmware, signing material, device-specific profiles, full kernel trees, virtual disks and the original installation workflow are excluded.

## Where to read the code

1. [Startup](MultiOS/startup) and [volume activation](MultiOS/storage/native) handle mappings and readiness. [Deployment policies](MultiOS/deployment) cover slot reuse, credential isolation and version-specific integration.
2. [Kernel patches](BuildSystem/build_os4/patches) and [Android framework changes](MultiOS/storage/android) limit reported internal free space. [Switch logic](MultiOS/slot_manager/ksu/lib/bootcontrol.sh) checks the selected slot and boot state.
3. The [storage protection experiment](docs/storage-protection.md) in `main` adds dm-thin backing leases, F2FS allocation limits and an experimental asynchronous growth step. To check the algorithms, run `python -B -X utf8 -m unittest discover -s Tests/host -p "test_backing_core.py" -v`. The tests check the extracted headers against the patches and exercise the C algorithms. Full kernel and device validation remain open.

Please report versions, expected behavior, failure stage and a minimal reproducible input. Omit hardware identifiers, credentials, raw device logs and firmware images.

For external contributions, work in your own fork and submit a pull request for maintainer review. Target `main` for all changes, including experimental storage work. See [contribution guidelines](CONTRIBUTING.md). Please report security concerns privately using [the security policy](SECURITY.md).

## Credits and licensing

Created and maintained by [@Blue-ISE](https://github.com/Blue-ISE) · [Repository](https://github.com/Blue-ISE/Xiaomi15-MultiOS) · [Attribution and contact](AUTHORS.md)

Copyright 2026 Xiaomi15-MultiOS Contributors

Thanks to the Linux, Android, Xiaomi, NexusHyper, PixelOS, KernelSU, Team Win, TWRP-Test, YuKongA and storage tooling communities. The [dependency table](ARCHITECTURE.md) identifies the role and revision of each recorded upstream. See [NOTICE](NOTICE), [Apache-2.0](LICENSE), [GPL-2.0-only](LICENSES/GPL-2.0-only.txt) and [third-party notices](MultiOS/slot_manager/ksu/third_party/NOTICE.md) for scope and attribution.

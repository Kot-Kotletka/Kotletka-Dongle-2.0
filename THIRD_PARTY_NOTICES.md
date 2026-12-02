# Notices and provenance

Kotletka Dongle 2.0 is an independent, unofficial firmware for the nRF52840
USB radio dongle used with Valve/HTC "Watchman" VR trackers. It is not made,
endorsed or supported by Valve Corporation, HTC or Nordic Semiconductor.
"Valve", "SteamVR" and "Index" are trademarks of Valve Corporation.

## Where each part of the source comes from

| Path | Origin |
|---|---|
| `firmware/cat_*.c`, `src/cat_*.h` | Written for this project: SOF sync, hop anchor, stored settings and erase journal, key store writer, RX guard, power, amplifier, diagnostics. |
| `src/air_*`, `src/nrf_esb_*`, `src/stock_*`, `src/main.c`, `src/hal_nrf.c`, `firmware/stock_*`, `firmware/sdk_*`, `firmware/startup.c` | Reconstructed in C from the behaviour of the stock Valve dongle application (`temp_app_stamped.bin`, 172,672 bytes, SHA-256 in `reference/stock-reference.json`), then changed by this project. Comments cite stock addresses where the behaviour was taken from. The aim is behavioural compatibility with the trackers, not a byte-identical copy. |
| `firmware/vendor/` | Nordic nRF5 SDK 15.2.0 files with the changes listed in `firmware/vendor/provenance.json`. Each file keeps its Nordic copyright and licence header. |
| `notices/nRF5_SDK/` | Unchanged licence texts from the Nordic nRF5 SDK 15.2.0 archive. |

No Valve binary, key or tool is part of this repository. The build does not
read the stock image.

## Not part of this repository

These are downloaded by `tools/bootstrap_dependencies.py`, checked against the
SHA-256 values in `dependencies.lock.json`, and keep their own licences:

* Nordic nRF5 SDK 15.2.0, including the prebuilt CryptoCell library
  `libnrf_cc310_softfp_0.9.10.a` (Nordic licence, see `notices/nRF5_SDK/`).
  The library is linked unchanged; its SHA-256 is pinned in
  `firmware/sdk_components.json`.
* GNU Arm Toolchain 15.2.rel1 (GPL with the GCC runtime library exception).
* For tests only: Unicorn Engine (GPLv2), installed from `tests/requirements.txt`.

## Released images

The release files are built from this source by `build.py all --verify`, which
checks every image against `reference/builds.json`. They contain Nordic SDK
code under the Nordic licence. The USB device keeps the stock vendor and
product IDs (28DE:2102) and manufacturer string, so SteamVR treats it as a
Watchman dongle; its product string is "Kotletka Dongle 2.0".

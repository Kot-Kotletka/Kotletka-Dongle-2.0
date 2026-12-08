<p align="right"><b>English</b> | <a href="README.ru.md">Русский</a></p>

<img src="assets/readme/banner.svg" width="900" alt="Kotletka Dongle 2.0: six dongles under their trackers take turns on one USB clock">

<h3 align="center">Firmware for nRF52840 SteamVR Dongles with USB synchronization</h3>

<p align="center">Make your own SteamVR Dongle (Vive Dongle, Watchman Dongle) for VIVE Tracker</p>

<p align="center">
  <a href="#download"><b>Download</b></a> ·
  <a href="#setup">Setup</a> ·
  <a href="#dongle-firmware-comparison">Firmware comparison</a> ·
  <a href="#tests">Tests</a> ·
  <a href="#building-from-source">Build</a>
</p>

## Dongle firmware comparison

Every 1.5 ms the tracker sends a data packet (DATA), and the dongle paired with it sends a reply (ACK). If the dongles are a few centimetres apart, a neighbouring dongle's reply (ACK) reaches the receiver many times stronger than the tracker's packet. If such a reply (ACK) falls into a dongle's receive window and their channels are ≤ 2 MHz apart, the tracker's packet is lost.

- **Stock Valve** — no synchronization: each dongle's tick runs from its own crystal. The ticks slowly drift apart, and the replies (ACK) of some dongles regularly fall into the receive windows of others.
- **Tundra SW** — the radio chips of one board are synchronized through a GPIO pin: at the start of every tick the main chip sends a pulse on this pin, and the other chips align the start of their tick to that pulse. Some chips start their tick together with the main chip, the others 0.75 ms later, so that the replies (ACK) of one set fall into the pause of the other. Different boards have no such link, and their ticks drift apart just as in Stock.
- **Kotletka Dongle 2.0** — the tick is synchronized over USB: once every 1 ms the computer sends an SOF frame to all USB devices, and every dongle adjusts its tick to it. The dongles need no wire or GPIO pins between them; it is enough to plug them into the same computer. The dongles are split into two groups: the second group starts its tick 0.75 ms after the first, so the replies (ACK) of one group fall into the pause of the other and stay out of its receive windows.

There are two groups because the tracker's packet and the reply (ACK) together take about 0.6 ms of the 1.5 ms tick, and this timing is set by the tracker firmware. Without overlap only two groups fit into a tick; three or four would need a rewritten tracker firmware. Two groups are enough. Dongles of different groups do not disturb each other because they receive at different times. Dongles of the same group receive at the same time, but on channels far from each other (see [Channels](#channels)).

<img src="assets/readme/firmwares-en.svg" width="900" alt="Dongle firmware comparison: Stock Valve Firmware, Tundra SW Firmware, Kotletka Dongle 2.0 Firmware. Red hatching marks an interference risk.">

## Channels

Each tracker and dongle pair uses 7 frequencies (channels) and moves to the next frequency every 1.5 ms. The channels are spread over the whole 2402–2480 MHz band, roughly one per 11 MHz, and the order of moving between them is shuffled. The channel set and the order are computed from the dongle ID; the starting channel is arbitrary.

- **Stock Valve, Tundra SW** — the dongles' channel sets and starting channels are independent, so in the same tick two pairs are often on channels ≤ 2 MHz apart. Then the reception is disturbed by the neighbouring tracker's packet or the neighbouring dongle's reply (ACK).
- **Kotletka Dongle 2.0** — dongles of the same group receive at the same time, so in every tick their channels must be far apart. For this, [Kotletka Coordinator 2.0](https://github.com/Kot-Kotletka/Kotletka-Coordinator-2.0) picks each dongle's group, ID and starting channel once.

<img src="assets/readme/channels-en.svg" width="900" alt="Channels of six dongles. In Stock and Tundra the channels are not coordinated, and at almost every moment some pair of dongles is ≤ 2 MHz apart. In Kotletka the channels are coordinated: within a group the channels are at least 9 MHz apart.">

## Tests

### First test: 7 trackers, 10 minutes

7 trackers ran for 10 minutes with each of three dongle setups:

- **Stock Valve** — nRF52840 dongles with the stock firmware;
- **Tundra SW** — Tundra SW3 and SW4 dongles;
- **Kotletka Dongle 2.0** — nRF52840 dongles with the Kotletka Dongle 2.0 firmware after Optimize.

<img src="assets/readme/tests-en.svg" width="900" alt="Missed IMU samples per minute for 7 trackers over 10 minutes: Stock Valve 1.575 %, Tundra SW 2.082 %, Kotletka Dongle 2.0 0.122 %. IMU pauses longer than 50 ms: 74, 1 and 0.">

Kotletka Dongle 2.0 misses 0.122 % of IMU samples: 13 times fewer than Stock Valve (1.575 %) and 17 times fewer than Tundra SW (2.082 %). The longest IMU pause is 16 ms against 290 and 278 ms.

### Second test: 13 trackers, SteamVR recording

13 trackers ran with each of two dongle setups:

- **Stock Valve** — nRF52840 dongles with the stock firmware;
- **Kotletka Dongle 2.0** — nRF52840 dongles with the Kotletka Dongle 2.0 firmware after Optimize.


https://github.com/user-attachments/assets/ac85f858-4c9f-4305-91b3-2987bbfaacf0


Over the last minute of the recording, Stock Valve missed 5.842 % of IMU samples, with 47 pauses longer than 50 ms, the longest 950 ms. Kotletka Dongle 2.0 missed 0.296 %, 20 times fewer, with 0 pauses longer than 50 ms, the longest 26 ms.

## Differences

| | Stock Valve | Tundra SW | **Kotletka Dongle 2.0** |
| --- | --- | --- | --- |
| Dongle synchronization | ❌ none | ⚠️ only within one board | ✅ all dongles in the computer, over USB |
| Channels of neighbouring dongles | ❌ can coincide | ❌ can coincide | ✅ coordinated |
| Transmitter power | fixed | fixed | ✅ adjustable, with a mode for the RFX2401C amplifier |
| Setup | not needed | not needed | once with [Kotletka Coordinator 2.0](https://github.com/Kot-Kotletka/Kotletka-Coordinator-2.0), then stored in the dongle |
| Source code | ❌ closed | ❌ closed | ✅ open |

## Download

Files are in [Releases](../../releases/latest):

| File | Board | Needed on the board | How to flash |
| --- | --- | --- | --- |
| `CAT_1.4.27_USB_DFU.zip` | nRF52840 | Nordic USB DFU bootloader and SoftDevice S140 6.1.1 | `nrfutil` over USB |
| `CAT_1.4.27_HOLYIOT21017_DFU.zip` | nRF52840 HOLYIOT-21017, RFX2401C amplifier | Nordic USB DFU bootloader and SoftDevice S140 6.1.1 | `nrfutil` over USB |
| `CAT_1.4.27_NANO.uf2` | nRF52840 nice!nano and other UF2 boards | UF2 bootloader (Adafruit) and SoftDevice S140 6.1.1 | copy the file to the board's drive |

## Setup

[Kotletka Coordinator 2.0](https://github.com/Kot-Kotletka/Kotletka-Coordinator-2.0) does the setup once: it writes a group, an ID and a starting channel into every dongle. The dongles keep these settings, so the Coordinator does not need to run while you play.

### 1. Flash the dongles

Take the file for your board from [Download](#download).

**Boards with the Nordic USB DFU bootloader** (`CAT_1.4.27_USB_DFU.zip`, `CAT_1.4.27_HOLYIOT21017_DFU.zip`):

- Install the classic nrfutil (pc-nrfutil); tested with 5.2.0.
- Put the board into its bootloader. On the nRF52840 Dongle press the RESET button: the red LED starts pulsing and a new COM port appears.
- Run the command with your file and your port:

```powershell
nrfutil dfu usb-serial -pkg CAT_1.4.27_USB_DFU.zip -p COM5
```

**Boards with the UF2 bootloader** (`CAT_1.4.27_NANO.uf2`):

- Press Reset twice quickly: a drive appears.
- Copy `CAT_1.4.27_NANO.uf2` to it. If the dongle does not appear afterwards, replug it.

### 2. Open Kotletka Coordinator 2.0

Plug the dongles into the computer and start [Kotletka Coordinator 2.0](https://github.com/Kot-Kotletka/Kotletka-Coordinator-2.0). All dongles appear in the table.

<img src="assets/readme/setup-open.svg" width="900" alt="Kotletka Coordinator 2.0 after flashing: six CAT dongles, synchronization off, no trackers paired">

### 3. Press Optimize

Press **Optimize**, tick **Select all** in the window and press **Optimize**.

The Coordinator picks a group, an ID and a starting channel for every dongle, writes them into the dongles, turns synchronization on and checks the result. While it writes, each dongle shows its state: **written** — the settings are written, **writing** — being written, **queued** — waiting in line.

When **Done** appears, press **Close**.

<img src="assets/readme/setup-optimize.svg" width="900" alt="Optimize: Select all, the settings are written into the dongles one by one, then Done and Close">

### 4. Pair the trackers

Press **Pair all** (or **Pair** in one dongle's row) and put the trackers into pairing mode one by one, as for normal pairing in SteamVR. While a dongle is looking for a tracker, a spinner turns on its button.

When all trackers are paired, every dongle shows its group (0 or 750) in the **SYNC** column and its tracker's serial number in the **Tracker** column.

<img src="assets/readme/setup-pair.svg" width="900" alt="Pair all: the trackers are paired one by one, every dongle shows its tracker's serial number">

## Building from source

Windows, Python 3.12. The first command downloads Nordic SDK 15.2.0 and the GNU Arm toolchain and checks their SHA-256. The `--verify` option compares the built files with the release files byte for byte.

```powershell
python tools/bootstrap_dependencies.py
python build.py all --verify
```

## Acknowledgements

- [ZuwaiiVR](https://github.com/ZuwaiiVR) — for the article [Advanced detailed overview](https://github.com/ZuwaiiVR/Watchman_V2_detailed/wiki/Advanced-detailed-overview): a detailed breakdown of the Watchman V2 dongle.
- [Codex](https://openai.com/codex/) and [Claude Code](https://claude.com/claude-code) — for help with developing the firmware and [Kotletka Coordinator 2.0](https://github.com/Kot-Kotletka/Kotletka-Coordinator-2.0).

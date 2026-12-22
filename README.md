# OpenOSC USB–UART Bridge R1 · ZT703S

**Experimental fork for the ZT703S only.** Use a PC serial terminal to talk to a logic-level UART while the scope displays both directions. The generator sends bytes to the target and CH1 receives the reply. R1 adds an optional instrument screen to the mode carousel.

[Bench results](docs/bridge/README.md) · [Build and test](docs/bridge/README.md#build-and-test) · [Upstream OpenOSC README](README.upstream.md) · [License](LICENSE)

| HEX + ASCII · LIVE | Text · HOLD |
|:---:|:---:|
| ![Commands and replies in HEX](docs/bridge/live.png) | ![Text history with independent positions](docs/bridge/txtHistory.png) |

These screenshots show the R1 LVGL interface with example data rendered on a PC. See also [HEX history](docs/bridge/hexHistory.png), [startup](docs/bridge/idle.png) and [the OFF screen captured on the ZT703S](docs/bridge/off-device.png).

## Check compatibility first

- R1 uses **115200 baud, 8N1** at 200 MHz. Use a PC to enter commands. There is no on-device command editor or preset sender.
- Check voltage compatibility before wiring. GEN is an uncalibrated analog output. Our unit measured about **2.50 V HIGH unloaded**. Check the target's input thresholds and absolute limits. Do not assume a 3.3 V or 5 V output.
- Use a low-voltage, common-ground logic UART only. Do not connect RS-232 or RS-485 lines directly. Check the ground potential, disable the 1 kHz reference and verify the jack before connecting. OFF does not guarantee zero volts or a high-impedance output.
- Use the ZT703S image only with compatible OpenOSC Recovery. Other models, including the ZT706S, are outside this test.

## Connect and run

1. With the target disconnected, select 200 MHz, enable the USB controller and turn on **Settings → Files & USB → USB → USB-UART Bridge**. The screen is hidden by default. Close any SCPI client and tap MODE until Bridge appears.
2. Connect the verified logic-level target as shown below. Do not connect supply rails or tie two outputs together.
3. Press **F1 Start**. GEN drives idle HIGH. Open the USB CDC port in a terminal at **115200, 8 data bits, no parity, 1 stop bit, no flow control**. While active, CDC carries raw bytes. SCPI commands sent here would reach the target.
4. Wait for traffic to finish, close the terminal and press **F1 Stop**. Check for OFF before leaving with MODE.

| Signal path | Connection |
|---|---|
| Target → PC · RX | Target TX → CH1 with a ×10 probe, 1.65 V threshold |
| PC → target · TX | GEN → 1 kΩ series resistor used on our bench → target RX |
| Reference | Instrument ground ↔ target ground |

## Controls

| Key | Function |
|---|---|
| F1 | Start or stop the bridge |
| F2 | Switch HEX + ASCII / TXT. In HOLD, return to the newest rows of the same snapshot |
| F3 | Freeze the display or resume LIVE. Forwarding continues during HOLD |
| ↑ / ↓ | Scroll both histories in HOLD. Hold to repeat. Each pane stops at its own boundary |
| F4 | Clear history and return to LIVE. Counters and transfer queues are preserved |

Each direction retains up to 128 bytes. HEX shows eight bytes per row. TXT wraps after 32 characters and treats CR, LF and CRLF as line endings. Other non-printable bytes appear as dots. A range such as 10–12/16 identifies the three visible rows. ERR combines error counters. Check both endpoints for data integrity.

## Install or roll back

Save your settings, back up the Recovery volume and keep a known-good ZT703S image. Disconnect probes and signal grounds. Leave only USB attached. Verify the downloaded image with `sha256sum -c SHA256SUMS` in the download folder.

Copy the verified OSC to `openosc/UPDATE` on the Recovery volume under an unused name such as `BR1.OSC`. Verify the copy, eject the volume, choose **UPDATE FIRMWARE** and confirm the model and version before installing. Check settings and outputs after startup. To roll back, repeat with the saved image.

Based on [bve/OpenOSC at 92e02dd](https://github.com/bve/OpenOSC/tree/92e02dd26b1789217b4de11b152190ed690398c1). This is an independent experimental build. [Upstream project](https://github.com/bve/OpenOSC) · [UART discussion #688](https://github.com/bve/OpenOSC/issues/688)

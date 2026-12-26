# OpenOSC USB–UART Bridge R2 for ZT703S

Use a PC terminal to talk to a microcontroller through your ZT703S. The scope shows commands and replies in separate panes. **Hold** freezes the display while bytes keep moving in both directions.

[Experimental release](https://github.com/icelord75/OpenOSC/releases/tag/v0.24.5-bridge-r2f) · [Bench results](docs/bridge/README.md) · [Upstream README](README.upstream.md) · [License](LICENSE)

| HEX + ASCII · Live | Text · Hold |
|:---:|:---:|
| ![HEX view with a temperature query and reply](docs/bridge/live.png) | ![Scrolling through earlier commands and replies](docs/bridge/txtHistory.png) |

*R2 interface rendered on a PC with example traffic.*

R1 ran at 115200 8N1. **R2** lets your terminal set the baud rate and frame, or you can lock both on the instrument. If you know the frame but have no idea how fast the board is talking, try **Detect**.

## Before connecting a board

**Experimental build for the STM32H7B0 ZT703S only.** Check your MCU and Recovery compatibility before installing. The GD32H737 variant and ZT706S are unsupported. This fork is based on [bve/OpenOSC at 3eac3c56](https://github.com/bve/OpenOSC/tree/3eac3c5617936fd26f39be992050d2c3da4250e4).

Use a low-voltage, non-inverted UART with a common ground. Never wire RS-232 or RS-485 directly. Check the ground potential before connecting USB and the target. Leave supply rails separate.

**Check GEN first.** GEN is an uncalibrated analog output. An earlier measurement on our unit gave about 2.5 V HIGH unloaded. Check your own output against the target's input limits and HIGH threshold. Disable the 1 kHz reference. GEN may be driven low in OFF and can float during Detect. Keep GEN disconnected until you need to transmit.

| Direction on screen | Wiring |
|---|---|
| RX · target to PC | Target TX → CH1, probe set to ×10. The decoder threshold is 1.65 V. |
| TX · PC to target | GEN → target RX. We used a 1 kΩ series resistor on our fixture. |
| Ground | Instrument GND ↔ target GND |

## First connection

1. With the target disconnected, enable the USB controller and **Settings → Files & USB → USB → USB-UART Bridge**. The mode is hidden by default. Tap **MODE** until Bridge appears.
2. Close any program using the instrument's serial port. Check the levels and wire the target as above. Keep the target quiet during startup.
3. Press **F1 Start**. GEN drives idle HIGH. Wait for USB to reconnect, then open the CDC port with flow control disabled. In **PC** mode your terminal sets the UART. Check the header before sending data.
4. To finish, let both directions drain, close the terminal and press **F1 Stop**. Wait for OFF before leaving with MODE.

While Bridge runs, CDC forwards raw bytes. **Any SCPI command sent to CDC goes to your target.** The release build blocks USBTMC commands while active. Instrument control returns after Stop.

## Select the rate and frame

| PC · default | Manual |
|---|---|
| Select the speed and frame in the terminal. To switch back to PC from OFF, press **F2 Baud → F2 PC → F1 Apply**. If Custom opens first, use F3 to return to the standard list. | From OFF, press **F2 Baud → F4 Frame**. Use ↑/↓ to choose a field and ←/→ to change it. Press **F1 Done**, choose the rate and press **F1 Apply**. A terminal can request different settings without moving the physical UART away from Manual. |

| Frame editor | Custom rates |
|:---:|:---:|
| ![Editing a 7E2 frame](docs/bridge/frame7E2.png) | ![Selecting a custom baud rate](docs/bridge/custom.png) |

*PC renders of the R2 menus. The header shows the applied settings until you press Apply.*

- **Frame** — 7 or 8 data bits, none/even/odd parity, 1 or 2 stop bits. Default 115200 8N1. Data is LSB first. In 7-bit modes only the low seven bits are sent and received bytes have bit 7 clear. Invalid parity or stop bits increment ERR and the character is discarded.
- **Standard rates** — 300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 57600 and 115200.
- **Custom** — 14400, 28800, 31250, 74880 and 76800. Choose **Enter value** for [integer entry](docs/bridge/number.png) from 300 to 115200. Use ←/→ to select a digit and ↑/↓ to edit it. Host and target support varies.
- **Changing settings** — pause both senders and let queued traffic finish. A busy link can reject a CDC change. Some drivers hide the failure. Check the displayed settings before resuming. PC and Manual keep separate settings until power-off.

## Detect baud

Connect ground and CH1 only. Choose the expected frame first. In OFF, press **F3 Detect** and send varied data after the first 50 ms. Capture ends after 256 edges or three seconds. Repeated patterns can give ambiguous results.

| 9600 7E1 | 115200 8N2 |
|:---:|:---:|
| ![Measured 9593 baud and suggested 9600](docs/bridge/detect7e1.png) | ![Measured 115040 baud and suggested 115200](docs/bridge/detect8n2.png) |

*Screen captures from the ZT703S running the release image.*

**F1 Apply** locks the suggested rate in Manual and keeps the frame. [The bridge stays OFF](docs/bridge/apply7e1.png) until you start it separately. **F2 Retry** repeats the capture. **F3 Cancel** keeps the previous settings. Detect estimates baud only and does not forward the sampled traffic.

## Read the traffic

| While running | Action |
|---|---|
| F2 | Switch HEX + ASCII / TXT. In Hold, show the newest rows of the same snapshot. |
| F3 | Toggle Hold / Live. Both directions continue forwarding. |
| ↑ / ↓ in Hold | Scroll both panes. Each stops at its own boundary. Hold a key to repeat. |
| F4 | Clear display history and resume Live. Transfer queues and counters are preserved. |

Each pane keeps 128 bytes. HEX shows eight bytes per row. TXT wraps at 32 characters and handles CR, LF and CRLF. Other non-printable bytes appear as dots. A position such as 10–12/16 means rows 10 through 12 of 16.

## Install or roll back

1. Save settings, back up the Recovery volume and keep a known-good ZT703S image. Disconnect all probes and signal grounds. Leave only USB attached.
2. Download the OSC and SHA256SUMS together. Run `sha256sum -c SHA256SUMS` before renaming the file.
3. Use compatible OpenOSC Recovery. Copy the verified image to `openosc/UPDATE` under an unused name such as `R2F.OSC`. Verify the copy, eject the volume and choose **UPDATE FIRMWARE**. Confirm the model and version **0.24.5-bridge-r2f**. Leave Recovery itself unchanged.
4. After startup, check settings and outputs before reconnecting. To roll back, repeat the same procedure with your saved image.

## What we tested

A ZT703S and a CP2104 exchanged 97 bytes each way in all 12 formats at 115200 baud. All 24 files matched. We also checked Detect and Manual at 9600 7E1 and 115200 8N2. These were short functional tests. See [measurements and reproduction steps](docs/bridge/README.md) and [the original discussion](https://github.com/bve/OpenOSC/issues/688).

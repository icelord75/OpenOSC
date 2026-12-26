# R2 bench results · ZT703S and CP2104

[User guide](../../README.md) · [Per-direction SHA-256 results](results.csv) · [Changes](../../CHANGELOG.md)

**Image tested** — 0.24.5-bridge-r2f, English, STM32H7B0 ZT703S, 1,507,156 bytes. The image in the release package is the same file that ran these tests. Its SHA-256 is `06d1f6e9a2a2aa6cd7978b302ce7df66491d208ffff0ac924006c989ab7c24f0`.

## Setup

We used Linux, pyserial 3.5 and a CP2104 on a D1 mini Pro with its ESP8266 held in reset. The pin labels refer to the ESP8266. On this fixture CH1 ×10 watched the board's RX pin (CP2104 TX). GEN fed the board's TX pin (CP2104 RX) through 1 kΩ. Both instruments shared ground. The supply rails were separate. See [wiring and level checks](../../README.md#before-connecting-a-board) before using a different board.

## PC mode at 115200 baud

We changed the frame through USB CDC without stopping Bridge. Each case sent independent binary patterns in both directions with overlapping reads. Each cell gives bytes received at the PC and at the CP2104. All payloads matched byte for byte and by SHA-256.

| Frame | N · none | E · even | O · odd |
|---|---:|---:|---:|
| 8 data, 1 stop | 97 / 97 | 97 / 97 | 97 / 97 |
| 8 data, 2 stop | 97 / 97 | 97 / 97 | 97 / 97 |
| 7 data, 1 stop | 97 / 97 | 97 / 97 | 97 / 97 |
| 7 data, 2 stop | 97 / 97 | 97 / 97 | 97 / 97 |

Total per direction was 1,164 bytes. Seven-bit cases used values 0–127. After Stop, the RX counters showed 1,164 received, zero framing errors, zero overflows, zero lost samples and no hardware fault. The peak DMA backlog was 17,703 samples at 1 MS/s. This is the maximum amount of queued capture data, not an end-to-end latency measurement.

## Detect and Manual

We chose each frame on the instrument, sent mixed data from the CP2104 and applied the proposed rate. The PC then requested **38400 8N1** on CDC. The physical link kept the Manual settings in both tests.

| Frame | CP2104 rate | Measured | Applied | Valid / invalid frames | Bytes each way |
|---|---:|---:|---:|---:|---:|
| [7E1](detect7e1.png) | 9600 | 9593 | [9600](apply7e1.png) | 43 / 0 | 97 |
| [8N2](detect8n2.png) | 115200 | 115040 | 115200 | 43 / 0 | 97 |

The 7E1 Manual test sent full-byte values over CDC. The expected UART data in the CSV uses the low seven bits. All four Manual comparisons passed.

## Startup and shutdown

All 35 settings and 28 scope fields checked after installation matched their saved values. The active bridge blocked a debug `BR:STAT?` request over USBTMC (EPIPE). SCPI returned after F1 Stop. The final checks showed GEN and the 1 kHz reference disabled.

![Bridge OFF before the tests, PC 115200 8N1](off.png)

These short runs check framing and data integrity on one fixture. We did not run a long soak or test every baud and frame combination on this image. On an earlier R2-E2m build we occasionally saw an extra RX count at startup. Its cause and delivery to the host were unconfirmed. Keep the target quiet until the port opens and verify the first reply.

## Reproduce the PC test

Use a dedicated fixture. The test sends arbitrary bytes. Enable Bridge in PC mode, press F1 Start and wait for the port to return. Substitute the actual CDC and CP2104 device paths. Close any other port clients.

```sh
set -e
for frame in 8N1 8N2 8E1 8E2 8O1 8O2 7N1 7N2 7E1 7E2 7O1 7O2
do
  python3 tools/bridge-bench/duplex.py --bridge-active \
    --bridge /dev/ttyACM0 --cp /dev/ttyUSB0 \
    --baud 115200 --frame "$frame" --size 97 --out "runs/$frame"
done
```

Press F1 Stop after the last run. Each result directory contains the expected and received files, timestamps and a JSON report. The separate matrix.py automation requires a debug image with USBTMC control.

## Build and test

Use the upstream [build instructions](../../README.upstream.md) and PlatformIO. Run from the repository root.

```sh
pio test -e native
pio test -e native_ui -f test_ui_settings_pages
python3 -m unittest discover -s tools/bridge-bench
OPENOSC_RELEASE_LANGUAGE=en pio run -e firmware
```

The normal build used 77,444 bytes of static RAM and 1,500,968 bytes of flash. The host checks included 828 native tests, 23 UI tests and 15 Python tests. A separate 46-test run enabled chained BDMA and debug control. The test suites overlap.

For development only, use a separate build directory and set `PLATFORMIO_BUILD_FLAGS=-DOPENOSC_BRIDGE_TMC=1`. That image has a **-dbg** suffix and is excluded from the release downloads.

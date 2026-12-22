# USB–UART Bridge R1 · Bench results

[User guide](../../README.md) · [R1 measurements](r1.json) · [UI3 measurements](ui3.json)

One full-duplex run per build on the same ZT703S at 200 MHz and CP2104 at 115200 8N1. Both used the same two deterministic streams. A is CP2104 → CH1 → USB CDC. B is USB CDC → GEN → CP2104. Both streams matched their originals byte for byte and by SHA-256. The operator switched views, scrolled both histories with key repeat and returned to LIVE. The timing and number of key presses varied.

| Measurement | UI3 | R1 |
|---|---:|---:|
| Bytes received per direction | 10,485,760 | 10,485,760 |
| Concurrent read interval | 912.033 s | 911.614 s |
| A throughput | 11,497.12 B/s | 11,502.40 B/s |
| B throughput | 11,329.68 B/s | 11,329.91 B/s |
| Longest host read interval A / B | 4.992 / 5.622 ms | 7.869 / 8.697 ms |
| Intervals above 4 ms A / B | 4 / 5 | 38 / 54 |
| Intervals above 7 ms A / B | 0 / 0 | 1 / 1 |
| Final ERR | 0 | 0 |

R1 took 925.494 s. Both peaks occurred at 270.123 s during TXT LIVE, outside the observed scrolling windows. Reads resumed within 38 µs of each other. These are intervals between host reads. They do not measure UART bit timing or establish the cause. R1 omits the UI3 timing report, so no R1 DMA peak is available. One run cannot establish a latency improvement or regression.

HEX reached both ends of the 16-row snapshot. On a TXT snapshot with six RX rows and four TX rows, TX stopped at the first row while RX kept scrolling. Returning to LIVE showed current data. After Stop, the right arrow left the normal OFF screen visible. All 35 checked settings matched before and after installation. GEN and the reference output were off after Stop.

![OFF screen captured over SCPI after the R1 test](off-device.png)

## Reproduce the transfer

The CP2104 was on a D1 mini Pro with the ESP8266 held in reset. Its header labels refer to the ESP8266. On this specific fixture, CP2104 TX was observed on the board RX pin with CH1 ×10, and GEN fed the board TX pin through 1 kΩ. Grounds were common. Check direction, idle levels and thresholds on your own board before connecting.

Use Python 3 with pyserial 3.5. Run the following only after verifying the wiring, selecting HEX LIVE and pressing Start. Replace both port paths with your actual ports. The test sends arbitrary bytes and requires a dedicated test fixture.

```sh
python3 tools/bridge-bench/duplex.py --bridge /dev/ttyACM0 --cp /dev/ttyUSB0 \
  --bridge-active --direction both --size 10485760 --pattern random \
  --timeout 1200 --out /tmp/openosc-bench --case R1-scroll-10M
```

Use F3 to hold, scroll HEX in both directions, switch to TXT with F2 and scroll again. Resume LIVE and repeat in reverse order. Wait for the script to finish before pressing Stop. Verify both hashes, byte counts, overlap and ERR. The attached JSON summaries omit local paths and port IDs.

## Build and test

Use the repository's PlatformIO configuration. The ZT703S firmware environment enables chained TX. Leave the optional diagnostic flags unset. This build retains the one-shot UART and continuous RX work in the same source tree.

```sh
OPENOSC_RELEASE_LANGUAGE=en pio run -e firmware
PLATFORMIO_BUILD_FLAGS=-DOPENOSC_BRIDGE_CHAIN=1 pio test -e native -f test_uart_bridge -f test_uart_once -f test_uart_rx -f test_decode_uart
pio test -e native_ui -f test_ui_settings_pages
bash tools/bridge-bench/preview.sh
python3 tools/bridge-bench/test_bench.py
```

The R1 build passed 42 UART and 14 UI tests. All 78 partial redraw frames matched full redraws. Three Linux pseudo-terminal tests passed. A separate clean build produced the same 1,404,040-byte OSC as the tested image.

SHA-256: `d5791a15de4b54001fb60a791c109e0ad643721e58d0876868c2c4db63931b15`

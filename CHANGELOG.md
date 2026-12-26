# USB-UART Bridge

## 0.24.5-bridge-r2f · 2026-12-26

- Select 7/8 data bits, none/even/odd parity and one/two stop bits via CDC or Manual. Detect validates the selected format and changes only the baud rate.
- Preserve continuous RX DMA and both 512-sample TX slots. Allow 48 bytes per slot for 9/10-bit frames, 45 for 11-bit and 42 for 12-bit frames.
- Check the full CDC request on idle and report the applied format in the header and Debug FMT. Add the short CP2104 --frames matrix. The normal image passed all 12 formats at 115200 and two Detect → Manual tests with a CP2104. [Results](docs/bridge/README.md).

## 0.24.5-bridge-r2e2m · 2026-12-26

- Port R2-E2 to main 3eac3c56 for the STM32H7B0 ZT703S. Keep the Bridge setting off by default and preserve the Preferences size bound.
- Release the parked jack for Detect and Bridge. Keep waveform sweeps out of UART startup and reject capture during a pending meter exit to voltage.
- Preserve the RenderIdle service hook and the upstream USB resume handling. Hardware verification is pending.

## 0.23.32-bridge-r2e2 · 2026-12-26

- Use CH1 alone for Detect and Bridge, including the initial scope activation from DMM. Temporarily suppress forced interleaving. Restore the saved scope request on exit or failed startup.
- Keep the Roll DMA layout, baud estimator, settling interval and USB mode transitions unchanged. Hardware validation pending.

## 0.23.32-bridge-r2e1 · 2026-12-26

- Detect borrows the scope capture hardware while preserving the meter profile and its running UART. Retry and Cancel use the same release path as completion.
- Discard the first 50 ms of Roll samples before collecting transitions for three seconds. The estimator, validator and active bridge are unchanged.
- Pending USB continuity and idle-line checks on hardware.

## 0.23.32-bridge-r2e · 2026-12-26

- F3 Detect in OFF captures CH1 at 1 MS/s with no generator start or CDC profile change. The stock UART estimator and validator check up to 256 transitions in a three-second window.
- Confirm the suggested rate with F1 to lock Manual. Retry or cancel without changing the previous rate. Start the bridge separately.
- Host tests only. Hardware testing on the ZT703S is pending.

## 0.23.32-bridge-r2d1 · 2026-12-26

- Decode up to eight pending DMA batches with interrupts enabled before the 32-sample commit check. Abort on activity or if the decoder cannot catch up. R2-D rejected idle changes to 300 baud on the bench.
- Tested Debug with CP2104. All 720 bytes at 300 baud survived 195 rate requests. Verified 40 switches, TX backpressure and 192 KiB of continuous RX across three runs at 115200 baud.

## 0.23.32-bridge-r2d · 2026-12-26

- Fix the RX-only 300 baud failure where D7 HIGH and the first half of the stop bit could qualify as idle. Count only subsequent HIGH samples, covering the second half of the stop bit plus one full idle bit. Require a longer quiet interval when framing is unknown.
- Check up to 32 newly published DMA samples before committing a CDC change or accepting debug Stop. Reject on LOW or excessive lag without advancing the decoder cursor. Keep the TX FIFO and BDMA chain checks.
- Host tests cover consecutive frames, the exact threshold, DMA gaps and wrap, and TX backpressure. Hardware verification is pending.

## 0.23.32-bridge-r2c · 2026-12-26

- Default to PC baud control on ZT703S. Keep separate Manual and Custom choices. Apply 8N1 changes at idle, preserve the accepted line coding on rejection and show the actual speed during HOLD.
- Add debug-only BR:STOP? with an IN completion check, SRC and REJ in BR:STAT?, and a Linux CP2104 matrix runner. Hardware verification pending.

## 0.23.32-bridge-r2b-custom · 2026-12-26

- Split the OFF menu into ten standard rates and five custom presets. Edit a preset or enter an integer from 300 to 115200 using OpenOSC FrequencyEditor. Check the TIM6 plan before applying and retain the last entered value in RAM.
- Both the regular and USBTMC debug builds use this menu. Hardware verification is pending.

## 0.23.32-bridge-r2b · 2026-12-26

- Choose one of 15 manual rates in OFF. RX, TIM6 and both TX watchdogs use the same applied preset. The CDC rate is advisory in manual mode. Frame format remains 8N1.
- Add an optional USBTMC debug build and [Linux bench control](README.md#bench-automation-on-linux). Start, Stop and rate selection stay local.
- Host checks only. Before deployment compare both images at identical traffic rates, test partial reads, disconnects, a stalled client and all manual presets. Retain the verified R2-A images for rollback.

## 0.23.32-bridge-r2a · 2026-12-26

- Select a fixed baud rate for the ZT703S bridge at build time. The receiver, DAC timer, USB line coding check and screen share the same selection. Independent SCPI UART commands retain 115200 8N1.
- Set the TX watchdog for each prepared block, including the eight idle ticks. At 300 baud a 48-byte block needs about 1.627 seconds and gets a 1.790-second deadline. The two slots keep separate deadlines. BDMA chaining, IRQ priorities and Roll DMA sampling are unchanged.
- The bench tool accepts `--baud` for both ports. Wiring is unchanged from R1.

### R2-A bench checks (historical)

Keep the verified R1 image for rollback. Follow the [installation procedure](README.md#install-or-roll-back) with only USB connected. Use separate unused filenames for the two R2-A images and check the displayed baud before connecting the fixture. With the bridge active and both terminal ports free, test 1024 bytes per direction at 300 baud and 10485760 at 115200. For the latter pass `--timeout 1260`. Verify TX timing, the last stop bit, both hashes, ERR, HEX/TXT and HOLD. Verify GEN is off after stopping. The software tests do not establish electrical performance.

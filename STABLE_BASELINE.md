# Spark Voice Working Baseline - 2026-10-21

Git tag: `v0.1.0-voice-working`

This repository snapshot is the stable product-firmware baseline verified on the
YD-ESP32-23 / ESP32-S3-N16R8 device on 2026-10-21. It uses the normal hardware
AES configuration. The software-AES comparison build is not the deployed
baseline.

## Identity of the verified firmware

| Item | Value |
|---|---|
| App partition | `ota_0 @ 0x20000` |
| BIN size | 2,979,536 bytes |
| BIN SHA256 | `3F97CA50369AD6DC7000D75ACEC019EF3292FFC8D38D2C659B9F8B178219F13E` |
| ELF SHA256 | `C4A0188F4FEA73867B3DE40358F1CD62B620C5E3F4FB43A4F8BE66EEC3C94960` |
| Embedded ELF SHA shown at boot | `c4a0188f4...` |
| Compile time shown at boot | `Oct 21 2026 19:15:21` |
| ESP-IDF | `v5.5.5` |
| Flash settings | 16 MiB, DIO, 80 MHz |

The post-flash boot log explicitly reported `Loaded app from partition at offset
0x20000`, followed by the compile time and embedded ELF SHA above. This ties the
running device to the BIN and ELF saved under `release/v0.1.0-voice-working/`.
BIN SHA256 and ELF SHA256 are intentionally different identifiers.

## Verified behavior

- Existing NVS data survived the app-only flash.
- Saved Wi-Fi profiles automatically reconnected and obtained an IP address.
- SNTP synchronized successfully.
- Dashboard TLS synchronization completed repeatedly.
- Green-button recording start and submit worked.
- The device recorded speech, uploaded it to the AI backend, received the AI
  text response, downloaded response PCM, and completed I2S TTS playback.
- The user confirmed that the complete AI voice interaction is working.

One captured successful request returned HTTP 200, stored a 60-byte AI text
response, downloaded 153,600 bytes of 24 kHz response PCM, and completed I2S
playback with `ESP_OK`. Non-blocking HTTP `EAGAIN` results were retried until the
response completed instead of being treated as a fatal voice failure.

## Stabilizing changes represented by this baseline

- Wi-Fi uses the shared NVS-backed station path, restores saved profiles, tries
  alternate saved candidates, and starts background data sync only after the
  station has an IP address.
- PSRAM is enabled for normal allocation. Large UI, recording, HTTP response,
  snapshot, text, and downloaded audio buffers use PSRAM where appropriate.
- 32 KiB of internal memory is reserved for DMA/internal-only allocations.
- LCD DMA buffers and I2S resources remain in DMA-capable internal memory.
- mbedTLS external-memory allocation and certificate bundle support are enabled.
- Hardware AES remains enabled in the deployed product configuration.
- Dashboard and voice HTTP operations share a request gate so background TLS
  work does not compete with I2S voice capture for critical internal memory.
- Voice capture releases I2S RX before network upload; playback resources are
  created on demand and released after playback.
- HTTP `ESP_ERR_HTTP_EAGAIN`/read-timeout progress is treated as retryable while
  the bounded request remains active.
- TLS, internal heap, DMA free/largest, PSRAM, stack, and cleanup stages have
  explicit diagnostics.

During the captured working interaction, the lowest reported DMA minimum was
38,176 bytes and the largest DMA-capable block remained 31,744 bytes. Dashboard
sync completed during/after the voice flow and cleanup restored DMA free memory
to approximately 94 KiB. No I2S or TLS allocation failure occurred.

## Preservation boundary

The Git baseline includes source code, build configuration, `sdkconfig`, the
partition table, documentation, tests, and the verified BIN/ELF. It deliberately
excludes NVS, Wi-Fi credentials, device tokens, binding data, serial logs, full
flash dumps, local build trees, and pre-flash backups.

The private, device-specific recovery backup remains outside Git under the local
`backups/` directory and must never be uploaded.

# Build and recovery guide

## Restore the stable source

Use a detached checkout when inspecting or rebuilding the immutable baseline:

```powershell
git fetch --tags
git switch --detach v0.1.0-voice-working
```

To develop from it without moving the tag:

```powershell
git switch -c feature/my-change v0.1.0-voice-working
```

Never force-update or delete `v0.1.0-voice-working`.

## Rebuild

The verified toolchain is ESP-IDF `v5.5.5`, targeting ESP32-S3. From an ESP-IDF
PowerShell environment:

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-baseline build
```

The committed root `sdkconfig`, `sdkconfig.defaults`, `partitions.csv`, root
`CMakeLists.txt`, and `main/CMakeLists.txt` define the baseline build. A newly
rebuilt binary is expected to be functionally equivalent, but timestamps and
other build metadata can change its SHA256. The exact verified artifacts are in
`release/v0.1.0-voice-working/`.

Run host logic tests with:

```powershell
powershell -ExecutionPolicy Bypass -File .\tests\run_host_tests.ps1
```

## Verify the preserved artifacts

```powershell
$release = 'D:\DevSpace\spark_terminal\release\v0.1.0-voice-working'
Get-FileHash -Algorithm SHA256 -LiteralPath `
  "$release\spark_terminal.bin", `
  "$release\spark_terminal.elf"
```

Expected values are recorded in `release/v0.1.0-voice-working/SHA256SUMS.txt`.

## Safe app-only recovery

This procedure applies to the verified partition table where `ota_0` begins at
`0x20000`. Confirm the target device and partition table before using it on any
other hardware. It writes only the app image; it does not erase or write NVS,
OTA Data, the partition table, bootloader, storage, or the full flash.

```powershell
$firmware = 'D:\DevSpace\spark_terminal\release\v0.1.0-voice-working\spark_terminal.bin'
$expected = '3F97CA50369AD6DC7000D75ACEC019EF3292FFC8D38D2C659B9F8B178219F13E'

if ((Get-FileHash -Algorithm SHA256 -LiteralPath $firmware).Hash -ne $expected) {
    throw 'Stable firmware SHA256 mismatch; recovery aborted'
}

& 'C:\Espressif\tools\python\v5.5.5\venv\Scripts\python.exe' `
  'C:\esp\v5.5.5\esp-idf\components\esptool_py\esptool\esptool.py' `
  --chip esp32s3 --port COM12 --baud 460800 `
  --before default_reset --after hard_reset `
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB `
  0x20000 $firmware
```

Do not use `erase_flash`. Device-specific NVS/Token/Wi-Fi/binding recovery must
use the separately protected local backup only after inspecting the exact target
and only when app-only recovery is insufficient.

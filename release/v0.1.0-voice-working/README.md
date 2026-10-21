# v0.1.0-voice-working

Release name: **Spark Voice Working Baseline - 2026-10-21**

These are the exact artifacts flashed and verified on the product device:

- `spark_terminal.bin`: app image for `ota_0 @ 0x20000`
- `spark_terminal.elf`: matching ELF with symbols for debugging

The running device reported compile time `Oct 21 2026 19:15:21` and embedded
ELF SHA prefix `c4a0188f4...`. See the repository root `STABLE_BASELINE.md` for
test evidence and `BUILD_AND_RECOVERY.md` for safe recovery instructions.

Do not confuse the BIN SHA256 with the ELF SHA256.

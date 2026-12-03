# Fault-Tolerant Delta OTA & Self-Healing Boot System

An industrial-grade, power-loss-safe differential Over-The-Air (OTA) firmware update and self-healing boot architecture for the **ESP32 / ESP32-S3** (ESP-IDF v5.4+).

## Key Capabilities

- **Streaming Differential Updates (`SDELTA` v1):** Reconstructs firmware updates from compact binary patches (`OP_COPY`, `OP_ADD`, `OP_INSERT` + Heatshrink) inside a fixed ≤16 KB RAM budget, reducing typical update payloads by 80–95%.
- **Power-Loss-Safe Resumable Flashing (`ota_journal`):** Dual 4 KB ping-pong flash sectors track monotonic sequence numbers, 4 KB sector-aligned offsets, and running CRC32 checksums so interrupted transfers resume cleanly from the last committed sector.
- **Staged Health Verification & 3-Strike Rollback:** A custom 2nd-stage bootloader and hardware Task Watchdog (TWDT) supervisor enforce `PENDING_VERIFY` -> `VALID` promotion or automatic rollback after 3 failed boot attempts.
- **Closed-Loop Post-Rollback Crash Diagnostics:** Extracts panic registers and backtraces from the flash `coredump` partition after a rollback and transmits structured `CRASH_REPORT` frames to the host for `addr2line` symbolication.
- **Transport-Agnostic Wire Protocol:** COBS-framed binary protocol with IEEE 802.3 CRC32 behind an abstract C `ota_transport_t` interface (UART, TCP).

## Repository Structure

```text
Delta_OTA/
├── firmware/
│   ├── CMakeLists.txt
│   ├── bootloader_components/   # Custom 2nd-stage bootloader hooks
│   ├── components/              # Core C modules (ota_protocol, journal, delta, supervisor)
│   └── main/                    # Application entry point, Kconfig, & transport drivers
├── tools/                       # Host Python delta generator, CLI & fault injector
└── tests/
    ├── host/                    # Host CMake/Unity & pytest unit/property tests
    └── hil/                     # Hardware-in-the-loop fault-injection tests
```

## Flash Partition Layout (4 MB+)

The partition table sits at `0xA000` (`CONFIG_PARTITION_TABLE_OFFSET=0xA000`) to give the custom 2nd-stage bootloader extra headroom:

| Partition | Type / Subtype | Offset | Size | Purpose |
| :--- | :--- | :--- | :--- | :--- |
| `nvs` | `data / nvs` | `0x00B000` | 24 KB | Non-volatile key-value storage |
| `otadata` | `data / ota` | `0x011000` | 8 KB | ESP-IDF OTA slot metadata |
| `ota_journal` | `data / 0x40` | `0x013000` | 8 KB | Dual 4 KB ping-pong power-loss-safe journal |
| `app_a` | `app / ota_0` | `0x020000` | 1.5 MB | Primary application slot (Slot A) |
| `app_b` | `app / ota_1` | `0x1A0000` | 1.5 MB | Secondary application slot (Slot B) |
| `coredump` | `data / coredump` | `0x320000` | 64 KB | ELF panic coredump storage |

## Build & Flash

### Prerequisites
- **ESP-IDF v5.4+**
- **Python 3.10+**
- **CMake 3.16+**

### Building Firmware
```bash
cd firmware
idf.py set-target esp32s3   # or esp32
idf.py build
idf.py -p <PORT> flash monitor
```

The embedded firmware version is configurable via `CONFIG_DELTA_OTA_FW_VERSION` in `menuconfig` (or `-DFW_VERSION_STR="x.y.z"`). Default settings in `firmware/sdkconfig.defaults` enable the custom partition table at `0xA000`, ELF flash coredumps with CRC32 verification, bootloader rollback support, and the hardware Task Watchdog (5s panic timeout). On boot, `app_main` logs the active slot (`app_a`/`app_b`), free heap, and validates `ota_journal`, `app_a`, `app_b`, and `coredump` partition bindings.

### Host Tooling Setup
```bash
python -m venv .venv
.venv/Scripts/activate   # or source .venv/bin/activate on Linux/macOS
pip install -r tools/requirements.txt
```

### Host Tests (Unity C + pytest)
```bash
cmake -B tests/host/build -S tests/host -G "MinGW Makefiles"
cmake --build tests/host/build
ctest --test-dir tests/host/build --output-on-failure
pytest tests/host -v
```

### Generating & Flashing a Differential Patch (`SDELTA` v1)
```bash
python -m tools.delta_gen v1.bin v2.bin v1_to_v2.sdelta
python -m tools.ota_cli status -p COM25
python -m tools.ota_cli flash v1_to_v2.sdelta -p COM25
python -m tools.ota_cli crash-report -p COM25 --elf firmware/build/delta_ota.elf
```

### Hardware-in-the-Loop (HIL) Fault-Injection Tests
```bash
pytest tests/hil/test_bitflip.py -v
pytest tests/hil/test_powerloss.py -v
pytest tests/hil/test_poison_rollback.py -v -s
```

## Measured Benchmarks (ESP32-S3, UART @ 921600 baud)

Reproduced via `python -m tools.benchmark`:

| Metric | Measured Value |
| :--- | :--- |
| Minor update patch (`v1.0.0 -> v1.0.1`) | **1,472 B** vs 272,400 B (**99.5% reduction**) |
| Code-shifting update (`v1.0.1 -> v1.0.2-bulk`) | **25,591 B** vs 272,592 B (**90.6% reduction**) |
| `ota_delta` static RAM (`.data` + `.bss`) | **0 B** (`sdelta_ctx_t` ≤ 16 KB budget) |
| `ota_engine` static RAM (incl. `sdelta_ctx_t` + 4 KB verify buf) | **19,314 B** |
| Delta transfer time (`25 KB` patch @ 921600 baud) | **14.72 s** (25,397 B) |
| 50% mid-flash reset resume | Resumed at **12,196/25,591 B**, remaining **13,395 B** in **8.61 s** |
| 3-strike poison rollback + coredump recovery time | **12.66 s** |

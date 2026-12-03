# Fault-Tolerant Delta OTA & Self-Healing Boot System

An industrial-grade, power-loss-safe differential Over-The-Air (OTA) firmware update and self-healing boot architecture for **ESP32 / ESP32-S3** (ESP-IDF v5.4+).

## Key Capabilities

- **Streaming Differential Updates (`SDELTA` v1):** Reconstructs firmware updates from compact binary patches (`OP_COPY`, `OP_ADD`, `OP_INSERT` + 1 KB-window LZSS) inside a fixed ≤16 KB RAM budget, shrinking typical updates by **90–99%**.
- **Power-Loss-Safe Resumable Flashing (`ota_journal`):** Dual 4 KB ping-pong flash sectors store monotonic sequence numbers, 4 KB sector-aligned target/patch offsets, and running IEEE 802.3 CRC32 checksums so interrupted transfers resume cleanly from the last committed sector.
- **Staged Health Verification & 3-Strike Rollback:** A custom 2nd-stage bootloader hook (`ota_boot`) and hardware Task Watchdog (TWDT) supervisor (`ota_supervisor`) enforce `PENDING_VERIFY` → `VALID` promotion or automatic rollback after 3 failed boot attempts.
- **Closed-Loop Post-Rollback Crash Diagnostics:** Extracts panic registers and backtraces from the flash `coredump` partition (with `RTC_NOINIT_ATTR` fallback) after a rollback and transmits structured `CRASH_REPORT` frames to the host for automated `addr2line` symbolication.
- **Transport-Agnostic Wire Protocol:** COBS-framed binary protocol with IEEE 802.3 CRC32 behind an abstract C `ota_transport_t` interface (`uart_transport`, `ota_tcp_transport`).

---

## System Architecture

```mermaid
flowchart LR
    Host["Host CLI (tools/ota_cli.py)"] -->|COBS + CRC32 over UART/TCP| Transport["ota_transport_t"]
    Transport --> Engine["ota_engine (State Machine)"]
    Engine -->|Stream <=16KB RAM| Delta["sdelta_apply (SDELTA v1)"]
    SlotA["Active Slot (app_a / ota_0)"] -->|Read Source| Delta
    Delta -->|4 KB Sector Erase/Write| SlotB["Inactive Slot (app_b / ota_1)"]
    Delta -->|Sector Commit| Journal["ota_journal (2x4 KB Ping-Pong)"]
    Boot["2nd-Stage Bootloader (ota_boot)"] -->|3-Strike Check| Journal
    Supervisor["ota_supervisor (TWDT + Self-Tests)"] -->|Promote VALID| Journal
    Coredump["coredump (64 KB Flash) + RTC"] -->|CRASH_REPORT| Engine
```

### Bootloader & Health-Verification State Machine

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> DOWNLOADING: OTA_START
    DOWNLOADING --> DOWNLOADING: 4 KB Sector Commit / Resume
    DOWNLOADING --> PENDING_VERIFY: OTA_FINISH + esp_image_verify()
    PENDING_VERIFY --> PENDING_VERIFY: Boot Attempt < 3 (ota_boot)
    PENDING_VERIFY --> VALID: Flash CRC + Heap + 30s TWDT Window
    PENDING_VERIFY --> ROLLBACK: Boot Attempts >= 3 (ota_boot)
    VALID --> IDLE: Next OTA
    ROLLBACK --> IDLE: CRASH_REPORT + CRASH_ACK
```

### Ping-Pong Metadata Journal (`ota_journal`)

```mermaid
flowchart TD
    Write["Commit 64-byte Record (seq_num + 1, CRC32)"] --> Check{"Active Sector < 64 slots?"}
    Check -->|Yes| Append["Append to next 0xFF slot + read-back verify"]
    Check -->|No| AltErase["Erase Alternate 4 KB Sector"]
    AltErase --> AltWrite["Write Record at Slot 0 of Alternate Sector"]
    AltWrite --> OldErase["Erase Old Sector"]
```

---

## Flash Partition Layout (4 MB+)

The partition table is placed at `0xA000` (`CONFIG_PARTITION_TABLE_OFFSET=0xA000`) to give the custom 2nd-stage bootloader extra headroom:

| Partition | Type / Subtype | Offset | Size | Purpose |
| :--- | :--- | :--- | :--- | :--- |
| `nvs` | `data / nvs` | `0x00B000` | 24 KB | Non-volatile key-value storage |
| `otadata` | `data / ota` | `0x011000` | 8 KB | ESP-IDF OTA slot selection |
| `ota_journal` | `data / 0x40` | `0x013000` | 8 KB | Dual 4 KB ping-pong power-loss-safe journal |
| `app_a` | `app / ota_0` | `0x020000` | 1.5 MB | Primary application slot (Slot A) |
| `app_b` | `app / ota_1` | `0x1A0000` | 1.5 MB | Secondary application slot (Slot B) |
| `coredump` | `data / coredump` | `0x320000` | 64 KB | ELF panic coredump storage |

---

## Repository Structure

```text
Delta_OTA/
├── .github/workflows/ci.yml     # Host CTest + pytest CI pipeline
├── firmware/
│   ├── CMakeLists.txt
│   ├── partitions.csv
│   ├── sdkconfig.defaults
│   ├── bootloader_components/
│   │   └── ota_boot/            # Custom 2nd-stage 3-strike rollback hook
│   ├── components/
│   │   ├── ota_protocol/        # COBS framing, CRC32, ota_transport_t, TCP driver
│   │   ├── ota_journal/         # 64B ping-pong journal + ESP-IDF partition HAL
│   │   ├── ota_delta/           # SDELTA v1 streaming reconstructor + 1KB LZSS
│   │   ├── ota_engine/          # OTA state machine & partial-slot resume verifier
│   │   └── ota_supervisor/      # TWDT health supervisor & coredump extractor
│   └── main/                    # Entry point, UART driver, compile-time poison triggers
├── tools/
│   ├── delta_gen.py             # Rolling-hash + OP_ADD/COPY/INSERT patch generator
│   ├── sdelta_lzss.py           # 1024B-window LZSS compressor
│   ├── protocol.py              # Python COBS/CRC32 client + Serial/TCP transports
│   ├── ota_cli.py               # Host CLI (status, flash, crash-report + addr2line)
│   ├── fault_injector.py        # Bit-flip & mid-flash DTR/RTS reset injectors
│   └── benchmark.py             # Reproducible HIL benchmark runner
└── tests/
    ├── host/                    # Unity C tests (incl. NOR power-cut sim) + pytest
    └── hil/                     # Hardware-in-the-loop fault-injection tests
```

---

## Build, Flash & Usage

### Prerequisites
- **ESP-IDF v5.4+**
- **Python 3.10+**
- **CMake 3.16+**

### Building & Flashing Firmware
```bash
cd firmware
idf.py set-target esp32s3   # or esp32
idf.py build
idf.py -p COM25 flash
```

### Host Tooling & Unit Tests
```bash
python -m venv .venv
.venv/Scripts/activate   # or source .venv/bin/activate on Linux/macOS
pip install -r tools/requirements.txt

cmake -B tests/host/build -S tests/host -G "MinGW Makefiles"
cmake --build tests/host/build
ctest --test-dir tests/host/build --output-on-failure
pytest tests/host -v
```

### Generating, Flashing & Diagnosing Updates
```bash
python -m tools.delta_gen v1.bin v2.bin v1_to_v2.sdelta
python -m tools.ota_cli status -p COM25
python -m tools.ota_cli flash v1_to_v2.sdelta -p COM25
python -m tools.ota_cli crash-report -p COM25 --elf firmware/build/delta_ota.elf
```

### Hardware-in-the-Loop (HIL) Fault-Injection Suite
```bash
pytest tests/hil/test_bitflip.py -v
pytest tests/hil/test_powerloss.py -v
pytest tests/hil/test_poison_rollback.py -v -s
```

---

## Sample Post-Rollback Crash Telemetry

After 3 failed boots of a `POISON_NULL_DEREF` update, the bootloader rolls back to the healthy slot and `ota_cli.py crash-report` outputs:

```json
{
  "reset_reason": "ESP_RST_PANIC",
  "failed_slot": "app_b",
  "rollback_count": 1,
  "has_coredump": true,
  "exc_task": "main",
  "exc_pc": "0x4200de21",
  "exc_pc_symbol": "0x4200de21: poison_trigger_null_deref at firmware/main/poison_faults.c:19",
  "exc_cause": 29,
  "exc_vaddr": "0x00000000",
  "backtrace": [
    "0x4200de21: poison_trigger_null_deref at firmware/main/poison_faults.c:19",
    "0x4200de2b: poison_faults_check_and_trigger at firmware/main/poison_faults.c:64",
    "0x4200dc66: app_main at firmware/main/main.c:67"
  ]
}
```

---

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

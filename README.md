# Fault-Tolerant Delta OTA & Self-Healing Boot System

An industrial-grade, power-loss-safe differential Over-The-Air (OTA) firmware update and self-healing boot architecture for the **ESP32** (ESP-IDF).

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
│   ├── components/              # Core C modules (protocol, journal, delta, supervisor)
│   └── main/                    # Application entry point & transport drivers
├── tools/                       # Host Python delta generator, CLI & fault injector
└── tests/
    ├── host/                    # Host CMake/Unity & pytest unit/property tests
    └── hil/                     # Hardware-in-the-loop fault-injection tests
```

## Prerequisites

- **ESP-IDF v5.2+** (`idf.py` configured for `esp32`)
- **Python 3.10+**
- **CMake 3.16+**

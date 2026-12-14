# mesh-network

[![CI](https://github.com/Lunar-Link/mesh-network/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/Lunar-Link/mesh-network/actions/workflows/ci.yml)

Node software for the Resilient Lunar Surface Communications Network capstone: a portable C library that makes a set of identical radio nodes discover each other, route around failures, and carry messages through outages until they can be delivered and confirmed. It is written to the brief's requirements and is independent of the radio and the microcontroller.

**Status (27 October 2026):** every layer is implemented and unit-tested on the host, and all fourteen simulator scenarios of PLAN.md Section 5 pass, with the routing and messaging sweeps at 200 of 200 seeds. The board firmware now has the platform port with flash storage, the line protocol on the USB serial port, and a driver for the REYAX RYLR999 radio; it builds but has not yet run on a board. A driver for the Waveshare Core1121-LF (Semtech LR1121) at 433 MHz was added on 31 October and tested against a fake chip; no module has run it yet. This is a starting point to be improved.

| Document | Contents |
|---|---|
| [SPEC.md](SPEC.md) | Requirements, system model, architecture, wire formats, state machines, port interface, parameters, traceability. |
| [PLAN.md](PLAN.md) | Ground rules, phases with exit criteria, test strategy, simulator scenarios, target build, open items. |
| [interface/README.md](interface/README.md) | The browser interface: use with a board or the simulator, panels, techniques. |

## Layout

```
mesh-network/
  platformio.ini      board build: Nucleo-F446RE, Nucleo-L476RG or Blue Pill, STM32Cube HAL, one environment per radio and chip
  src/                board application and platform port (table below)
    radio/<driver>/     one folder per radio driver; the build environment picks one
    mcu/<chip>/         f446, l476 or f103: clock, I2C, ADC, random seed and flash per chip; the environment picks one
  include/            firmware headers: pin map, port, radio interface, node identity
  lib/lmesh/          the protocol library, found by PlatformIO automatically
    library.json        manifest and the library's compiler flags
    include/lmesh/      public headers, included by the platform and the application
    src/                library modules, one per protocol concern
  sim/                host simulator: virtual clock and medium, scenario runner
  interface/          browser page for a plugged-in node, and its simulator bridge (serve.py)
  tests/unit/         host unit tests
  CMakeLists.txt      host build: library, simulator, tests
```

The folder is a PlatformIO project: `src/` is the firmware and `lib/lmesh/` is the library in the PlatformIO library layout, so it can also be a dependency of another project. The simulator and tests build only with CMake on the host and are never compiled into firmware. The library has no radio or board code; that belongs in `src/` behind the port in `lmesh_port.h`.

### Public headers

| File | Contents |
|---|---|
| `lmesh.h` | The API: init, tick, next wake time, radio receive and transmit-done entry points, send and cancel, HELLO ping, queries for the interface, the line protocol. |
| `lmesh_config.h` | Compile-time parameters with defaults, each overridable by a `-D` flag. |
| `lmesh_types.h` | Node identifiers, error codes, priorities, message types and states, events, query rows, counters, identity. |
| `lmesh_port.h` | The platform port: clock, random, radio send, channel busy, airtime estimate, battery, health, storage. The application callbacks: events and command execution. |
| `lmesh_state.h` | The complete node state as fixed-size tables, so the application can allocate it statically. |

### Library modules

| File | Layer | Contents |
|---|---|---|
| `frame.c` | link | Frame header codec, CRC-32 and AES-CMAC integrity tag, network-id filter. |
| `aes.c` | link | AES-128 forward cipher used by the CMAC tag. |
| `link.c` | link | Transmit queue with due times and priority bands, one frame in flight, hop acknowledgments with status codes, retries with airtime-scaled backoff, repeat detection, link failure counting. |
| `flood.c` | link | Controlled flood for status and route requests: duplicate cache keyed by origin and sequence, hop limit, random rebroadcast delay. |
| `neighbor.c` | routing | Neighbor table: φ accrual liveness from HELLO arrival intervals, failed unicasts, restart detection, HELLO loss bitmap, bidirectional ETX. |
| `hello.c` | routing | HELLO encode and decode, periodic, triggered and ping sends, pagination of the route list, replacement of a neighbor's route vector. |
| `route.c` | routing | Route table: feasibility condition, selection with hysteresis, retraction, expiry, sequence-number requests. |
| `store.c` | message | Fixed message store: checksummed records, lifetime countdown, eviction order, message-id counter. |
| `message.c` | message | Submit, forward, deliver; custody transfer; receipts; origin re-send; message states and events; weighted round-robin scheduler. |
| `dedup.c` | message | Per-origin sliding windows at the destination; recent-forward cache at relays. |
| `status.c` | message | Status frame encode and decode, node table, station identifier. |
| `host.c` | interface | Line protocol: command parser, JSON formatting of events and table dumps. |
| `node.c` | glue | Initialization, tick, dispatch of received frames to modules, event delivery, queries. |
| `internal.h` | all | Byte-order helpers, wrap-safe time comparison, shared helpers. |

### Firmware

| File | Contents |
|---|---|
| `src/main.c` | Start-up and the main loop: console, radio, `lmesh_tick()` when due or after input, sleep between interrupts. |
| `src/board.c`, `include/board.h` | Radio SPI and UART, host serial, battery sense, radio reset line, written against the pin map's names. |
| `include/pins_nucleo64.h`, `include/pins_bluepill.h` | Pin map per board: which pins, UARTs and interrupt lines carry each function. The two Nucleos share one. |
| `src/mcu/f446/`, `src/mcu/l476/`, `src/mcu/f103/` | What differs per chip: clock (84 MHz HSI, 80 MHz MSI or 64 MHz HSI), I2C, ADC, the random seed (ADC noise, or the L476's RNG), the storage flash backend, and `mcu.h` with the board's pin map, SPI prescalers, the battery ADC channel and the storage geometry. |
| `src/port.c` | The `lmesh_port` functions: SysTick clock, random numbers from a per-start seed, the radio driver, battery voltage; the node identity. |
| `src/console.c` | Line protocol on the host UART (the ST-LINK virtual COM port on a Nucleo, a USB serial adapter on a Blue Pill): command lines in, replies and events out, never blocking. A command waits for room in the transmit ring, so a burst is answered in turn. |
| `src/storage.c` | The library's storage slots in a wear-leveled log at the top of flash (F446: sectors 5 to 7, 384 KB; L476: 64 pages of bank 2, 128 KB; F103: the top 8 KB), safe against power loss mid-write. |
| `src/serial.c` | Interrupt-driven UART receive and transmit rings shared by the console and UART radios. |
| `src/interrupts.c` | Interrupt handlers shared by every chip, named through the pin map. |
| `include/radio.h` | The interface every radio driver implements: init, send, airtime estimate, poll, and optional channel sensing. |
| `tools/flash.py` | Reads which chip the attached ST-LINK sees (either Nucleo, or a Blue Pill), builds the matching environment and flashes it, with the node id and callsign. |
| `src/base64url.c`, `include/base64url.h` | Unpadded base64url, for the LR1121's REYAX framing. |
| `include/node_config.h` | Node id, network id, network key and callsign, set per board with `-D` flags. |
| `src/radio/rylr999/` | REYAX RYLR999 (868/915 MHz LoRa, AT commands over the radio UART): configures the module, sends frames as base64url text, parses `+RCV`, estimates airtime with Semtech's formula. |
| `src/radio/rylr498/` | REYAX RYLR498 (433 MHz LoRa, AT commands over the radio UART): the RYLR999 driver's scheme at the RF study's band and settings, with a fallback for firmware that cannot store the band. |
| `src/radio/lr1121/` | Waveshare Core1121-LF (Semtech LR1121 over SPI1): own SPI command layer with BUSY handling, bring-up with TCXO, RF switch and calibration, LoRa frames in the REYAX modules' on-air form (or raw), CAD channel sensing, power down. |
| `src/radio/none/` | No radio: frames go nowhere and complete after the simulator's airtime model. For testing the console on one board. |

### Simulator and tests

| File | Contents |
|---|---|
| `sim/sim_net.c` | Virtual medium: per-link up/down, loss, RSSI and SNR, LoRa airtime from the driver's formula when set, half-duplex receivers, node kill and revive, link cut, event-driven clock stepping, frame and iteration hooks; the port implementation for simulated nodes. |
| `sim/sim_topo.c` | Topologies: line, diamond, random connected graphs from a seed, BFS distances, diameter, kill candidates that keep the graph connected. |
| `sim/sim_check.c` | Observation and checks: event and frame capture, convergence tracking, route-graph loop walk, per-hop metric identity, metrics and CSV output. |
| `sim/sim_msg.c` | Message tracking: per-message state history, exactly-once delivery, one terminal state per message, hop-count bound, store-record disappearance audit. |
| `sim/sim_scenarios.c` | Scenarios S1 to S16 of PLAN.md Section 5 plus S12L, and `terrain`: a crew walking a route over a link table, telemetry up every 30 s and messages down every 60 s, with physics and route outage per second and an optional timeline CSV. |
| `sim/sim_terrain.c` | Terrain medium: reads a link table from `terrain-sims/models/linktable.py`, turns margin into frame loss with a logistic curve, sets RSSI and SNR, powers relays on at their drop time, and draws model error per seed (a common bias plus a per-pair offset that decorrelates along a mobile node's track). |
| `sim/terrain/` | Link tables; `plan0.txt` is route plan 0 (design-reference EVA, 2 km) at SF9 with isotropic antennas, used by CTest. |
| `sim/sim_console.c` | `lmesh_console [line\|ring\|diamond\|random] [nodes] [seed] [loss_pct]`: a simulated network with one node's line protocol on stdin and stdout, advanced by `@t <ms>` lines; `@kill`, `@revive`, `@cut`, `@join`, `@attach`, `@topo` control it. Drives `interface/` without boards. |
| `sim/sim_main.c` | Runner: `lmesh_sim <scenario> [seed] [csv]`, `lmesh_sim sweep <scenario> <seeds> [--known file]`, `lmesh_sim regress <file>`; `-v` prints every node's event stream; `--terrain <table>` with `--sigma`, `--bias`, `--decor` and `--timeline` for the terrain run. |
| `sim/regression_seeds.txt` | Seeds that once failed, one `<scenario> <seed>` per line; `regress` re-runs them and `sweep --known` skips them. Empty when everything passes. |
| `sim/results/` | Sweep output: one CSV row per run and one per message for the S9 and S11 sweeps. |
| `tests/unit/test_smoke.c` | Initialization contract, argument validation, tick and wake bound. `test_<module>.c` holds each module's tests. |
| `tests/unit/test_lr1121.c` | The LR1121 driver on a fake chip (`lr1121_fake/board.h` stands in for the HAL): command bytes against the user manual, BUSY, reception, and CAD through the real link layer. Built three ways: 433 MHz, HF path, carrier test. |

## Techniques

- **Layered, externally clocked library.** Link, routing, and message layers behind a thin platform port. A single `lmesh_tick()` runs every timer; `lmesh_next_wake_ms()` lets the platform sleep. No heap, no blocking, no floating point.
- **Authenticated frames.** An 8-byte header and a 4-byte tag, CRC-32 for the bench or truncated AES-128-CMAC under a network key. Authentication without encryption keeps the design inside amateur-radio rules.
- **Hop-acknowledged unicast with custody.** Each hop acknowledges a data frame only after storing the message, so custody passes hop by hop. Timeouts and backoffs scale from the radio's airtime estimate rather than fixed constants.
- **Proactive distance-vector routing.** Periodic HELLOs carry each node's route vector; link cost is bidirectional ETX. Loop avoidance follows the Babel routing protocol: destination sequence numbers, a feasibility condition on accepted updates, explicit retractions, triggered updates, and sequence-number requests to unblock after failures. A neighbor that reboots faster than the down-detection time is recognized from its HELLO and its stale route vector dropped, and a node ignores a neighbor's routes while that neighbor still advertises an old sequence number for it.
- **Store-carry-forward messaging.** Messages wait in a fixed store while there is no route and go out when one appears. Lifetimes count down on each node's own clock, so no shared time is needed. The origin keeps a shadow copy and re-sends end to end until a receipt arrives.
- **Exactly-once delivery.** Repeat detection at the hop, a recent-forward cache at relays, and per-origin sliding windows at the destination; commands run once and their result is replayed in later receipts.
- **Priority without starvation.** Weighted round-robin across urgent, normal, and routine classes with weights 4:2:1, bounding a routine message's wait to seven handovers.
- **Status floods and a node table.** Each node floods a small health frame about once a minute; every node holds a table of all nodes and their links, so the interface can be plugged into any node.
- **Line protocol for the interface.** Text commands in, one JSON object per line out. The node never waits on it.
- **Host simulation first.** Deterministic, seeded scenarios with built-in invariant checks gate each phase before hardware.
- **Terrain links from a precomputed table.** The R2 hybrid model with antenna patterns runs offline in Python, the same model as the Malapert planner; the simulator reads directed loss per time step, so runs stay seeded, fast and Python-free. Seeds sample the model's error instead of only the protocol's randomness.

## Build and test

Requires CMake 3.16 or newer and a C11 compiler.

```
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/lmesh_sim S4 1
./build/lmesh_sim sweep S6 200
./build/lmesh_sim --terrain sim/terrain/plan0.txt --timeline plan0.csv terrain 1
./build/lmesh_sim --terrain sim/terrain/plan0.txt --sigma 8 --bias 6 sweep terrain 200
```

A link table for another route plan or placement comes from `terrain-sims` (`python -B -m models.linktable --list`, then `--plan <i> -o <file>`, or a scenario JSON; see its `models/README.md`).

The browser interface for a node is in `interface/`; `python interface/serve.py --sim` runs it against `lmesh_console`.

`-DLMESH_PROFILE=<name>` on the first command builds the library, simulator and tests with a board's settings: `radio` (the radio environments' timers), `f103` and `u073` (the same timers with that board's table sizes), `cmac` (the same timers with AES-CMAC tags) or `default`. Use a build folder per profile. Scenario times that wait for routing follow the HELLO period and offered loads follow the store size; CI runs all five.

CTest runs the unit tests, seed 1 of every scenario, 20-seed sweeps of S3, S6, S9, S11, S15 and S16, and the terrain run on plan 0 (seed 1, and 10 seeds with model error). The build defaults to Release; a sweep of 200 seeds takes seconds.

The board firmware builds with PlatformIO (the VS Code extension, or `pio` from its core) for a Nucleo-F446RE, a Nucleo-L476RG or a Blue Pill (STM32F103C8). The two Nucleo-64 boards take the same wiring; the Blue Pill has its own pin map and smaller tables (see below). Environments are named `<radio>_<chip>`, with chip `f446`, `l476` or `f103`. The radios are `rylr999` (`rylr999_f446` is the default), `lr1121` (the 433 MHz design radio), `rylr498` (a 433 MHz AT-command module) and `none` (no radio).

The easiest way to flash is `tools/flash.py`. It asks the attached ST-LINK which chip it sees, builds the matching environment and programs it. Give each board its own node id, and the callsign before transmitting:

```
python tools/flash.py --list                       # attached ST-LINKs and the chip behind each
python tools/flash.py --node-id 1                  # rylr999 on the only attached board
python tools/flash.py lr1121 --node-id 2 --station-id N0CALL
python tools/flash.py --node-id 3 --serial 0670FF565357657287163507   # one of several attached boards
python tools/flash.py rylr498 --node-id 4 --chip f103                 # name the chip when its id cannot be read
pio device monitor -p COM8
```

Or use PlatformIO directly when you know the chip. Its upload picks the first ST-LINK it finds, so attach one board at a time (PowerShell shown):

```
pio run -e lr1121_l476
$env:PLATFORMIO_BUILD_FLAGS='-DNODE_ID=2 -DSTATION_ID=\"N0CALL\"'
pio run -e rylr999_l476 -t upload
```

Message ids, the route sequence number and the duplicate windows survive resets and re-flashing; a full chip erase clears them. On connect the node prints a `boot` event and, with the RYLR999, a `radio` event with `"state":"ready"` once the module is configured; then the commands of SPEC.md Section 11 work from any serial terminal.

**Authenticated frames.** The `rylr999_f446_cmac` and `lr1121_l476_cmac` environments tag frames with AES-CMAC instead of CRC-32. They need the network's own key in `include/network_key.h`, which git ignores, and stop with an error without it, with the key published in this repository, or with one that is not 16 bytes:

```
python -c "import os; print('#define NETWORK_KEY {' + ', '.join(map(str, os.urandom(16))) + '}')" | Out-File -Encoding ascii include/network_key.h
```

Use the same file for every node, and flash them all: nodes with CMAC and nodes with CRC-32 drop each other's frames.

**Blue Pill.** The `f103` environments run the same firmware on a Blue Pill (STM32F103C8T6: 20 KB of RAM, 64 KB of flash). They build, but no Blue Pill has run them yet.

| Function | Blue Pill pin | Notes |
|---|---|---|
| Radio SPI (SPI1) | PA5 SCK, PA6 MISO, PA7 MOSI, PA4 NSS | 4 MHz |
| Radio reset, interrupt, BUSY | PB0 reset, PB1 interrupt (`RADIO_DIO0`), PA8 BUSY | The Core1121-LF's DIO9 goes to PB1. |
| UART radio (USART3) | PB10 TX to the module's RXD, PB11 RX from its TXD | 115200 baud; RYLR999 and RYLR498. Reset on PB0. |
| Line protocol (USART1) | PA9 TX, PA10 RX | To a USB serial adapter (adapter RX to PA9, TX to PA10, grounds joined), 115200 baud. |
| Battery sense (ADC1) | PA0 | Through the 2:1 divider. |
| Second SPI (SPI2) | PB13 SCK, PB14 MISO, PB15 MOSI, PB12 NSS | Reserved. |
| Sensor bus (I2C1) | PB6 SCL, PB7 SDA | Needs pull-up resistors on the bus; the F1 has none for these pins. |

- **Programming.** The board has no debug probe. Wire an ST-LINK to its SWD header (SWDIO, SWCLK, GND) and power the board, from the dongle's 3.3 V pin or its own USB. A Nucleo's ST-LINK works too, from its CN4 header with both CN2 jumpers removed; CN4 does not supply power. `tools/flash.py` recognizes the chip, uses an ST-LINK dongle that has no serial port when it is the only ST-LINK attached, and accepts clone chips that answer with another debug id. `--chip f103` skips the id read. PlatformIO's own upload is `pio run -e rylr498_f103 -t upload`.
- **Smaller tables.** To fit the RAM, `platformio.ini` builds these environments with 12 store records (default 64), 8 neighbors (16), 16 recent-forward entries (64) and a 2 KB console ring (8 KB). The sizes are local, so a Blue Pill works in a network of nodes built with the defaults. It holds at most 12 messages at a time (its own unconfirmed ones and those it relays): a `send` beyond that is refused until one completes, and relayed messages are evicted in the specified order. It tracks at most 8 neighbors. A table dump holds about 1 KB and then ends with `"truncated":true`: 5 `links` rows, 5 or 6 `nodes` rows, 7 `msgs` rows and 15 `routes` rows, so the interface shows that many.
- **Storage.** The log is the top 8 KB of flash, so it wears faster than on the Nucleos. The duplicate windows are saved at most once a minute (10 s elsewhere), which gives about 80 days of continuous incoming messages at the flash's rated 10,000 erase cycles; after a power cut, a message delivered in the last minute may be delivered once more.
- **Power.** Run the RYLR999 from its own 5 V supply as on the Nucleo. The Blue Pill's 3.3 V regulator is small and differs from board to board, and a RYLR498 or Core1121-LF draws about 140 mA at +22 dBm, so give the module its own 3.3 V supply, grounds joined, unless the board's regulator is known to carry it.

**RYLR999 wiring.** Module RXD_LoRa to A0 (PA0), TXD_LoRa to A1 (PA1), RST to D9 (PC7), GND to GND. The module needs 5 V at up to 950 mA at +30 dBm, more than the Nucleo's USB supply gives, so power it from a separate 5 V supply with grounds joined. The driver defaults to +10 dBm for the bench. The driver queries the module's settings at start and writes only those that differ, because the module keeps them in flash. RF settings are `-D` flags in `rylr999.c` and must match on every node. It never sets the module's `AT+CPIN` password, which would encrypt the link (not allowed under Part 97).

**RYLR498 wiring and settings.** Module RXD to A0 (PA0), TXD to A1 (PA1), NRST to D9 (PC7), VDD to 3V3, GND to GND; check the pin numbers against the module's datasheet. The module runs on 3.3 V and draws 140 mA at +22 dBm, which the Nucleo's 3V3 pin can supply. It talks at 115200 baud, the module's default. The AT commands, base64url framing, query-before-write bring-up and airtime estimate are the RYLR999 driver's. The defaults are the RF study's: 433 MHz, SF9, 125 kHz, CR 4/5, preamble 12, +22 dBm. Every RF setting is a `-D` flag at the top of `rylr498.c`, checked against REYAX's limits (390 to 525 MHz, 0 to 22 dBm, SF9 at most at 125 kHz), and must match on every node. A 120-byte frame takes about 913 ms at SF9 because of the base64 expansion. Lower the power with `-DRYLR498_POWER_DBM=10` for boards a few meters apart. Firmware before 1.2.0 rejects the `,M` that stores the band in flash; the driver then sets the band without it after each reset, and the `ready` event shows `"band_stored":false`. 420 to 450 MHz is the 70 cm amateur band in the US, so set `STATION_ID` to the callsign.

**Core1121-LF wiring.** The module is 3.3 V only, on supply and logic, and the driver needs every signal below. Pin numbers are the schematic's; check them against the signal names printed on the module. The table is for the Nucleo boards; on a Blue Pill take the pins from its table above by `board.h` name.

| Module pin | Signal | Nucleo pin | Arduino header | `board.h` name |
|---|---|---|---|---|
| 8 | 3V3 | 3V3 | CN6 | |
| 2, 7, 15 | GND | GND | CN6 | |
| 14 | NSS | PB6 | D10 | `RADIO_NSS` |
| 13 | SCK | PA5 | D13 | `RADIO_SCK` |
| 12 | MOSI | PA7 | D11 | `RADIO_MOSI` |
| 11 | MISO | PA6 | D12 | `RADIO_MISO` |
| 10 | NRESET | PC7 | D9 | `RADIO_RESET` |
| 9 | BUSY | PA9 | D8 | `RADIO_BUSY` |
| 3 | DIO9 | PA10 | D2 | `RADIO_DIO0` (the board's radio interrupt line, not the chip's DIO0) |
| 1, 4, 5, 6, 16 | ANT, DIO8, DIO7, NC, 2.4G_ANT | not connected | | |

**LR1121 settings.** Every RF setting is a `-D` flag at the top of `lr1121.c`, checked with `_Static_assert`, and must match on every node. The defaults are the RF study's: 433 MHz, LoRa SF9, 125 kHz, CR 4/5, preamble 12, explicit header, CRC on, RX boosted, HP PA at +22 dBm with a 48 µs ramp. The sub-GHz limits are the module's 410 to 510 MHz, not the chip's 150 to 960 MHz. By default each frame goes on air the way an RYLR498 sends `AT+SEND=0`: a 5-byte header (destination address 0, source address `NODE_ID`, both little-endian 16-bit, then the text length) followed by the frame as base64url text. LR1121 and RYLR498 nodes therefore hear each other when their RF settings match, which the defaults of both drivers do (433 MHz, SF9, 125 kHz, CR 4/5, preamble 12, sync word 0x12 = `NETWORKID` 18). The header layout was measured by others on an RYLR998 (github.com/benj2468/wayfinder, pull request 91) and has not yet been checked on an RYLR498 here. The text costs airtime: a 120-byte frame takes 858 ms instead of 653. `-DLR1121_REYAX=0` sends raw frames instead, for a network of LR1121 nodes only; received packets are accepted in either form. `-DLR1121_RX_DUMP=1` prints the length and first 16 bytes of every received packet on the console, to check the framing on the bench. The driver never uses the chip's crypto engine, so nothing is encrypted (Part 97). `STATION_ID` works as with the other drivers. The `lr1121` environment uses the same mesh timers as `rylr999`; keep the two in step. `-DLR1121_HF=1` selects the module's other path, the HF PA and the 2.4G_ANT connector, at 2425 MHz and +13 dBm by default.

The driver senses the channel with CAD through `radio_channel_busy()`, which the port hands to the library as `radio_busy`. The link layer calls it before each queued frame and on busy puts the frame back for 1 to 4 slots; hop acknowledgments go out without sensing. `-DLR1121_CAD=0` turns it off. The call blocks the main loop for the CAD, about 17 ms at SF9.

### Core1121-LF bring-up checklist

Do these in order, on one board first. Nothing here has run on real hardware yet, so each step is also a test of the driver. Stop at the first step that fails. A failed bring-up prints a `radio` error event and retries every 2 s.

**Before powering anything**

1. Confirm the module is 3.3 V from the Nucleo and shares its ground. 5 V on any pin can damage it.
2. Connect the antenna or a dummy load to the sub-GHz connector before any transmission. The schematic calls it ANT2 (`LORA_ANT`); ANT1 is 2.4 GHz. Match them against Waveshare's pinout picture, since the wiki does not state which is which in text. Do not transmit with this connector open.
3. Set the callsign: `$env:PLATFORMIO_BUILD_FLAGS='-DNODE_ID=1 -DSTATION_ID=\"YOURCALL\"'`.

**Step 1: SPI and version readback, no RF needed**

1. `python tools/flash.py lr1121 --node-id 1`, then `pio device monitor`.
2. Pass: `{"ev":"radio","driver":"lr1121","state":"ready","version":"xx.03.xx.xx",...}` within a second of the `boot` event. The second byte `03` means LR1121 in transceiver mode; note the firmware version in the last two bytes.
3. If it fails, read the `reply` field:

| Reply | Likely cause | Check |
|---|---|---|
| `boot timeout` | BUSY stuck high | BUSY on D8, NRESET on D9, 3.3 V present. |
| `spi` | BUSY went high and stayed there during a command | Same, then the SPI wires. |
| `not an LR1121 in transceiver mode` | Wrong bytes back, or other firmware | MISO and MOSI swapped. A use case of `DF` is the bootloader; Waveshare's demo package has a firmware update example. |
| `errors 0x0020` | TCXO did not start | Try `-DLR1121_TCXO_DELAY=600`, then other `LR1121_TCXO_TUNE` codes; ask Waveshare for the TCXO part. |
| `errors 0x0010` or `0x0080` | Image calibration or PLL lock | Band and `LR1121_CAL_FREQ1`/`2` settings. |

**Step 2: transmit power**

1. Connect the sub-GHz connector through at least 30 dB of attenuation to a power meter or spectrum analyzer rated for +22 dBm. This step keys a carrier, so use a dummy load path, not an antenna.
2. Build with a 30 s carrier after bring-up: `$env:PLATFORMIO_BUILD_FLAGS='-DLR1121_TEST_CW_MS=30000 -DSTATION_ID=\"YOURCALL\"'`, then `python tools/flash.py lr1121`.
3. Record output power, frequency error at 433.000 MHz, and supply current. Expect about +22 dBm less the switch and filter losses; the datasheet gives +19 dBm minimum and +22 typical for the HP PA, ±2 dB step accuracy, about 100 mA at 434/490 MHz, and Waveshare states 115 mA at +22 dBm.
4. Semtech's PA settings are for its own 868 to 928 MHz match. If power is low or harmonics are high, try `LR1121_PA_DUTY` 2 to 4 with `LR1121_PA_HP_SEL` 7, and record what gave the best result. Check the second and third harmonics against Part 97 limits.
5. Rebuild without `LR1121_TEST_CW_MS` when done, or the node keys up at every reset.

**Step 3: two-node link**

1. Flash a second board with `-DNODE_ID=2`, otherwise identical. Start with `-DLR1121_POWER_DBM=0` and the nodes a few meters apart, or use attenuators, so the receivers are not overloaded.
2. Pass: each node prints a `neighbor` event within two HELLO periods (120 s). `links` shows the other node with plausible RSSI and SNR.
3. `send 2 n 600 hello` on node 1. Pass: `rx` on node 2, and Delivered on node 1. Repeat 100 times and read `stats` on both.
4. Time a frame on a scope, DIO9 rise against the start of `SetTx`. The driver's estimate is 243 ms on air for 30 bytes, 653 ms for 120, plus a 10 ms margin.

**Step 4: channel sensing, which the study's delivery figures assume**

1. With node 2 sending a long frame, confirm node 1 defers: its `tx_frames` in `stats` stop rising until the frame ends, and the driver's `cad_busy` counter rises in the debugger.
2. Find the CAD detection limit. Step attenuation on the link and record the detection rate at the demodulation limit and 6 dB below it. The study's harness treats everything down to 6 dB below as detected. Tune `LR1121_CAD_PEAK`, `LR1121_CAD_MIN` and `LR1121_CAD_SYMBOLS`; the manual says these must be tested at sensitivity to limit false detections, and Semtech's value of 53 comes from its own measurements.
3. Measure false detections with both nodes silent.
4. Measure time from the start of CAD to the first transmitted symbol. Compare with the 26 ms estimate. It is how long two nodes can both see a clear channel.

Warnings are errors on every target. Override a parameter with, for example, `-DCMAKE_C_FLAGS=-DLMESH_STORE_SIZE=32`.

## Versioning

The node firmware, the library and the browser interface share one release number, currently **1.1.0**, in [semantic versioning](https://semver.org) form MAJOR.MINOR.PATCH:

- **MAJOR** goes up for a change that breaks compatibility with the previous release: a change to the over-the-air frame or message formats, so nodes on the old and new releases cannot work in one network, or to the line protocol of SPEC.md Section 11, so the old interface cannot drive the new firmware or the reverse. Every node and the interface must then be updated together.
- **MINOR** goes up for a compatible addition, such as a new command, event field or interface panel. Older nodes keep working in the network; they just lack the new feature.
- **PATCH** goes up for a fix that changes no format or behavior anyone depends on.

The number lives in `lib/lmesh/include/lmesh/lmesh_version.h` (`LMESH_VERSION`), `lib/lmesh/library.json` and `UI_VERSION` in `interface/js/state.js`; change all three together, and tag the release commit `v<version>`. The node reports its version in the `id` reply and the `boot` event. The interface shows it in the header and warns when the major versions differ, or when the firmware predates 1.0.0 and reports none. The version nibble in the frame header (SPEC.md Section 5) is separate: it counts revisions of the frame format only, and a change to it is always a major release.

## Conventions

C11, no dynamic allocation, no radio names in `lib/lmesh/`, American English, and minimal comments: one line at the top of a file saying what it is, and a line before a large section when its purpose is not evident.

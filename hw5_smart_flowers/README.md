# Smart Flowers — Homework 5 (UDP), Variant 14

A client-server garden simulation written in C for Linux. Flowers lose moisture,
request watering, and may die from drying or overwatering. Gardeners select
watering requests, move to flowers, and perform watering. Independent applications
exchange **UDP datagrams** over IPv4; a server keeps the current garden state.

## Requirements

- Linux (Ubuntu or Astra Linux), GCC, Make, pthreads, POSIX sockets.
- Python 3 for `make check`; Bash for the local demonstration script.
- A reachable IPv4 address and an available UDP port.
- `pdflatex` to rebuild the report.

## Build

```bash
make
```

The `build/` directory contains four executables: `server`, `flower`,
`gardener`, and `observer`.

## Run on one computer

For one flower and one gardener, use separate terminals in the project directory:

```bash
# Terminal 1: server
./build/server 127.0.0.1 19014 tests/one_flower.cfg

# Terminal 2: flower 1
./build/flower 127.0.0.1 19014 1

# Terminal 3: gardener 1
./build/gardener 127.0.0.1 19014 1

# Terminal 4: observer
./build/observer 127.0.0.1 19014
```

The server waits until **all required flower and gardener clients** are registered.
An observer may connect before or after the simulation starts. Additional
observers use the same command in other terminals.

A local demonstration can also start the number of workers specified in a file:

```bash
bash scripts/run_demo.sh tests/balanced.cfg
bash scripts/run_demo.sh tests/overwatering.cfg 19015
```

## Interactive settings

The server can read settings directly from the terminal:

```bash
./build/server 127.0.0.1 19014
```

The prompts show valid ranges. Once the settings have been entered, start the
required flower and gardener clients in other terminals. The number of each
client is determined by `flower_count` and `gardener_count`.

## Run across several computers

Bind the server to an accessible IPv4 address or all local interfaces:

```bash
./build/server 0.0.0.0 19014 tests/balanced.cfg
```

Start clients on other machines with the **actual server IPv4 address**:

```bash
./build/flower 192.168.1.10 19014 1
./build/gardener 192.168.1.10 19014 1
./build/observer 192.168.1.10 19014
```

The sample IP is illustrative; use the address assigned to the server computer.
Allow inbound UDP traffic on the selected port if a firewall is enabled.

## UDP interaction

The programs exchange individual datagrams without establishing a connection.
Workers register using `HELLO FLOWER <id>` or `HELLO GARDENER <id>`; observers
register using `HELLO OBSERVER`. The server responds with `WELCOME` and sends
`FJOB` / `GJOB` requests to workers. The worker performs the model step and
returns `FRESULT` / `GRESULT`. Only the server stores and commits the results.

A gardener's job includes the current flower states. The server verifies the
worker number and model tick before accepting the response; a repeated response
cannot update the same worker's tick twice. Outstanding jobs are retransmitted
when their response is missing. Clients send periodic `PING` datagrams and the
server responds with `PONG` to detect inactive participants.

A disconnected worker can start again under its original number once the old
registration expires (normally within 2.5 seconds) or after the old program
sends `QUIT`. While a worker is absent, the server waits rather than executing
its job locally. Observers can disconnect and reconnect independently; each
receives a new snapshot when registered and after each completed tick.

UDP does not guarantee delivery or ordering. This application retries worker
jobs and ignores late or duplicate results. Observer updates are best-effort
snapshots; a lost datagram does not stop the simulation. The protocol is intended
for a trusted local network and does not provide authentication or encryption.

## Completion and timing

- Normally the simulation stops after 50 ticks or when all flowers are inactive.
- Press `Ctrl+C` in the server terminal to stop it. The server sends `FINISH`
  notifications to registered participants. Clients also stop if the server
  becomes unreachable.
- Press `Ctrl+C` in a worker terminal to disconnect that worker. The server
  pauses until a worker with that role and number reconnects.
- `SMART_FLOWERS_TICK_MS` controls the delay between model ticks (10–10000 ms).
  The default is 120 ms. For example:

```bash
SMART_FLOWERS_TICK_MS=2000 ./build/server 127.0.0.1 19014 tests/one_flower.cfg
```

## Configuration values

All flowers start at moisture 100. Configuration files contain `key=value` lines.

| Key | Allowed values |
|---|---|
| `flower_count` | 1–100 |
| `drying_rates` | One positive integer per flower, comma-separated |
| `request_threshold` | 1–100 |
| `dry_threshold` | 0–99, strictly below `request_threshold` |
| `watering_duration` | Positive integer (ticks) |
| `recovery_duration` | Nonnegative integer (ticks) |
| `protection_interval` | Nonnegative integer (ticks) |
| `gardener_count` | 1–10 |
| `gardener_speed` | Positive integer |
| `request_policy` | `first` or `driest` |

For example, `request_threshold=30` and `dry_threshold=10` allow a flower to
request watering before it dies from drying. Flower states are `NORMAL`,
`WILTING`, `WATERING`, `RECOVERING`, `DRY`, and `DEAD_OVERWATERED`.

## Tests and report

```bash
make check       # UDP integration tests and 13 configuration scenarios
make report      # Build report/report.pdf with pdflatex
make clean       # Remove executable files and simulation.log
```

The server prints its event log and final statistics to the terminal, and also
writes events to `simulation.log`. Worker terminals display their own activity;
observers display the overall garden state. The report is available in
`report/report.tex` and `report/report.pdf`.

## Project structure

```text
smart_flowers_hw5/
├── include/              # Model and UDP protocol declarations
├── src/
│   ├── server.c          # Model scheduler and UDP server
│   ├── server_clients.c  # UDP client registration and results
│   ├── client.c          # Flower, gardener, observer clients
│   ├── network.c         # UDP datagram operations
│   ├── worker_protocol.c # Model task and result serialization
│   ├── flower_logic.c    # Flower state transitions
│   ├── gardener_logic.c  # Gardener actions
│   ├── request_logic.c   # Watering request selection
│   └── ...               # Configuration, logging, statistics
├── tests/                # 13 scenarios and UDP integration checks
├── scripts/run_demo.sh   # Local simulation launcher
├── report/               # Russian report (LaTeX and PDF)
├── Makefile
├── Doxyfile
└── README.md
```

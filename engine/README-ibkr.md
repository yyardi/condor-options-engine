# IBKR paper gateway

`IbkrGateway` implements the `Gateway` interface (interface.md section 6) over
the official IB TWS C++ API. It is off by default so the normal build needs
nothing from IB.

## Build

```bash
scripts/fetch_tws_api.sh                 # one time, ~2 min
cmake -S engine -B engine/build -DCONDOR_WITH_IBKR=ON
cmake --build engine/build -j8
ctest --test-dir engine/build            # includes 3 offline IBKR tests
```

The fetch script pulls two things into `engine/third_party/` (git-ignored):

- **TWS API C++ client** — IB ships the macOS API as an install4j DMG; the
  script extracts `source/cppclient/client` straight out of the installer
  payload (no clicking through the installer). The client is GPLv3-licensed
  source, currently API version 10.50.
- **Intel RDFP decimal library** (`libbid.a`) — the client's `Decimal` type
  links against it; fetched from the netlib mirror and built with the flags
  IB documents in `Intel_lib_build.txt`.

CMake additionally FetchContents **protobuf v3.12.4**: the client ships
protoc-3.12-generated message code, and 3.12.x is the only runtime series
whose generated-code floor accepts it (3.20 and 21.x both refuse).

## Run against the paper account

1. Log in to TWS (or IB Gateway) with the paper account.
2. Global Configuration → API → Settings: enable *ActiveX and Socket
   Clients*, note the socket port (TWS paper: **7497**, IB Gateway paper:
   **4002**), and add 127.0.0.1 to trusted IPs (or disable *Read-Only API*
   for order tests).
3. Wire it like the mock:

```cpp
condor::IbkrConfig config;
config.port = 7497;                      // TWS paper
condor::IbkrGateway gateway(config);
gateway.set_listener(&engine);           // engine's GatewayListener callbacks
if (!gateway.connect()) { /* nothing listening */ }
gateway.subscribe("SPY");                // ticks + CHAIN snapshots start
```

## What v1 does

- `connect()` — socket connect + EReader message thread; waits for TWS to
  hand out order ids.
- `subscribe(u)` — resolves the underlying conid, streams ticks
  (`on_tick`), picks the **front expiry** via `reqSecDefOptParams`, resolves
  conids for every option of that expiry, then every `snapshot_interval_ms`
  assembles a `ChainEvent` from snapshot quotes of the
  `strikes_each_side`-wide window around spot (`on_chain`). Greeks map from
  IB's model computation ticks; absent values stay null, like the replay
  format.
- `submit(order)` — all legs become one SMART **BAG combo LIMIT** order
  (credit = negative limit price, IB's combo convention). Leg conids come
  from chain discovery, so subscribe first; unknown legs are rejected via
  `on_order_reject`. Acks map from `orderStatus`, fills from `execDetails`
  (one `FillEvent` per leg execution), cancels via `on_cancel_ack`.
- Disconnects surface as `on_disconnect`; reconnection is not automatic yet.

## Not in v1

- Reconnect/backoff after `on_disconnect`.
- More than the front expiry, or re-centering the strike window when spot
  drifts out of it.
- Market-data line budgeting (the snapshot window is 2 × strikes_each_side
  lines per refresh; fine for one underlying on a paper account).

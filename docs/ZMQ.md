# Daemon ZeroMQ interfaces

Zano provides optional ZeroMQ request/reply RPC and block/mempool notifications.
Both are disabled by default, independently of HTTP RPC. This is a Zano protocol:
topic names and single-frame framing follow Monero, but block, transaction,
mining, and RPC payloads are **not** interchangeable with Monero.

## Build

libzmq is vendored as the `contrib/zeromq` Git submodule, pinned to upstream
v4.3.5 (`622fc6dde99ee172ebaa9c8628d85a7a1995a21d`). Initialize it before enabling ZMQ:

```sh
git submodule update --init contrib/zeromq
cmake -S . -B build -DENABLE_ZMQ=ON # plus your normal Zano build options
cmake --build build --target daemon simplewallet
```

`ENABLE_ZMQ` defaults to `OFF`; disabled builds and mobile dependencies
are unchanged. A ZMQ-enabled daemon does not require ZMQ support in simplewallet.
CMake builds and links the vendored static library on all supported desktop
platforms. No system libzmq, cppzmq, pkg-config, or libsodium installation is
required. Optional libzmq transports, CURVE, upstream tests, tools, and docs are
disabled; Zano's own tests remain controlled by Zano's `BUILD_TESTS` option.
Recursive clones and the existing recursive CI checkout initialize this submodule
alongside the other dependencies.

## Run

```sh
build/src/zanod --zmq-rpc-bind-port 19112 \
  --zmq-pub tcp://127.0.0.1:19113
```

Options are also accepted in the daemon configuration file, without the `--`:

| Option | Default | Meaning |
|---|---|---|
| `zmq-rpc-bind-port` | `0` | RPC TCP port; zero disables request/reply |
| `zmq-rpc-bind-ip` | `127.0.0.1` | IPv4 or IPv6 literal |
| `zmq-pub` | none | Publication endpoint; repeat for multiple endpoints |
| `no-zmq` | false | Overrides both interfaces |
| `restricted-zmq-rpc` | false | Restricts ZMQ RPC to the read-only methods below |
| `confirm-zmq-rpc-external-bind` | false | Required for non-loopback RPC binds |

Use explicit ports for either network; example ports above are not reserved or
automatically selected by Zano. PUB can run without request/reply and vice versa.
Endpoint bind failures are fatal startup errors.

**Neither interface provides encryption or authentication.** Keep endpoints on
loopback, or use firewall restrictions and an SSH tunnel to trusted clients.
External RPC requires explicit confirmation, even in restricted mode. PUB exposes
public blockchain and accepted mempool data. It does not publish private wallet
data or transactions kept only for block processing.

## Simplewallet synchronization over ZMQ

With `ENABLE_ZMQ=ON`, simplewallet defaults to ZMQ for initial synchronization,
subsequent block/transaction retrieval, and mempool scanning in both the
interactive console and wallet-RPC mode. The existing wallet RPC codecs,
block processing, and validation are reused; the data travels over ZMQ REQ/REP,
not HTTP. There is **no automatic HTTP fallback**.
The wallet-RPC server's own client-facing HTTP API and authentication remain
unchanged; ZMQ replaces its wallet-to-daemon transport, not the wallet API.

The wallet also subscribes to
`json-minimal-chain_main:` and `json-minimal-txpool_add:` at
`tcp://<daemon-host>:19113`. This is a wallet connection default, not an
automatically enabled daemon port: start the daemon with `--zmq-pub` as above.
ZMQ request/reply must also be enabled on the daemon for synchronization.

```sh
build/src/simplewallet --wallet-file my.wallet \
  --daemon-address tcp://127.0.0.1:19112 \
  --daemon-zmq-pub tcp://127.0.0.1:19113
```

`--daemon-address tcp://host:port` selects the ZMQ request/reply endpoint.
An existing HTTP-style daemon address can still supply the host; in ZMQ mode
the default RPC endpoint is then `tcp://<host>:19112`, not the HTTP port.
`--daemon-zmq-rpc tcp://host:port` overrides that RPC endpoint explicitly.
`--daemon-zmq-pub` independently overrides the PUB endpoint. IPv6 endpoints use
brackets, for example `tcp://[::1]:19112`. Only TCP ZMQ endpoints are supported.

To explicitly use the previous HTTP data transport:

```sh
build/src/simplewallet --wallet-file my.wallet \
  --daemon-transport http --daemon-address http://127.0.0.1:11211
```

Builds without ZMQ support retain HTTP as their default; explicitly requesting
`--daemon-transport zmq` in such a build reports an error. PUB payloads are only
refresh hints and never directly modify wallet state. Wallet transaction relay
privacy/Tor settings are unchanged by selection of the synchronization transport.

While connected, a block or mempool event schedules a refresh and mempool scan.
Bursts are coalesced, with at most one automatic refresh every two seconds.
A 60-second reconciliation refresh recovers missed events, including mempool
removals and subscription setup races. Connecting or reconnecting also schedules
a catch-up refresh. An idle notification connection does not poll the daemon
every two seconds; only the local scheduler is checked every 200 milliseconds.

An unavailable/disconnected publisher, `--no-daemon-zmq`, or a build without
ZMQ support uses two-second refresh polling, with an explicit log message.
Polling uses the selected data transport: losing PUB does **not** switch a
ZMQ wallet to HTTP. If ZMQ RPC itself is unavailable, the wallet reports failure
and retries; HTTP must be explicitly selected.
Connection interruptions are retried automatically; failed wallet refreshes
retry after two seconds even if the notification connection remains healthy.
PoS mining retains its independent two-second iteration schedule.

Console commands and background refreshes are serialized against the same
wallet; refresh pauses while a command (including a password prompt) holds it.
Manual `refresh` remains available. In console mode, `--no-refresh` now disables
both startup and background refresh; it does not disable a manual refresh.
Offline mode never starts a subscriber or automatic refresh worker. One-shot
console commands do not start a background worker either.

PUB connections are unencrypted and unauthenticated. Use only a trusted endpoint
and network or an SSH tunnel, just as for other daemon interfaces.

## Logging

In the daemon console, `set_log 2` enables a `ZMQ published` entry after each
successful PUB send, containing only the topic and frame size in bytes.
This confirms submission to the PUB socket, not delivery to any subscriber.

In the simplewallet console, `set_log 2` logs received
notification topics and frame sizes, plus automatic refresh start/completion,
blocks fetched, and wallet height. Receipt confirms arrival at the wallet;
refresh completion confirms that block refresh and mempool scanning finished.
These messages do not log notification payloads or wallet secrets.

Simplewallet writes these entries to its log file (`--log-file`). Run
`enable_console_logger` to also show them in its console; it follows the current
`set_log` level. For startup diagnostics or wallet-RPC mode, use `--log-level 2`.
The daemon accepts `--log-level 2` as well. Levels 0 and 1 omit routine
publication, receipt, and refresh diagnostics. Existing connection/disconnection,
fallback notices, and errors retain their normal visibility.

## Request/reply RPC

Connect a ZeroMQ `REQ` socket to the RPC endpoint. Send a **single frame** containing
a JSON-RPC 2.0 request and receive a single JSON response frame:

```json
{"jsonrpc":"2.0","id":1,"method":"getblockcount","params":{}}
```

Methods, parameter types, results, errors, and synchronization checks are those
of Zano's existing HTTP `/json_rpc` interface. Legacy/binary wallet operations
use the separate binary envelope below, not JSON-RPC method aliases.
JSON-RPC batches and no-response
notifications are not supported; every REQ receives a reply. Include `jsonrpc`,
`id`, `method`, and `params` in requests. Unknown methods return `-32601`,
malformed JSON returns `-32700`, and invalid requests return `-32600`.
Multipart requests are rejected without preventing subsequent requests.

Restricted mode allows only:

* `getblockcount`, `getlastblockheader`, `getblockheaderbyhash`,
  `getblockheaderbyheight`
* `getinfo`, `get_pool_info`, `get_all_pool_tx_list`, `get_tx_details`,
  `get_pool_txs_brief_details`, `get_current_core_tx_expiration_median`
* Wallet synchronization reads: `get_est_height_from_date`, `get_alias_details`,
  `get_alias_by_address`, `get_alias_reward`, `get_all_alias_details`,
  `get_aliases`, `alias_lookup`, `get_blocks_details`, `get_asset_info`, `getrandom_outs`,
  `getrandom_outs3`, `getrandom_outs4`

These are Zano method names, not Monero's separate ZMQ RPC method catalog.
Restricted mode applies only to ZMQ and does not change HTTP RPC policy.

### Binary wallet RPC envelope

The Zano wallet extension uses the same REQ/REP socket and single-frame framing.
Both requests and replies start with the eight ASCII bytes `ZANWRPC1`, without
a terminating NUL, followed by Zano/epee portable-storage binary serialization:

* Request: `uri` (string), `body` (binary string).
* Reply: `code` (uint32), `body` (binary string).

The body retains the existing operation's exact binary or JSON encoding. Codes
use HTTP-style values (`200`, `400`, `403`, `413`, `500`) for compatibility with
the existing codecs; no HTTP connection or HTTP wire headers are involved.
Nested binary envelopes are rejected.

Read-only routes available in restricted mode:

* `/getheight`, `/getinfo`, `/gettransactions`
* `/getblocks.bin`, `/get_o_indexes.bin`, `/get_tx_pool.bin`
* `/getrandom_outs.bin`, `/getrandom_outs3.bin`, `/getrandom_outs4.bin`
* `/check_keyimages.bin`, `/get_pos_details.bin`
* `/json_rpc`, subject to the same restricted JSON-RPC method allowlist above

Unrestricted mode additionally supports `/sendrawtransaction` and `/force_relay`;
`/start_mining` and `/stop_mining` require a build with `CPU_MINING_ENABLED`.
Other legacy routes are not exposed. Existing daemon admin-API gates still
apply, including `--rpc-enable-admin-api` for force relay and pool management.
Restricted mode permits wallet synchronization but not transaction submission
or staking/block submission. Remove the restricted flag only on a trusted,
appropriately firewalled RPC endpoint when those write operations are needed.

Requests are limited to 16 MiB and replies to 64 MiB. Block synchronization
batches are shortened to fit; the next request resumes from the returned chain
history, without changing block contents. An individual block or another
operation's response that exceeds the limit returns `413` explicitly.

One client worker owns the persistent REQ socket, including across interactive
and automatic refresh calls. Timed-out or malformed replies cause socket
replacement before another request. A failed operation is not automatically
replayed by the transport, avoiding ambiguous duplicate write requests.
Wallet shutdown cancels a pending ZMQ request rather than waiting for its full
connection timeout.

## Event subscriptions

Connect a ZeroMQ `SUB` socket to a PUB endpoint and subscribe to a topic prefix,
for example `json-minimal-chain_main:`. Each message is **one frame**:

```text
topic-name:JSON
```

There is no multipart topic frame, NUL terminator, or Bitcoin-style sequence
frame. Split on the **first** colon. All hashes are lowercase hexadecimal.

| Topic | Zano JSON payload |
|---|---|
| `json-minimal-chain_main` | `{"first_height":123,"first_prev_id":"<hash>","ids":["<hash>"]}` |
| `json-full-chain_main` | Array of `{"id":"<block hash>","blob":"<canonical Zano block hex>"}` |
| `json-minimal-txpool_add` | Array of `{"id":"<hash>","blob_size":1234,"fee":1000000000}` |
| `json-full-txpool_add` | Array of `{"id":"<transaction hash>","blob":"<canonical Zano transaction hex>"}` |
| `json-full-miner_data` | `{"height":124,"prev_id":"<hash>","pow_difficulty":"123","pos_difficulty":"456"}` |

`chain_main` is published after successful database commit, for new main-chain
blocks only. A successful reorganization reports the replacement blocks in
ascending height order, starting at the fork height. Uncommitted/invalid blocks
and alternative blocks that do not become main-chain blocks are not published.
`first_height` is zero-based; `first_prev_id` is the predecessor of the first
replacement block. It can therefore identify a reorganization.

`txpool_add` reports newly committed, non-`kept_by_block` transactions, not failed
submissions or duplicate insertions. Fees use atomic Zano units. Zano does not
define Monero transaction weight, so minimal events do not include `weight`.
Full events carry lossless canonical Zano binary objects encoded as hexadecimal,
not Monero transaction/block JSON. Decode `blob` with Zano's block/transaction
deserializer. This avoids Zano's diagnostic JSON serializer, which is not a valid
wire format for all transaction extras.
There are no transaction-removal or chain-detachment topics.

`miner_data` follows main-chain changes and describes the next height and tip.
Both difficulties are decimal strings, since Zano has separate PoW and PoS
difficulties. It is an invalidation hint, **not** a Monero mining template:
it does not contain Monero's seed hash, backlog, or reward/weight fields.
Fetch a Zano block template through RPC when needed. Mempool changes are signaled
by `txpool_add`, not by an additional `miner_data` event.

## Delivery, resource limits, and shutdown

ZeroMQ PUB/SUB is best-effort, not a durable event log. Initial subscription
setup, slow subscribers, reconnects, and shutdown can lose notifications.
There is no replay or initial-state message. Fetch an initial snapshot through
RPC and periodically reconcile height/tip and mempool state; never treat an event
as independently verified blockchain or wallet state. A wallet can use events
to trigger RPC refreshes, but must retain catch-up/recovery logic.
Do not assume a total ordering between concurrently processed chain and pool
events.

One worker owns all ZMQ sockets. Core callbacks enqueue notifications without
waiting for subscribers. The application queue is limited to 32 MiB, individual
notifications/incoming request frames to 16 MiB, and socket high-water marks to
1,000 messages.
Oversized incoming frames are disconnected by libzmq. Oversized notifications
and application-queue overflow drop the affected event and log a resynchronization
warning; blockchain processing continues. Unexpected transport failures are
logged and request daemon shutdown rather than silently abandoning the service.
Normal shutdown stops ZMQ before core deinitialization and discards pending
notifications without waiting for disconnected clients.

## Tests

```sh
cmake -S . -B build -DENABLE_ZMQ=ON -DBUILD_TESTS=ON
cmake --build build --target zmq_tests zmq_rpc_tests
cmake --build build --target wallet_refresh_tests zmq_wallet_tests
ctest --test-dir build -R '^(wallet_refresh|zmq|zmq_rpc|zmq_wallet)_tests$' --output-on-failure
```

`wallet_refresh_tests` checks the polling-only implementation even in a
ZMQ-enabled build; `zmq_wallet_tests` covers notifications, reconciliation,
refresh retries, disconnect fallback, reconnect catch-up, and idle shutdown.
`zmq_rpc_tests` also verifies binary wallet RPC, restricted-mode enforcement,
timeout/socket recovery, and a generated wallet's initial synchronization and
mempool scan with HTTP unavailable.

# drand on Logos

Public randomness and timelock rounds from [drand](https://drand.love) — the League of Entropy's
threshold-BLS beacon — carried over **Logos Delivery**, as a [Logos Basecamp](https://github.com/logos-co/logos-basecamp)
module you can run in the app or headless.

<p align="center"><img src="brand/icon.png" width="96" alt="drand icon"></p>

- **`drand_core`** — a Basecamp core module. It listens on the Delivery topic
  `/drand/1/quicknet/json`, **verifies every round against drand quicknet's public key** (BLS12-381,
  via [blst](https://github.com/supranational/blst)), and keeps the recent ones. Switch on the
  **relay** and it also fetches rounds from the drand HTTP API and publishes them on that topic for
  everyone else. Other modules call `verify(round, sig)`, `getRound(round)`, `roundAt(time)`.
  It also does **timelock encryption**: `seal(text, round)` / `open(ciphertext)` in drand's own
  **tlock** format, so `tle`, tlock-rs and tlock-js open what it seals, and the other way round.
- **`drand`** — a small Basecamp view: the latest verified round, recent rounds, the relay switch,
  a **timelock demo** (write a message, seal it to a round a minute from now, watch it open by
  itself), a box to open any tlock ciphertext, and a verify tool.

![The drand view](docs/view.png)

![Timelock demo: a sealed message opened by itself when its round came out; a sealed bid is still locked](docs/timelock.png)

## Why

A drand round is a BLS signature over the round number, made by a threshold of the League of
Entropy's members. Once round *N* is published, anyone can check it, and nobody could have
produced it earlier unless a threshold of members colluded. That gives two things apps on Logos
need and can't easily build alone:

- **Public randomness** — `sha256(signature)`: unbiasable, verifiable, the same for everyone.
  Fair draws, shuffles, committee selection, game dice.
- **Timelock encryption** — with [tlock](https://github.com/drand/tlock), data sealed *to round N*
  can be opened by anyone once round *N* is out, and by nobody before. Commit–reveal games,
  sealed-bid auctions, hidden votes, embargoed releases — with no keeper who could peek early and no
  keeper who must stay online to reveal.

Apps could fetch rounds from drand's HTTP API directly. Carrying them on Delivery means a Logos app
needs no extra network dependency, gets rounds pushed instead of polling, and can catch up from
Delivery's store. **The relay is not trusted**: every round is self-verifying, so a relay can only
withhold rounds, never forge them.

## Using it from your app

### Over Delivery, without drand_core

Subscribe to `/drand/1/quicknet/json`. Messages use the Loam wire format: the message bytes are
the base64 **text** of this JSON:

```json
{"v":1, "chain":"52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971",
 "round":34350393, "sig":"<96 hex chars: the 48-byte G1 signature>"}
```

- Through `loam_core`: base64-decode the `received` event's `payloadB64` once → the JSON.
- Raw `delivery_module`: `messageReceived`'s `{"_bytes"}` is URL-safe base64 → decode it, then
  base64-decode the result again.

**Verify before use** (that is the whole point): quicknet is `bls-unchained-g1-rfc9380` —
signature in G1 (48 bytes), public key in G2 (96 bytes), message `sha256(round as 8-byte big-endian)`,
hash-to-curve DST `BLS_SIG_BLS12381G1_XMD:SHA-256_SSWU_RO_NUL_`. Public key:

```
83cf0f2896adee7eb8b5f01fcad3912212c437e0073e911fb90022d3e760183c8c4b450b6a0a6c3ac6a5776a2d1064510d1fec758c921cc22b0e17e63aaf4bcb5ed66304de9cf809bd274ca73bab4af5a6e9c76a4bc09e76eae8991ef5ece45a
```

Round *N* is published at `1692803367 + (N − 1) × 3` (unix seconds). Randomness is `sha256(sig)`.
In Rust, [`tlock`](https://crates.io/crates/tlock) and [`drand-verify`](https://crates.io/crates/drand-verify)
do both; [`core/src/drand_verify.hpp`](core/src/drand_verify.hpp) is a 100-line C++ version on blst.

**Seal only to rounds the relays publish.** Relays publish every *step*-th round (default 3, so
`N % 3 == 0`, one every 9 s) to stay inside the RLN message budget. If you seal to a round no relay
publishes, it still opens — fetch it from `https://api.drand.sh/<chain>/public/<N>` — but not over
Delivery.

**Late or offline?** A round you missed is in Delivery's store for a while (logos.test keeps about
3 days) — or fetch it from the drand HTTP API. Both are equally safe, because you verify.

### Through drand_core (Basecamp module)

Declare `drand_core` in your module's `dependencies` and call it. Every method returns a JSON string.

| Method | Returns |
|---|---|
| `snapshot()` | Everything: node status, latest round, recent rounds, relay settings and counters |
| `verify(round, sigHex)` | `{"ok":true,"valid":true,"randomness":"<hex>"}` or `valid:false` + `error` |
| `getRound(round)` | `{"ok":true,"round","sig","randomness","source","at","time"}`; a round not held but already published is fetched over HTTP: `{"ok":false,"pending":true}`, then it arrives via `roundReceived` |
| `roundAt(unixSecs)` | The first round published at or after that time, and `relayedRound`: the first one from then on that relays publish — the round to seal to |
| `roundTime(round)` | When a round is published, and the current round |
| `setRelay("true"/"false")` | Relay on/off (persisted) |
| `setConfig(json)` | `{"step":3, "maxPerWindow":75, "sources":["https://api.drand.sh", …]}` (persisted) |
| `start(cfgJson)` | Start (or adopt) the Delivery node; done automatically a second after load |
| `seal(text, round)` | tlock-encrypt `text` to `round`: `{"ok":true,"id","ciphertext":<armored age file>,"round","time"}`. Also listed in `snapshot().sealed` (without the text) |
| `sealMine(text, round)` | The same, marked `mine: true` in `snapshot().sealed`: what the user sealed in the drand view, listed apart from other modules' seals |
| `open(ciphertext)` | `{"ok":true,"plaintext"}` once the round is out; `{"ok":false,"locked":true,"round","time"}` before; `{"ok":false,"pending":true}` while the round's signature is fetched (call again) |
| `forgetSealed(id)` | Drop a sealed item (`""` = all, `"mine"` / `"others"` = only the user's own / only other modules') |
| `fetchLatest()` | Fetch the newest round over HTTP now |

Events: `roundReceived(json)` for every new verified round, `stateChanged(json)` with the snapshot.

From a QML view: `logos.callModuleAsync("drand_core", "verify", [round, sig], cb)`.

## Timelock encryption (tlock)

`drand_core` implements drand's [tlock](https://github.com/drand/tlock) scheme in C++
([`core/src/tlock.hpp`](core/src/tlock.hpp), on blst and OpenSSL):

- **Seal:** a random 16-byte key is encrypted to the *identity* `sha256(round)` with Boneh–Franklin
  identity-based encryption under quicknet's public key; the message is encrypted with that key.
  The output is an [age](https://age-encryption.org) v1 file with a `-> tlock <round> <chain hash>`
  recipient stanza, ASCII-armored.
- **Open:** round *N*'s signature *is* the private key for identity `sha256(N)`. Once the round is
  published anyone can open the file; before that, nobody can — including whoever sealed it.

The format is the one drand's `tle` CLI, [tlock-rs](https://github.com/thibmeu/tlock-rs) and
[tlock-js](https://github.com/drand/tlock-js) use. `core/test/tlock_test.cpp` checks both directions
against tlock-rs: a file sealed by tlock-rs opens here, and files sealed here (empty, short, and
>64 KiB, which spans two payload chunks) open in tlock-rs. To try the interop yourself: in the view, seal a message and press "Copy ciphertext"; any tlock
tool (`tle`, tlock-rs's `tlock_age`, tlock-js) opens it after its round when pointed at drand's
quicknet chain. The other way, paste a quicknet tlock file into "Open a tlock ciphertext".

Use it for commit–reveal (seal the move, reveal happens by itself), sealed-bid auctions, hidden
votes until a deadline, or a message to the future. Sealed items in the demo are kept in the
module's data folder (`sealed.json`, at most 20); the ciphertext is not secret once its round is out.

## Running a relay

More relays = more availability; they cannot forge rounds, so anyone can run one.

**In Basecamp:** install `drand` (it pulls `drand_core`), open it, press **Start relaying**.

**Headless** with [`logosctl`](https://github.com/logos-co/logos-basecamp) (Basecamp 0.3.x):

```sh
logosctl package install -y --file drand_core.lgx    # and delivery_module, if not installed
logosctl module load drand_core
logosctl call drand_core setRelay str:true
logosctl call drand_core snapshot
```

`DRAND_RELAY=1` in the daemon's environment turns the relay on at start; `DRAND_NODE_CONFIG`
(JSON) overrides the Delivery node config (e.g. `{"rln":true}` to use the RLN-on `logos.test` preset).

**Sharing a node.** `drand_core` doesn't need a Delivery node of its own. If another module in the
same Basecamp or `logosctl` session already created one (`loam_core`, an app), `drand_core`
**adopts** it and only subscribes its topic. The node's config then is that module's.

**The RLN budget.** Under RLN a node may publish a fixed number of messages per epoch (about 100 per
10 minutes), shared by every app on that node. The relay caps itself at `maxPerWindow` sends per
600 s (default 75) and publishes every `step`-th round (default 3 → ~67 per 10 min). Every other
round would be exactly 100: no room for anything else on the node.

## Trust model and limits

- **What you trust:** that fewer than a threshold of League of Entropy members collude. If they did,
  they could compute future rounds early — and open timelocked data early. Nothing in drand or here
  can detect that. This is the same assumption every drand/tlock user makes.
- **What you don't trust:** relays, Delivery, the HTTP API. A bad relay can only drop rounds.
- **Liveness:** if drand stalls, rounds (and timelocked data) arrive late — never early.
- **Not Logos-native:** the beacon is an external network. A threshold beacon run by Logos node
  operators is possible later; this is the pragmatic first step.

## Building

Basecamp 0.3.x, `logos-module-builder` 0.3.1, Nix:

```sh
nix build ./core#lgx-portable    # drand_core (Linux x86_64)
nix build ./ui#lgx-portable      # drand view
```

CI ([`.github/workflows/build.yml`](.github/workflows/build.yml)) builds Linux x86_64, Linux ARM64 and
macOS Apple Silicon; releases carry one merged package per module with all three. See
[RELEASING.md](RELEASING.md).

Tests: `core/test/verify_test.cpp` checks BLS verification against a real quicknet round;
`core/test/tlock_test.cpp` checks tlock interop with tlock-rs (see `core/test/README.md`).
`ui/harness/` renders the view offscreen against a running `drand_core`.

blst is compiled from source inside the module build (`blst-src` flake input, v0.3.14) with
`__BLST_PORTABLE__`, so the module runs on any x86_64 CPU and picks the ADX/BMI2 code at run time.

`core/src/delivery_transport.hpp` and `segment_compat.hpp` are vendored from
[loam-basecamp](https://github.com/vpavlin/loam-basecamp) (`core/include/loam/`, efaeaec): the node
lifecycle (create or adopt, start, peerless reconnect) and the Loam wire format.

`legacy/` holds the first relay, a Python script driving `logosctl`; it is no longer used.

## License

MIT or Apache-2.0, at your option.

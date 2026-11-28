# drand-relay

Relays drand **quicknet** rounds onto Logos Delivery so Logos apps (first: Undergrowth) can use
timelock encryption (tlock) and public randomness over Delivery.

- Topic: `/drand/1/quicknet/json`, plain relay, logos.test.
- Message: `{"v":1,"chain":"52db9ba7…e971","round":N,"sig":"<hex>"}`. Every 3rd round
  (`N % 3 == 0`, a 9 s step); seal only to such rounds.
- Not trusted: verify `sig` against quicknet's public key (`bls-unchained-g1-rfc9380`),
  randomness = sha256(sig). The relay publishes only when two drand HTTP endpoints agree.
- Sends through an existing logosctl session (default: the logos-pin hub's), so it runs no
  Delivery node of its own. That node's RLN membership is shared: cap 75 sends / 600 s.
- Fallback for clients: fetch the same round from `https://api.drand.sh/<chain>/public/<N>`.

Deploy: `relay.py` → `/root/drand-relay/`, `drand-relay.service` → `/etc/systemd/system/`.

License: MIT or Apache-2.0, at your option.

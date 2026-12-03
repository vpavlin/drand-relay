#pragma once

#include <string>
#include "logos_module_context.h"

struct DrandCorePrivate;

/**
 * DrandCoreImpl - drand "quicknet" randomness on Logos Delivery.
 *
 * Listens on the Delivery content topic /drand/1/quicknet/json, verifies every round it
 * receives against quicknet's BLS public key (blst), and keeps the recent ones. Optionally
 * RELAYS: fetches every STEP-th round from the drand HTTP API, verifies it, and publishes it
 * on the topic, so Logos apps get rounds without talking to drand themselves. A round is
 * self-verifying, so nobody has to trust the relay.
 *
 * Other modules can call verify(round, sig) and getRound(round), and listen to roundReceived.
 * Uses for a round: public randomness (sha256 of the signature) and timelock encryption
 * (tlock: whatever is sealed to round N opens when round N's signature is published).
 *
 * The Delivery node: created on start, or ADOPTED when another module on the same host
 * (loam_core, another app) already created it. Rounds use the Loam wire format: the bytes on
 * the wire are the base64 text of the JSON {"v":1,"chain","round","sig"}.
 *
 * Settings persist in <instancePersistencePath>/drand.json. Headless: DRAND_RELAY=1 turns the
 * relay on at start, DRAND_NODE_CONFIG (JSON) overrides the delivery node config.
 *
 * Module glue rules: every public method returns a JSON string, at most 4 arguments, no
 * default arguments, no trailing comments on declarations.
 */
class DrandCoreImpl : public LogosModuleContext
{
public:
    DrandCoreImpl();
    ~DrandCoreImpl() override;

    // Full state: node, latest round, recent rounds, relay settings and counters.
    std::string snapshot();

    // Start the delivery node (or adopt the running one) and listen. Called automatically
    // about a second after load; calling it again does nothing. cfgJson: delivery node
    // config overrides as JSON, "" or "{}" for the default (logos.test without RLN).
    std::string start(const std::string& cfgJson);

    // Relay on or off: "true" / "false". Persisted.
    std::string setRelay(const std::string& enabled);

    // configJson: {"step": 3, "maxPerWindow": 75, "sources": ["https://api.drand.sh", ...]}.
    // Missing keys keep their value. step >= 1; maxPerWindow counts sends per 600 s.
    std::string setConfig(const std::string& configJson);

    // Verify a round: {"ok":true,"valid":true,"randomness":"<hex>"} or valid:false + error.
    std::string verify(const std::string& round, const std::string& sigHex);

    // A round we hold: {"ok":true,"round","sig","randomness","source","at"}. A round we lack
    // that has already been published is fetched over HTTP: {"ok":false,"pending":true}; it
    // then arrives through roundReceived and the next getRound.
    std::string getRound(const std::string& round);

    // When a round is published (unix seconds) and which round is current now.
    std::string roundTime(const std::string& round);

    // The round published at or after unix time unixSecs, and the first round from then on that
    // the relay publishes (a multiple of its step): the round to seal to for "open at that time".
    std::string roundAt(const std::string& unixSecs);

    // Timelock (tlock, compatible with drand's tle / tlock-rs / tlock-js): seal text to a round.
    // Returns {"ok":true,"id","ciphertext":<armored age file>,"round","time"}; the item is also kept
    // in snapshot().sealed (without the text) so a view can show it and open it later.
    std::string seal(const std::string& text, const std::string& round);
    // The same, marked as the user's own (snapshot().sealed[].mine = true): for the drand view, so
    // the user's messages are listed apart from what other modules (e.g. a game) seal.
    std::string sealMine(const std::string& text, const std::string& round);

    // Open a tlock ciphertext (armored or binary age). {"ok":true,"plaintext","round"} once the
    // round is out; {"ok":false,"locked":true,"round","time"} before; {"ok":false,"pending":true}
    // while the round's signature is being fetched (call again).
    std::string open(const std::string& ciphertext);

    // Drop a sealed item from the list (id from seal / snapshot().sealed). "" clears the list,
    // "mine" only the user's own, "others" only those sealed by other modules.
    std::string forgetSealed(const std::string& id);

    // Fetch the latest round over HTTP now (it is verified like any other).
    std::string fetchLatest();

protected:
    void onContextReady() override;

logos_events:
    // {"round","sig","randomness","source":"delivery"|"http"|"relay","at"} for every new verified round.
    void roundReceived(const std::string& json);
    // The snapshot() JSON, on any change.
    void stateChanged(const std::string& json);

private:
    DrandCorePrivate* d = nullptr;
    friend struct DrandCorePrivate;
};

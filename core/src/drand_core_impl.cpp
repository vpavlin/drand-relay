// drand_core_impl.cpp - listen for, verify, and optionally relay drand quicknet rounds on
// Logos Delivery. See drand_core_impl.h for the API and README.md for the protocol.
#include "drand_core_impl.h"
#include "logos_sdk.h"            // LogosModules + LogosMap (nlohmann::json)
#include "logos_lp_client.h"      // raw delivery event subscribe (payload untouched)
#include "logos_result.h"         // StdLogosResult
#include "delivery_transport.hpp" // vendored from loam-basecamp core/include/loam (wire v1)
#include "drand_verify.hpp"
#include "tlock.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>

using json = nlohmann::json;
using DT = loam::delivery::DeliveryTransport<LogosMap>;

static const char* kVersion = "0.3.4";
static const char* kTopic = "/drand/1/quicknet/json";
static const int kWindowSecs = 600;
static const size_t kKeepRounds = 600;
static const size_t kRecentShown = 20;
static const size_t kKeepSealed = 20;

template <typename F>
static auto guarded(const char* where, F fn)
{
    return [where, fn](auto&&... args) mutable {
        try {
            if constexpr (std::is_invocable_v<F&, decltype(args)...>) fn(std::forward<decltype(args)>(args)...);
            else if constexpr (std::is_invocable_v<F&>) fn();
        }
        catch (const std::exception& e) { std::fprintf(stderr, "[drand_core] %s: %s\n", where, e.what()); }
        catch (...) { std::fprintf(stderr, "[drand_core] %s: unknown exception\n", where); }
    };
}

static std::array<uint8_t, 32> sha256(const uint8_t* p, size_t n)
{
    const QByteArray h = QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(p), int(n)),
                                                  QCryptographicHash::Sha256);
    std::array<uint8_t, 32> out{};
    std::copy(h.begin(), h.begin() + 32, out.begin());
    return out;
}

static int64_t nowSecs() { return QDateTime::currentSecsSinceEpoch(); }
static int64_t nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

static bool parseRound(const std::string& s, uint64_t& out)
{
    if (s.empty() || s.size() > 19) return false;
    uint64_t v = 0;
    for (char c : s) { if (c < '0' || c > '9') return false; v = v * 10 + uint64_t(c - '0'); }
    if (v == 0) return false;
    out = v;
    return true;
}

static std::string errJson(const std::string& msg) { return json{{"ok", false}, {"error", msg}}.dump(); }

struct SealedRec {
    std::string id, ciphertext;
    uint64_t round = 0;
    int64_t createdAt = 0;
    bool mine = false;   // sealed from the drand view (sealMine), not by another module
};

struct RoundRec {
    std::string sig, randomness, source;
    int64_t at = 0;
};

struct DrandCorePrivate {
    DrandCoreImpl* q;
    QObject* loop = nullptr;
    QNetworkAccessManager* nam = nullptr;
    QTimer* timer = nullptr;
    std::recursive_mutex mtx;

    std::unique_ptr<DT> transport;
    std::unique_ptr<logos::LpClient> raw;
    std::vector<logos::LpSubscription> rawSubs;
    bool started = false;
    std::string nodeError, nodeWarning;
    std::string rlnCfg;                         // the RLN-on node config ("" = never RLN)
    std::string rlnMode = "off";               // status().node.rln
    std::unique_ptr<logos::LpClient> rlnClient; // rln_module: is there an active membership (createNode)

    std::map<uint64_t, RoundRec> rounds;   // verified rounds we hold, newest last
    std::set<uint64_t> fetching;           // HTTP fetches in flight

    // Settings (persisted).
    bool relay = false;
    int step = 3;
    int maxPerWindow = 75;
    std::vector<std::string> sources = {"https://api.drand.sh", "https://api2.drand.sh",
                                        "https://drand.cloudflare.com", "https://api3.drand.sh"};

    // Counters.
    uint64_t received = 0, verified = 0, rejected = 0, duplicates = 0;
    uint64_t relaySent = 0, relayFailed = 0, relaySkipped = 0;
    uint64_t lastRelayed = 0;
    std::string relayError;
    std::deque<int64_t> sentTimes;
    bool emitArmed = false;
    std::vector<SealedRec> sealed;   // newest first, at most kKeepSealed

    explicit DrandCorePrivate(DrandCoreImpl* q_) : q(q_) {}
    ~DrandCorePrivate() { delete timer; delete nam; delete loop; }

    std::string dataPath() const
    {
        const std::string dir = q->instancePersistencePath();
        return dir.empty() ? std::string() : dir + "/drand.json";
    }

    void load()
    {
        const std::string p = dataPath();
        if (p.empty()) return;
        std::ifstream f(p);
        if (!f) return;
        std::stringstream ss; ss << f.rdbuf();
        const json j = json::parse(ss.str(), nullptr, false);
        applyConfig(j);
        if (j.is_object() && j.contains("relay") && j["relay"].is_boolean()) relay = j["relay"].get<bool>();
    }

    std::string sealedPath() const
    {
        const std::string dir = q->instancePersistencePath();
        return dir.empty() ? std::string() : dir + "/sealed.json";
    }

    void loadSealed()
    {
        const std::string p = sealedPath();
        if (p.empty()) return;
        std::ifstream f(p);
        if (!f) return;
        std::stringstream ss; ss << f.rdbuf();
        const json j = json::parse(ss.str(), nullptr, false);
        if (!j.is_array()) return;
        for (const auto& e : j) {
            if (!e.is_object() || !e.contains("id") || !e.contains("ciphertext") || !e.contains("round")) continue;
            if (!e["id"].is_string() || !e["ciphertext"].is_string() || !e["round"].is_number_unsigned()) continue;
            SealedRec r{e["id"].get<std::string>(), e["ciphertext"].get<std::string>(), e["round"].get<uint64_t>(),
                        e.contains("createdAt") && e["createdAt"].is_number() ? e["createdAt"].get<int64_t>() : 0,
                        e.contains("mine") && e["mine"].is_boolean() && e["mine"].get<bool>()};
            sealed.push_back(r);
        }
    }

    void saveSealed()
    {
        const std::string p = sealedPath();
        if (p.empty()) return;
        json j = json::array();
        for (const auto& r : sealed) j.push_back({{"id", r.id}, {"ciphertext", r.ciphertext}, {"round", r.round}, {"createdAt", r.createdAt}, {"mine", r.mine}});
        const std::string tmp = p + ".tmp";
        { std::ofstream f(tmp, std::ios::trunc); f << j.dump(); }
        std::rename(tmp.c_str(), p.c_str());
    }

    void save()
    {
        const std::string p = dataPath();
        if (p.empty()) return;
        json j = {{"relay", relay}, {"step", step}, {"maxPerWindow", maxPerWindow}, {"sources", sources}};
        const std::string tmp = p + ".tmp";
        { std::ofstream f(tmp, std::ios::trunc); f << j.dump(2); }
        std::rename(tmp.c_str(), p.c_str());
    }

    std::string applyConfig(const json& j)
    {
        if (!j.is_object()) return "";
        if (j.contains("step")) {
            if (!j["step"].is_number_integer() || j["step"].get<int>() < 1 || j["step"].get<int>() > 1200)
                return "step must be a whole number from 1 to 1200";
            step = j["step"].get<int>();
        }
        if (j.contains("maxPerWindow")) {
            if (!j["maxPerWindow"].is_number_integer() || j["maxPerWindow"].get<int>() < 1)
                return "maxPerWindow must be a whole number above 0";
            maxPerWindow = j["maxPerWindow"].get<int>();
        }
        if (j.contains("sources")) {
            if (!j["sources"].is_array() || j["sources"].empty()) return "sources must be a list of URLs";
            std::vector<std::string> s;
            for (const auto& u : j["sources"]) {
                if (!u.is_string()) return "sources must be a list of URLs";
                std::string v = u.get<std::string>();
                while (!v.empty() && v.back() == '/') v.pop_back();
                if (v.rfind("https://", 0) != 0 && v.rfind("http://", 0) != 0) return "a source must start with https://";
                s.push_back(v);
            }
            sources = s;
        }
        return "";
    }

    // ── state ────────────────────────────────────────────────────────────────────────────
    json roundJson(uint64_t r, const RoundRec& x) const
    {
        return {{"round", r}, {"sig", x.sig}, {"randomness", x.randomness}, {"source", x.source},
                {"at", x.at}, {"time", drand::timeOf(int64_t(r))}};
    }

    json state()
    {
        const int64_t now = nowSecs();
        json node = {{"started", started}, {"ready", transport && transport->ready()},
                     {"adopted", transport && transport->adopted()}, {"peers", transport ? transport->peers() : 0},
                     {"status", transport ? transport->status() : std::string("not started")},
                     {"rx", transport ? transport->rx() : 0}, {"tx", transport ? transport->tx() : 0}};
        if (!nodeError.empty()) node["error"] = nodeError;
        node["rln"] = rlnMode;
        if (!nodeWarning.empty()) node["warning"] = nodeWarning;
        json recent = json::array();
        size_t n = 0;
        for (auto it = rounds.rbegin(); it != rounds.rend() && n < kRecentShown; ++it, ++n) recent.push_back(roundJson(it->first, it->second));
        json latest = rounds.empty() ? json(nullptr) : roundJson(rounds.rbegin()->first, rounds.rbegin()->second);
        pruneWindow(now);
        const uint64_t cur = uint64_t(drand::roundAt(now));
        return {
            {"ok", true}, {"version", kVersion}, {"topic", kTopic},
            {"chain", {{"name", "quicknet"}, {"hash", drand::kQuicknetChain}, {"publicKey", drand::kQuicknetPublicKey},
                       {"genesis", drand::kQuicknetGenesis}, {"period", drand::kQuicknetPeriod},
                       {"scheme", "bls-unchained-g1-rfc9380"}}},
            {"now", now}, {"currentRound", cur}, {"node", node}, {"latest", latest}, {"recent", recent},
            {"held", rounds.size()},
            {"sealed", sealedJson()},
            {"counters", {{"received", received}, {"verified", verified}, {"rejected", rejected}, {"duplicates", duplicates}}},
            {"relay", {{"enabled", relay}, {"step", step}, {"maxPerWindow", maxPerWindow}, {"windowSecs", kWindowSecs},
                       {"sentInWindow", sentTimes.size()}, {"sent", relaySent}, {"failed", relayFailed},
                       {"skipped", relaySkipped}, {"lastRound", lastRelayed}, {"lastError", relayError},
                       {"sources", sources}, {"nextRound", nextDue(cur)}}},
        };
    }

    json sealedJson() const
    {
        json a = json::array();
        for (const auto& r : sealed)
            a.push_back({{"id", r.id}, {"round", r.round}, {"time", drand::timeOf(int64_t(r.round))},
                         {"createdAt", r.createdAt}, {"ciphertext", r.ciphertext}, {"roundHeld", rounds.count(r.round) > 0},
                         {"mine", r.mine}});
        return a;
    }

    void pruneWindow(int64_t now)
    {
        while (!sentTimes.empty() && now - sentTimes.front() >= kWindowSecs) sentTimes.pop_front();
    }

    uint64_t nextDue(uint64_t cur) const
    {
        uint64_t n = std::max(cur + 1, lastRelayed + 1);
        n += (uint64_t(step) - n % uint64_t(step)) % uint64_t(step);
        return n;
    }

    // Coalesce stateChanged: at most one every 250 ms.
    void changed()
    {
        if (emitArmed) return;
        emitArmed = true;
        QTimer::singleShot(250, loop, guarded("emit", [this] {
            std::string s;
            { std::lock_guard<std::recursive_mutex> lk(mtx); emitArmed = false; s = state().dump(); }
            q->stateChanged(s);
        }));
    }

    void onLoop(std::function<void()> fn)
    {
        QMetaObject::invokeMethod(loop, guarded("loop", std::move(fn)), Qt::QueuedConnection);
    }

    // ── rounds ───────────────────────────────────────────────────────────────────────────
    // Verify and keep a round. Returns true when it was new and valid.
    bool accept(uint64_t r, const std::string& sig, const std::string& source)
    {
        if (rounds.count(r)) { ++duplicates; return false; }
        const auto v = drand::verifyRound(r, sig, sha256);
        if (!v.valid) {
            ++rejected;
            std::fprintf(stderr, "[drand_core] rejected round %llu from %s: %s\n", (unsigned long long)r, source.c_str(), v.error.c_str());
            return false;
        }
        ++verified;
        RoundRec rec{sig, v.randomness, source, nowMs()};
        rounds[r] = rec;
        while (rounds.size() > kKeepRounds) rounds.erase(rounds.begin());
        const std::string ev = roundJson(r, rec).dump();
        QTimer::singleShot(0, loop, guarded("roundReceived", [this, ev] { q->roundReceived(ev); }));
        changed();
        return true;
    }

    void onFrame(const loam::delivery::Frame& f)
    {
        if (f.topic != kTopic) return;
        ++received;
        // Loam wire: f.bytes is the JSON. Tolerate one more base64 layer (raw senders).
        json j = json::parse(f.bytes, nullptr, false);
        if (!j.is_object()) j = json::parse(loam::delivery::b64::decode(f.bytes), nullptr, false);
        if (!j.is_object() || !j.contains("round") || !j.contains("sig") || !j["round"].is_number_unsigned() || !j["sig"].is_string()) {
            ++rejected; changed(); return;
        }
        if (j.contains("chain") && j["chain"].is_string() && j["chain"].get<std::string>() != drand::kQuicknetChain) {
            ++rejected; changed(); return;
        }
        accept(j["round"].get<uint64_t>(), j["sig"].get<std::string>(), "delivery");
        changed();
    }

    // ── HTTP ─────────────────────────────────────────────────────────────────────────────
    // Fetch round r ("latest" when r == 0) trying the sources in order; cb(round, sig) or cb(0, error).
    void fetch(uint64_t r, size_t idx, std::function<void(uint64_t, std::string)> cb)
    {
        if (idx >= sources.size()) { cb(0, "no drand source answered"); return; }
        const std::string url = sources[idx] + "/" + drand::kQuicknetChain + "/public/" + (r ? std::to_string(r) : std::string("latest"));
        QNetworkRequest req(QUrl(QString::fromStdString(url)));
        req.setTransferTimeout(6000);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("drand_core (Logos Basecamp)"));
        QNetworkReply* reply = nam->get(req);
        QObject::connect(reply, &QNetworkReply::finished, loop, guarded("fetch", [this, reply, r, idx, cb] {
            reply->deleteLater();
            std::lock_guard<std::recursive_mutex> lk(mtx);
            if (reply->error() == QNetworkReply::NoError) {
                const json j = json::parse(reply->readAll().toStdString(), nullptr, false);
                if (j.is_object() && j.contains("round") && j["round"].is_number_unsigned() && j.contains("signature") && j["signature"].is_string()
                    && (r == 0 || j["round"].get<uint64_t>() == r)) {
                    cb(j["round"].get<uint64_t>(), j["signature"].get<std::string>());
                    return;
                }
            }
            fetch(r, idx + 1, cb);
        }));
    }

    void fetchInto(uint64_t r, const std::string& source)
    {
        if (fetching.count(r)) return;
        fetching.insert(r);
        fetch(r, 0, [this, r, source](uint64_t got, std::string sig) {
            fetching.erase(r);
            if (got) accept(got, sig, source);
            changed();
        });
    }

    // ── relay ────────────────────────────────────────────────────────────────────────────
    void relayTick()
    {
        if (!relay || !transport || !transport->ready()) return;
        const int64_t now = nowSecs();
        const uint64_t cur = uint64_t(drand::roundAt(now));
        // The first round at or after the current one that is a multiple of step and newer than the
        // last relayed: never a backlog (a node that was down skips what it missed).
        const uint64_t due = nextDue(cur > 0 ? cur - 1 : 0);
        // Not published yet (1 s margin), or a relay of this round already in flight.
        if (drand::timeOf(int64_t(due)) + 1 > now || fetching.count(due)) return;
        pruneWindow(now);
        if (int(sentTimes.size()) >= maxPerWindow) {
            ++relaySkipped; lastRelayed = due; relayError = "rate cap reached"; changed(); return;
        }
        fetching.insert(due);
        fetch(due, 0, [this, due](uint64_t got, std::string sig) {
            fetching.erase(due);
            lastRelayed = std::max(lastRelayed, due);
            if (!got) { ++relayFailed; relayError = sig; changed(); return; }
            const auto v = drand::verifyRound(got, sig, sha256);
            if (!v.valid) { ++relayFailed; relayError = "drand source sent an invalid round: " + v.error; changed(); return; }
            const json msg = {{"v", 1}, {"chain", drand::kQuicknetChain}, {"round", got}, {"sig", sig}};
            sentTimes.push_back(nowSecs());
            if (transport->send(kTopic, msg.dump())) { ++relaySent; relayError.clear(); }
            else { ++relayFailed; relayError = "send failed (node not ready?)"; }
            // No self-echo on Delivery: keep our own copy.
            accept(got, sig, "relay");
            changed();
        });
    }

    // ── node ─────────────────────────────────────────────────────────────────────────────
    void startNode(const std::string& cfgJson)
    {
        if (started) return;
        started = true;
        DT::Ops ops;
        // The node config is picked when the node is made: RLN on when rln_module already holds an
        // active membership in the logos.test relay registry, RLN off otherwise (as loam_core 0.8.0).
        ops.createNode = [this](const std::string& cfg, DT::Cb cb) {
            auto create = [this, cb](const std::string& c) {
                q->modules().delivery_module.createNodeAsync(c, [this, cb](StdLogosResult r) {
                    onLoop([this, cb, r] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(r.success, r.error); changed(); });
                });
            };
            if (rlnCfg.empty()) { create(cfg); return; }
            if (!rlnClient) rlnClient = std::make_unique<logos::LpClient>("rln_module", "drand_core");
            const std::string on = rlnCfg;
            rlnClient->invokeAsync("get_memberships", json::array({"logos:testnet:e72240617cdefc92c4f7ec302bbc0127e74ea426ec5680fcea4ba3058071c834"}),
                [this, create, cfg, on](json r) {
                    for (int i = 0; i < 3 && r.is_string(); i++) r = json::parse(r.get<std::string>(), nullptr, false);
                    if (r.is_object() && !r.contains("memberships") && r.contains("value")) r = r["value"];
                    bool active = false;
                    if (r.is_object() && r.contains("memberships") && r["memberships"].is_array())
                        for (const auto& m : r["memberships"])
                            if (m.is_object() && m.value("state", std::string()) == "active") active = true;
                    onLoop([this, create, cfg, on, active] {
                        std::lock_guard<std::recursive_mutex> lk(mtx);
                        rlnMode = active ? "on" : "off: no active RLN membership yet";
                        std::fprintf(stderr, "drand_core: RLN %s\n", active ? "on" : "off (no active membership)");
                        create(active ? on : cfg);
                    });
                }, 8000);
        };
        ops.start = [this](DT::Cb cb) {
            q->modules().delivery_module.startAsync([this, cb](StdLogosResult r) {
                onLoop([this, cb, r] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(r.success, r.error); changed(); });
            });
        };
        ops.stop = [this](DT::Cb cb) {
            q->modules().delivery_module.stopAsync([this, cb](StdLogosResult r) {
                onLoop([this, cb, r] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(r.success, r.error); });
            });
        };
        ops.subscribe = [this](const std::string& t, DT::Cb cb) {
            q->modules().delivery_module.subscribeAsync(t, [this, cb](StdLogosResult r) {
                onLoop([this, cb, r] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(r.success, r.error); });
            });
        };
        ops.sendRaw = [this](const std::string& t, const LogosMap& p, DT::Cb cb) {
            q->modules().delivery_module.sendAsync(t, p, [this, cb](StdLogosResult r) {
                onLoop([this, cb, r] {
                    std::lock_guard<std::recursive_mutex> lk(mtx);
                    if (!r.success) { ++relayFailed; relayError = "send: " + r.error; changed(); }
                    cb(r.success, r.error);
                });
            });
        };
        if (!raw) raw = std::make_unique<logos::LpClient>("delivery_module", "drand_core");
        // messageReceived: [hash, contentTopic, payload, (source,) ts] - the timestamp is last.
        ops.onMessage = [this](DT::RecvCb rcb) {
            auto sub = raw->subscribe("messageReceived", [this, rcb](nlohmann::json a) {
                if (!a.is_array() || a.size() < 4) return;
                const std::string topic = a.at(1).is_string() ? a.at(1).get<std::string>() : std::string();
                const int64_t ts = a.back().is_number() ? (int64_t)a.back().get<double>() : 0;
                LogosMap payload = a.at(2);
                onLoop([this, rcb, topic, payload, ts] { std::lock_guard<std::recursive_mutex> lk(mtx); rcb(topic, "", payload, ts); });
            });
            if (sub.valid()) rawSubs.push_back(std::move(sub));
        };
        ops.onNodeStarted = [this](std::function<void(bool, const std::string&)> cb) {
            auto sub = raw->subscribe("nodeStarted", [this, cb](nlohmann::json a) {
                if (!a.is_array() || a.empty()) return;
                const bool ok = a.at(0).is_boolean() && a.at(0).get<bool>();
                const std::string msg = (a.size() > 1 && a.at(1).is_string()) ? a.at(1).get<std::string>() : std::string();
                onLoop([this, cb, ok, msg] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(ok, msg); changed(); });
            });
            if (sub.valid()) rawSubs.push_back(std::move(sub));
        };
        ops.metrics = [this](std::function<void(bool, const std::string&)> cb) {
            q->modules().delivery_module.getNodeInfoAsync("Metrics", [this, cb](StdLogosResult r) {
                const std::string v = r.value.is_string() ? r.value.get<std::string>() : r.value.dump();
                const bool ok = r.success;
                onLoop([this, cb, ok, v] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(ok, v); });
            });
        };
        ops.connectionStatus = [this](std::function<void(bool, const std::string&)> cb) {
            q->modules().delivery_module.getConnectionStatusAsync([this, cb](StdLogosResult r) {
                const std::string v = r.value.is_string() ? r.value.get<std::string>() : r.value.dump();
                const bool ok = r.success;
                onLoop([this, cb, ok, v] { std::lock_guard<std::recursive_mutex> lk(mtx); cb(ok, v); });
            });
        };

        DT::Config cfg;
        json app = cfgJson.empty() ? json::object() : json::parse(cfgJson, nullptr, false);
        if (!app.is_object()) app = json::object();
        if (const char* env = std::getenv("DRAND_NODE_CONFIG")) {
            const json e = json::parse(env, nullptr, false);
            if (e.is_object()) for (auto it = e.begin(); it != e.end(); ++it) app[it.key()] = it.value();
        }
        // RLN: "rln": false = always off; otherwise on only with an active membership (createNode).
        // Mix off unless asked: the logos.test preset's Mix RLN plugin needs the LEZ chain to START.
        const bool rlnOff = app.contains("rln") && app["rln"].is_boolean() && !app["rln"].get<bool>();
        app.erase("rln");
        cfg.rln = false;
        cfg.nodeConfigJson = loam::delivery::nodeConfig<LogosMap>(app, false).dump();
        rlnMode = rlnOff ? "off (rln:false)" : "checking";
        const bool logosTest = !app.contains("preset") || (app["preset"].is_string() && app["preset"].get<std::string>() == "logos.test");
        if (!rlnOff && logosTest) {
            json r = app;
            if (!r.contains("mix")) r["mix"] = false;
            rlnCfg = loam::delivery::nodeConfig<LogosMap>(r, true).dump();
        } else if (!rlnOff) {
            rlnMode = "set by the preset";
            cfg.nodeConfigJson = loam::delivery::nodeConfig<LogosMap>(app, true).dump();
        }
        cfg.onlyJoinedTopics = true;

        transport = std::make_unique<DT>(ops, cfg);
        transport->onFrame = [this](const loam::delivery::Frame& f) { onFrame(f); };
        transport->onReady = [this] { nodeError.clear(); changed(); };
        transport->onError = [this](const std::string& m) { nodeError = m; changed(); };
        transport->onWarning = [this](const std::string& m) { nodeWarning = m; changed(); };
        transport->join(kTopic);
        transport->start();
        changed();
    }
};

// ── public API ────────────────────────────────────────────────────────────────────────────

DrandCoreImpl::DrandCoreImpl() : d(new DrandCorePrivate(this))
{
    d->loop = new QObject();
    d->nam = new QNetworkAccessManager();
}

DrandCoreImpl::~DrandCoreImpl()
{
    delete d;
}

void DrandCoreImpl::onContextReady()
{
    // No calls to other modules here (Basecamp 0.3 rejects them): load settings, then start a
    // second later on this module's thread.
    {
        std::lock_guard<std::recursive_mutex> lk(d->mtx);
        d->load();
        d->loadSealed();
        if (const char* r = std::getenv("DRAND_RELAY")) d->relay = std::string(r) == "1" || std::string(r) == "true";
    }
    d->timer = new QTimer();
    QObject::connect(d->timer, &QTimer::timeout, d->loop, guarded("tick", [this] {
        std::lock_guard<std::recursive_mutex> lk(d->mtx);
        if (d->transport) d->transport->tick(nowMs());
        d->relayTick();
    }));
    d->timer->start(1000);
    QTimer::singleShot(1000, d->loop, guarded("auto start", [this] {
        std::lock_guard<std::recursive_mutex> lk(d->mtx);
        d->startNode("");
        // A first round to show, so a fresh view isn't empty until the next relayed one.
        d->fetchInto(0, "http");
    }));
}

std::string DrandCoreImpl::snapshot()
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    return d->state().dump();
}

std::string DrandCoreImpl::start(const std::string& cfgJson)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    if (!cfgJson.empty() && !json::parse(cfgJson, nullptr, false).is_object()) return errJson("cfgJson must be a JSON object");
    d->startNode(cfgJson);
    return d->state().dump();
}

std::string DrandCoreImpl::setRelay(const std::string& enabled)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    std::string v = enabled;
    for (auto& c : v) c = char(std::tolower((unsigned char)c));
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    if (v != "true" && v != "false" && v != "1" && v != "0") return errJson("enabled must be true or false");
    d->relay = (v == "true" || v == "1");
    d->relayError.clear();
    d->save();
    d->changed();
    return d->state().dump();
}

std::string DrandCoreImpl::setConfig(const std::string& configJson)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    const json j = json::parse(configJson, nullptr, false);
    if (!j.is_object()) return errJson("config must be a JSON object");
    const std::string err = d->applyConfig(j);
    if (!err.empty()) return errJson(err);
    d->save();
    d->changed();
    return d->state().dump();
}

std::string DrandCoreImpl::verify(const std::string& round, const std::string& sigHex)
{
    uint64_t r = 0;
    if (!parseRound(round, r)) return errJson("round must be a positive whole number");
    const auto v = drand::verifyRound(r, sigHex, sha256);
    json out = {{"ok", true}, {"round", r}, {"valid", v.valid}};
    if (v.valid) out["randomness"] = v.randomness;
    else out["error"] = v.error;
    return out.dump();
}

std::string DrandCoreImpl::getRound(const std::string& round)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    uint64_t r = 0;
    if (!parseRound(round, r)) return errJson("round must be a positive whole number");
    auto it = d->rounds.find(r);
    if (it != d->rounds.end()) { json o = d->roundJson(r, it->second); o["ok"] = true; return o.dump(); }
    const int64_t t = drand::timeOf(int64_t(r));
    if (t > nowSecs()) {
        return json{{"ok", false}, {"pending", false}, {"error", "round is not published yet"}, {"time", t}}.dump();
    }
    d->fetchInto(r, "http");
    return json{{"ok", false}, {"pending", true}, {"time", t}}.dump();
}

std::string DrandCoreImpl::roundTime(const std::string& round)
{
    uint64_t r = 0;
    if (!parseRound(round, r)) return errJson("round must be a positive whole number");
    const int64_t now = nowSecs();
    return json{{"ok", true}, {"round", r}, {"time", drand::timeOf(int64_t(r))}, {"now", now},
                {"currentRound", drand::roundAt(now)}}.dump();
}

std::string DrandCoreImpl::roundAt(const std::string& unixSecs)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    uint64_t t = 0;
    if (!parseRound(unixSecs, t)) return errJson("unixSecs must be a positive whole number");
    // The first round whose publish time is >= t.
    int64_t r = drand::roundAt(int64_t(t));
    if (drand::timeOf(r) < int64_t(t)) ++r;
    if (r < 1) r = 1;
    const int64_t step = d->step;
    const int64_t aligned = r + (step - r % step) % step;
    const int64_t now = nowSecs();
    return json{{"ok", true}, {"round", r}, {"time", drand::timeOf(r)}, {"step", step},
                {"relayedRound", aligned}, {"relayedTime", drand::timeOf(aligned)},
                {"now", now}, {"currentRound", drand::roundAt(now)}}.dump();
}

static std::string sealInto(DrandCorePrivate* d, const std::string& text, const std::string& round, bool mine)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    uint64_t r = 0;
    if (!parseRound(round, r)) return errJson("round must be a positive whole number");
    if (text.size() > 64 * 1024) return errJson("text is limited to 64 KiB here");
    const auto res = tlock::seal(text, r, drand::kQuicknetPublicKey, drand::kQuicknetChain);
    if (!res.ok) return errJson("seal failed: " + res.error);
    const QByteArray idb = QCryptographicHash::hash(QByteArray::fromStdString(res.text), QCryptographicHash::Sha256).toHex().left(16);
    SealedRec rec{idb.toStdString(), res.text, r, nowMs(), mine};
    d->sealed.insert(d->sealed.begin(), rec);
    // Keep at most kKeepSealed of each kind, so other modules' seals never push out the user's own.
    size_t kept = 0;
    d->sealed.erase(std::remove_if(d->sealed.begin(), d->sealed.end(), [&](const SealedRec& x) {
        return x.mine == mine && ++kept > kKeepSealed; }), d->sealed.end());
    d->saveSealed();
    d->changed();
    return json{{"ok", true}, {"id", rec.id}, {"ciphertext", res.text}, {"round", r},
                {"time", drand::timeOf(int64_t(r))}}.dump();
}

std::string DrandCoreImpl::seal(const std::string& text, const std::string& round) { return sealInto(d, text, round, false); }

std::string DrandCoreImpl::sealMine(const std::string& text, const std::string& round) { return sealInto(d, text, round, true); }

std::string DrandCoreImpl::open(const std::string& ciphertext)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    const auto info = tlock::inspect(ciphertext);
    if (!info.ok) return errJson(info.error);
    if (info.chain != drand::kQuicknetChain)
        return errJson("sealed to another drand chain (" + info.chain.substr(0, 12) + "...); only quicknet is supported");
    const int64_t t = drand::timeOf(int64_t(info.round));
    auto it = d->rounds.find(info.round);
    if (it == d->rounds.end()) {
        if (t > nowSecs())
            return json{{"ok", false}, {"locked", true}, {"round", info.round}, {"time", t},
                        {"error", "locked until round " + std::to_string(info.round)}}.dump();
        d->fetchInto(info.round, "http");
        return json{{"ok", false}, {"pending", true}, {"round", info.round}, {"time", t}}.dump();
    }
    const auto res = tlock::open(ciphertext, it->second.sig);
    if (!res.ok) return errJson("open failed: " + res.error);
    return json{{"ok", true}, {"plaintext", res.text}, {"round", info.round}, {"time", t}}.dump();
}

std::string DrandCoreImpl::forgetSealed(const std::string& id)
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    if (id.empty()) d->sealed.clear();
    else if (id == "mine" || id == "others") {
        const bool m = id == "mine";
        d->sealed.erase(std::remove_if(d->sealed.begin(), d->sealed.end(), [&](const SealedRec& r) { return r.mine == m; }), d->sealed.end());
    } else d->sealed.erase(std::remove_if(d->sealed.begin(), d->sealed.end(), [&](const SealedRec& r) { return r.id == id; }), d->sealed.end());
    d->saveSealed();
    d->changed();
    return d->state().dump();
}

std::string DrandCoreImpl::fetchLatest()
{
    std::lock_guard<std::recursive_mutex> lk(d->mtx);
    d->fetchInto(0, "http");
    return d->state().dump();
}

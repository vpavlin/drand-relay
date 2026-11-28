#!/usr/bin/env python3
"""drand quicknet -> Logos Delivery relay.

Publishes every STEP-th quicknet round (round % STEP == 0) to the content topic
/drand/1/quicknet/json as {"v":1,"chain":<chain hash>,"round":N,"sig":<hex>}.

The relay is NOT trusted: clients verify `sig` against quicknet's public key
(bls-unchained-g1-rfc9380; randomness = sha256(sig)). The relay only fetches the
round from two independent drand HTTP endpoints and refuses to publish when they
disagree.

It sends through an existing logosctl session (CTL, default the logos-pin hub's)
so it adds no Delivery node of its own. That node's RLN membership is shared,
so the relay caps itself at MAX_PER_WINDOW sends per WINDOW seconds.
"""
import base64, json, os, subprocess, sys, time, urllib.request

CHAIN = "52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971"
GENESIS, PERIOD = 1692803367, 3
TOPIC = "/drand/1/quicknet/json"
STEP = int(os.environ.get("DRAND_STEP", "3"))
WINDOW = 600
MAX_PER_WINDOW = int(os.environ.get("DRAND_MAX_PER_WINDOW", "75"))
CTL = os.environ.get("DRAND_CTL", "/root/pin-hub/ctl.sh")
SOURCES = ["https://api.drand.sh", "https://api2.drand.sh", "https://drand.cloudflare.com", "https://api3.drand.sh"]


def log(*a):
    print(time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), *a, flush=True)


def fetch(src, rnd):
    with urllib.request.urlopen(f"{src}/{CHAIN}/public/{rnd}", timeout=5) as r:
        d = json.load(r)
    if d.get("round") != rnd or not isinstance(d.get("signature"), str):
        raise ValueError("bad reply")
    return d["signature"]


def agreed_sig(rnd):
    """The round's signature, once two sources return the same one; None otherwise."""
    got = []
    for src in SOURCES:
        try:
            got.append(fetch(src, rnd))
        except Exception:
            continue
        if len(got) >= 2:
            if got[0] == got[1]:
                return got[0]
            log("sources disagree on round", rnd)
            return None
    return None


def ctl(*args, timeout=30):
    try:
        r = subprocess.run([CTL, "-j", *args], capture_output=True, text=True, timeout=timeout)
        line = (r.stdout.strip().splitlines() or [""])[-1]
        return json.loads(line) if line else {}
    except Exception as e:
        return {"status": "error", "message": str(e)}


def send(msg):
    # Loam wire (loam_core, loam-transport): the message bytes on the wire are the BASE64 TEXT of the
    # JSON, and {"_bytes"} adds delivery's own base64 layer on top.
    inner = base64.b64encode(json.dumps(msg, separators=(",", ":")).encode())
    body = base64.b64encode(inner).decode()
    reply = ctl("call", "delivery_module", "send", "str:" + TOPIC, "json:" + json.dumps({"_bytes": body}))
    res = reply.get("result")
    if isinstance(res, str):
        try:
            res = json.loads(res)
        except Exception:
            pass
    if isinstance(res, dict) and "success" in res:
        return bool(res["success"]), res
    return reply.get("status") == "ok", res


def round_at(t):
    return int((t - GENESIS) // PERIOD) + 1


def time_of(rnd):
    return GENESIS + (rnd - 1) * PERIOD


def main():
    log(f"relay up: every {STEP}th quicknet round -> {TOPIC} via {CTL}, cap {MAX_PER_WINDOW}/{WINDOW}s")
    sent = []  # send times, for the rate cap
    fails = 0
    nxt = round_at(time.time()) + 1
    while True:
        nxt += (-nxt) % STEP
        wait = time_of(nxt) + 1.0 - time.time()
        if wait > 0:
            time.sleep(wait)
        now = time.time()
        sent = [t for t in sent if now - t < WINDOW]
        if len(sent) >= MAX_PER_WINDOW:
            log("rate cap reached, skipping round", nxt)
            nxt += STEP
            continue
        sig = None
        for _ in range(3):
            sig = agreed_sig(nxt)
            if sig:
                break
            time.sleep(1)
        if not sig:
            log("no agreed signature for round", nxt)
            nxt += STEP
            continue
        ok, res = send({"v": 1, "chain": CHAIN, "round": nxt, "sig": sig})
        sent.append(time.time())
        if ok:
            if fails:
                log(f"send ok again at round {nxt} after {fails} failures")
            elif nxt % 200 == 0:
                log("sent round", nxt)
            fails = 0
        else:
            fails += 1
            if fails in (1, 10) or fails % 100 == 0:
                log(f"send failed ({fails}x) round {nxt}:", str(res)[:200])
        nxt += STEP
        # Never fall behind: skip to the next due round if we were slow.
        nxt = max(nxt, round_at(time.time()) + 1)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(0)

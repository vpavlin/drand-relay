// drand_verify.hpp - verify drand "quicknet" rounds (bls-unchained-g1-rfc9380) with blst.
//
// quicknet signs each round with a BLS12-381 threshold key, "min-sig" layout:
//   public key  : G2, 96 bytes compressed
//   signature   : G1, 48 bytes compressed
//   message     : sha256(round as 8-byte big-endian)   ("unchained": no previous signature)
//   hash-to-G1  : RFC 9380, DST "BLS_SIG_BLS12381G1_XMD:SHA-256_SSWU_RO_NUL_"
//   randomness  : sha256(signature bytes)
//
// Header-only; the caller supplies sha256 (the core uses QCryptographicHash, the test OpenSSL).
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include <blst.h>
}

namespace drand {

using Sha256 = std::function<std::array<uint8_t, 32>(const uint8_t *, size_t)>;

inline const char *kQuicknetChain = "52db9ba70e0cc0f6eaf7803dd07447a1f5477735fd3f661792ba94600c84e971";
inline const char *kQuicknetPublicKey =
    "83cf0f2896adee7eb8b5f01fcad3912212c437e0073e911fb90022d3e760183c8c4b450b6a0a6c3ac6a5776a2d1064510d1fec758c921cc22b0e17e63aaf4bcb5ed66304de9cf809bd274ca73bab4af5a6e9c76a4bc09e76eae8991ef5ece45a";
inline constexpr int64_t kQuicknetGenesis = 1692803367;
inline constexpr int64_t kQuicknetPeriod = 3;
inline const char *kDst = "BLS_SIG_BLS12381G1_XMD:SHA-256_SSWU_RO_NUL_";

inline bool fromHex(const std::string &hex, std::vector<uint8_t> &out) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string h = hex;
    if (h.size() >= 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
    if (h.size() % 2) return false;
    out.clear();
    out.reserve(h.size() / 2);
    for (size_t i = 0; i < h.size(); i += 2) {
        int a = nib(h[i]), b = nib(h[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(uint8_t(a * 16 + b));
    }
    return true;
}

inline std::string toHex(const uint8_t *p, size_t n) {
    static const char *hx = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { s.push_back(hx[p[i] >> 4]); s.push_back(hx[p[i] & 15]); }
    return s;
}

// The round that is current at unix time t (seconds), and when round r is published.
inline int64_t roundAt(int64_t t) { return t < kQuicknetGenesis ? 0 : (t - kQuicknetGenesis) / kQuicknetPeriod + 1; }
inline int64_t timeOf(int64_t r) { return kQuicknetGenesis + (r - 1) * kQuicknetPeriod; }

struct Result {
    bool valid = false;
    std::string error;        // set when !valid
    std::string randomness;   // hex sha256(sig), set when valid
};

// Verify one round. pubKeyHex defaults to quicknet's key.
inline Result verifyRound(uint64_t round, const std::string &sigHex, const Sha256 &sha256,
                          const std::string &pubKeyHex = kQuicknetPublicKey) {
    Result r;
    std::vector<uint8_t> sig, pk;
    if (!fromHex(sigHex, sig) || sig.size() != 48) { r.error = "signature must be 48 bytes of hex"; return r; }
    if (!fromHex(pubKeyHex, pk) || pk.size() != 96) { r.error = "public key must be 96 bytes of hex"; return r; }
    blst_p1_affine s;
    blst_p2_affine k;
    if (blst_p1_uncompress(&s, sig.data()) != BLST_SUCCESS || !blst_p1_affine_in_g1(&s)) {
        r.error = "signature is not a point in G1"; return r;
    }
    if (blst_p2_uncompress(&k, pk.data()) != BLST_SUCCESS || !blst_p2_affine_in_g2(&k)) {
        r.error = "public key is not a point in G2"; return r;
    }
    uint8_t be[8];
    for (int i = 0; i < 8; ++i) be[i] = uint8_t(round >> (56 - 8 * i));
    const auto msg = sha256(be, 8);
    const std::string dst = kDst;
    const BLST_ERROR e = blst_core_verify_pk_in_g2(&k, &s, true, msg.data(), msg.size(),
                                                   reinterpret_cast<const uint8_t *>(dst.data()), dst.size(),
                                                   nullptr, 0);
    if (e != BLST_SUCCESS) { r.error = "signature does not verify for this round"; return r; }
    const auto rnd = sha256(sig.data(), sig.size());
    r.valid = true;
    r.randomness = toHex(rnd.data(), rnd.size());
    return r;
}

}  // namespace drand

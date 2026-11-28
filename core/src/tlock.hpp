// tlock.hpp - drand timelock encryption (tlock), compatible with drand's `tle`, tlock-rs/tlock_age
// and tlock-js: age v1 files whose recipient stanza is `-> tlock <round> <chain hash hex>`.
//
//   seal:  a random 16-byte age file key is IBE-encrypted to "round N" (Boneh-Franklin, as in
//          drand/kyber EncryptCCAonG2 for G1-signature chains such as quicknet); the message is
//          encrypted with the file key (age payload: HKDF-SHA256 + ChaCha20-Poly1305 STREAM).
//   open:  round N's signature IS the IBE private key for identity sha256(N): it decrypts the
//          file key, and the file key the message. Nobody can open before the round exists.
//
// Header-only; needs blst (pairing) and OpenSSL libcrypto (sha256, HKDF, HMAC, ChaCha20-Poly1305,
// RAND). Only the quicknet layout (public key in G2, signatures in G1) is implemented.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

extern "C" {
#include <blst.h>
}

namespace tlock {

using Bytes = std::vector<uint8_t>;

struct Result {
    bool ok = false;
    std::string error;
    std::string text;   // seal: the armored ciphertext; open: the plaintext
    uint64_t round = 0; // the round the ciphertext is sealed to
    std::string chain;  // its chain hash (hex)
};

namespace detail {

inline const char *kG1Dst = "BLS_SIG_BLS12381G1_XMD:SHA-256_SSWU_RO_NUL_";

inline std::array<uint8_t, 32> sha256(std::initializer_list<std::pair<const uint8_t *, size_t>> parts) {
    SHA256_CTX c;
    SHA256_Init(&c);
    for (auto &p : parts) SHA256_Update(&c, p.first, p.second);
    std::array<uint8_t, 32> out{};
    SHA256_Final(out.data(), &c);
    return out;
}

inline bool fromHex(const std::string &hex, Bytes &out) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if (hex.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = nib(hex[i]), b = nib(hex[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(uint8_t(a * 16 + b));
    }
    return true;
}

inline std::string toHex(const uint8_t *p, size_t n) {
    static const char *hx = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s.push_back(hx[p[i] >> 4]); s.push_back(hx[p[i] & 15]); }
    return s;
}

// base64, standard alphabet. pad=false: age's unpadded form.
inline std::string b64enc(const uint8_t *p, size_t n, bool pad) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (p[i] << 16) | (p[i + 1] << 8) | p[i + 2];
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += t[v & 63];
    }
    if (n - i == 1) {
        uint32_t v = p[i] << 16;
        o += t[v >> 18]; o += t[(v >> 12) & 63];
        if (pad) o += "==";
    } else if (n - i == 2) {
        uint32_t v = (p[i] << 16) | (p[i + 1] << 8);
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63];
        if (pad) o += "=";
    }
    return o;
}

inline bool b64dec(const std::string &in, Bytes &out) {
    int T[256];
    for (int &x : T) x = -1;
    const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i) T[(unsigned char)t[i]] = i;
    out.clear();
    uint32_t v = 0;
    int bits = 0;
    for (unsigned char c : in) {
        if (c == '=' || c == '\n' || c == '\r') continue;
        if (T[c] < 0) return false;
        v = (v << 6) | uint32_t(T[c]);
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(uint8_t((v >> bits) & 0xff)); }
    }
    return true;
}

inline bool hkdf(const Bytes &ikm, const Bytes &salt, const std::string &info, uint8_t *out, size_t outLen) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
    if (!c) return false;
    bool ok = EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) > 0 &&
              EVP_PKEY_CTX_set1_hkdf_salt(c, salt.empty() ? (const unsigned char *)"" : salt.data(), int(salt.size())) > 0 &&
              EVP_PKEY_CTX_set1_hkdf_key(c, ikm.data(), int(ikm.size())) > 0 &&
              EVP_PKEY_CTX_add1_hkdf_info(c, (const unsigned char *)info.data(), int(info.size())) > 0;
    size_t len = outLen;
    ok = ok && EVP_PKEY_derive(c, out, &len) > 0 && len == outLen;
    EVP_PKEY_CTX_free(c);
    return ok;
}

inline bool chacha(bool enc, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *in, size_t n,
                   uint8_t *out, uint8_t tag[16]) {
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    if (!c) return false;
    int len = 0;
    bool ok = EVP_CipherInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr, enc ? 1 : 0) > 0 &&
              EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) > 0 &&
              EVP_CipherInit_ex(c, nullptr, nullptr, key, nonce, enc ? 1 : 0) > 0;
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, tag) > 0;
    if (ok && n) ok = EVP_CipherUpdate(c, out, &len, in, int(n)) > 0;
    if (ok) ok = EVP_CipherFinal_ex(c, out + len, &len) > 0;
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, tag) > 0;
    EVP_CIPHER_CTX_free(c);
    return ok;
}

// GT element bytes as drand/kyber and tlock-rs hash them: arkworks' little-endian Fq12
// serialization, reversed = coefficients from the highest down, each big-endian.
inline Bytes gtBytes(const blst_fp12 &f) {
    Bytes out;
    out.reserve(576);
    uint8_t be[48];
    for (int i = 1; i >= 0; --i)
        for (int j = 2; j >= 0; --j)
            for (int k = 1; k >= 0; --k) {
                blst_bendian_from_fp(be, &f.fp6[i].fp2[j].fp[k]);
                out.insert(out.end(), be, be + 48);
            }
    return out;
}

inline blst_fp12 pairing(const blst_p1_affine &p, const blst_p2_affine &q) {
    blst_fp12 ml, gt;
    blst_miller_loop(&ml, &q, &p);
    blst_final_exp(&gt, &ml);
    return gt;
}

// r = H3(sigma, msg) as a scalar: drand's "expand": sha256(i_le16 || sha256("IBE-H3"||sigma||msg)),
// top bit cleared, first value below the group order (big-endian).
inline bool h3(const uint8_t sigma[16], const uint8_t msg[16], blst_scalar &r) {
    const auto base = sha256({{(const uint8_t *)"IBE-H3", 6}, {sigma, 16}, {msg, 16}});
    for (uint32_t i = 1; i < 65535; ++i) {
        const uint8_t le[2] = {uint8_t(i & 0xff), uint8_t(i >> 8)};
        auto h = sha256({{le, 2}, {base.data(), 32}});
        h[0] >>= 1;
        blst_scalar_from_bendian(&r, h.data());
        if (blst_scalar_fr_check(&r)) return true;
    }
    return false;
}

inline std::array<uint8_t, 16> h2(const blst_fp12 &rgid) {
    const Bytes g = gtBytes(rgid);
    const auto h = sha256({{(const uint8_t *)"IBE-H2", 6}, {g.data(), g.size()}});
    std::array<uint8_t, 16> o{};
    std::memcpy(o.data(), h.data(), 16);
    return o;
}

inline std::array<uint8_t, 16> h4(const uint8_t sigma[16]) {
    const auto h = sha256({{(const uint8_t *)"IBE-H4", 6}, {sigma, 16}});
    std::array<uint8_t, 16> o{};
    std::memcpy(o.data(), h.data(), 16);
    return o;
}

inline std::array<uint8_t, 32> roundId(uint64_t round) {
    uint8_t be[8];
    for (int i = 0; i < 8; ++i) be[i] = uint8_t(round >> (56 - 8 * i));
    return sha256({{be, 8}});
}

// IBE-encrypt a 16-byte file key to `round`: U (G2, 96 bytes) || V (16) || W (16).
inline bool ibeEncrypt(const blst_p2_affine &pk, uint64_t round, const uint8_t key[16], Bytes &out) {
    const auto id = roundId(round);
    blst_p1 qid;
    blst_hash_to_g1(&qid, id.data(), id.size(), (const uint8_t *)kG1Dst, std::strlen(kG1Dst), nullptr, 0);
    uint8_t sigma[16];
    if (RAND_bytes(sigma, 16) != 1) return false;
    blst_scalar r;
    if (!h3(sigma, key, r)) return false;
    // U = r * G2
    blst_p2 u;
    blst_p2_mult(&u, blst_p2_generator(), r.b, 255);
    uint8_t uc[96];
    blst_p2_compress(uc, &u);
    // e(Qid, pk)^r = e(r * Qid, pk)
    blst_p1 rq;
    blst_p1_mult(&rq, &qid, r.b, 255);
    blst_p1_affine rqa;
    blst_p1_to_affine(&rqa, &rq);
    const auto hv = h2(pairing(rqa, pk));
    const auto hw = h4(sigma);
    out.assign(uc, uc + 96);
    for (int i = 0; i < 16; ++i) out.push_back(sigma[i] ^ hv[i]);
    for (int i = 0; i < 16; ++i) out.push_back(key[i] ^ hw[i]);
    return true;
}

inline bool ibeDecrypt(const blst_p1_affine &sig, const Bytes &ct, uint8_t key[16], std::string &err) {
    if (ct.size() != 128) { err = "tlock stanza body must be 128 bytes"; return false; }
    blst_p2_affine u;
    if (blst_p2_uncompress(&u, ct.data()) != BLST_SUCCESS || !blst_p2_affine_in_g2(&u)) { err = "bad ciphertext point"; return false; }
    const auto hv = h2(pairing(sig, u));
    uint8_t sigma[16];
    for (int i = 0; i < 16; ++i) sigma[i] = ct[96 + i] ^ hv[i];
    const auto hw = h4(sigma);
    for (int i = 0; i < 16; ++i) key[i] = ct[112 + i] ^ hw[i];
    // Check U == r * G2 (rejects a wrong signature / tampered ciphertext).
    blst_scalar r;
    if (!h3(sigma, key, r)) { err = "decryption failed"; return false; }
    blst_p2 chk;
    blst_p2_mult(&chk, blst_p2_generator(), r.b, 255);
    uint8_t cc[96];
    blst_p2_compress(&cc[0], &chk);
    if (std::memcmp(cc, ct.data(), 96) != 0) { err = "wrong signature for this ciphertext"; return false; }
    return true;
}

inline std::string wrap64(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i += 64) o += s.substr(i, 64) + "\n";
    if (s.size() % 64 == 0) o += "\n";   // age: the last body line is always shorter than 64
    return o;
}

}  // namespace detail

// Seal `plaintext` to quicknet round `round`. Returns an ASCII-armored age file.
inline Result seal(const std::string &plaintext, uint64_t round, const std::string &pubKeyHex, const std::string &chainHex) {
    using namespace detail;
    Result res;
    Bytes pk;
    blst_p2_affine pka;
    if (!fromHex(pubKeyHex, pk) || pk.size() != 96 || blst_p2_uncompress(&pka, pk.data()) != BLST_SUCCESS) {
        res.error = "bad public key"; return res;
    }
    Bytes fileKey(16);
    if (RAND_bytes(fileKey.data(), 16) != 1) { res.error = "no randomness"; return res; }
    Bytes body;
    if (!ibeEncrypt(pka, round, fileKey.data(), body)) { res.error = "IBE encryption failed"; return res; }
    std::string header = "age-encryption.org/v1\n-> tlock " + std::to_string(round) + " " + chainHex + "\n" +
                         wrap64(b64enc(body.data(), body.size(), false)) + "---";
    uint8_t hk[32], mac[32];
    unsigned int macLen = 32;
    if (!hkdf(fileKey, {}, "header", hk, 32)) { res.error = "HKDF failed"; return res; }
    HMAC(EVP_sha256(), hk, 32, (const uint8_t *)header.data(), header.size(), mac, &macLen);
    header += " " + b64enc(mac, 32, false) + "\n";
    // Payload: 16-byte nonce, then STREAM chunks of 64 KiB.
    Bytes file(header.begin(), header.end());
    uint8_t nonce[16], pkey[32];
    RAND_bytes(nonce, 16);
    if (!hkdf(fileKey, Bytes(nonce, nonce + 16), "payload", pkey, 32)) { res.error = "HKDF failed"; return res; }
    file.insert(file.end(), nonce, nonce + 16);
    const size_t chunk = 65536;
    const uint8_t *p = (const uint8_t *)plaintext.data();
    size_t left = plaintext.size();
    uint64_t counter = 0;
    do {
        const size_t n = std::min(left, chunk);
        const bool last = left <= chunk;
        uint8_t iv[12] = {0};
        for (int i = 0; i < 8; ++i) iv[3 + i] = uint8_t(counter >> (56 - 8 * i));
        iv[11] = last ? 1 : 0;
        Bytes out(n);
        uint8_t tag[16];
        if (!chacha(true, pkey, iv, p, n, out.data(), tag)) { res.error = "encryption failed"; return res; }
        file.insert(file.end(), out.begin(), out.end());
        file.insert(file.end(), tag, tag + 16);
        p += n; left -= n; ++counter;
        if (last) break;
    } while (true);
    const std::string b = b64enc(file.data(), file.size(), true);
    std::string armored = "-----BEGIN AGE ENCRYPTED FILE-----\n";
    for (size_t i = 0; i < b.size(); i += 64) armored += b.substr(i, 64) + "\n";
    armored += "-----END AGE ENCRYPTED FILE-----\n";
    res.ok = true; res.text = armored; res.round = round; res.chain = chainHex;
    return res;
}

// Parse an armored (or binary) tlock age file: which round and chain it needs, plus the parts.
struct Parsed {
    Bytes file;            // the binary age file
    size_t macStart = 0;   // index of "---" (the MAC covers file[0 .. macStart+3))
    Bytes mac;
    Bytes body;            // the tlock stanza body (128 bytes)
    size_t payload = 0;    // index of the payload (nonce)
    uint64_t round = 0;
    std::string chain;
};

inline bool parse(const std::string &input, Parsed &out, std::string &err) {
    using namespace detail;
    std::string s = input;
    while (!s.empty() && (s[0] == ' ' || s[0] == '\n' || s[0] == '\r' || s[0] == '\t')) s.erase(0, 1);
    const std::string begin = "-----BEGIN AGE ENCRYPTED FILE-----", end = "-----END AGE ENCRYPTED FILE-----";
    if (s.rfind(begin, 0) == 0) {
        const size_t e = s.find(end);
        if (e == std::string::npos) { err = "armor has no END line"; return false; }
        if (!b64dec(s.substr(begin.size(), e - begin.size()), out.file)) { err = "armor is not base64"; return false; }
    } else {
        out.file.assign(s.begin(), s.end());
    }
    const std::string f(out.file.begin(), out.file.end());
    if (f.rfind("age-encryption.org/v1\n", 0) != 0) { err = "not an age file"; return false; }
    size_t pos = 22;
    bool found = false;
    while (pos < f.size()) {
        const size_t nl = f.find('\n', pos);
        if (nl == std::string::npos) { err = "truncated header"; return false; }
        const std::string line = f.substr(pos, nl - pos);
        if (line.rfind("---", 0) == 0) {
            out.macStart = pos;
            if (!b64dec(line.size() > 4 ? line.substr(4) : "", out.mac) || out.mac.size() != 32) { err = "bad header MAC"; return false; }
            out.payload = nl + 1;
            break;
        }
        if (line.rfind("-> ", 0) != 0) { err = "bad header line"; return false; }
        // A stanza: args on this line, body lines until one shorter than 64 chars.
        std::vector<std::string> args;
        size_t a = 3;
        while (a <= line.size()) {
            size_t sp = line.find(' ', a);
            if (sp == std::string::npos) sp = line.size();
            args.push_back(line.substr(a, sp - a));
            a = sp + 1;
        }
        std::string body;
        pos = nl + 1;
        while (true) {
            const size_t bnl = f.find('\n', pos);
            if (bnl == std::string::npos) { err = "truncated stanza"; return false; }
            const std::string bl = f.substr(pos, bnl - pos);
            body += bl;
            pos = bnl + 1;
            if (bl.size() < 64) break;
        }
        if (!args.empty() && args[0] == "tlock") {
            if (args.size() != 3) { err = "tlock stanza needs a round and a chain hash"; return false; }
            out.round = std::strtoull(args[1].c_str(), nullptr, 10);
            out.chain = args[2];
            if (!b64dec(body, out.body)) { err = "bad tlock stanza body"; return false; }
            found = true;
        }
    }
    if (!out.payload) { err = "no header MAC"; return false; }
    if (!found) { err = "not a tlock file (no tlock stanza)"; return false; }
    if (out.payload + 16 + 16 > out.file.size()) { err = "truncated payload"; return false; }
    return true;
}

// Open with round `round`'s signature (hex, G1, 48 bytes).
inline Result open(const std::string &input, const std::string &sigHex) {
    using namespace detail;
    Result res;
    Parsed p;
    if (!parse(input, p, res.error)) return res;
    res.round = p.round; res.chain = p.chain;
    Bytes sig;
    blst_p1_affine sa;
    if (!fromHex(sigHex, sig) || sig.size() != 48 || blst_p1_uncompress(&sa, sig.data()) != BLST_SUCCESS) {
        res.error = "bad signature"; return res;
    }
    uint8_t key[16];
    if (!ibeDecrypt(sa, p.body, key, res.error)) return res;
    const Bytes fileKey(key, key + 16);
    uint8_t hk[32], mac[32];
    unsigned int macLen = 32;
    if (!hkdf(fileKey, {}, "header", hk, 32)) { res.error = "HKDF failed"; return res; }
    HMAC(EVP_sha256(), hk, 32, p.file.data(), p.macStart + 3, mac, &macLen);
    if (std::memcmp(mac, p.mac.data(), 32) != 0) { res.error = "header MAC does not match"; return res; }
    const Bytes nonce(p.file.begin() + long(p.payload), p.file.begin() + long(p.payload) + 16);
    uint8_t pkey[32];
    if (!hkdf(fileKey, nonce, "payload", pkey, 32)) { res.error = "HKDF failed"; return res; }
    size_t at = p.payload + 16;
    const size_t chunk = 65536 + 16;
    uint64_t counter = 0;
    std::string plain;
    while (at < p.file.size()) {
        const size_t n = std::min(chunk, p.file.size() - at);
        if (n < 16) { res.error = "truncated payload"; return res; }
        const bool last = at + n == p.file.size();
        uint8_t iv[12] = {0};
        for (int i = 0; i < 8; ++i) iv[3 + i] = uint8_t(counter >> (56 - 8 * i));
        iv[11] = last ? 1 : 0;
        Bytes out(n - 16);
        uint8_t tag[16];
        std::memcpy(tag, p.file.data() + at + n - 16, 16);
        if (!chacha(false, pkey, iv, p.file.data() + at, n - 16, out.data(), tag)) { res.error = "payload does not decrypt"; return res; }
        plain.append(out.begin(), out.end());
        at += n; ++counter;
    }
    res.ok = true; res.text = plain;
    return res;
}

// Just the round and chain a ciphertext needs (no signature).
inline Result inspect(const std::string &input) {
    Result res;
    Parsed p;
    if (!parse(input, p, res.error)) return res;
    res.ok = true; res.round = p.round; res.chain = p.chain;
    return res;
}

}  // namespace tlock

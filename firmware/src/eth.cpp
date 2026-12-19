// eth.cpp - see eth.h
#include "eth.h"
#include <string.h>

// ---------------- Keccak-256 ----------------
static const uint64_t RC[24] = {
  0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808AULL, 0x8000000080008000ULL,
  0x000000000000808BULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
  0x000000000000008AULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000AULL,
  0x000000008000808BULL, 0x800000000000008BULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
  0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800AULL, 0x800000008000000AULL,
  0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};
static const int ROT[25] = {0, 1, 62, 28, 27, 36, 44, 6, 55, 20, 3, 10, 43,
                            25, 39, 41, 45, 15, 21, 8, 18, 2, 61, 56, 14};

static inline uint64_t rol(uint64_t x, int n) { return n ? (x << n) | (x >> (64 - n)) : x; }

static void keccakF(uint64_t a[25]) {
  for (int round = 0; round < 24; round++) {
    uint64_t c[5], d[5], b[25];
    for (int x = 0; x < 5; x++) c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
    for (int x = 0; x < 5; x++) d[x] = c[(x + 4) % 5] ^ rol(c[(x + 1) % 5], 1);
    for (int i = 0; i < 25; i++) a[i] ^= d[i % 5];
    for (int x = 0; x < 5; x++)
      for (int y = 0; y < 5; y++)
        b[y + 5 * ((2 * x + 3 * y) % 5)] = rol(a[x + 5 * y], ROT[x + 5 * y]);
    for (int x = 0; x < 5; x++)
      for (int y = 0; y < 5; y++)
        a[x + 5 * y] = b[x + 5 * y] ^ ((~b[(x + 1) % 5 + 5 * y]) & b[(x + 2) % 5 + 5 * y]);
    a[0] ^= RC[round];
  }
}

void keccak256(const uint8_t *data, size_t len, uint8_t out[32]) {
  const size_t rate = 136;
  uint64_t st[25];
  memset(st, 0, sizeof(st));
  uint8_t block[136];
  while (true) {
    size_t n = len < rate ? len : rate;
    bool last = len < rate;
    memset(block, 0, rate);
    memcpy(block, data, n);
    if (last) {
      block[n] ^= 0x01;        // Keccak padding (not SHA3's 0x06)
      block[rate - 1] ^= 0x80;
    }
    for (size_t i = 0; i < rate / 8; i++) {
      uint64_t w = 0;
      for (int j = 7; j >= 0; j--) w = (w << 8) | block[i * 8 + j];
      st[i] ^= w;
    }
    keccakF(st);
    if (last) break;
    data += n;
    len -= n;
  }
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(st[i / 8] >> (8 * (i % 8)));
}

// ---------------- RLP encoding ----------------
// A tiny writer that appends bytes to a buffer and remembers if it ran out of space.
struct Buf {
  uint8_t *p; size_t cap; size_t len; bool ok;
  void put(uint8_t b) { if (len < cap) p[len++] = b; else ok = false; }
  void put(const uint8_t *d, size_t n) { for (size_t i = 0; i < n; i++) put(d[i]); }
};

static void rlpLength(Buf &b, size_t len, uint8_t offset) {
  if (len < 56) { b.put((uint8_t)(offset + len)); return; }
  uint8_t tmp[8]; int n = 0;
  for (size_t v = len; v; v >>= 8) tmp[n++] = (uint8_t)(v & 0xff);
  b.put((uint8_t)(offset + 55 + n));
  while (n) b.put(tmp[--n]);
}

static void rlpBytes(Buf &b, const uint8_t *d, size_t n) {
  if (n == 1 && d[0] < 0x80) { b.put(d[0]); return; }
  rlpLength(b, n, 0x80);
  b.put(d, n);
}

static void rlpUint(Buf &b, uint64_t v) {
  uint8_t tmp[8]; int n = 0;
  for (uint64_t x = v; x; x >>= 8) tmp[n++] = (uint8_t)(x & 0xff);
  uint8_t be[8];
  for (int i = 0; i < n; i++) be[i] = tmp[n - 1 - i];
  rlpBytes(b, be, n);  // zero becomes an empty string (0x80)
}

static void rlpBig32(Buf &b, const uint8_t v[32]) {  // 32-byte number, leading zeros removed
  int i = 0;
  while (i < 32 && v[i] == 0) i++;
  rlpBytes(b, v + i, 32 - i);
}

// Writes the list items of the transaction (without the list header).
static void txFields(Buf &b, const EthTx &tx) {
  rlpUint(b, tx.chainId);
  rlpUint(b, tx.nonce);
  rlpUint(b, tx.maxPriorityFee);
  rlpUint(b, tx.maxFee);
  rlpUint(b, tx.gasLimit);
  rlpBytes(b, tx.to, 20);
  rlpUint(b, tx.value);
  b.put(0x80);  // data: empty
  b.put(0xc0);  // access list: empty list
}

// Builds 0x02 || rlp([fields..., (optional signature)]).
static size_t buildTx(const EthTx &tx, bool withSig, uint8_t yParity, const uint8_t *r,
                      const uint8_t *s, uint8_t *out, size_t cap) {
  uint8_t body[200];
  Buf inner = {body, sizeof(body), 0, true};
  txFields(inner, tx);
  if (withSig) {
    rlpUint(inner, yParity);
    rlpBig32(inner, r);
    rlpBig32(inner, s);
  }
  if (!inner.ok) return 0;
  Buf outer = {out, cap, 0, true};
  outer.put(0x02);
  rlpLength(outer, inner.len, 0xc0);
  outer.put(body, inner.len);
  return outer.ok ? outer.len : 0;
}

void ethTxSigningHash(const EthTx &tx, uint8_t out[32]) {
  uint8_t raw[220];
  size_t n = buildTx(tx, false, 0, nullptr, nullptr, raw, sizeof(raw));
  keccak256(raw, n, out);
}

size_t ethTxSigned(const EthTx &tx, uint8_t yParity, const uint8_t r[32], const uint8_t s[32],
                   uint8_t *out, size_t outCap) {
  return buildTx(tx, true, yParity, r, s, out, outCap);
}

// ---------------- Addresses and text ----------------
static const char HEXCHARS[] = "0123456789abcdef";

void toHex(const uint8_t *data, size_t len, char *out) {
  for (size_t i = 0; i < len; i++) {
    out[2 * i] = HEXCHARS[data[i] >> 4];
    out[2 * i + 1] = HEXCHARS[data[i] & 15];
  }
  out[2 * len] = 0;
}

void ethAddressFromPubkey(const uint8_t pub[64], uint8_t addr[20]) {
  uint8_t h[32];
  keccak256(pub, 64, h);
  memcpy(addr, h + 12, 20);
}

void ethAddressToText(const uint8_t addr[20], char out[43]) {
  char lower[41];
  toHex(addr, 20, lower);
  uint8_t h[32];
  keccak256((const uint8_t *)lower, 40, h);
  out[0] = '0'; out[1] = 'x';
  for (int i = 0; i < 40; i++) {
    char c = lower[i];
    int nib = (i % 2 == 0) ? (h[i / 2] >> 4) : (h[i / 2] & 15);
    if (c >= 'a' && nib >= 8) c = c - 'a' + 'A';
    out[2 + i] = c;
  }
  out[42] = 0;
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool ethAddressFromText(const char *t, uint8_t addr[20]) {
  if (!t || t[0] != '0' || (t[1] != 'x' && t[1] != 'X')) return false;
  if (strlen(t) != 42) return false;
  for (int i = 0; i < 20; i++) {
    int hi = hexVal(t[2 + 2 * i]), lo = hexVal(t[3 + 2 * i]);
    if (hi < 0 || lo < 0) return false;
    addr[i] = (uint8_t)(hi * 16 + lo);
  }
  return true;
}

void weiToEthText(uint64_t wei, char out[32]) {
  const uint64_t ONE = 1000000000000000000ULL;  // 10^18
  uint64_t whole = wei / ONE, frac = wei % ONE;
  char digits[19];
  for (int i = 17; i >= 0; i--) { digits[i] = '0' + (frac % 10); frac /= 10; }
  digits[18] = 0;
  int end = 18;
  while (end > 0 && digits[end - 1] == '0') end--;  // drop trailing zeros
  digits[end] = 0;
  // write the whole part
  char w[24]; int n = 0;
  if (whole == 0) w[n++] = '0';
  while (whole) { w[n++] = '0' + (whole % 10); whole /= 10; }
  int k = 0;
  while (n) out[k++] = w[--n];
  if (end > 0) {
    out[k++] = '.';
    for (int i = 0; i < end; i++) out[k++] = digits[i];
  }
  out[k] = 0;
}

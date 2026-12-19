// eth.h - small Ethereum helpers: Keccak-256, RLP, transaction hash, addresses.
// No Arduino code in here, so it can also be tested on a normal PC.
#pragma once
#include <stdint.h>
#include <stddef.h>

// One Ethereum "type 2" (EIP-1559) transfer. Only plain ETH sends, no contract data.
struct EthTx {
  uint64_t chainId;      // 11155111 for Sepolia
  uint64_t nonce;        // how many transactions this address has sent before
  uint64_t maxPriorityFee; // tip per gas, in wei
  uint64_t maxFee;       // max total fee per gas, in wei
  uint64_t gasLimit;     // 21000 for a plain transfer
  uint8_t  to[20];       // receiver address
  uint64_t value;        // amount in wei (1 ETH = 10^18 wei)
};

// Keccak-256 (the hash Ethereum uses).
void keccak256(const uint8_t *data, size_t len, uint8_t out[32]);

// The 32-byte hash the device signs for this transaction.
void ethTxSigningHash(const EthTx &tx, uint8_t out[32]);

// Builds the final signed transaction bytes. Returns the length (0 if the buffer is too small).
size_t ethTxSigned(const EthTx &tx, uint8_t yParity, const uint8_t r[32], const uint8_t s[32],
                   uint8_t *out, size_t outCap);

// Address from a 64-byte public key (x || y).
void ethAddressFromPubkey(const uint8_t pub[64], uint8_t addr[20]);

// Address as "0x..." text with EIP-55 upper/lower case checksum. out needs 43 bytes.
void ethAddressToText(const uint8_t addr[20], char out[43]);

// Parses "0x" + 40 hex characters. Returns false if the text is not a valid address.
bool ethAddressFromText(const char *text, uint8_t addr[20]);

// Formats wei as ETH text, e.g. 10000000000000000 -> "0.01". out needs 32 bytes.
void weiToEthText(uint64_t wei, char out[32]);

// Hex helpers.
void toHex(const uint8_t *data, size_t len, char *out);  // out needs 2*len+1 bytes

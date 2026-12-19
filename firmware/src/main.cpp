// CryptoVault - a tiny Sepolia (Ethereum testnet) hardware wallet for the ESP32-S3.
// Board: ESP32-S3 DevKitC (N16R8) + 0.96" SSD1306 OLED + 2 buttons.
// TESTNET ONLY. This is a learning project, not a safe place for real money.

#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <Preferences.h>
#include <esp_system.h>
#if __has_include("esp_random.h")
#include "esp_random.h"
#endif
#if __has_include("bootloader_random.h")
#include "bootloader_random.h"
#define HAVE_BOOTLOADER_RANDOM 1
#else
#include <WiFi.h>
#endif

#include <Bitcoin.h>                  // uBitcoin: keys, HD wallets, signing
#include "utility/trezor/bip39.h"     // 12-word recovery phrase
extern "C" {
#include "utility/trezor/pbkdf2.h"    // turns the PIN into an encryption key
}
#include "utility/trezor/sha2.h"
#include "utility/trezor/memzero.h"   // wipes secrets from memory
#include "eth.h"

// ---------------- Wiring (change here if you wire differently) ----------------
const int PIN_BTN_LEFT  = 4;   // LEFT button  = change digit / back / cancel
const int PIN_BTN_RIGHT = 5;   // RIGHT button = OK / next / approve (hold)
const int PIN_SDA = 8;         // OLED SDA
const int PIN_SCL = 9;         // OLED SCL

// ---------------- Settings ----------------
const uint64_t SEPOLIA_CHAIN_ID = 11155111ULL;  // the device refuses every other network
const char *DERIVATION_PATH = "m/44'/60'/0'/0/0"; // same first account as MetaMask
const uint32_t PIN_KDF_ROUNDS = 10000;           // more = slower to guess, slower to unlock
const uint8_t MAX_PIN_TRIES = 10;                 // wallet is erased after this many wrong PINs
const uint32_t HOLD_TO_APPROVE_MS = 2000;
const uint32_t CONFIRM_TIMEOUT_MS = 60000;

// For the 1.3" SH1106 screen use: U8G2_SH1106_128X64_NONAME_F_HW_I2C instead.
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
Preferences store;

// ---------------- Wallet state in RAM ----------------
bool unlocked = false;
PrivateKey accountKey;          // the key that signs (only in RAM, only while unlocked)
uint8_t myAddr[20];
char myAddrText[43];
char balanceText[16] = "";      // last balance the laptop told us (the device itself is offline)

// =====================================================================
// Screen helpers
// =====================================================================
// Shows up to 6 lines of text (21 characters each) with the small font.
void showLines(const char *l1, const char *l2 = "", const char *l3 = "", const char *l4 = "",
               const char *l5 = "", const char *l6 = "") {
  const char *lines[6] = {l1, l2, l3, l4, l5, l6};
  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  for (int i = 0; i < 6; i++) oled.drawStr(0, 10 + i * 10, lines[i]);
  oled.sendBuffer();
}

// Copies part of a string into a small buffer (used to split the address over 2 lines).
void sub(const char *src, int from, int count, char *out) {
  strncpy(out, src + from, count);
  out[count] = 0;
}

// =====================================================================
// Buttons
// =====================================================================
enum Btn { BTN_NONE, BTN_LEFT, BTN_RIGHT };

bool down(int pin) { return digitalRead(pin) == LOW; }  // pressed = connected to GND

void handleSerial();  // defined further down

// Waits until a button is pressed and released. Returns BTN_LEFT or BTN_RIGHT.
// While waiting (PIN entry, setup screens) it keeps answering the laptop, so the
// laptop can still find the device and is told "ERR LOCKED" instead of silence.
Btn waitButton() {
  while (true) {
    if (!unlocked) handleSerial();
    if (down(PIN_BTN_LEFT) || down(PIN_BTN_RIGHT)) {
      delay(30);  // debounce
      Btn b = down(PIN_BTN_LEFT) ? BTN_LEFT : (down(PIN_BTN_RIGHT) ? BTN_RIGHT : BTN_NONE);
      if (b == BTN_NONE) continue;
      while (down(PIN_BTN_LEFT) || down(PIN_BTN_RIGHT)) delay(5);
      delay(30);
      return b;
    }
    delay(5);
  }
}

// Non-blocking check used on the home screen: returns a button once per press.
Btn pollButton() {
  static bool wasDown = false;
  bool l = down(PIN_BTN_LEFT), r = down(PIN_BTN_RIGHT);
  if ((l || r) && !wasDown) { wasDown = true; delay(30); return l ? BTN_LEFT : BTN_RIGHT; }
  if (!l && !r) wasDown = false;
  return BTN_NONE;
}

// =====================================================================
// Secrets: random numbers, PIN, storage
// =====================================================================
// Fills buf with true random bytes from the chip's hardware random generator.
void trueRandom(uint8_t *buf, size_t len) {
#ifdef HAVE_BOOTLOADER_RANDOM
  bootloader_random_enable();   // makes the generator truly random with Wi-Fi off
  esp_fill_random(buf, len);
  bootloader_random_disable();
#else
  WiFi.mode(WIFI_STA);          // fallback: the radio also feeds the generator
  delay(50);
  esp_fill_random(buf, len);
  WiFi.mode(WIFI_OFF);
#endif
}

// Turns a 4-digit PIN + salt into a 32-byte key (slow on purpose).
void pinToKey(const uint8_t pin[4], const uint8_t salt[16], uint8_t key[32]) {
  pbkdf2_hmac_sha256(pin, 4, salt, 16, PIN_KDF_ROUNDS, key, 32);
}

// Lets the user type 4 digits. LEFT = next number, RIGHT = accept digit.
void enterPin(const char *title, uint8_t pin[4]) {
  int pos = 0, digit = 0;
  while (pos < 4) {
    char row[16];
    for (int i = 0; i < 4; i++) {
      row[i * 2] = (i < pos) ? '*' : (i == pos ? ('0' + digit) : '_');
      row[i * 2 + 1] = ' ';
    }
    row[8] = 0;
    oled.clearBuffer();
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 10, title);
    oled.setFont(u8g2_font_10x20_tf);
    oled.drawStr(24, 40, row);
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 62, "L=change  R=next");
    oled.sendBuffer();
    if (waitButton() == BTN_LEFT) digit = (digit + 1) % 10;
    else { pin[pos++] = digit; digit = 0; }
  }
}

void wipeWallet() {
  store.clear();
  unlocked = false;
  accountKey = PrivateKey();
  memzero(myAddr, sizeof(myAddr));
}

// Builds the signing key and address from the 16 secret bytes (the "entropy").
void loadAccount(const uint8_t entropy[16]) {
  showLines("Unlocking...", "", "please wait");
  const char *phrase = mnemonic_from_data(entropy, 16);
  HDPrivateKey root(phrase, strlen(phrase), "", 0);
  HDPrivateKey child = root.derive(DERIVATION_PATH);
  accountKey = child;  // keep only the account key
  PublicKey pub = accountKey.publicKey();
  ethAddressFromPubkey(pub.point, myAddr);
  ethAddressToText(myAddr, myAddrText);
  memzero((void *)phrase, strlen(phrase));
  unlocked = true;
}

// Saves the secret encrypted with the PIN.
void saveWallet(const uint8_t entropy[16], const uint8_t pin[4]) {
  uint8_t salt[16], key[32], enc[16], hash[32];
  trueRandom(salt, 16);
  showLines("Saving...", "", "please wait");
  pinToKey(pin, salt, key);
  for (int i = 0; i < 16; i++) enc[i] = entropy[i] ^ key[i];
  sha256_Raw(entropy, 16, hash);
  store.putBytes("salt", salt, 16);
  store.putBytes("enc", enc, 16);
  store.putBytes("chk", hash, 4);     // lets us tell if a PIN is right
  store.putUChar("fails", 0);
  memzero(key, sizeof(key));
}

// =====================================================================
// First-time setup: make a new wallet
// =====================================================================
void createWallet() {
  showLines("CryptoVault", "", "No wallet yet.", "", "Press RIGHT to", "create a new one.");
  while (waitButton() != BTN_RIGHT) {}

  uint8_t entropy[16];
  trueRandom(entropy, 16);
  const char *phrase = mnemonic_from_data(entropy, 16);

  // Split the phrase into 12 words.
  char words[12][12];
  memset(words, 0, sizeof(words));
  int w = 0, c = 0;
  for (const char *p = phrase; *p && w < 12; p++) {
    if (*p == ' ') { w++; c = 0; }
    else if (c < 11) words[w][c++] = *p;
  }
  memzero((void *)phrase, strlen(phrase));

  showLines("Get a pen and paper.", "", "You will see 12", "words. Write them", "down in order.", "RIGHT = start");
  while (waitButton() != BTN_RIGHT) {}

  int i = 0;
  while (i < 12) {
    char top[24];
    snprintf(top, sizeof(top), "Word %d of 12", i + 1);
    oled.clearBuffer();
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 10, top);
    oled.setFont(u8g2_font_10x20_tf);
    oled.drawStr(4, 40, words[i]);
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 62, "L=back  R=next");
    oled.sendBuffer();
    if (waitButton() == BTN_RIGHT) i++;
    else if (i > 0) i--;
  }
  memzero(words, sizeof(words));

  showLines("Did you write all", "12 words down?", "", "RIGHT = yes", "LEFT = show again");
  if (waitButton() == BTN_LEFT) { memzero(entropy, 16); ESP.restart(); }

  uint8_t pin1[4], pin2[4];
  while (true) {
    enterPin("Choose a 4-digit PIN", pin1);
    enterPin("Type the PIN again", pin2);
    if (memcmp(pin1, pin2, 4) == 0) break;
    showLines("PINs did not match.", "", "Try again.", "", "", "RIGHT = ok");
    waitButton();
  }
  saveWallet(entropy, pin1);
  loadAccount(entropy);
  memzero(entropy, 16);
  memzero(pin1, 4);
  memzero(pin2, 4);
}

// =====================================================================
// Unlock with PIN
// =====================================================================
void unlockWallet() {
  while (!unlocked) {
    uint8_t pin[4], salt[16], enc[16], chk[4], key[32], entropy[16], hash[32];
    enterPin("Enter PIN", pin);
    showLines("Checking PIN...");
    store.getBytes("salt", salt, 16);
    store.getBytes("enc", enc, 16);
    store.getBytes("chk", chk, 4);
    pinToKey(pin, salt, key);
    for (int i = 0; i < 16; i++) entropy[i] = enc[i] ^ key[i];
    sha256_Raw(entropy, 16, hash);
    memzero(key, sizeof(key));
    memzero(pin, sizeof(pin));

    if (memcmp(hash, chk, 4) == 0) {
      store.putUChar("fails", 0);
      loadAccount(entropy);
    } else {
      uint8_t fails = store.getUChar("fails", 0) + 1;
      store.putUChar("fails", fails);
      if (fails >= MAX_PIN_TRIES) {
        wipeWallet();
        showLines("Too many wrong PINs.", "", "Wallet erased.", "", "Restarting...");
        delay(3000);
        ESP.restart();
      }
      char msg[24];
      snprintf(msg, sizeof(msg), "%d tries left", MAX_PIN_TRIES - fails);
      showLines("Wrong PIN.", "", msg, "", "", "RIGHT = try again");
      waitButton();
    }
    memzero(entropy, sizeof(entropy));
  }
}

// =====================================================================
// Home screen
// =====================================================================
void showHome() {
  char a1[22], a2[22], bal[22] = "";
  sub(myAddrText, 0, 21, a1);
  sub(myAddrText, 21, 21, a2);
  if (balanceText[0]) snprintf(bal, sizeof(bal), "Bal: %s ETH", balanceText);
  showLines("CryptoVault  Sepolia", "Your address:", a1, a2, bal, "Waiting for laptop..");
}

// Stores a balance like "0.048979" sent by the laptop. Only digits and one dot,
// at most 12 characters, so "Bal: <text> ETH" fits on one 21-character line.
bool setBalanceText(const char *t) {
  size_t n = strlen(t);
  if (n == 0 || n > 12) return false;
  int dots = 0;
  for (size_t i = 0; i < n; i++) {
    if (t[i] == '.') { if (++dots > 1) return false; }
    else if (t[i] < '0' || t[i] > '9') return false;
  }
  strcpy(balanceText, t);
  return true;
}

// =====================================================================
// Signing a transaction (asks the user first)
// =====================================================================
// Draws the "do you approve?" screen. held = how long RIGHT has been held (0 = not held).
void drawTxScreen(const char *amount, const char *a1, const char *a2, const char *fee, uint32_t held) {
  oled.clearBuffer();
  oled.setFont(u8g2_font_5x8_tf);
  oled.drawStr(0, 7, "SEND");
  oled.drawStr(0, 15, amount);
  oled.drawStr(0, 23, "TO");
  oled.drawStr(0, 31, a1);
  oled.drawStr(0, 39, a2);
  oled.drawStr(0, 47, fee);
  if (held == 0) {
    oled.drawStr(0, 55, "HOLD RIGHT = approve");
    oled.drawStr(0, 63, "LEFT = cancel");
  } else {
    oled.drawFrame(0, 50, 128, 6);
    oled.drawBox(0, 50, (128 * held) / HOLD_TO_APPROVE_MS, 6);
    oled.drawStr(0, 63, "Keep holding RIGHT...");
  }
  oled.sendBuffer();
}

// Shows the transaction and waits. Returns true only if RIGHT is held for 2 seconds.
bool askUserToApprove(const EthTx &tx) {
  char toText[43], wei[32], amount[40], feeEth[32], fee[48], a1[22], a2[22];
  ethAddressToText(tx.to, toText);
  weiToEthText(tx.value, wei);
  snprintf(amount, sizeof(amount), "%s ETH", wei);
  uint64_t feeGwei = (tx.gasLimit * tx.maxFee + 999999999ULL) / 1000000000ULL;  // round up
  weiToEthText(feeGwei * 1000000000ULL, feeEth);
  snprintf(fee, sizeof(fee), "Max fee %s ETH", feeEth);
  sub(toText, 0, 21, a1);
  sub(toText, 21, 21, a2);

  while (down(PIN_BTN_LEFT) || down(PIN_BTN_RIGHT)) delay(5);  // wait for buttons to be free
  uint32_t start = millis();
  while (millis() - start < CONFIRM_TIMEOUT_MS) {
    if (down(PIN_BTN_RIGHT)) {
      uint32_t t0 = millis();
      while (down(PIN_BTN_RIGHT)) {
        uint32_t held = millis() - t0 + 1;
        if (held >= HOLD_TO_APPROVE_MS) return true;
        drawTxScreen(amount, a1, a2, fee, held);
        delay(20);
      }
    }
    if (down(PIN_BTN_LEFT)) { while (down(PIN_BTN_LEFT)) delay(5); return false; }
    drawTxScreen(amount, a1, a2, fee, 0);
    delay(20);
  }
  return false;  // nobody answered in 60 seconds
}

// Handles: SIGN <chainId> <nonce> <maxPriorityFee> <maxFee> <gasLimit> <to> <valueWei>
void handleSign(char *args) {
  // Split the line into 7 parts separated by spaces.
  char *part[7];
  int count = 0;
  for (char *tok = strtok(args, " "); tok && count < 7; tok = strtok(nullptr, " ")) part[count++] = tok;
  if (count != 7) { Serial.println("ERR BAD_FORMAT"); return; }
  EthTx tx;
  tx.chainId        = strtoull(part[0], nullptr, 10);
  tx.nonce          = strtoull(part[1], nullptr, 10);
  tx.maxPriorityFee = strtoull(part[2], nullptr, 10);
  tx.maxFee         = strtoull(part[3], nullptr, 10);
  tx.gasLimit       = strtoull(part[4], nullptr, 10);
  const char *toText = part[5];
  tx.value          = strtoull(part[6], nullptr, 10);

  // Safety rules: Sepolia only, plain transfer, sane fees.
  if (tx.chainId != SEPOLIA_CHAIN_ID) { Serial.println("ERR NOT_SEPOLIA"); return; }
  if (!ethAddressFromText(toText, tx.to)) { Serial.println("ERR BAD_ADDRESS"); return; }
  if (tx.gasLimit < 21000 || tx.gasLimit > 100000) { Serial.println("ERR BAD_GAS"); return; }
  if (tx.maxFee > 10000000000000ULL || tx.maxPriorityFee > tx.maxFee) { Serial.println("ERR BAD_FEE"); return; }

  bool ok = askUserToApprove(tx);
  if (!ok) { Serial.println("ERR REJECTED"); showHome(); return; }

  showLines("Signing...");
  uint8_t hash[32], sig[65], raw[200];
  ethTxSigningHash(tx, hash);
  Signature s = accountKey.sign(hash);
  s.bin(sig, 65);  // r (32) | s (32) | recovery id (1)
  size_t n = ethTxSigned(tx, sig[64] & 1, sig, sig + 32, raw, sizeof(raw));
  char hex[2 * sizeof(raw) + 1];
  toHex(raw, n, hex);
  Serial.print("SIGNED 0x");
  Serial.println(hex);
  memzero(sig, sizeof(sig));
  showLines("Signed!", "", "The laptop will now", "send it to Sepolia.");
  delay(2000);
  showHome();
}

// Reads one line from the laptop and answers it.
void handleSerial() {
  static char line[256];
  static size_t len = 0;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch != '\n') { if (len < sizeof(line) - 1) line[len++] = ch; continue; }
    line[len] = 0;
    len = 0;
    if (strcmp(line, "PING") == 0) Serial.println("PONG CryptoVault 1");
    else if (strcmp(line, "ADDR") == 0) {
      if (unlocked) { Serial.print("ADDR "); Serial.println(myAddrText); }
      else Serial.println("ERR LOCKED");
    } else if (strncmp(line, "SIGN ", 5) == 0) {
      if (unlocked) handleSign(line + 5); else Serial.println("ERR LOCKED");
    } else if (strncmp(line, "BAL ", 4) == 0) {   // BAL <eth>  -> show balance on screen
      if (!unlocked) Serial.println("ERR LOCKED");
      else if (setBalanceText(line + 4)) { showHome(); Serial.println("OK"); }
      else Serial.println("ERR BAD_FORMAT");
    } else if (line[0]) Serial.println("ERR UNKNOWN_COMMAND");
  }
}

// =====================================================================
// Arduino entry points
// =====================================================================
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN_LEFT, INPUT_PULLUP);
  pinMode(PIN_BTN_RIGHT, INPUT_PULLUP);
  Wire.begin(PIN_SDA, PIN_SCL);
  oled.begin();
  store.begin("vault", false);

  // Hold BOTH buttons while plugging in = erase the wallet.
  if (down(PIN_BTN_LEFT) && down(PIN_BTN_RIGHT)) {
    showLines("ERASE WALLET?", "", "Your 12 words are", "the only backup.", "", "R=erase  L=keep");
    while (down(PIN_BTN_LEFT) || down(PIN_BTN_RIGHT)) delay(5);
    if (waitButton() == BTN_RIGHT) { wipeWallet(); showLines("Wallet erased."); delay(1500); }
  }

  if (!store.isKey("enc")) createWallet();
  else unlockWallet();
  showHome();
}

void loop() {
  handleSerial();
  // Hold LEFT for 2 seconds on the home screen to lock the wallet.
  if (pollButton() == BTN_LEFT) {
    uint32_t t0 = millis();
    while (down(PIN_BTN_LEFT) && millis() - t0 < 2000) delay(10);
    if (millis() - t0 >= 2000) {
      unlocked = false;
      accountKey = PrivateKey();
      balanceText[0] = 0;   // don't leave the balance on screen after locking
      showLines("Locked.");
      delay(1000);
      unlockWallet();
      showHome();
    }
  }
  delay(5);
}

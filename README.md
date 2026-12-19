<div align="center">

# 🔐 CryptoVault

### An open-source ESP32-S3 hardware wallet for Ethereum (Sepolia testnet)

The private key is created and kept **on the device**. The laptop can only *ask* for a signature —
the device shows the transaction on its own screen and signs it **only while you hold a physical button**.

![MCU](https://img.shields.io/badge/MCU-ESP32--S3-E7352C?logo=espressif&logoColor=white)
![Build](https://img.shields.io/badge/build-PlatformIO-F5822A?logo=platformio&logoColor=white)
![Framework](https://img.shields.io/badge/framework-Arduino-00979D?logo=arduino&logoColor=white)
![Laptop app](https://img.shields.io/badge/laptop%20app-Python%203-3776AB?logo=python&logoColor=white)
![Network](https://img.shields.io/badge/network-Sepolia%20testnet-627EEA?logo=ethereum&logoColor=white)
![Use](https://img.shields.io/badge/use-TESTNET%20ONLY-red)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)

<table>
  <tr>
    <td align="center"><img src="docs/images/hardware.jpg" height="230" alt="CryptoVault on a breadboard"></td>
    <td align="center"><img src="docs/images/screen-approve.jpg" height="230" alt="Approval screen"></td>
    <td align="center"><img src="docs/images/screen-hold-right.jpg" height="230" alt="Holding RIGHT to approve"></td>
  </tr>
  <tr>
    <td align="center"><sub>The device</sub></td>
    <td align="center"><sub>Every transaction is shown first</sub></td>
    <td align="center"><sub>Hold RIGHT for 2 s to sign</sub></td>
  </tr>
</table>

</div>

> [!WARNING]
> **Testnet only.** CryptoVault is a learning project. A development board has no tamper-resistant secure
> element, so the firmware refuses every network except **Sepolia**, whose ETH is free and worthless.
> Never use it for real funds.

---

## Contents

- [How it works](#how-it-works)
- [Features](#features)
- [Hardware](#hardware)
- [Getting started](#getting-started)
- [Usage](#usage)
- [Security design](#security-design)
- [USB protocol](#usb-protocol)
- [Project structure](#project-structure)
- [Testing and results](#testing-and-results)
- [Troubleshooting](#troubleshooting)
- [Limitations and future work](#limitations-and-future-work)
- [Acknowledgements](#acknowledgements)
- [License](#license)

---

## How it works

CryptoVault splits a wallet along a **trust boundary**. Everything that touches the private key runs on the
ESP32-S3; everything that needs the internet runs on the laptop. The laptop is treated as untrusted — even if it
is infected, it cannot read the key or sign anything without you.

![System architecture](docs/images/architecture.png)

1. **You run** `py wallet.py send 0xRECEIVER 0.001` on the laptop.
2. **The laptop** fetches the nonce and fees from a Sepolia node and sends a `SIGN …` request over USB.
3. **The device** checks it against fixed safety rules and shows the amount, receiver and maximum fee on the OLED.
4. **You compare** the receiver on the device with the one you intended and **hold RIGHT for 2 seconds**.
5. **The device** signs the EIP-1559 transaction and returns it; the laptop double-checks the signature and broadcasts it.

The device never connects to a network — Wi-Fi stays off — and its only link to the outside world is the USB cable.

## Features

| | |
|---|---|
| 🎲 **On-device key generation** | 128 bits from the ESP32-S3 hardware random number generator, never exported |
| 📝 **12-word recovery phrase** | Standard BIP-39 words, shown once; the same words restore the account in MetaMask |
| 🔢 **PIN protection** | Secret encrypted under a PBKDF2-stretched 4-digit PIN; wiped after 10 wrong attempts |
| 👀 **What you see is what you sign** | Amount, receiver and max fee shown on the device before anything is signed |
| ✋ **Hold-to-approve** | RIGHT held for 2 s signs; LEFT or a 60 s timeout cancels |
| 🛡️ **Rules enforced in firmware** | Sepolia only, plain transfers, bounded gas and fees — a hacked laptop can't change them |
| ✍️ **Real Ethereum signing on a microcontroller** | RLP + Keccak-256 + secp256k1 ECDSA (RFC 6979), EIP-1559 type-2 transactions |
| 🔍 **Signature cross-check** | The laptop recovers the signer and refuses to broadcast if it isn't the wallet |
| 💰 **Balance on screen** | `wallet.py balance` also shows the balance on the device's home screen |
| 🔌 **No drivers** | Uses the ESP32-S3's native USB — appears as a standard serial port |

## Hardware

### Parts

| Part | Notes |
|---|---|
| ESP32-S3-N16R8 development board | 16 MB flash, 8 MB PSRAM, two USB-C ports. Tested on a **YD-ESP32-23** (DevKitC-1 compatible) |
| 0.96" SSD1306 OLED, 128×64, I²C | 4 pins: GND, VCC, SCL, SDA |
| 2 × tactile push buttons | LEFT = change / back / cancel · RIGHT = OK / next / approve |
| Half-size breadboard + 8 female-to-male jumper wires | |
| USB-C **data** cable | Charge-only cables will not work |

### Wiring

| Part pin | ESP32-S3 pin | Purpose |
|---|---|---|
| OLED GND | GND | Ground |
| OLED VCC | 3V3 | 3.3 V supply |
| OLED SCL | GPIO 9 | I²C clock |
| OLED SDA | GPIO 8 | I²C data |
| LEFT button | GPIO 4 ↔ GND | Active-low input (internal pull-up) |
| RIGHT button | GPIO 5 ↔ GND | Active-low input (internal pull-up) |

The buttons need no resistors: the firmware enables the ESP32-S3's internal pull-ups, so a pressed button reads LOW.
Pins can be changed at the top of [`firmware/src/main.cpp`](firmware/src/main.cpp).

![Circuit diagram](docs/images/circuit-diagram.png)

<details>
<summary><b>Board pin map and breadboard layout</b></summary>
<br>

![Board pins used](docs/images/wiring-board-pins.jpg)

![Breadboard layout](docs/images/wiring-breadboard.jpg)

</details>

<details>
<summary><b>Block diagram</b></summary>
<br>

![Block diagram](docs/images/block-diagram.png)

</details>

> [!IMPORTANT]
> The board has two USB-C ports. Use the one marked **USB** (the ESP32-S3's native USB), not **COM**.
> The labels are printed on the back of the board.
>
> <img src="docs/images/board-back.jpg" width="300" alt="Back of the board with USB and COM labels">

## Getting started

### 1. Install the tools

- [Visual Studio Code](https://code.visualstudio.com/) with the [PlatformIO](https://platformio.org/install/ide?install=vscode) extension
- [Python 3.10+](https://www.python.org/downloads/)
- [Git](https://git-scm.com/) (PlatformIO uses it to download the uBitcoin library)

### 2. Upload the firmware

```bash
git clone https://github.com/Aman-user01/Hardware-Crypto-Wallet.git
cd Hardware-Crypto-Wallet/firmware
pio run -t upload          # or open the firmware folder in VS Code and click PlatformIO → Upload
```

The first build downloads the ESP32-S3 toolchain (a few hundred MB) and takes several minutes.

> [!TIP]
> **First upload fails with `Failed to connect to ESP32-S3`?** The factory firmware doesn't support automatic
> reset. Hold **BOOT**, tap **RST**, release **BOOT**, then upload again. Later uploads work without this.
> Re-uploading the firmware **keeps your wallet** — it lives in a separate flash partition.

### 3. Create the wallet on the device

1. The screen says **No wallet yet** — press **RIGHT**.
2. Write down the **12 words** on paper, in order (RIGHT = next, LEFT = back). Never photograph them.
3. Confirm, then choose a **4-digit PIN** twice (LEFT changes the digit, RIGHT accepts it).

![Set-up screens](docs/images/setup-screens.png)

### 4. Install the laptop app

```bash
cd ../desktop
py -m pip install -r requirements.txt        # Windows
python3 -m pip install -r requirements.txt   # macOS / Linux
```

### 5. Get free test ETH

```bash
py wallet.py address
```

Paste the address into a Sepolia faucet (for example the
[Google Cloud Web3 faucet](https://cloud.google.com/application/web3/faucet/ethereum/sepolia)) and wait a minute.

### 6. Send your first transaction

```bash
py wallet.py send 0xRECEIVER_ADDRESS 0.001
```

Check the receiver on the OLED, then **hold RIGHT for 2 seconds**. The laptop broadcasts the signed
transaction and prints an Etherscan link.

## Usage

### Laptop commands

Run these in the `desktop` folder (use `python3` instead of `py` on macOS / Linux).

| Command | What it does |
|---|---|
| `py wallet.py address` | Shows the wallet address |
| `py wallet.py balance` | Shows the Sepolia balance on the laptop **and** on the device's screen |
| `py wallet.py send 0xTO 0.001` | Sends 0.001 Sepolia ETH after approval on the device |
| `py wallet.py --port COM4 balance` | Uses a specific serial port (normally found automatically) |

Set the `SEPOLIA_RPC` environment variable to use a different Sepolia JSON-RPC endpoint
(default: `https://ethereum-sepolia-rpc.publicnode.com`).

### Device buttons

| Screen | Button | Action |
|---|---|---|
| Enter PIN | LEFT / RIGHT | Change digit / accept digit |
| Home screen | Hold LEFT 2 s | Lock the wallet (PIN needed again) |
| Transaction | Hold RIGHT 2 s | **Approve and sign** |
| Transaction | LEFT | Cancel (also cancels itself after 60 s) |
| While plugging in | Hold LEFT + RIGHT | Erase prompt (RIGHT erases, LEFT keeps) |
| Board | RST | Restart — the wallet is kept, the PIN is asked again |

<table>
  <tr>
    <td align="center"><img src="docs/images/screen-enter-pin.jpg" height="170" alt="Entering the PIN"></td>
    <td align="center"><img src="docs/images/screen-home-balance.jpg" height="170" alt="Home screen with balance"></td>
  </tr>
  <tr>
    <td align="center"><sub>Entering the PIN</sub></td>
    <td align="center"><sub>Home screen: address and balance</sub></td>
  </tr>
</table>

### Example session

```text
> py wallet.py send 0xC751A280EB180B25DBAdd9b9CAB93dc97adf5727 0.001
From:    0xde50a8346814A969f4C379fE398EafB54042ECBE
To:      0xC751A280EB180B25DBAdd9b9CAB93dc97adf5727
Amount:  0.001 ETH
Max fee: 0.00002100000084 ETH

Check the device screen. HOLD RIGHT for 2 seconds to approve, LEFT to cancel.

Sent! Transaction: https://sepolia.etherscan.io/tx/0x6dde41e9267039057d196a280304fdde378c8a53c419b92828b414ab812c380e
Waiting for it to be included in a block...
Confirmed!
New balance: 0.04795799999916 Sepolia ETH
```

## Security design

### From random bits to an address

![Key derivation](docs/images/key-derivation.png)

- **Entropy:** 16 bytes from the hardware RNG, with the chip's internal noise source enabled (`bootloader_random_enable()`).
- **Recovery phrase:** BIP-39 — 128 bits + 4-bit checksum = 12 words of 11 bits.
- **Account:** BIP-32 / BIP-44 path `m/44'/60'/0'/0/0`, the same first account MetaMask uses.
- **Address:** last 20 bytes of Keccak-256 of the public key, with the EIP-55 checksum.

### PIN protection

![PIN encryption](docs/images/pin-encryption.png)

Only the 16-byte entropy is stored, and never in plain form. The PIN is stretched with
**PBKDF2-HMAC-SHA256 (10,000 iterations)** and a random salt; the result is XOR-ed with the entropy.
A 4-byte check value recognises a wrong PIN without storing the PIN itself. The private key exists only in RAM
while the wallet is unlocked, and temporary secrets are wiped with `memzero()`.

| NVS key | Size | Contents |
|---|---|---|
| `salt` | 16 B | Random salt, new for every wallet |
| `enc` | 16 B | entropy ⊕ first 16 bytes of PBKDF2(PIN, salt) |
| `chk` | 4 B | First 4 bytes of SHA-256(entropy) |
| `fails` | 1 B | Wrong-PIN counter — the wallet is erased at 10 |

### What the device refuses

These checks run **before** anything is shown, and the laptop cannot change them:

| Rule | Check | Reply if broken |
|---|---|---|
| Sepolia only | `chainId == 11155111` | `ERR NOT_SEPOLIA` |
| Valid receiver | `0x` + 40 hex characters | `ERR BAD_ADDRESS` |
| Plain transfer | 21,000 ≤ gas ≤ 100,000, empty data | `ERR BAD_GAS` |
| Bounded fees | max fee ≤ 10,000 gwei and tip ≤ max fee | `ERR BAD_FEE` |
| User approval | RIGHT held 2 s; LEFT or 60 s cancels | `ERR REJECTED` |
| Unlocked | PIN entered | `ERR LOCKED` |

### Signing

The transaction is encoded as `0x02 ‖ RLP([chainId, nonce, tip, maxFee, gas, to, value, data, accessList])`,
hashed with Keccak-256 (original Keccak padding, implemented in [`eth.cpp`](firmware/src/eth.cpp)) and signed with
secp256k1 ECDSA from trezor-crypto: **deterministic nonces (RFC 6979)**, random blinding against side channels and
**low-s** signatures. The laptop recovers the signer with `eth-account` and refuses to broadcast if it isn't the wallet.

<details>
<summary><b>Message sequence of a send</b></summary>
<br>

![Signing sequence](docs/images/signing-sequence.png)

</details>

<details>
<summary><b>EIP-1559 transaction structure</b></summary>
<br>

![EIP-1559 transaction](docs/images/eip1559-transaction.png)

</details>

<details>
<summary><b>Device states</b></summary>
<br>

![Device states](docs/images/device-states.png)

</details>

## USB protocol

The device appears as a USB CDC serial port (VID `0x303A`, PID `0x1001`). Every command and reply is one line of text,
so it can be tested with any serial terminal.

| Laptop sends | Device replies |
|---|---|
| `PING` | `PONG CryptoVault 1` |
| `ADDR` | `ADDR 0x…` or `ERR LOCKED` |
| `SIGN <chainId> <nonce> <tip> <maxFee> <gas> <to> <valueWei>` | `SIGNED 0x02…` after approval, or an `ERR …` code |
| `BAL <eth>` | `OK` (shows the balance on the home screen) |
| anything else | `ERR UNKNOWN_COMMAND` |

All numbers are decimal; fees are in wei per gas and the value is in wei.

## Project structure

```text
Hardware-Crypto-Wallet/
├── firmware/                  ESP32-S3 firmware (PlatformIO, Arduino framework)
│   ├── platformio.ini         board, 16 MB flash / 8 MB PSRAM, native USB, libraries
│   └── src/
│       ├── main.cpp           screens, buttons, PIN, encrypted storage, USB protocol, signing
│       ├── eth.h              Ethereum helper API
│       └── eth.cpp            Keccak-256, RLP, EIP-1559 hashing, EIP-55 addresses (no Arduino code)
├── desktop/
│   ├── wallet.py              laptop app: address · balance · send
│   └── requirements.txt       pyserial, requests, eth-account
└── docs/images/               diagrams and photos used in this README
```

## Testing and results

- **Device protocol tests — 16/16 passed.** Wrong networks (mainnet, Polygon), bad addresses, gas and fee limits,
  malformed commands and balance input were all refused by the real device, before any screen was shown.
- **Laptop tests — 9/9 passed.** Invalid and mistyped addresses (EIP-55), bad amounts and insufficient balance are
  caught before the device is contacted.
- **End to end on Sepolia — passed.** Unlock, wrong PIN, faucet deposit, a cancelled request (no transaction) and two
  device-signed transfers:

| Transaction | Block | Etherscan |
|---|---|---|
| Transfer 1 (nonce 0) | 12,369,182 | [0xabe4a222…4996776](https://sepolia.etherscan.io/tx/0xabe4a222fc86ac486a84a60fa96676c1e09e19015df4b5fe7f44c9cf94996776) |
| Transfer 2 (nonce 1) | 12,369,626 | [0x6dde41e9…812c380e](https://sepolia.etherscan.io/tx/0x6dde41e9267039057d196a280304fdde378c8a53c419b92828b414ab812c380e) |

| Measurement | Result |
|---|---|
| USB command round trip (`PING`, 50 runs) | 5.0 ms average |
| Firmware size | 412,921 B flash (6.3 %), 22,204 B RAM (6.8 %) |
| Wallet data in flash | 37 bytes |

## Troubleshooting

| Problem | Fix |
|---|---|
| `CryptoVault not found` | Use the port marked **USB** and a data cable; close any open Serial Monitor; make sure the firmware is uploaded. The message lists every port it tried and why it failed. |
| `Enter your PIN on the device...` | The wallet is locked — enter the PIN; the laptop waits up to 2 minutes. |
| Upload fails: `Failed to connect to ESP32-S3` | Hold **BOOT**, tap **RST**, release **BOOT**, then upload again. |
| Blank screen after an upload | Unplug the board and plug it back in without touching BOOT. |
| `Not signed: ERR REJECTED` | LEFT was pressed, or RIGHT wasn't held within 60 s. Run the command again. |
| `ERR NOT_SEPOLIA`, `ERR BAD_FEE`, … | The device refused an unsafe request — see [What the device refuses](#what-the-device-refuses). |
| Address rejected: *fails its EIP-55 checksum* | The address has a typo. Copy it again. |
| Forgot the PIN | Hold LEFT + RIGHT while plugging in to erase, then restore the account from your 12 words in another wallet. |

## Limitations and future work

**Limitations**

- No secure element, and flash encryption / secure boot are not enabled — someone with physical access could copy
  the flash and try all 10,000 PINs offline. This is why the device is testnet-only.
- 4-digit PIN; no way to restore an existing phrase on the device.
- Plain ETH transfers only (no tokens or contract calls); one transfer is limited to about 18.4 ETH by the 64-bit value field.

**Future work**

- Enable ESP32-S3 flash encryption and secure boot, or add a secure element (e.g. ATECC608).
- Longer PINs or a passphrase, with increasing delays after wrong attempts.
- Restore mode for entering a 12- or 24-word phrase with the buttons.
- ERC-20 token transfers and EIP-712 typed-data signing, decoded on the screen.
- A custom PCB and a 3D-printed enclosure.

## Acknowledgements

Built with [Arduino-ESP32](https://github.com/espressif/arduino-esp32), [PlatformIO](https://platformio.org/),
[U8g2](https://github.com/olikraus/u8g2), [uBitcoin](https://github.com/micro-bitcoin/uBitcoin) with
[trezor-crypto](https://github.com/trezor/trezor-firmware), [pyserial](https://github.com/pyserial/pyserial),
[requests](https://github.com/psf/requests) and [eth-account](https://github.com/ethereum/eth-account).

Standards: [BIP-39](https://github.com/bitcoin/bips/blob/master/bip-0039.mediawiki),
[BIP-32](https://github.com/bitcoin/bips/blob/master/bip-0032.mediawiki),
[BIP-44](https://github.com/bitcoin/bips/blob/master/bip-0044.mediawiki),
[EIP-55](https://eips.ethereum.org/EIPS/eip-55), [EIP-155](https://eips.ethereum.org/EIPS/eip-155),
[EIP-1559](https://eips.ethereum.org/EIPS/eip-1559), [RFC 6979](https://www.rfc-editor.org/rfc/rfc6979).

## License

Released under the [MIT License](LICENSE). The libraries it uses keep their own licenses.

---

<div align="center">

**Aman Hussain** · B.Tech Electronics and Communication Engineering · Jamia Hamdard, New Delhi<br>
Project-II, supervised by Dr. Naved Alam

</div>

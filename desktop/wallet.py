"""CryptoVault laptop app.

Talks to the CryptoVault device over USB and to the Sepolia test network over the internet.
The private key never leaves the device: the laptop only prepares the transaction,
the device shows it, you approve it with the button, and the device signs it.

Usage (in a terminal, inside the "desktop" folder):
    python wallet.py address              show your wallet address
    python wallet.py balance              show your Sepolia ETH balance (also on the device screen)
    python wallet.py send 0xTO 0.01       send 0.01 Sepolia ETH to 0xTO
Add --port COM5 if the device is not found automatically.
"""
import argparse
import os
import sys
import time
from decimal import Decimal, InvalidOperation

import requests
import serial
import serial.tools.list_ports
from eth_account import Account
from eth_utils import is_address, is_checksum_address, to_checksum_address

RPC_URL = os.environ.get("SEPOLIA_RPC", "https://ethereum-sepolia-rpc.publicnode.com")
CHAIN_ID = 11155111  # Sepolia
EXPLORER = "https://sepolia.etherscan.io/tx/"
WEI_PER_ETH = 10**18
MAX_WEI = 2**64 - 1  # the device stores amounts in 64 bits (about 18.4 ETH max)


# ---------------------------------------------------------------- device (USB)
class Device:
    def __init__(self, port):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = 115200
        self.ser.timeout = 2
        # Keep both lines LOW. On the ESP32-S3's USB port, RTS=1 resets the chip and
        # DTR=1 (with RTS=0) holds GPIO0 low, which makes the next reset boot into
        # upload ("download") mode instead of running the wallet firmware.
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.open()
        time.sleep(0.3)
        self.ser.reset_input_buffer()

    def ask(self, command, timeout=3):
        """Sends one line and returns the device's one-line answer."""
        self.ser.reset_input_buffer()
        self.ser.write((command + "\n").encode())
        self.ser.flush()
        end = time.time() + timeout
        while time.time() < end:
            line = self.ser.readline().decode(errors="ignore").strip()
            if line:
                return line
        return ""

    def address(self):
        """Returns the address. Waits (up to 2 minutes) if the device still needs its PIN."""
        told = False
        for _ in range(120):
            reply = self.ask("ADDR")
            if reply.startswith("ADDR "):
                return reply.split()[1]
            if reply == "ERR LOCKED" and not told:
                print("Enter your PIN on the device...")
                told = True
            time.sleep(1)
        sys.exit("The device did not unlock. Check the screen and try again.")


def find_device(port=None):
    ports = [port] if port else [p.device for p in serial.tools.list_ports.comports()]
    problems = []
    for p in ports:
        try:
            dev = Device(p)
            if dev.ask("PING").startswith("PONG CryptoVault"):
                return dev
            dev.ser.close()
            problems.append(f"  {p}: opened, but it did not answer like a CryptoVault")
        except (serial.SerialException, OSError) as e:
            if "PermissionError" in str(e) or "Access is denied" in str(e):
                problems.append(f"  {p}: busy - close the PlatformIO/Arduino Serial Monitor and try again")
            else:
                problems.append(f"  {p}: could not open ({e})")
    msg = "CryptoVault not found.\n"
    if not ports:
        msg += "No serial ports at all. Use a DATA cable and the port marked 'USB' on the board."
    else:
        msg += "\n".join(problems)
        msg += ("\nIf a port opened but did not answer: upload the firmware (README step 2),"
                "\nthen press RST on the board and try again.")
    sys.exit(msg)


# ---------------------------------------------------------------- network (Sepolia)
def rpc(method, params=None):
    r = requests.post(RPC_URL, json={"jsonrpc": "2.0", "id": 1, "method": method,
                                     "params": params or []}, timeout=20)
    data = r.json()
    if "error" in data:
        raise RuntimeError(data["error"].get("message", str(data["error"])))
    return data["result"]


def get_balance(addr):
    return int(rpc("eth_getBalance", [addr, "latest"]), 16)


def fees():
    """Returns (tip, max fee) per gas in wei."""
    base = int(rpc("eth_getBlockByNumber", ["latest", False])["baseFeePerGas"], 16)
    try:
        tip = int(rpc("eth_maxPriorityFeePerGas"), 16)
    except Exception:
        tip = 1_500_000_000  # 1.5 gwei
    tip = max(tip, 1_000_000_000)
    return tip, base * 2 + tip


def eth_text(wei):
    return f"{Decimal(wei) / WEI_PER_ETH:f}"


def show_balance_on_device(dev, wei):
    """Shows the balance on the device's home screen, rounded to 6 decimals."""
    text = f"{Decimal(wei) / WEI_PER_ETH:.6f}".rstrip("0").rstrip(".")
    if dev.ask(f"BAL {text}") != "OK":
        print("(Could not show the balance on the device screen. Is the latest firmware uploaded?)")


# ---------------------------------------------------------------- commands
def cmd_address(args):
    dev = find_device(args.port)
    addr = dev.address()
    print("Your address:", addr)
    print("Get free test ETH: search 'Sepolia faucet' and paste this address.")


def cmd_balance(args):
    dev = find_device(args.port)
    addr = dev.address()
    balance = get_balance(addr)
    print("Address:", addr)
    print("Balance:", eth_text(balance), "Sepolia ETH")
    show_balance_on_device(dev, balance)


def cmd_send(args):
    if not is_address(args.to):
        sys.exit("That receiver address is not valid.")
    # Mixed upper/lower case carries an EIP-55 checksum; a wrong pattern means a typo.
    # (eth_utils 6 no longer checks this inside is_address, so check it here.)
    body = args.to[2:]
    if body != body.lower() and body != body.upper() and not is_checksum_address(args.to):
        sys.exit("That address fails its EIP-55 checksum (upper/lower-case pattern), "
                 "which usually means a typo. Copy the address again.")
    to = to_checksum_address(args.to)
    try:
        value = int(Decimal(args.amount) * WEI_PER_ETH)
    except InvalidOperation:
        sys.exit("Amount must be a number, e.g. 0.01")
    if value <= 0 or value > MAX_WEI:
        sys.exit("Amount must be more than 0 and at most 18 ETH.")

    dev = find_device(args.port)
    me = dev.address()
    nonce = int(rpc("eth_getTransactionCount", [me, "pending"]), 16)
    tip, max_fee = fees()
    gas = 21000
    balance = get_balance(me)
    if balance < value + gas * max_fee:
        sys.exit(f"Not enough Sepolia ETH. You have {eth_text(balance)}, "
                 f"need about {eth_text(value + gas * max_fee)} including the fee.")

    print(f"From:    {me}\nTo:      {to}\nAmount:  {eth_text(value)} ETH\n"
          f"Max fee: {eth_text(gas * max_fee)} ETH")
    print("\nCheck the device screen. HOLD RIGHT for 2 seconds to approve, LEFT to cancel.")
    reply = dev.ask(f"SIGN {CHAIN_ID} {nonce} {tip} {max_fee} {gas} {to} {value}", timeout=90)
    if not reply.startswith("SIGNED "):
        sys.exit("Not signed: " + (reply or "no answer from device"))
    raw = reply.split()[1]

    # Double-check the device's work before sending anything.
    if Account.recover_transaction(raw) != me:
        sys.exit("Safety check failed: signature does not match your address. Not sent.")

    tx_hash = rpc("eth_sendRawTransaction", [raw])
    print("\nSent! Transaction:", EXPLORER + tx_hash)
    print("Waiting for it to be included in a block...")
    for _ in range(60):
        receipt = rpc("eth_getTransactionReceipt", [tx_hash])
        if receipt:
            ok = int(receipt["status"], 16) == 1
            print("Confirmed!" if ok else "The transaction failed on chain.")
            new_balance = get_balance(me)
            print("New balance:", eth_text(new_balance), "Sepolia ETH")
            show_balance_on_device(dev, new_balance)
            return
        time.sleep(3)
    print("Still pending. Check the link above in a minute.")


def main():
    parser = argparse.ArgumentParser(description="CryptoVault laptop app (Sepolia testnet)")
    parser.add_argument("--port", help="serial port, e.g. COM5 (found automatically if left out)")
    sub = parser.add_subparsers(dest="cmd", required=True)
    sub.add_parser("address", help="show your address")
    sub.add_parser("balance", help="show your balance")
    s = sub.add_parser("send", help="send Sepolia ETH")
    s.add_argument("to", help="receiver address, 0x...")
    s.add_argument("amount", help="amount in ETH, e.g. 0.01")
    args = parser.parse_args()
    {"address": cmd_address, "balance": cmd_balance, "send": cmd_send}[args.cmd](args)


if __name__ == "__main__":
    main()

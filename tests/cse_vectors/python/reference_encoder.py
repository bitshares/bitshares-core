#!/usr/bin/env python3
"""
CSE-1 + MuHash reference implementation (Python).

Cross-language reference for the C++ CSE-1 encoder / MuHash commitment
(/libraries/chain/cse_encoding.{hpp,cpp} and muhash_commitment.{hpp,cpp}).

ChaCha20 is implemented per RFC 8439 directly in both C++ and Python, so the
output is unambiguous and byte-identical across languages (no OpenSSL EVP
nonce/counter interpretation differences).

Byte-for-byte compatibility rules (must match C++ exactly):
  * leaf  = SHA256("BTS/CSE/1" || u8 space || u8 type || u64 instance(LE)
                   || canonical_body)
  * element = ChaCha20_expand(sha512_trunc256(leaf)) mod p
             sha512_trunc256 = first 32 bytes of SHA-512 (NOT FIPS SHA-512/256)
             ChaCha20 (RFC 8439): 32-byte key, counter = 0, 12-byte nonce
             (all zeros), encrypt 384 zero bytes -> 384-byte keystream,
             big-endian integer mod p.
  * p = 2^3072 - 1103717
  * insert : num = num * element mod p
  * remove : den = den * element mod p
  * finalize = SHA256( (num * modinv(den, p)) mod p ), result serialized as
             exactly 384 big-endian bytes then hashed.
"""

import hashlib
import struct

CSE_DOMAIN = b"BTS/CSE/1"
MODULUS = (1 << 3072) - 1103717
ELEMENT_BYTES = 384


def sha256(data: bytes) -> bytes:
    return hashlib.sha256(data).digest()


def sha512_trunc256_key(data: bytes) -> bytes:
    # First 32 bytes of SHA-512, per BSIP 3.1. Not FIPS SHA-512/256.
    return hashlib.sha512(data).digest()[:32]


def rotl(v: int, c: int) -> int:
    return ((v << c) | (v >> (32 - c))) & 0xFFFFFFFF


def quarter_round(state, a, b, c, d):
    state[a] = (state[a] + state[b]) & 0xFFFFFFFF
    state[d] = rotl(state[d] ^ state[a], 16)
    state[c] = (state[c] + state[d]) & 0xFFFFFFFF
    state[b] = rotl(state[b] ^ state[c], 12)
    state[b] = (state[b] + state[a]) & 0xFFFFFFFF
    state[d] = rotl(state[d] ^ state[b], 8)
    state[a] = (state[a] + state[c]) & 0xFFFFFFFF
    state[b] = rotl(state[b] ^ state[a], 7)


def chacha20_block(key: bytes, counter: int, nonce: bytes) -> bytes:
    # RFC 8439 §2.3
    state = [
        0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,  # constants
    ]
    # key (8 little-endian words)
    for i in range(8):
        state.append(
            key[4 * i] | (key[4 * i + 1] << 8) | (key[4 * i + 2] << 16)
            | (key[4 * i + 3] << 24)
        )
    state.append(counter & 0xFFFFFFFF)                      # counter
    # nonce (3 little-endian words)
    for i in range(3):
        state.append(
            nonce[4 * i] | (nonce[4 * i + 1] << 8)
            | (nonce[4 * i + 2] << 16) | (nonce[4 * i + 3] << 24)
        )
    assert len(state) == 16

    working = list(state)
    for _ in range(10):  # 20 rounds = 10 double rounds
        # Column rounds
        quarter_round(working, 0, 4, 8, 12)
        quarter_round(working, 1, 5, 9, 13)
        quarter_round(working, 2, 6, 10, 14)
        quarter_round(working, 3, 7, 11, 15)
        # Diagonal rounds
        quarter_round(working, 0, 5, 10, 15)
        quarter_round(working, 1, 6, 11, 12)
        quarter_round(working, 2, 7, 8, 13)
        quarter_round(working, 3, 4, 9, 14)

    out = bytearray()
    for i in range(16):
        v = (working[i] + state[i]) & 0xFFFFFFFF
        out += v.to_bytes(4, "little")
    return bytes(out)


def chacha20_expand(key: bytes, nbytes: int = ELEMENT_BYTES) -> bytes:
    # Encrypt nbytes of zero bytes, counter starting at 0, 12-byte zero nonce.
    nonce = b"\x00" * 12
    out = bytearray()
    counter = 0
    offset = 0
    while offset < nbytes:
        block = chacha20_block(key, counter, nonce)
        take = min(nbytes - offset, 64)
        out += block[:take]
        offset += take
        counter += 1
    return bytes(out)


def expand_element(leaf: bytes) -> int:
    key = sha512_trunc256_key(leaf)
    keystream = chacha20_expand(key)
    return int.from_bytes(keystream, "big") % MODULUS


def compute_leaf(space: int, otype: int, instance: int, body: bytes) -> bytes:
    h = hashlib.sha256()
    h.update(CSE_DOMAIN)
    h.update(bytes([space]))
    h.update(bytes([otype]))
    h.update(struct.pack("<Q", instance))  # u64 little-endian
    h.update(body)
    return h.digest()


def modinv(a: int, m: int) -> int:
    return pow(a, -1, m)


class MuHash:
    def __init__(self):
        self.num = 1
        self.den = 1
        self.dirty = False

    def insert(self, leaf: bytes):
        self.num = (self.num * expand_element(leaf)) % MODULUS
        self.dirty = True

    def remove(self, leaf: bytes):
        self.den = (self.den * expand_element(leaf)) % MODULUS
        self.dirty = True

    def finalize(self) -> bytes:
        inv_den = modinv(self.den, MODULUS)
        result = (self.num * inv_den) % MODULUS
        b = result.to_bytes(ELEMENT_BYTES, "big")
        return sha256(b)


def encode_sample_account(name: str, balance: int) -> bytes:
    nb = name.encode("utf-8")
    body = bytearray()
    body.append(1)                       # tag 1
    body += struct.pack("<I", len(nb))   # u32 length LE
    body += nb
    body.append(2)                       # tag 2
    body += struct.pack("<q", balance)   # i64 LE
    return bytes(body)


def rolling_digest(objects):
    m = MuHash()
    for space, otype, instance, body in objects:
        m.insert(compute_leaf(space, otype, instance, body))
    return m.finalize()


if __name__ == "__main__":
    objs = [
        (1, 2, 1001, encode_sample_account("alice", 1000)),
        (1, 2, 1002, encode_sample_account("bob", 2000)),
        (1, 2, 1003, encode_sample_account("carol", 3000)),
    ]
    roll = rolling_digest(objs)
    print("python rolling digest:", roll.hex())
    print("expected c++ digest   : 7fdc423fbb1cd8225510731d240ff90a860cfa3f6359c8b18da692e5460d3777")
    assert roll.hex() == "7fdc423fbb1cd8225510731d240ff90a860cfa3f6359c8b18da692e5460d3777", "MISMATCH with C++"
    print("PASS: python matches C++ digest")

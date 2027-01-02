"""Key vault backends for release signing.

``SoftHsmVault`` stores a non-extractable AES-256 key in a PKCS#11 token
and seals private key material with AES-256-GCM. SoftHSM 2.6 implements
the required mechanisms. A hardware PKCS#11 module with AES support works
without code changes.

``PlaintextVault`` exists for tests and local experiments. It provides no
confidentiality and must be enabled with an explicit flag.
"""

from __future__ import annotations

import os
import struct
from pathlib import Path
from typing import Optional

try:
    import pkcs11  # type: ignore
    from pkcs11 import Attribute, KeyType, Mechanism, ObjectClass  # type: ignore
    HAS_PKCS11 = True
except ImportError:
    pkcs11 = None  # type: ignore
    Attribute = KeyType = Mechanism = ObjectClass = None  # type: ignore
    HAS_PKCS11 = False


BLOB_MAGIC = b"BTSV"
BLOB_VERSION = 1
DEFAULT_KEY_LABEL = "bts-release-vault"
DEFAULT_TOKEN_LABEL = "bitshares-release"
AAD_PREFIX = b"BTS-PQ-1 release vault v1:"

CANDIDATE_MODULES = (
    "/usr/lib/softhsm/libsofthsm2.so",
    "/usr/lib/x86_64-linux-gnu/softhsm/libsofthsm2.so",
    "/usr/lib64/softhsm/libsofthsm2.so",
    "/usr/local/lib/softhsm/libsofthsm2.so",
    "/opt/homebrew/lib/softhsm/libsofthsm2.so",
)

_LIB_CACHE: dict[str, object] = {}


class VaultError(RuntimeError):
    """The vault is unavailable or an operation failed."""


class VaultIntegrityError(VaultError):
    """A sealed blob failed authentication or failed its header checks."""


def find_pkcs11_module() -> Optional[str]:
    """Return the PKCS#11 module path, or None when none is installed."""
    explicit = os.environ.get("BTS_PKCS11_MODULE")
    if explicit:
        return explicit if os.path.exists(explicit) else None
    for candidate in CANDIDATE_MODULES:
        if os.path.exists(candidate):
            return candidate
    return None


def read_pin(pin_file: Optional[str] = None, prompt: bool = True) -> str:
    """Read the token PIN from the environment, a file, or a prompt.

    The PIN is never accepted on the command line because process lists
    expose arguments to every local user.
    """
    environment = os.environ.get("BTS_HSM_PIN")
    if environment:
        return environment
    pin_file = pin_file or os.environ.get("BTS_HSM_PIN_FILE")
    if pin_file:
        return Path(pin_file).read_text(encoding="utf-8").strip()
    if prompt:
        import getpass
        return getpass.getpass("SoftHSM PIN: ")
    raise VaultError("no PIN source available")


class SoftHsmVault:
    """Seal and unseal key material with a PKCS#11 AES-256-GCM key."""

    backend = "softhsm"

    def __init__(self, module_path: Optional[str] = None,
                 token_label: Optional[str] = None,
                 pin: Optional[str] = None,
                 key_label: str = DEFAULT_KEY_LABEL):
        if not HAS_PKCS11:
            raise VaultError(
                "python-pkcs11 is not installed; install "
                "tooling/requirements-release-signing.txt"
            )
        self.module_path = module_path or find_pkcs11_module()
        if not self.module_path:
            raise VaultError(
                "no PKCS#11 module found; install softhsm2 or set "
                "BTS_PKCS11_MODULE"
            )
        self.token_label = (
            token_label
            or os.environ.get("BTS_HSM_TOKEN_LABEL")
            or DEFAULT_TOKEN_LABEL
        )
        self.key_label = key_label
        self._pin = pin if pin is not None else read_pin()
        self._session = None
        self._key = None

    def _ensure_key(self):
        if self._key is not None:
            return self._key
        if self.module_path not in _LIB_CACHE:
            _LIB_CACHE[self.module_path] = pkcs11.lib(self.module_path)
        library = _LIB_CACHE[self.module_path]
        try:
            token = library.get_token(token_label=self.token_label)
        except Exception as error:
            raise VaultError(
                f"token {self.token_label!r} not found in {self.module_path}: "
                f"{error}"
            ) from error
        try:
            self._session = token.open(user_pin=self._pin, rw=True)
        except Exception as error:
            raise VaultError(f"cannot open token {self.token_label!r}: {error}") from error
        try:
            self._key = self._session.get_key(
                object_class=ObjectClass.SECRET_KEY,
                key_type=KeyType.AES,
                label=self.key_label,
            )
        except Exception:
            try:
                self._key = self._session.generate_key(
                    KeyType.AES,
                    256,
                    label=self.key_label,
                    store=True,
                    template={
                        Attribute.EXTRACTABLE: False,
                        Attribute.SENSITIVE: True,
                        Attribute.ENCRYPT: True,
                        Attribute.DECRYPT: True,
                    },
                )
            except Exception as error:
                raise VaultError(f"cannot create vault key: {error}") from error
        try:
            extractable = bool(self._key[Attribute.EXTRACTABLE])
            sensitive = bool(self._key[Attribute.SENSITIVE])
        except Exception:
            extractable = True
            sensitive = False
        if extractable or not sensitive:
            raise VaultError("vault key is extractable; refusing to use it")
        return self._key

    def _aad(self, name: str) -> bytes:
        return AAD_PREFIX + name.encode("utf-8")

    def seal(self, name: str, plaintext: bytes) -> bytes:
        key = self._ensure_key()
        nonce = os.urandom(12)
        params = pkcs11.GCMParams(nonce=nonce, aad=self._aad(name), tag_bits=128)
        try:
            ciphertext = key.encrypt(
                plaintext, mechanism=Mechanism.AES_GCM,
                mechanism_param=params,
            )
        except Exception as error:
            raise VaultError(f"AES-GCM seal failed: {error}") from error
        encoded_name = name.encode("utf-8")
        if len(encoded_name) > 0xFFFF:
            raise VaultError("object name is too long")
        return (
            BLOB_MAGIC
            + bytes((BLOB_VERSION,))
            + struct.pack(">H", len(encoded_name))
            + encoded_name
            + nonce
            + ciphertext
        )

    def unseal(self, name: str, blob: bytes) -> bytes:
        if len(blob) < 7 + 12 + 16:
            raise VaultIntegrityError("sealed blob is too short")
        if blob[:4] != BLOB_MAGIC:
            raise VaultIntegrityError("sealed blob magic does not match BTSV")
        if blob[4] != BLOB_VERSION:
            raise VaultIntegrityError(f"unsupported vault version {blob[4]}")
        name_length = struct.unpack(">H", blob[5:7])[0]
        header_end = 7 + name_length
        if header_end + 12 + 16 > len(blob):
            raise VaultIntegrityError("sealed blob header is truncated")
        encoded_name = blob[7:header_end]
        if encoded_name != name.encode("utf-8"):
            raise VaultIntegrityError("sealed blob belongs to another object")
        nonce = blob[header_end:header_end + 12]
        ciphertext = blob[header_end + 12:]
        key = self._ensure_key()
        params = pkcs11.GCMParams(nonce=nonce, aad=self._aad(name), tag_bits=128)
        try:
            return key.decrypt(
                ciphertext, mechanism=Mechanism.AES_GCM,
                mechanism_param=params,
            )
        except Exception as error:
            raise VaultIntegrityError(
                f"sealed blob failed authentication: {error}"
            ) from error

    def describe(self) -> dict:
        return {
            "backend": "softhsm",
            "module": self.module_path,
            "token": self.token_label,
            "key_label": self.key_label,
            "algorithm": "AES-256-GCM",
            "extractable": False,
        }

    def close(self) -> None:
        if self._session is not None:
            try:
                self._session.close()
            finally:
                self._session = None
                self._key = None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, traceback):
        self.close()
        return False


class PlaintextVault:
    """Unencrypted vault for tests and local experiments.

    The header is unauthenticated. It only prevents accidental cross-use of
    a blob with the wrong object name.
    """

    backend = "none"

    def __init__(self, allow_plaintext: bool = False):
        if not allow_plaintext:
            raise VaultError(
                "plaintext vault requires --allow-plaintext-keys"
            )

    def seal(self, name: str, plaintext: bytes) -> bytes:
        encoded_name = name.encode("utf-8")
        return b"BTSP" + bytes((1,)) + struct.pack(">H", len(encoded_name)) + encoded_name + plaintext

    def unseal(self, name: str, blob: bytes) -> bytes:
        if len(blob) < 7 or blob[:4] != b"BTSP" or blob[4] != 1:
            raise VaultIntegrityError("invalid plaintext blob")
        name_length = struct.unpack(">H", blob[5:7])[0]
        header_end = 7 + name_length
        if blob[7:header_end] != name.encode("utf-8"):
            raise VaultIntegrityError("plaintext blob belongs to another object")
        return blob[header_end:]

    def describe(self) -> dict:
        return {
            "backend": "none",
            "algorithm": "none",
            "warning": "private keys are not encrypted",
        }

    def close(self) -> None:
        return None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, traceback):
        self.close()
        return False


def open_vault(backend: str, module_path: Optional[str] = None,
               token_label: Optional[str] = None,
               pin: Optional[str] = None,
               allow_plaintext: bool = False):
    """Construct a vault from a backend name."""
    if backend == "softhsm":
        return SoftHsmVault(module_path=module_path, token_label=token_label, pin=pin)
    if backend == "none":
        return PlaintextVault(allow_plaintext=allow_plaintext)
    raise VaultError(f"unknown vault backend {backend!r}")

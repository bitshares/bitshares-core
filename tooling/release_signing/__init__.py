"""Release signing package: SoftHSM vault, LMS, ML-DSA-87, dual records."""

from .dual import (
    DUAL_VERSION,
    LMS_PLACEHOLDER,
    MLDSA_PLACEHOLDER,
    PlaceholderRefused,
    SigningError,
    VerificationError,
    sign_artifact,
    verify_artifact,
)
from .lms import (
    LmsBusyError,
    LmsError,
    LmsExhaustedError,
    LmsSigner,
    LmsStateError,
)
from .mldsa import (
    LibOqsMlDsa87,
    MlDsaError,
    OpenSslMlDsa87,
    detect_backend,
)
from .vault import (
    PlaintextVault,
    SoftHsmVault,
    VaultError,
    VaultIntegrityError,
    find_pkcs11_module,
    open_vault,
    read_pin,
)

__all__ = [
    "DUAL_VERSION",
    "LMS_PLACEHOLDER",
    "MLDSA_PLACEHOLDER",
    "PlaceholderRefused",
    "SigningError",
    "VerificationError",
    "sign_artifact",
    "verify_artifact",
    "LmsBusyError",
    "LmsError",
    "LmsExhaustedError",
    "LmsSigner",
    "LmsStateError",
    "LibOqsMlDsa87",
    "MlDsaError",
    "OpenSslMlDsa87",
    "detect_backend",
    "PlaintextVault",
    "SoftHsmVault",
    "VaultError",
    "VaultIntegrityError",
    "find_pkcs11_module",
    "open_vault",
    "read_pin",
]

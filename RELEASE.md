# BitShares Core v2.0.0-PQ Release Notes

## ⚠️ CRITICAL: Post-Quantum Cryptography (PQC) Transition

**This release introduces mandatory post-quantum cryptography for all witnesses.**  
The classical secp256k1/ECDSA signature scheme is deprecated and will be sunset per BTS-PQ-1 specification.

---

## What Witnesses Must Do Before Upgrading

### 1. Generate PQ Signing Key (REQUIRED)

```bash
# Generate a PQ signing key using the PQ key generation tool
# (create-pq-key CLI flag not yet available; use the PQ keygen utility)

# Output example:
# PQ Public Key:  BTSMLD7K4J2X9V8N3M5Q7W6E4R5T7Y8U9I0O1P2A3S4D5F6G7H8J9K0L
# PQ Private Key: PQ-WIF:5K4J2X9V8N3M5Q7W6E4R5T7Y8U9I0O1P2A3S4D5F6G7H8J9K0L
```

### 2. Update `config.ini`

```ini
# REMOVE or comment out legacy witness-id:
# witness-id = "1.6.123"

# PQ signing key — set this to your generated PQ public key (BTSMLD...)
# Note: pq-signing-key config option is wired through the witness plugin;
# verify it is accepted by your build before upgrading.
pq-signing-key = BTSMLD7K4J2X9V8N3M5Q7W6E4R5T7Y8U9I0O1P2A3S4D5F6G7H8J9K0L
```

### 3. Register PQ Key On-Chain

```bash
./build/programs/cli_wallet/cli_wallet -u ws://localhost:8090

# In wallet:
>>> unlock "your-password"
>>> create_witness_pq "your-witness-account" "https://your-witness-url" "BTSMLD7K4J2X9V8N3M5Q7W6E4R5T7Y8U9I0O1P2A3S4D5F6G7H8J9K0L" true
```

### 4. Verify Binary Integrity (MANDATORY)
```bash
# Download release artifacts
VERSION="v2.0.0-PQ"
wget "https://github.com/bitshares/bitshares-core/releases/download/${VERSION}/witness_node"
wget "https://github.com/bitshares/bitshares-core/releases/download/${VERSION}/witness_node.sha256"

# Verify hash
sha256sum -c witness_node.sha256
# MUST output: witness_node: OK

# If FAILS — DO NOT RUN. Report in #bitshares-witnesses immediately.
```

See [Reproducible Builds Verification](docs/operations/reproducible-builds.md) for full verification including cosign signatures.

---

## PQC Transition Timeline (BTS-PQ-1 Spec)

| Phase | Date | Action |
|-------|------|--------|
| **Fork Activation** | Gate G1 (readiness-based) | Hard fork activates; PQ signatures required for new witnesses |
| **Migration Window** | 12+ months post-fork | Legacy witnesses can migrate via `create_witness_pq` |
| **Emergency Sunset** | Governance vote | Immediate legacy rejection if quantum threat detected |
| **Legacy Sunset** | 2030 (Gate G2: 90% migration) | Legacy-only transactions rejected |
| **Legacy Removal** | 2032-2035 | secp256k1 code removable from binaries |

**Current status**: Pre-fork. Witnesses should migrate NOW during the migration window.

---

## New PQ Operations (Witness-Relevant)

| Operation | Purpose | Witness Action |
|-----------|---------|----------------|
| `create_witness_pq` | Register PQ signing key | **REQUIRED** for all witnesses |
| `update_witness_pq` | Rotate PQ key | Use for key rotation |
| `account_migrate_pq` | Migrate account to PQ authority | Not witness-specific but relevant for users |

---

## P2P Network Changes

- **Bidirectional ML-KEM-1024 handshake** — Peers exchange KEM ciphertexts both directions
- **AES-256-GCM session keys** — Derived from hybrid ECDH + ML-KEM shared secrets via HKDF-SHA-384
- **Protocol version byte** — Message frames include version (1=legacy, 2=PQ)
- **Downgrade protection** — Planned via ML-DSA-87 transcript signatures (not yet enforced in this release)
- **Legacy peer compatibility** — Classical ECDH peers can still connect; PQ rekey only occurs between PQ-capable peers

No configuration changes needed for P2P — it's automatic.

---

## Governance Changes (Witnesses Vote On)

| Parameter | Description | Witness Responsibility |
|-----------|-------------|------------------------|
| `disabled_pq_schemes` | Bitmask of disabled PQ schemes | Vote to disable compromised schemes |
| `pq_emergency_sunset` | One-way emergency latch | Vote ONLY if quantum threat confirmed |
| `pq_authority_deadline` | Legacy authority sunset timestamp | Vote to extend (never shorten) |
| `pq_migration_percent` | Gate G2 migration threshold | Monitor; 90% triggers legacy sunset |

**Floor checks enforced** — Cannot disable all PQ schemes, cannot strand funds, cannot re-enable ECDSA after sunset.

---

## Reproducible Build Verification

This release uses **Gitian-equivalent reproducible builds** (3 independent builders):

| Builder | Type |
|---------|------|
| GitHub Actions Runner 1 | Ubuntu 24.04 |
| GitHub Actions Runner 2 | Ubuntu 24.04 |
| Self-Hosted (bitshares-infra) | Dedicated hardware |

**All three must produce bit-identical SHA256 hashes.**

### Verified Hashes (This Release)

| Binary | SHA256 |
|--------|--------|
| witness_node | `REPLACE_WITH_ACTUAL_HASH_AT_RELEASE` |
| cli_wallet | `REPLACE_WITH_ACTUAL_HASH_AT_RELEASE` |

### Verification Commands
```bash
# Quick hash verification
wget "https://github.com/bitshares/bitshares-core/releases/download/v2.0.0-PQ/witness_node"
wget "https://github.com/bitshares/bitshares-core/releases/download/v2.0.0-PQ/witness_node.sha256"
sha256sum -c witness_node.sha256
# Output: witness_node: OK

# Cosign signature verification (future — pipeline not yet available)
# wget "https://github.com/bitshares/bitshares-core/releases/download/v2.0.0-PQ/verified-hashes.txt"
# wget "https://github.com/bitshares/bitshares-core/releases/download/v2.0.0-PQ/verified-hashes.txt.sig"
# wget "https://github.com/bitshares/bitshares-core/releases/download/v2.0.0-PQ/verified-hashes.txt.crt"
# cosign verify-blob --signature verified-hashes.txt.sig --certificate verified-hashes.txt.crt verified-hashes.txt
# sha256sum -c verified-hashes.txt
```

See [docs/operations/reproducible-builds.md](docs/operations/reproducible-builds.md) for full details.

---

## Breaking Changes

| Change | Impact | Migration |
|--------|--------|-----------|
| `witness-id` removed from config | Legacy ECDSA witness ID no longer used | Use `pq-signing-key` instead |
| Legacy block signatures rejected | Post-fork: blocks from PQ-registered witnesses must have PQ signatures | Register PQ key before fork |
| Legacy transaction signatures rejected | Post-sunset: transactions with only secp256k1 signatures rejected | Users must add PQ signatures |
| `create_witness` / `update_witness` deprecated | Replaced by `create_witness_pq` / `update_witness_pq` | Use PQ variants |

---

## New RPC Methods (Witness-Relevant)

| Method | Description |
|--------|-------------|
| `verify_account_authority_pq` | Verify account authority with PQ keys |
| `get_required_signatures_pq` | Get required PQ signatures for transaction |
| `get_potential_signatures_pq` | Get potential PQ signers |
| `get_pq_migration_stats` | Get network PQ migration statistics |

---

## Wallet V2 (For Witness Operators Using CLI Wallet)

- **Argon2id KDF** (replaces SHA-512)
- **AES-256-GCM sealed box** (replaces AES-CBC)
- **Zeroization on lock** — All keys (classical + PQ + PQ memo) wiped from memory
- **PQ memo key import/export** — `import_pq_memo_key`, `export_pq_memo_key`

---

## Migration Checklist for Witnesses

| Step | Command | Done |
|------|---------|------|
| 1. Verify binary | `sha256sum -c witness_node.sha256` | ☐ |
| 2. Generate PQ key | `witness_node --create-pq-key` | ☐ |
| 3. Update config.ini | Add `pq-signing-key` | ☐ |
| 4. Register on-chain | `create_witness_pq "account" "url" "BTSMLD..." true` | ☐ |
| 5. Restart node | `systemctl restart bitshares-witness` | ☐ |
| 6. Verify block production | Check logs for PQ signatures | ☐ |
| 7. Monitor migration stats | `get_pq_migration_stats` | ☐ |

---

## Support & Resources

| Resource | Link |
|----------|------|
| Witness Chat | #bitshares-witnesses (Discord/Matrix) |
| PQC Spec | `BitShares_PQC_Build_Specification.md` |
| BTS-PQ-1 Spec | `docs/BTS-PQ-1-Base-Specification.md` |
| Reproducible Builds | `docs/operations/reproducible-builds.md` |
| Witness Guide | `docs/witness-guide.md` |
| Issues | https://github.com/bitshares/bitshares-core/issues |
| Security | security@bitshares.org |

---

## Verification Artifacts (Attached to This Release)

- `witness_node` — Main witness binary
- `witness_node.sha256` — SHA256 hash
- `cli_wallet` — CLI wallet binary
- `cli_wallet.sha256` — SHA256 hash
- `verified-hashes.txt` — Cosign-signed hash manifest (future — pipeline not yet available)
- `verified-hashes.txt.sig` — Cosign signature (future — pipeline not yet available)
- `verified-hashes.txt.crt` — Cosign certificate (future — pipeline not yet available)
- `sbom.cdx.json` — CycloneDX SBOM
- `release_signatures/` — Dual LMS + ML-DSA signatures (future — not yet available)

---

**Release Manager**: BitShares Core Team  
**PQC Specification**: BTS-PQ-1 Base Specification v2.0  
**Hard Fork**: Gate G1 (readiness-based activation)
# AGENTS.md

Guidance for AI coding agents working in this repository (bitshares-core).

## Language and authorship
- All commits, code comments and Markdown files are written in **English**.
- Commits are authored by the repository owner (pi314x). Do not add AI tools as authors or
  co-authors.

## Build
- CMake project; out-of-source build: `mkdir build && cd build && cmake .. && make -j$(nproc)`.
- Tests are Boost.Test based and live under `tests/`.

## Ongoing work: post-quantum migration
- Plan: `POST_QUANTUM_MIGRATION.md` in bitshares-core; fc-specific notes in `POST_QUANTUM.md`
  in bitshares-fc.
- Follow NIST standards only: FIPS 203 (ML-KEM), FIPS 204 (ML-DSA), FIPS 205 (SLH-DSA),
  FIPS 206 (FN-DSA, once final), SP 800-227 (hybrid KEM), and the NIST IR 8547 timeline.
- Consensus rules: every protocol change must sit behind a hardfork time
  (`libraries/chain/hardfork.d/`) and must not change how historical blocks validate.
- Consensus-critical PQ verification must use the pinned, vendored implementation, never
  whatever system library version happens to be installed.

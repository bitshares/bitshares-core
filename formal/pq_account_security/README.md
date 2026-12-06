# Formal model of the PQ-D account-security state machine

BSIP PQ-D section 10 requires the state machine of sections 2–8 (co-signed owner change,
recovery, contest, guardians, spent recovery keys, sentinels, vault accounts) to be specified
and model-checked before HF-PQ1b is scheduled.

`model_check.py` is an explicit-state model checker (breadth-first search over all reachable
states) written in plain Python 3, with the model and the properties in the same file:

    python3 -I formal/pq_account_security/model_check.py

It runs in a few seconds and exits with 0 if every property holds.

`PQAccountSecurity.tla` is the same model as a TLA+ specification, checked with TLC:

    formal/pq_account_security/tlc_check.sh /path/to/tla2tools.jar

The script checks every configuration of the Python model with TLC (TLA+ tools v1.8.0, Java
11 or later) and requires TLC to find exactly as many distinct states as the Python model,
which cross-checks the two implementations against each other. CI runs both on every push
(`.github/workflows/formal-model.yml`, with the TLA+ tools pinned by SHA-256).

The TLA+ state is one record (`st`) and the successor relation is the set-valued operator
`Succ`. P1 is an invariant, P3 an action property, and P2, which says that a good state is
*reachable* (a branching-time property that temporal logic in TLC cannot state directly), is
an invariant that runs a bounded breadth-first search over `Succ` from every frozen state,
exactly as the Python model does. Each property was confirmed to be non-vacuous by mutation:
without vigilance P1 fails, with confirmed freezes that cannot be lifted P2 fails, and with
changes that execute while the account is frozen P3 fails.

## Model

One account. Every factor (owner, active, recovery key, sentinel, guardian set) has a set of
holders: the legitimate holder `L` holds all of them, an attacker `A` holds copies of the
stolen factors. Delays are abstract ticks (owner change 3, co-signed owner change 1, active
change and vault operation 1, recovery 2, sentinel freeze 1, two freezes per sentinel). The
transition rules follow `libraries/chain/db_pq.cpp` and `libraries/chain/pq_evaluator.cpp`.

Assumptions:
- **Vigilance:** time does not pass while `L` could still stop one of the attacker's pending
  changes or contest the attacker's recovery. A delay protects only someone who reacts
  within it.
- **Sensible holder:** `L` never accepts the attacker's recovery and never co-signs the
  attacker's owner change. All other moves of `L`, harmful to itself or not, are explored.

## Properties

For no stolen factor and for each single stolen factor, with and without guardians:

- **P1:** the attacker never executes an authority change and never moves vault funds.
- **P2:** from every reachable frozen state, `L` alone (the attacker idle) reaches an unfrozen
  state in which the attacker gained nothing.
- **P3:** no pending change executes while the account is frozen.

Non-vacuity: with two stolen factors (owner and recovery key) the attacker can take the
account over, as expected.

## Status and limits

- The model is abstract: one account, no fees, no multi-signature authorities, no proposals,
  a bounded number of pending changes (one per kind and author, at most one owner change per
  account as in PQ-C section 3), and sentinel freeze limits without the 30-day window.
- P2 is checked within a bound of 12 steps of `L`; the Python and TLA+ models share the bound.
- Model traces are replayed on the chain: `model_check.py --export-traces` writes 96 random
  walks (8 per configuration, 14 steps, fixed seed) to `tests/tests/pq_model_traces.hxx`, and
  `chain_test/pq_model_trace_tests` performs each move as an operation, lets time pass for
  each tick (only as far as the model's remaining delays allow), and compares owner, active,
  recovery key, pending changes, recovery, freeze, executed changes and vault transfers with
  the model after every step. `--check-traces` (run by CI) fails if the header is out of date.
  The replay found one difference, now fixed in both models: they allowed a pending owner
  change per author, the chain allows one per account (PQ-C section 3).

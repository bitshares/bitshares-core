# Formal model of the PQ-D account-security state machine

BSIP PQ-D section 10 requires the state machine of sections 2–8 (co-signed owner change,
recovery, contest, guardians, spent recovery keys, sentinels, vault accounts) to be specified
and model-checked before HF-PQ1b is scheduled.

`model_check.py` is an explicit-state model checker (breadth-first search over all reachable
states) written in plain Python 3, with the model and the properties in the same file:

    python3 -I formal/pq_account_security/model_check.py

It runs in a few seconds and exits with 0 if every property holds. CI runs it on every push
(`.github/workflows/formal-model.yml`).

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
  a bounded number of pending changes (one per kind and author), and sentinel freeze limits
  without the 30-day window.
- A TLA+ version (checked with TLC) is still to be written; the TLA+ tools could not be
  downloaded in the environment where this model was written.
- Model traces are not yet replayed as unit tests; the chain tests in
  `tests/tests/pq_recovery_tests.cpp` and `tests/tests/pq_account_security_tests.cpp` cover
  the same scenarios by hand.

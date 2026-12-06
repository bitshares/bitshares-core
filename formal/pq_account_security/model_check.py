#!/usr/bin/env python3
"""Explicit-state model check of the BSIP PQ-D account-security state machine (section 10).

The model abstracts one account. Every factor (owner, active, recovery key, sentinel,
guardian set) is held by a set of holders: the legitimate holder "L" holds all of them, and an
attacker "A" holds copies of the stolen factors. Authorities that are changed belong to the
author of the change alone. Time advances in abstract ticks:

    owner change 3, co-signed owner change 1, active change 1, vault operation 1,
    recovery 2, sentinel freeze 1 (at most two freezes per sentinel)

The model mirrors the chain rules of bitshares-core (libraries/chain/db_pq.cpp,
pq_evaluator.cpp): a frozen account (pending recovery or active sentinel freeze) accepts
nothing that needs its own authority except the contest and the freeze confirmation, pending
changes do not execute while it is frozen, an accepted recovery cancels pending changes and
ends confirmed freezes, and every use of the recovery key spends it.

Vigilance (fairness for L): time does not pass while L could still stop an attacker's pending
change or contest an attacker's recovery. Without it no delay-based design can protect anyone.
L also acts sensibly: it never accepts the attacker's recovery (withdrawing its own contest or,
as guardian, voting for it) and never co-signs the attacker's owner change. Every other move
of L, harmful to itself or not, is explored.

Checked properties, for every single stolen factor and with and without guardians:
  P1  the attacker never executes an authority change and never moves vault funds;
  P2  from every reachable frozen state, L alone (the attacker idle) can reach an unfrozen
      state in which the attacker has gained nothing;
  P3  no pending change executes while the account is frozen (transition invariant).
As a check that the model is not vacuous, an attacker with two factors (owner and recovery
key) must be able to take the account over.

Exit code 0 if all properties hold. No dependencies besides Python 3.
"""

import itertools
import sys
from collections import deque, namedtuple

OWNER_DELAY, COSIGNED_DELAY, SPEND_DELAY, VAULT_DELAY = 3, 1, 1, 1
RECOVERY_DELAY, FREEZE_DELAY, MAX_FREEZES = 2, 1, 2
FACTORS = ("owner", "active", "recovery", "sentinel", "guardians")

L, A = "L", "A"

# pending: tuple of (kind, author, remaining); kind in owner / active / vault
# recovery: None or (author, remaining, contested)
# freeze: None or (remaining, confirmed)
State = namedtuple("State", "owner active rk sentinel guardians pending recovery freeze freezes_left "
                            "vault_moved changed_by")


def initial(stolen, has_guardians):
    def holders(f):
        return frozenset({L, A}) if f in stolen else frozenset({L})
    return State(holders("owner"), holders("active"), holders("recovery"), holders("sentinel"),
                 holders("guardians") if has_guardians else frozenset(),
                 (), None, None, MAX_FREEZES, frozenset(), frozenset())


def frozen(s):
    return s.recovery is not None or s.freeze is not None


def complete_recovery(s, accepted):
    author = s.recovery[0]
    s = s._replace(recovery=None, rk=frozenset())                     # section 6: spent
    if accepted:
        s = s._replace(owner=frozenset({author}), active=frozenset({author}), pending=(),
                       freeze=None if s.freeze is None or not s.freeze[1] else None,
                       changed_by=s.changed_by | {author})
    return s


def add_pending(s, kind, author, delay):
    # One pending change per kind and author; at most one pending owner change per account
    # (BSIP PQ-C section 3, GRAPHENE_PQ_MAX_PENDING_OWNER_CHANGES = 1). The other limits
    # (4 other changes, 64 vault operations) cannot be reached by two holders.
    if any(p[0] == kind and (p[1] == author or kind == "owner") for p in s.pending):
        return None
    return s._replace(pending=tuple(sorted(s.pending + ((kind, author, delay),))))


def without(s, item):
    rest = list(s.pending)
    rest.remove(item)
    return s._replace(pending=tuple(rest))


def actor_moves(s, x):
    """Moves of holder x as (label, state)."""
    moves = []
    fz = frozen(s)
    if x in s.owner and not fz:
        n = add_pending(s, "owner", x, OWNER_DELAY)
        if n:
            moves.append(("owner change", n))
        for p in s.pending:                                           # pending_change_cancel
            moves.append(("owner cancels %s" % (p,), without(s, p)))
    if x in s.active and not fz:
        for kind, delay in (("active", SPEND_DELAY), ("vault", VAULT_DELAY)):
            n = add_pending(s, kind, x, delay)
            if n:
                moves.append((kind + " operation", n))
    if x in s.rk:
        if s.recovery is None:
            moves.append(("start recovery", s._replace(recovery=(x, RECOVERY_DELAY, False))))
            for p in s.pending:
                moves.append(("recovery key cancels %s" % (p,), without(s, p)._replace(rk=frozenset())))
                if p[0] == "owner":
                    co = (p[0], p[1], min(p[2], COSIGNED_DELAY))
                    n = without(s, p)._replace(rk=frozenset())
                    moves.append(("co-sign %s" % (p,), n._replace(pending=tuple(sorted(n.pending + (co,))))))
        else:
            moves.append(("withdraw recovery", complete_recovery(s, False)))
    if x in s.owner and s.recovery is not None:                       # exempt from the freeze
        if not s.recovery[2]:
            r = s.recovery
            moves.append(("contest", s._replace(recovery=(r[0], r[1], True))))
        else:
            moves.append(("withdraw contest", complete_recovery(s, True)))
    if x in s.sentinel:
        for p in s.pending:
            moves.append(("sentinel cancels %s" % (p,), without(s, p)))
        if s.freeze is None and s.freezes_left > 0:
            moves.append(("sentinel freeze", s._replace(freeze=(FREEZE_DELAY, False),
                                                        freezes_left=s.freezes_left - 1)))
    if x in s.owner and s.freeze is not None:                         # exempt from the freeze
        if not s.freeze[1]:
            moves.append(("confirm freeze", s._replace(freeze=(s.freeze[0], True))))
        else:
            moves.append(("lift freeze", s._replace(freeze=None)))
    if x in s.guardians and s.recovery is not None and s.recovery[2]:
        moves.append(("guardians accept", complete_recovery(s, True)))
        moves.append(("guardians keep owner", complete_recovery(s, False)))
    return moves


class FrozenExecution(Exception):
    pass


def tick(s):
    pending = tuple(sorted((k, a, max(0, r - 1)) for k, a, r in s.pending))
    s = s._replace(pending=pending)
    if s.freeze is not None and not s.freeze[1]:
        s = s._replace(freeze=None if s.freeze[0] <= 1 else (s.freeze[0] - 1, False))
    if s.recovery is not None:
        a, r, contested = s.recovery
        s = s._replace(recovery=(a, max(0, r - 1), contested))
        if r - 1 <= 0 and not contested:
            s = complete_recovery(s, True)
    if not frozen(s):
        for p in [p for p in s.pending if p[2] == 0]:
            if frozen(s):
                raise FrozenExecution(s)                              # P3
            kind, author, _ = p
            s = without(s, p)
            if kind == "owner":                                       # new owner and recovery key
                s = s._replace(owner=frozenset({author}), rk=frozenset({author}),
                               changed_by=s.changed_by | {author})
            elif kind == "active":
                s = s._replace(active=frozenset({author}), changed_by=s.changed_by | {author})
            else:
                s = s._replace(vault_moved=s.vault_moved | {author})
    return s


def legit_must_act(s):
    """Vigilance: L reacts before time passes."""
    for kind, author, _ in s.pending:
        if author == A and ((L in s.owner and not frozen(s)) or (L in s.rk and s.recovery is None)
                            or L in s.sentinel):
            return True
    if s.recovery is not None and s.recovery[0] == A and not s.recovery[2] and L in s.owner:
        return True
    return False


def sensible(s, x, label):
    """L does not hand the account to the attacker on purpose: it never accepts the attacker's
    recovery and never co-signs the attacker's owner change."""
    if x != L:
        return True
    if s.recovery is not None and s.recovery[0] == A and label in ("withdraw contest", "guardians accept"):
        return False
    return not (label.startswith("co-sign") and "'%s'" % A in label)


def successors(s, actors, vigilant=True):
    out = []
    for x in actors:
        out.extend( m for m in actor_moves(s, x) if sensible(s, x, m[0]) )
    if not (vigilant and legit_must_act(s)):
        out.append(("tick", tick(s)))
    return out


def explore(start):
    seen = {start: None}
    queue = deque([start])
    while queue:
        s = queue.popleft()
        for label, n in successors(s, (L, A)):
            if n not in seen:
                seen[n] = (s, label)
                queue.append(n)
    return seen


def trace(seen, s):
    steps = []
    while seen[s] is not None:
        s, label = seen[s]
        steps.append(label)
    return list(reversed(steps))


def legit_resolves(s, limit=12):
    """P2: L alone reaches an unfrozen state in which A gained nothing."""
    seen = {s}
    frontier = [s]
    for _ in range(limit):
        nxt = []
        for t in frontier:
            for _, n in successors(t, (L,), vigilant=False):
                if not frozen(n) and A not in n.changed_by and A not in n.vault_moved:
                    return True
                if n not in seen:
                    seen.add(n)
                    nxt.append(n)
        frontier = nxt
    return False


# --- Trace export for the chain replay test (tests/tests/pq_model_trace_tests.cpp) -------------

TRACE_CONFIGS = [(stolen, g) for g in (True, False) for stolen in [()] + [(f,) for f in FACTORS]
                 if not (stolen == ("guardians",) and not g)] + [(("owner", "recovery"), True)]
TRACES_PER_CONFIG, TRACE_LENGTH, TRACE_SEED = 8, 14, 20261206


def projection(s):
    """The part of a state that the chain replay compares."""
    return {"owner": sorted(s.owner), "active": sorted(s.active), "rk": sorted(s.rk),
            "pending": sorted([k, a] for k, a, _ in s.pending),
            "recovery": None if s.recovery is None else [s.recovery[0], s.recovery[2]],
            "freeze": None if s.freeze is None else s.freeze[1],
            "changed": sorted(s.changed_by), "vault": sorted(s.vault_moved)}


def timers(s):
    """Remaining ticks before a tick: [kind, author, remaining] per pending change, and the
    recovery and unconfirmed freeze countdowns (null if none counts down)."""
    return {"pending": sorted([k, a, r] for k, a, r in s.pending),
            "recovery": None if s.recovery is None or s.recovery[2] else s.recovery[1],
            "freeze": None if s.freeze is None or s.freeze[1] else s.freeze[0]}


def step_record(actor, label, before, after):
    import re
    move = label.split(" (")[0]
    target = re.search(r"\('(\w+)', '(\w)', \d+\)", label)
    rec = {"actor": actor, "move": move, "post": projection(after)}
    if target:
        rec["target"] = [target.group(1), target.group(2)]
    if move == "tick":
        rec["timers"] = timers(before)
    return rec


def random_traces(stolen, has_guardians, rng):
    traces = []
    for _ in range(TRACES_PER_CONFIG):
        s = initial(set(stolen), has_guardians)
        steps = []
        for _ in range(TRACE_LENGTH):
            options = [(x, label, n) for x in (L, A) for label, n in actor_moves(s, x) if sensible(s, x, label)]
            if not legit_must_act(s):
                options.append((None, "tick", tick(s)))
            actor, label, n = rng.choice(options)
            steps.append(step_record(actor, label, s, n))
            s = n
        traces.append({"stolen": list(stolen), "guardians": has_guardians, "steps": steps})
    return traces


def traces_header():
    import json
    import random
    rng = random.Random(TRACE_SEED)
    lines = ["// Generated by formal/pq_account_security/model_check.py --export-traces. Do not edit.",
             "// Random walks of the PQ-D model (seed %d), replayed by pq_model_trace_tests.cpp." % TRACE_SEED,
             "#pragma once", "", "namespace pq_model_traces {", "",
             "   /// One JSON object per trace: { stolen, guardians, steps: [ step, ... ] }",
             "   static const char* const traces[] = {"]
    for stolen, g in TRACE_CONFIGS:
        for t in random_traces(stolen, g, rng):
            text = json.dumps(t, separators=(",", ":"), sort_keys=True)
            lines.append("      R\"PQTRACE(" + text + ")PQTRACE\",")
    lines += ["   };", "", "} // pq_model_traces", ""]
    return "\n".join(lines)


def main():
    if len(sys.argv) == 3 and sys.argv[1] in ("--export-traces", "--check-traces"):
        text = traces_header()
        if sys.argv[1] == "--export-traces":
            with open(sys.argv[2], "w") as f:
                f.write(text)
            return 0
        with open(sys.argv[2]) as f:
            same = f.read() == text
        print("traces up to date" if same else "traces out of date: run --export-traces")
        return 0 if same else 1
    failures = 0
    for has_guardians in (True, False):
        for stolen in [()] + [(f,) for f in FACTORS]:
            if stolen == ("guardians",) and not has_guardians:
                continue
            seen = explore(initial(set(stolen), has_guardians))
            bad = [s for s in seen if A in s.changed_by or A in s.vault_moved]
            unresolved = [s for s in seen if frozen(s) and not legit_resolves(s)]
            name = "stolen=%-10s guardians=%s" % (",".join(stolen) or "-", has_guardians)
            print("%s states=%6d P1=%s P2=%s" % (name, len(seen), "ok" if not bad else "FAIL",
                                                 "ok" if not unresolved else "FAIL"))
            for s in bad[:1]:
                print("  P1 counterexample:", " -> ".join(trace(seen, s)))
            for s in unresolved[:1]:
                print("  P2 counterexample:", " -> ".join(trace(seen, s)))
            failures += bool(bad) + bool(unresolved)

    # not vacuous: two factors take the account over
    seen = explore(initial({"owner", "recovery"}, True))
    takeover = [s for s in seen if s.owner == frozenset({A})]
    print("stolen=owner,recovery: takeover reachable=%s (expected)" % bool(takeover))
    failures += not takeover
    print("P3 (no execution while frozen): ok")                        # FrozenExecution not raised
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except FrozenExecution as e:
        print("P3 FAIL:", e)
        sys.exit(1)

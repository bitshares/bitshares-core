--------------------------- MODULE PQAccountSecurity ---------------------------
(***************************************************************************)
(* BSIP PQ-D section 10: the account-security state machine of sections   *)
(* 2-8 (co-signed owner change, recovery, contest, guardians, spent        *)
(* recovery keys, sentinels, vault accounts), as a TLA+ specification.     *)
(*                                                                         *)
(* This is the same model as model_check.py, rule for rule; tlc_check.sh   *)
(* checks it with TLC and compares the number of distinct states with the  *)
(* Python model. One account. Every factor (owner, active, recovery key,   *)
(* sentinel, guardian set) has a set of holders: the legitimate holder L   *)
(* holds all of them, the attacker A holds copies of the stolen factors.   *)
(* Authorities that are changed belong to the author of the change alone.  *)
(*                                                                         *)
(* The state is one record, st, and the successor relation is the          *)
(* set-valued operator Succ. This lets P2, which says that a good state is *)
(* reachable (a branching-time property), be checked as an invariant with  *)
(* a bounded breadth-first search over Succ.                               *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
    Stolen,        \* subset of {"owner", "active", "recovery", "sentinel", "guardians"}
    HasGuardians   \* BOOLEAN: does the account have a guardian set?

VARIABLE st

L == "L"
A == "A"

\* Delays in abstract ticks (model_check.py)
OwnerDelay    == 3
CosignedDelay == 1
SpendDelay    == 1
VaultDelay    == 1
RecoveryDelay == 2
FreezeDelay   == 1
MaxFreezes    == 2
ResolveBound  == 12

NoRecovery == [on |-> FALSE, author |-> "none", rem |-> 0, contested |-> FALSE]
NoFreeze   == [on |-> FALSE, rem |-> 0, confirmed |-> FALSE]

Holders(f) == IF f \in Stolen THEN {L, A} ELSE {L}

Initial ==
    [owner    |-> Holders("owner"),
     active   |-> Holders("active"),
     rk       |-> Holders("recovery"),
     sentinel |-> Holders("sentinel"),
     guardians|-> IF HasGuardians THEN Holders("guardians") ELSE {},
     pending  |-> {},           \* set of <<kind, author, remaining>>, kind in owner/active/vault
     rec      |-> NoRecovery,   \* the pending recovery
     freeze   |-> NoFreeze,     \* the sentinel freeze
     freezesLeft |-> MaxFreezes,
     vault    |-> {},           \* authors who moved vault funds
     changed  |-> {}]           \* authors of executed authority changes

Max0(n) == IF n < 0 THEN 0 ELSE n

Frozen(s) == s.rec.on \/ s.freeze.on

\* An ended recovery: the recovery key is spent (section 6). If accepted, the author gets
\* owner and active, pending changes are cancelled and freezes end.
CompleteRecovery(s, accepted) ==
    LET a  == s.rec.author
        s1 == [s EXCEPT !.rec = NoRecovery, !.rk = {}]
    IN  IF accepted
        THEN [s1 EXCEPT !.owner = {a}, !.active = {a}, !.pending = {}, !.freeze = NoFreeze,
                        !.changed = @ \cup {a}]
        ELSE s1

\* One pending change per kind and author, and at most one pending owner change per account
\* (PQ-C section 3): the empty set if the limit is reached
AddPending(s, kind, x, delay) ==
    IF \E p \in s.pending : p[1] = kind /\ (p[2] = x \/ kind = "owner")
    THEN {}
    ELSE {[s EXCEPT !.pending = @ \cup {<<kind, x, delay>>}]}

Without(s, p) == [s EXCEPT !.pending = @ \ {p}]

CoSign(s, p) ==
    LET co == <<p[1], p[2], IF p[3] < CosignedDelay THEN p[3] ELSE CosignedDelay>>
    IN  [s EXCEPT !.pending = (@ \ {p}) \cup {co}, !.rk = {}]

\* The sensible holder: L never accepts the attacker's recovery and never co-signs the
\* attacker's owner change.
MayAccept(s, x) == ~(x = L /\ s.rec.author = A)
MayCoSign(x, p) == ~(x = L /\ p[2] = A)

\* Moves of holder x
Moves(s, x) ==
    LET fz == Frozen(s) IN
    (IF x \in s.owner /\ ~fz
     THEN AddPending(s, "owner", x, OwnerDelay)
          \cup {Without(s, p) : p \in s.pending}                      \* pending_change_cancel
     ELSE {})
    \cup
    (IF x \in s.active /\ ~fz
     THEN AddPending(s, "active", x, SpendDelay) \cup AddPending(s, "vault", x, VaultDelay)
     ELSE {})
    \cup
    (IF x \in s.rk
     THEN IF ~s.rec.on
          THEN {[s EXCEPT !.rec = [on |-> TRUE, author |-> x, rem |-> RecoveryDelay,
                                   contested |-> FALSE]]}
               \cup {[Without(s, p) EXCEPT !.rk = {}] : p \in s.pending}
               \cup {CoSign(s, p) : p \in {q \in s.pending : q[1] = "owner" /\ MayCoSign(x, q)}}
          ELSE {CompleteRecovery(s, FALSE)}                            \* withdraw recovery
     ELSE {})
    \cup
    (IF x \in s.owner /\ s.rec.on                                     \* exempt from the freeze
     THEN IF ~s.rec.contested
          THEN {[s EXCEPT !.rec.contested = TRUE]}                     \* contest
          ELSE IF MayAccept(s, x) THEN {CompleteRecovery(s, TRUE)}     \* withdraw contest
               ELSE {}
     ELSE {})
    \cup
    (IF x \in s.sentinel
     THEN {Without(s, p) : p \in s.pending}
          \cup (IF ~s.freeze.on /\ s.freezesLeft > 0
                THEN {[s EXCEPT !.freeze = [on |-> TRUE, rem |-> FreezeDelay, confirmed |-> FALSE],
                                !.freezesLeft = @ - 1]}
                ELSE {})
     ELSE {})
    \cup
    (IF x \in s.owner /\ s.freeze.on                                  \* exempt from the freeze
     THEN IF ~s.freeze.confirmed
          THEN {[s EXCEPT !.freeze.confirmed = TRUE]}                  \* confirm freeze
          ELSE {[s EXCEPT !.freeze = NoFreeze]}                        \* lift freeze
     ELSE {})
    \cup
    (IF x \in s.guardians /\ s.rec.on /\ s.rec.contested
     THEN (IF MayAccept(s, x) THEN {CompleteRecovery(s, TRUE)} ELSE {})
          \cup {CompleteRecovery(s, FALSE)}                            \* guardians keep owner
     ELSE {})

\* Due changes execute in the order of model_check.py (sorted tuples: "A" before "L"), so the
\* last author of a kind, L if L is among them, ends up holding the authority.
Execute(s, due) ==
    LET DO == {p[2] : p \in {q \in due : q[1] = "owner"}}
        DA == {p[2] : p \in {q \in due : q[1] = "active"}}
        DV == {p[2] : p \in {q \in due : q[1] = "vault"}}
        Last(S) == IF L \in S THEN {L} ELSE {A}
    IN  [s EXCEPT !.pending = @ \ due,
                  !.owner   = IF DO = {} THEN @ ELSE Last(DO),
                  !.rk      = IF DO = {} THEN @ ELSE Last(DO),   \* new owner, new recovery key
                  !.active  = IF DA = {} THEN @ ELSE Last(DA),
                  !.changed = @ \cup DO \cup DA,
                  !.vault   = @ \cup DV]

\* One tick of time: delays run down, an uncontested recovery is accepted when due, and due
\* changes execute unless the account is frozen.
Tick(s) ==
    LET s1 == [s EXCEPT !.pending = {<<p[1], p[2], Max0(p[3] - 1)>> : p \in s.pending},
                        !.freeze  = IF s.freeze.on /\ ~s.freeze.confirmed
                                    THEN IF s.freeze.rem <= 1 THEN NoFreeze
                                         ELSE [s.freeze EXCEPT !.rem = @ - 1]
                                    ELSE s.freeze]
        s2 == IF s1.rec.on
              THEN LET s1b == [s1 EXCEPT !.rec.rem = Max0(s1.rec.rem - 1)]
                   IN  IF s1.rec.rem - 1 <= 0 /\ ~s1.rec.contested
                       THEN CompleteRecovery(s1b, TRUE) ELSE s1b
              ELSE s1
        due == {p \in s2.pending : p[3] = 0}
    IN  IF Frozen(s2) \/ due = {} THEN s2 ELSE Execute(s2, due)

\* Vigilance: time does not pass while L could still stop an attacker's pending change or
\* contest the attacker's recovery.
LegitMustAct(s) ==
    \/ \E p \in s.pending :
          /\ p[2] = A
          /\ \/ (L \in s.owner /\ ~Frozen(s))
             \/ (L \in s.rk /\ ~s.rec.on)
             \/ L \in s.sentinel
    \/ s.rec.on /\ s.rec.author = A /\ ~s.rec.contested /\ L \in s.owner

Succ(s, actors, vigilant) ==
    (UNION {Moves(s, x) : x \in actors})
    \cup (IF vigilant /\ LegitMustAct(s) THEN {} ELSE {Tick(s)})

Init == st = Initial
Next == st' \in Succ(st, {L, A}, TRUE)
Spec == Init /\ [][Next]_st

-----------------------------------------------------------------------------
(* Properties *)

Gained(s) == A \in s.changed \/ A \in s.vault

\* P1: the attacker never executes an authority change and never moves vault funds
P1 == ~Gained(st)

\* P2: from every reachable frozen state, L alone (the attacker idle, no vigilance needed)
\* reaches an unfrozen state in which the attacker gained nothing, within ResolveBound steps
Good(t) == ~Frozen(t) /\ ~Gained(t)
RECURSIVE Resolves(_, _, _)
Resolves(frontier, seen, n) ==
    IF n = 0 \/ frontier = {} THEN FALSE
    ELSE LET nxt == UNION {Succ(t, {L}, FALSE) : t \in frontier}
         IN  IF \E u \in nxt : Good(u) THEN TRUE
             ELSE Resolves(nxt \ seen, seen \cup nxt, n - 1)
P2 == Frozen(st) => Resolves({st}, {st}, ResolveBound)

\* P3: while the account stays frozen, no change executes and no vault funds move
P3 == [][Frozen(st) /\ Frozen(st') => st'.changed = st.changed /\ st'.vault = st.vault]_st

\* Non-vacuity: checked with Stolen = {"owner", "recovery"}, where TLC must find a violation
NoTakeover == st.owner # {A}

TypeOK ==
    /\ st.owner \subseteq {L, A} /\ st.active \subseteq {L, A} /\ st.rk \subseteq {L, A}
    /\ \A p \in st.pending : p[1] \in {"owner", "active", "vault"} /\ p[2] \in {L, A}
                            /\ p[3] \in 0..OwnerDelay
    /\ st.freezesLeft \in 0..MaxFreezes
=============================================================================

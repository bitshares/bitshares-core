#!/usr/bin/env bash
# Checks PQAccountSecurity.tla with TLC for every configuration that model_check.py checks,
# and compares TLC's number of distinct states with the Python model's.
#
# Usage: tlc_check.sh /path/to/tla2tools.jar
# Exit code 0 if P1, P2, P3, TypeOK and deadlock freedom hold everywhere, the state counts
# agree, and the non-vacuity configuration violates NoTakeover.
set -euo pipefail

jar="${1:?usage: tlc_check.sh /path/to/tla2tools.jar}"
here="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cp "$here/PQAccountSecurity.tla" "$work/"

python_out="$(python3 -I "$here/model_check.py")"
failures=0

tlc() {   # tlc <name> <cfg text>; prints TLC's output
   printf '%s\n' "$2" > "$work/$1.cfg"
   ( cd "$work" && java -XX:+UseParallelGC -cp "$jar" tlc2.TLC -workers auto \
        -metadir "$work/states-$1" -config "$1.cfg" PQAccountSecurity.tla 2>&1 ) || true
}

for guardians in TRUE FALSE; do
   for stolen in - owner active recovery sentinel guardians; do
      [[ "$stolen" == guardians && "$guardians" == FALSE ]] && continue
      if [[ "$stolen" == - ]]; then set_text="{}"; else set_text="{\"$stolen\"}"; fi
      name="stolen_${stolen/-/none}_g${guardians}"
      out="$(tlc "$name" "SPECIFICATION Spec
CONSTANTS Stolen = $set_text
          HasGuardians = $guardians
INVARIANTS TypeOK P1 P2
PROPERTIES P3")"
      states="$(sed -n 's/.* \([0-9]*\) distinct states found.*/\1/p' <<< "$out" | tail -1)"
      py_guardians=$([[ "$guardians" == TRUE ]] && echo True || echo False)
      expected="$(awk -v s="stolen=$stolen" -v g="guardians=$py_guardians" \
                   '$1 == s && $2 == g { sub("states=", "", $3); if ($3 == "") print $4; else print $3 }' \
                   <<< "$python_out")"
      if grep -q "No error has been found" <<< "$out" && [[ -n "$states" && "$states" == "$expected" ]]; then
         echo "stolen=$stolen guardians=$guardians: ok ($states states, Python $expected)"
      else
         echo "stolen=$stolen guardians=$guardians: FAIL (TLC $states states, Python $expected)"
         echo "$out" | tail -30
         failures=$((failures + 1))
      fi
   done
done

out="$(tlc nonvacuity "SPECIFICATION Spec
CONSTANTS Stolen = {\"owner\", \"recovery\"}
          HasGuardians = TRUE
INVARIANT NoTakeover")"
if grep -q "Invariant NoTakeover is violated" <<< "$out"; then
   echo "stolen=owner,recovery: takeover reachable (expected)"
else
   echo "stolen=owner,recovery: FAIL, no takeover found"
   echo "$out" | tail -30
   failures=$((failures + 1))
fi

exit $(( failures > 0 ))

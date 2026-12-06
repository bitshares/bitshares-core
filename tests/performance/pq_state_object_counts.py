#!/usr/bin/env python3
"""Estimate the number of live objects per type on a BitShares node (BSIP PQ-C-1 measurements).

Usage: pq_state_object_counts.py [api url [space.type ...]]   (default https://api.bts.mobi/ws)

Prints "space.type count" lines for the object types that the state hash covers, as input for
the performance test pq_state_hash_benchmark (environment variable PQ_STATE_COUNTS). Only
public chain data is queried (database_api get_objects).

Object ids are never reused, but have holes (removed objects; even 1.2.7 and 1.6.0 are absent
on mainnet). For each type, the last window of ids with live objects is found by an exponential
and a binary search, and the share of live ids below it is sampled in random windows (counted
exactly for small types). Types whose objects are removed are searched over the whole id range
and sampled more densely. The result is an estimate: sparse types have a sampling error of
roughly 1/sqrt(live objects seen).
"""
import json
import random
import sys
import time
import urllib.error
import urllib.request

URL = sys.argv[1] if len(sys.argv) > 1 else "https://api.bts.mobi/ws"
WINDOW = 1000         # ids per get_objects call
SAMPLES = {False: 20, True: 300}   # random windows per type (removable types are sparse)
random.seed(20261206)

# (space, type, removable): the types the state hash covers on mainnet (1.11, 2.7 and 2.9 are
# excluded; 1.23-1.25 do not exist before HF-PQ1)
TYPES = [
    (1, 2, False), (1, 3, False), (1, 4, True), (1, 5, False), (1, 6, False), (1, 7, True),
    (1, 8, True), (1, 9, False), (1, 10, True), (1, 12, True), (1, 13, True), (1, 14, False),
    (1, 15, True), (1, 16, True), (1, 17, True), (1, 18, True), (1, 19, True), (1, 20, True),
    (1, 21, True), (1, 22, True),
    (2, 0, False), (2, 1, False), (2, 3, False), (2, 4, False), (2, 5, False), (2, 6, False),
    (2, 8, False), (2, 10, True), (2, 11, False), (2, 12, False), (2, 13, False), (2, 14, True),
    (2, 15, False), (2, 16, False), (2, 17, True), (2, 18, True),
]


def call(method, params):
    """database_api call; retries transport errors (rate limits), raises on API errors."""
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "call",
                       "params": ["database", method, params]}).encode()
    req = urllib.request.Request(URL, body, {"Content-Type": "application/json"})
    for attempt in range(6):
        try:
            with urllib.request.urlopen(req, timeout=60) as r:
                reply = json.load(r)
        except (urllib.error.URLError, TimeoutError, ValueError):
            time.sleep(2 ** attempt)
            continue
        if "result" in reply:
            return reply["result"]
        raise RuntimeError(f"{method}: {reply.get('error')}")
    raise RuntimeError(f"{method}: no answer from {URL}")


def live(space, typ, start, n=WINDOW):
    ids = [f"{space}.{typ}.{i}" for i in range(start, start + n)]
    return sum(1 for o in call("get_objects", [ids, False]) if o is not None)


def limit_order_hint():
    """Limit order ids are very sparse (hundreds of millions of ids, few live orders), so the
    probes can miss every live window. The newest orders of a few large markets anchor the
    search instead."""
    core = "1.3.0"
    best = -1
    for quote in ("1.3.113", "1.3.121", "1.3.1325", "1.3.4157", "1.3.5286", "1.3.5542"):
        try:
            orders = call("get_limit_orders", [core, quote, 100])
        except RuntimeError:
            continue
        for o in orders:
            best = max(best, int(o["id"].split(".")[2]))
    return best


HINTS = {(1, 7): limit_order_hint}


def max_instance(space, typ, removable):
    """Highest id of the last window of ids with live objects, or -1 if none was found.
    Windows are probed at instances 2^(k/4) up to 2^32. For types whose objects are never
    removed the search stops 12 probes (a factor of 8) past the last live window; removable
    types can have long empty stretches and are probed over the whole range. The result is
    refined between the last live and the next empty probe."""
    last, nxt, misses, probed = -1, None, 0, set()
    hint = HINTS[(space, typ)]() if (space, typ) in HINTS else -1
    if hint >= 0:
        last = hint - hint % WINDOW
        probed.add(last)
    for k in range(0, 129):
        pos = int(2 ** (k / 4)) - 1
        if pos in probed:
            continue
        probed.add(pos)
        if live(space, typ, pos) > 0:
            if pos > last:
                last, nxt, misses = pos, None, 0
        elif pos > last:
            misses += 1
            nxt = pos if nxt is None else nxt
            if not removable and misses >= 12:
                break
    if last < 0:
        return -1
    lo, hi = last, nxt if nxt is not None else last + WINDOW
    while hi - lo > WINDOW:
        mid = (lo + hi) // 2
        if live(space, typ, mid) > 0:
            lo = mid
        else:
            hi = mid
    return lo + WINDOW - 1


def main():
    total = 0
    only = set(sys.argv[2:])   # optional: only these types, e.g. 1.7
    for space, typ, removable in TYPES:
        if only and f"{space}.{typ}" not in only:
            continue
        try:
            top = max_instance(space, typ, removable)
        except RuntimeError as e:
            if "has not been initialized" not in str(e):
                raise
            top = -1   # index not created by this node (e.g. 1.9 without its plugin)
        if top < 0:
            count = 0
        elif top < WINDOW * SAMPLES[removable]:
            count = sum(live(space, typ, s) for s in range(0, top + 1, WINDOW))
        else:
            starts = random.sample(range(0, top + 1 - WINDOW), SAMPLES[removable])
            share = sum(live(space, typ, s) for s in starts) / (len(starts) * WINDOW)
            count = round(share * (top + 1))
        total += count
        print(f"{space}.{typ} {count}", flush=True)
    print(f"# total {total}", file=sys.stderr)


if __name__ == "__main__":
    main()

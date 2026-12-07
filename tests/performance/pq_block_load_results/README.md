# Block size load test results

JSON reports of `performance_test -t pq_block_load_tests`
(`tests/performance/pq_block_load_test.cpp`). Plan §7.4 discusses the results.

Name a file after the machine and the month, and keep its `setup` block unchanged: CPU,
threads, build type, block interval and the network model (bandwidth, latency and hops of the
propagation estimate).

| File | Machine | Notes |
|---|---|---|
| `cloud-4vcpu-2026-12.json` | Shared 4-vCPU cloud VM, Xeon @ 2.3 GHz | First, indicative run. Not reference witness hardware. |

Run on the reference witness hardware with a Release build:

```
PQ_LOAD_REPORT=tests/performance/pq_block_load_results/<machine>-<yyyy-mm>.json \
  tests/performance_test -t pq_block_load_tests --log_level=message
```

The propagation figure is a model: per hop it adds the latency, the transfer time of the
block at the given bandwidth, and the measured time the receiving node needs (unpack,
pre-verification, `push_block`). Real networks add queueing and
variance. Use `PQ_LOAD_BANDWIDTH_MBIT`, `PQ_LOAD_LATENCY_MS` and `PQ_LOAD_HOPS` to model the
measured witness network.

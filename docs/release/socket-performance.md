# Native socket performance in Unreal Engine

How long does it take to send one sample, handle it in a second game-thread callback and get an echo back? This is a local round trip through two VaRest endpoints in the same UE 5.9 Development Editor process. It includes game ticks, scheduling, queuing, the loopback interface and both directions of the exchange.

## Measurements

VaRest 2.2.0 on Linux x86-64, AMD Ryzen 9 7950X3D, NullRHI, 19 December 2026. One 120.024 s run per protocol. Each client kept up to eight 1,024-byte payloads in flight. All 2,069,851 echoes matched their sender, sequence and contents.

| Mode | Clients | Echoes | Echoes/s | p50 | p95 | p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| TCP with Length32 | 32 | 1,839,301 | 15,324.4 | 16.7 ms | 17.1 ms | 17.7 ms |
| UDP unicast | 4 | 230,550 | 1,920.9 | 16.7 ms | 17.2 ms | 17.7 ms |

Each echo counts one payload out and one back. The two workloads have different client counts and fixed windows, so the rates cannot rank the transports or establish maximum bandwidth. On a network, UDP packets can arrive out of order or go missing. These timings do not predict Internet ping.

The TCP server drained all pending echoes, then disconnected all 32 peers at three boundaries. All **96 reconnects** succeeded. The rate includes the pauses. Per-message latency excludes time between waves. Percentiles use the upper edge of 0.1 ms buckets with an overflow bucket at ten seconds.

| Whole editor RSS in MiB | Start | Highest sample | End |
| --- | ---: | ---: | ---: |
| TCP | 1,712.96 | 1,730.23 | 1,730.23 |
| UDP | 1,730.23 | 1,741.61 | 1,741.61 |

RSS uses the process-wide physical memory counter sampled roughly once per second and at the endpoints. UDP ran second in the same process. These numbers include engine allocations and retained allocator pages. They cannot isolate per-socket memory or rule out long-term leaks.

## Repeat the test

Use the repository checkout with automation tests built and set the editor and project paths as described by [the runner](../../Tools/run_tests.sh). The benchmark is opt-in and runs separately from the correctness suite.

```sh
VAREST_EXTRA_ARGS="-VaRestSocketSeconds=120" Tools/run_tests.sh --no-build Bench.VaRest.Sockets
```

Search the editor log for `VaRestSocketLoad`. The duration applies to each transport, defaults to 30 seconds and accepts 4–3,600 seconds. Allow time for both phases and editor startup in `VAREST_TEST_TIMEOUT`. Compare runs with the same editor mode, frame cadence, client count, window and payload size. [Benchmark source](../../Source/VaRestSockets/Private/Tests/VaRestSocketLoadTest.cpp).

# VaRest 2.1.0 JSON benchmarks

**VaRest parsed four inventory responses 5.2–5.5× faster than Unreal Engine 5.9’s built-in UTF-8 reader** on one Linux desktop. For 35,074 items, parsing took 46.60 ms with VaRest and 253.22 ms with Unreal. The resulting VaRest tree held about 45% less memory in a separate test.

[Compare response sizes on the website](https://varest.ufna.dev/#performance) or [repeat the benchmark](#repeat-the-benchmark).

## Parse time

Each test starts with the same UTF-8 bytes in memory and builds a document tree. The Unreal column uses `FJsonSerializer` and `TJsonReaderFactory<UTF8CHAR>::CreateFromView`. The VaRest column uses `FVaRestJson::Parse`, including the copy it makes before parsing in place. Both timed scopes include destruction of the local result. Download time, HTTP processing, conversion to game structs and rendering are outside the measurement.

| Input bytes | Items | Unreal Engine | VaRest | UE time / VaRest time |
| ---: | ---: | ---: | ---: | ---: |
| 59,092 | 223 | 1.52 ms | 0.29 ms | 5.24× |
| 235,991 | 890 | 6.33 ms | 1.15 ms | 5.50× |
| 944,204 | 3,527 | 25.51 ms | 4.69 ms | 5.44× |
| 9,448,081 | 35,074 | 253.22 ms | 46.60 ms | 5.43× |

The [fixture generator](https://github.com/ufna/VaRest/blob/v2.1.0/Tools/gen_bench_json.py) uses seed `20261019`. Each item has numeric IDs, multilingual strings, nested fields and an array of tags. File names are approximate. The [website](https://varest.ufna.dev/#performance) rounds the actual byte sizes to decimal kB and MB.

## Retained memory

A separate run used Unreal’s Low Level Memory Tracker (`-llm`). It counted tagged allocations still live after parsing while the document was held. In this test the engine path first converts the bytes to `FString`. The temporary string has gone out of scope when the tracker reads the result. The VaRest tree retains its private input buffer. Peak usage and total process memory were outside the test.

| Input bytes | Unreal Engine via FString | VaRest Parse |
| ---: | ---: | ---: |
| 59,092 | 0.5 MiB | 0.3 MiB |
| 235,991 | 2.0 MiB | 1.2 MiB |
| 944,204 | 7.9 MiB | 4.4 MiB |
| 9,448,081 | 78.4 MiB | 43.0 MiB |

The tracker reported 8.0 MiB for an 8 MiB allocation and 6,400,000 bytes for 100,000 allocations of 64 bytes. Results are rounded to 0.1 MiB. The largest document saved about 35.4 MiB, or 45% of the engine result.

## Measurements by run

18 December 2026 / Linux x86-64 / Ryzen 9 7950X3D / UE 5.9.0 Development Editor / clang 20.1.8

The isolated project loaded only the VaRestJson module from [v2.1.0](https://github.com/ufna/VaRest/tree/v2.1.0/Source/VaRestJson) with the existing engine libraries. The build used unity, `-O3` and no precompiled header. The editor ran on logical CPUs 0–7 and 16–23 on a shared machine with normal frequency scaling.

After one pilot launch, three separate editor processes ran [Bench.VaRest.Json.ParseAndWrite](https://github.com/ufna/VaRest/blob/v2.1.0/Source/VaRestJson/Private/Tests/VaRestJsonBenchTest.cpp) with `-nullrhi -nollm`. Each cell lists the three per-process medians in milliseconds, in launch order. The summary uses the median of each triple and divides the Unreal median by the VaRest median. The memory run contributes no timings.

| Input bytes | Repetitions per process | Unreal UTF-8, ms | VaRest Parse, ms |
| ---: | ---: | --- | --- |
| 59,092 | 51 | 1.57 / 1.52 / 1.51 | 0.29 / 0.28 / 0.29 |
| 235,991 | 51 | 6.35 / 6.33 / 5.90 | 1.14 / 1.17 / 1.15 |
| 944,204 | 15 | 26.01 / 25.51 / 23.85 | 4.69 / 4.74 / 4.57 |
| 9,448,081 | 7 | 262.19 / 253.22 / 250.03 | 46.60 / 46.48 / 48.14 |

The benchmark checks item counts between Unreal’s FString reader and VaRest. It does not check every field for equality. The isolated module also passed all 47 registered `VaRest.Json` functional tests. Different payload shapes, platforms and builds can produce different ratios.

## Repeat the benchmark

Use the full [v2.1.0 checkout](https://github.com/ufna/VaRest/tree/v2.1.0) with a [built development host](../dev/host-project.md#desktop-automation) and the module tests present. The plugin download omits test sources. Set `VAREST_ENGINE` to the engine directory and `VAREST_PROJECT` to the absolute path of the project file. From the repository root on Linux, run the following in a fresh test project.

```bash
set -eu
bench="$(dirname "$VAREST_PROJECT")/Saved/VaRestBench"
python3 Tools/gen_bench_json.py "$bench"
export VAREST_NO_TESTSERVER=1
for run in pilot time1 time2 time3 memory; do
    mode=-nollm
    if [ "$run" = memory ]; then mode=-llm; fi
    VAREST_EXTRA_ARGS="$mode" Tools/run_tests.sh --no-build Bench.VaRest.Json.ParseAndWrite
    cp -f "$bench/results.md" "$bench/$run.md"
done
```

For the time comparison use the rows named `engine (UTF-8 reader)` and `VaRest Parse (copy + in situ)`. For retained memory use the `engine (FString, v1 path)` and `VaRest Parse (copy + in situ)` rows from `memory.md`. The legacy label describes a reader path. Both baseline measurements use Unreal Engine 5.9.

For capture cost, queue limits and overflow behavior, see the separate [Inspector load test](validation.md#inspector-under-load).

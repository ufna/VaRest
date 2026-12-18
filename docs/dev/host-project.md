# Development host and validation

The checkout is a plugin. Enable it as `VaRest` in a separate Unreal project. Use the complete checkout for automation. A consumer package omits the test suites.

## Check the source first

Set `VAREST_ENGINE` to the engine checkout containing `Engine/` and `VAREST_HOST` to the host directory. The standard host is `VaRestHost.uproject`. For a custom host supply the full path in `VAREST_PROJECT` and run the test runner with `--no-build`.

```sh
realpath "$VAREST_HOST/Plugins/VaRest"
git rev-parse --show-toplevel
```

For a symlink the paths should agree. For a separate copy compare `VaRest.uplugin` and `Source/` with the checkout before trusting results. A host pointing to a different worktree can run outdated tests. Keep each project's build products isolated.

The WebSocket certificate test reads `Tools/testserver/certs/test-server.pem` from the plugin directory. If your isolated host omits Tools, pass `-VaRestTestServerCertificate=/absolute/path/to/Tools/testserver/certs/test-server.pem` in `VAREST_EXTRA_ARGS`. The plugin only needs the public test certificate.

## Local services

Python uses only the standard library. The servers bind to loopback. These commands exercise the fixtures independently of Unreal.

```sh
python3 -I Tools/testserver/selftest.py
python3 -I Tools/testserver/ws_selftest.py
python3 -I Tools/testserver/proxy_selftest.py
python3 -I Tools/testserver/route_proxy_selftest.py
```

## Desktop automation

Use the same runner on Windows, macOS and Linux with a built editor and a full developer checkout in the project. Point `--engine` to an engine installation, an UnrealEditor.app bundle or the editor executable. Use Python 3.9 or later. Run one suite per project at a time. This command launches the editor with compilation disabled.

```sh
python3 -I Tools/run_tests.py --engine "/path/to/UE_5.9" --project "/path/to/Relay.uproject" --smoke --json
python3 -I Tools/run_tests.py --engine "/path/to/UE_5.9" --project "/path/to/Relay.uproject" --json VaRest
```

On Windows use `py -3` in place of `python3`. Both arguments also accept defaults from `VAREST_ENGINE` and `VAREST_PROJECT`. The test log lives at `Saved/Logs/VaRestTests.log`. The runner owns loopback HTTP, TLS and silent TCP listeners for the duration of the tests. Use `VAREST_TEST_TIMEOUT` for the process timeout in seconds (default 1800) and `VAREST_EXTRA_ARGS` for space-separated editor switches. `VAREST_NO_TESTSERVER=1` is reserved for tests with their own listeners.

The five `VaRest.WebSocket.Pressure.Wire` cases exercise the socket transport selected by that build. Check the packed-frame case for 65,536 messages in order, half of them empty. Also run the [Relay smoke pass](../../Demo/README.md#reproduce-the-checks) and check the five Project Settings pages, Inspector HTTP timing and WebSocket frames during Play.

## Linux build graph and compatibility wrapper

Use the graph and isolation rules in [AGENTS.md](../../AGENTS.md) for every native target. For a VaRestHost editor graph, choose an unused absolute path in managed scratch for `GRAPH`.

```sh
"$VAREST_ENGINE/Engine/Build/BatchFiles/Linux/Build.sh" VaRestHostEditor Linux Development \
  -Project="$VAREST_HOST/VaRestHost.uproject" -NoHotReload -WriteOutdatedActions="$GRAPH"
```

Inspect the entire graph, response files, unity members and link inputs and outputs. Stop on engine compilation, host compilation or new PCH actions. The graph itself runs header processing and cannot establish link or runtime success. Only run automation on a matching separately built editor.

```sh
Tools/run_tests.sh --no-build --json --smoke
Tools/run_tests.sh --no-build --json VaRest.Integration.Http.ProfileMatch
Tools/run_tests.sh --no-build VaRest.Http.Hub.Services
Tools/run_tests.sh --no-build VaRest.Http.Auth.ReplaySendsTheBodyAgain
Tools/run_tests.sh --no-build VaRest
```

The runner starts and stops the server, reads the run log in the host's `Saved/Logs` and fails on an empty filter. Benchmarks and host-dependent probes live outside the default suite. Editor checks do not qualify monolithic Development, Shipping, other platforms or UE6.

With `--json`, stdout carries a single JSON object with `exitCode`, `filter`, `completed`, `passed`, `failed` and `log`. Diagnostics go to stderr. Check the exit code even if the run completed. Counts are null if no complete automation log was parsed.


## Choosing a suite

The default `VaRest` filter runs all product checks. `--smoke` selects ten exact names across JSON, HTTP, auth, retries, cache, restart replay, WebSocket, Socket.IO, WebRTC and redaction. Its checks are already in the full run. Each run compares the discovered count with the unique completed paths. The smoke filter also requires every named case to be present.

Run `Tools/run_interop.sh --no-build` separately against the pinned official Socket.IO server. It uses a new output directory, a matching editor and four consecutive loopback ports starting at 19700 by default. The regular `VaRest.SocketIO.Handshake` tests run without Node. See the [validation record](../release/validation.md).

Benchmarks under `Bench.VaRest` require their own fixtures. The [JSON benchmark guide](../release/json-performance.md#repeat-the-benchmark) covers fixture generation, repeated timing runs and a separate memory run.

Raw engine libwebsockets qualification is opt-in. Add `ProjectDefinitions.Add("VAREST_LWS_PROBES=1");` to a dedicated editor target before building it to include the historical W0 probe sources and static dependencies. The regular product transport tests stay enabled without this definition. Proxy and route harnesses require that explicit qualification build. Keep their results separate from the product suite.

# VaRest NetDriver checks

This fixture launches a Linux Unreal server and a separate native or browser client for each [driver](../../docs/dev/replication.md). It checks rejection of a wrong path and browser origin before joining. The server replicates a random integer on the owning player controller. Its RepNotify sends a reliable server RPC. A reliable client RPC confirms the value. The runner matches the actual driver class and number on both ends so a fallback to UDP cannot pass.

## Prepare a disposable native project

Use a UE 5.9 source build with the editor and its third-party dependencies installed. Set `UE` to the engine checkout and `RUN` to a new absolute scratch directory outside the repository. Run from the repository root. Keep the name `WebRelay` on both ends because the project name participates in Unreal's network version.

```sh
mkdir -p "$RUN/Native/Config" "$RUN/Native/Content" "$RUN/Native/Plugins"
cp -f Tools/replication/WebRelay.uproject "$RUN/Native/"
cp -R Tools/replication/NetProbe "$RUN/Native/Plugins/"
python3 -IB Tools/package_source.py "$RUN/Native/Plugins" --netdriver
native="$RUN/Native/WebRelay.uproject"
editor="$UE/Engine/Binaries/Linux/UnrealEditor-Cmd"
bash "$UE/Engine/Build/BatchFiles/Linux/Build.sh" UnrealEditor Linux Development -Project="$native"
python3 -IB Tools/replication/check.py "$editor" "$native" "$RUN/native-results"
```

By default the runner starts two clients in succession against each server. Add `--emulate` to simulate 10% packet loss and 35 ms lag in Unreal on native processes. Use `--only WebRTC` or `--only WebSocket` for one driver. The listener uses loopback TCP ports 18782 and 18783. Use `--port` to change the first port. The WebRTC test uses local ICE candidates and needs no external signaling or TURN service.

## Run a browser against the Linux server

Follow the [WebRelay packaging steps](../browser/README.md#packaged-ue-59-game). Add `--replication` to the prepare step so that the Wasm build includes the same test classes and the experimental drivers.

```sh
python3 -IB Tools/browser/unreal.py prepare "$RUN/WebRelay" --replication
```

After packaging, set `PROBE_CHROME` to Chromium and use the same Python environment as WebRelay. The check starts its own Unreal server and page server. The separate HTTP fixture is unnecessary here.

```sh
python3 -IB Tools/replication/check.py "$editor" "$native" "$RUN/web-results" --stage "$RUN/archive/Wasm"
```

Inspect the server logs and each browser's `console.log` and `result.json` in the output directory. These tests use Unreal generic replication, a local server and a Development client. They do not measure throughput or validate TURN, mobile networks, a public TLS proxy or Iris.

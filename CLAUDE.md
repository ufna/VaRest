# Project Instructions for AI Agents

This file provides instructions and context for AI coding agents working on this project.

<!-- BEGIN BEADS INTEGRATION v:1 profile:minimal hash:1105d646 -->
## Beads Issue Tracker

This project uses **bd (beads)** for issue tracking. Run `bd prime` to see full workflow context and commands.

### Quick Reference

```bash
bd ready              # Find available work
bd show <id>          # View issue details
bd update <id> --claim  # Claim work
bd close <id>         # Complete work
```

### Rules

- Use `bd` for ALL task tracking — do NOT use TodoWrite, TaskCreate, or markdown TODO lists
- Run `bd prime` for detailed command reference and session close protocol
- Use `bd remember` for persistent knowledge — do NOT use MEMORY.md files

**Architecture in one line:** issues live in a local Dolt DB; sync uses `refs/dolt/data` on your git remote; `.beads/issues.jsonl` is a passive export. See https://github.com/gastownhall/beads/blob/main/docs/core-concepts/sync-concepts.md for details and anti-patterns.

## Agent Context Profiles

The managed Beads block is task-tracking guidance, not permission to override repository, user, or orchestrator instructions.

- **Conservative (default)**: Use `bd` for task tracking. Do not run git commits, git pushes, or Dolt remote sync unless explicitly asked. At handoff, report changed files, validation, and suggested next commands.
- **Minimal**: Keep tool instruction files as pointers to `bd prime`; use the same conservative git policy unless active instructions say otherwise.
- **Team-maintainer**: Only when the repository explicitly opts in, agents may close beads, run quality gates, commit, and push as part of session close. A current "do not commit" or "do not push" instruction still wins.

## Session Completion

This protocol applies when ending a Beads implementation workflow. It is subordinate to explicit user, repository, and orchestrator instructions.

1. **File issues for remaining work** - Create beads for anything that needs follow-up
2. **Run quality gates** (if code changed) - Tests, linters, builds
3. **Update issue status** - Close finished work, update in-progress items
4. **Handle git/sync by active profile**:
   ```bash
   # Conservative/minimal/default: report status and proposed commands; wait for approval.
   git status

   # Team-maintainer opt-in only, unless current instructions forbid it:
   git pull --rebase
   git push
   git status
   ```
5. **Hand off** - Summarize changes, validation, issue status, and any blocked sync/commit/push step

**Critical rules:**
- Explicit user or orchestrator instructions override this Beads block.
- Do not commit or push without clear authority from the active profile or the current user request.
- If a required sync or push is blocked, stop and report the exact command and error.
<!-- END BEADS INTEGRATION -->


## Build & Test

See [host and validation](docs/dev/host-project.md). Verify that the host uses this checkout
and inspect the fresh action graph before a build. Run `Tools/run_tests.sh --no-build VaRest`
against the separately built editor. Use the other filters in the guide for focused checks.

WebSocket NoPCH/nonunity checks temporarily set `PCHUsage = PCHUsageMode.NoPCHs; bUseUnity = false;`
in `VaRestWebSocket.Build.cs` and `VaRestTests.Build.cs`, then restore those exact edits. Always inspect
`-WriteOutdatedActions=<file>` before compiling: every compiled source and produced output must belong to the plugin.
UHT can invalidate unrelated generated engine code even during a dry run; `-Module` and `-UsePrecompiled` do not
guarantee isolation. Stop on engine actions; do not rebuild the engine or alter generated files, timestamps or caches.

If the milestone accepts a compile-only fallback, validate and replay only the saved JSON's plugin `Compile` actions
with no PCH, snapshot the response files, and redirect only `.o`/`.d` outputs into an isolated plugin Intermediate directory.
Keep normal libraries byte-identical (hash before/after), then run `Tools/run_tests.sh --no-build VaRest.WebSocket.Module`.
Record the limit: this verifies standalone translation units, **not NoPCH linking**; normal/monolithic link gates remain separate.

**Dev-loop hazards** (inherited from VaCuus, each one cost real time there):

- **No editor may be running while you build** -- it holds the module `.so` files. Kill **by PID**,
  never `pkill -f <pattern>` (the pattern matches your own shell and kills it).
- **`-ExecCmds` splits on commas.** For automation use `Automation RunTests X; Quit` (Automation
  splits its own argument on `;` and its own Quit exits with the result code). `…, Quit` never
  fires and the editor idles forever.
- **Read results from the log file**, not stdout (`Tools/run_tests.sh` does).
- **`ShutdownModule` never runs** in an `Automation RunTests …; Quit` run.
- **`exit 127` with no callstack is a stale engine module**; the message is on stderr.

## Native networking contract

Read [the service example](docs/dev/first-look.md) and [ownership rules](docs/dev/varest2.md).
Agents read the supplied contract directly, add game-owned C++ operations and verify a local success
and failure. Keep the public SDK native. Blueprint adapters belong in the consuming game.
VaRest 2 has no V1 redirects, editor graph nodes, API assets or schema code generation.

`VaRestJson` and `VaRestHttp` are the core, including cache and durable offline replay.
`VaRestWebSocket` uses its platform transport and the Linux native owner where applicable.
`VaRestSocketIO` depends on it. `VaRestInspector` and the desktop UI are optional.
`VaRestWebRTC` provides native data channels. `VaRestBrowser` targets Wasm and embeds scripts from `Source/VaRestBrowser/Web/` at link time. See [realtime.md](docs/dev/realtime.md).
`Tools/package_source.py` stages a consumer package. Test from the full checkout.
Keep persisted settings and storage formats deliberate when changing native types.

## Conventions & Patterns

- **Comments explain *why*, and cite engine source as `file:line`. Open every line you cite.**
- **Restore-the-bug is the proof standard.** For a correctness claim: break it deliberately, watch
  the specific test fail, restore, and report both outcomes.
- **Prefer enforcement by shape over enforcement by comment.** Make the wrong call fail to compile
  (`[[nodiscard]]` builders, private members reachable only through the correct path).
- **Threading rule**. Control operations run on the game thread. Parsing, decoding and disk
  work use background tasks. The default completion thread is the game thread.
- **Push back with sources** when a premise is wrong.

## HTTP cache and offline workflow

[Persistence and replay](docs/dev/cache-offline.md) covers the cache and queue contracts.
The chain is custom Outer → Offline → Cache → Retry → AuthGate → boundary → limiter →
AuthApply → custom PerAttempt → log → transport. Hub clients have independent reachability
unless explicitly grouped. Standalone scope 0 uses the process default. Preserve queue identity,
activation after login, and cancellation plus asynchronous flush. Handle false Flush admission.

For each edited C++ version and native target, generate a fresh `-WriteOutdatedActions=<file>`
graph and inspect every action, command, recursive response, unity member, link input and output
closure before building. Run automation with `--no-build` after the separately guarded build.
Build and runtime work stay sequential. Editor/NoPCH permits plugin Compile/Link and explicit
receipt metadata only; stop on engine/host Compile/Link or PCH creation. Authorized monolithic
VaRestHost Linux Development/Shipping gates permit exactly the named final executable Link and
its declared products/receipt metadata, with only plugin compiles otherwise. UHT dry-runs can
change freshness. Do not alter generated files, caches, timestamps or objects, or use global
unity flags, Module/UsePrecompiled switches or a historical recovery as a new graph waiver.

HTTP NoPCH/nonunity verification temporarily sets `PCHUsage = PCHUsageMode.NoPCHs;`
and `bUseUnity = false;` in **only** `Source/VaRestHttp/VaRestHttp.Build.cs` and
`Source/VaRestTests/VaRestTests.Build.cs`. Save exact initial bytes/hashes, inspect the fresh full
graph, and restore exact bytes on every exit; never commit those switches. Inspect a fresh normal
restore graph, build within its allowed closure, then run the module smoke. A separately approved
compile-only fallback proves standalone translation units, not NoPCH linking/runtime. Record
native/UBA reuse honestly. Linux checks do not prove Win64/MSVC, Mac or mobile builds.

The automation runner defaults to `-ForceDPCVars=HomeScreen.EnableHomeScreen=0`. This isolates
UE Editor Home Screen's unrelated `https://www.google.com/generate_204` three-second probe,
not VaRest connectivity. UE5.8 DeviceProfileManager applies ForceDPCVars before the MainFrame
Home Screen registration gate; retain actual startup CVar0 evidence with the source gate when
validating this setting. Absence of a timeout alone does not measure all engine network traffic.
Known startup warnings remain separately recorded; do not claim pristine output.

Tests deliberately producing real HTTP Connection/activity-timeout failures must inject per-client
or per-test connectivity. Such failures correctly leave the shared process default offline and can
otherwise suppress later healthy HTTP/WS fixtures. Do not reset production default reachability
to hide that test interaction. Test barriers use owned counters/quiescence; only fully drain after
held logical operations reach terminal state. Check new untracked content for whitespace too.

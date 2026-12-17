# Contributing to VaRest

VaRest 2 development happens on `develop`. The current preview targets UE 5.9 C++. For the original VaRest 1.x Blueprint API on UE5, consult [Vengaunt’s fork](https://github.com/vengaunt/VaRest#engine-support).

## Where to start

- [Ask a question](https://github.com/ufna/VaRest/discussions/new?category=q-a) about using VaRest. Mark the reply that solved it as the answer.
- [Share an idea](https://github.com/ufna/VaRest/discussions/new?category=ideas) with a concrete example from your game.
- Report a [bug](https://github.com/ufna/VaRest/issues/new?template=bug.yml) or [documentation problem](https://github.com/ufna/VaRest/issues/new?template=docs.yml). Include the smallest example that shows the problem. A few steps in [Relay](../Demo/README.md) are often enough.

Public posts and patches must be safe to share. Use invented player data and remove keys, cookies, private URLs and restricted SDK details from captures, logs and fixtures.

## Sending a patch

Branch from `develop` and open your pull request against it. Explain what changes for the caller and how you checked it. For a runtime fix, include a focused regression test or reproducible steps with the engine version and target. For API changes, update the [integration guide](../docs/dev/using-varest.md) or relevant example. See the [development host](../docs/dev/host-project.md) for local setup.

## How we label issues and pull requests

Maintainers use the same three labels on an issue and its related pull request. The forms supply the version and kind where possible.

| Label | Choose one |
| --- | --- |
| Version | `version: 2.x` for current work or [`version: 1.x`](https://github.com/ufna/VaRest/issues?q=is%3Aclosed+label%3A%22version%3A%201.x%22) for the original plugin |
| Kind | `bug`, `enhancement`, `documentation` or `question` |
| Main area | `area: http`, `area: json`, `area: realtime`, `area: inspector`, `area: web`, `area: platforms`, `area: integration` or legacy `area: blueprints` |

Use `area: platforms` for build and packaging problems, `area: web` for browser behavior and `area: integration` for game code, examples and Verse. Add `good first issue` or `help wanted` when a contribution would be useful.

On closing an issue, link the solution or explain the decision. **Completed** covers resolved reports, answered questions and features available in the named version. **Not planned** covers retired code paths and proposals outside the current scope. A solution in 2.x does not imply a 1.x backport.

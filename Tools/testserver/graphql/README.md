# VaRest GraphQL interoperability

This loopback fixture runs GraphQL.js, graphql-ws and graphql-sse on Node 22 or 24. It is separate from the game and Relay. Run the following from the repository root.

```sh
npm ci --prefix Tools/testserver/graphql --ignore-scripts
node Tools/testserver/graphql/server.mjs
```

With a built Unreal editor project containing the checkout and its automation tests, run the following in a second terminal. The test uses port 18779 on 127.0.0.1. Stop the fixture with Ctrl+C when finished.

```sh
python3 -IB Tools/run_tests.py --engine "$UE" --project "$PROJECT" Interop.VaRest.GraphQL
```

The test checks partial data, HTTP status handling, cache eligibility and account isolation, idempotency, live events, parallel subscriptions, cancellation, a server restart, replay of an offline mutation and a login change. A second run can use the same server. Run one native test at a time because the score is shared.

The browser test launches its own fixture on a free port. Set `CHROME` to a local Chrome or Chromium executable. Playwright can also use its default installed browser. The test exercises the page adapter directly, independently of Unreal compilation.

```sh
CHROME="$(command -v google-chrome)" node Tools/browser/test-graphql.cjs
```

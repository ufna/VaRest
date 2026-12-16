# Add one service operation with a coding agent

Use the smallest available contract. A natural-language description, two JSON examples, an OpenAPI document or existing service code can supply the same facts. Read the relevant operations directly. No project asset, import step or generated client is required.

## Example request for the agent

> Add GetPlayerProfile to our game service. Read GET /profile and use displayName, level and online for map, maxPlayers and ranked in POST /matches. Return a cancelable handle. Surface both HTTP and decoding failures. Test one success and one rejected payload on loopback. Keep the patch in the game module.

## Native implementation

Use the [profile service example](using-varest.md#a-game-owned-profile-service) for the module rules, reflected DTO, client lifetime, health endpoint and full request. The example is included in the plugin archive. Relay exercises the same field checks against a live server in [its profile action](../../Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayGameMode.cpp).

Require HTTP 200 and a JSON object with a string `displayName`, numeric `level` and boolean `online`. Check the fields before converting to `FPlayerProfile`. A missing boolean and a player who is actually offline must take different paths. `StrictDecode()` alone preserves a missing property's default value. Reject an empty 204 response even though it is an HTTP success.

Keep the request handle. Call `Cancel()` when leaving the screen if pending work should stop. A destroyed owner suppresses callbacks. Copy values needed after the callback returns. On failure inspect `Result.Error.Kind`, `Result.Error.HttpStatus` and the decode message.

The example uses a five-second total deadline and at most two retries for GET. For a write without a deduplication contract, use `.NoRetry().Deadline(5.f)` and leave `.Idempotent()` unset. Decide separately which reads to cache and which operations the server can safely accept after an offline interval. Never log credentials.

## Reproduce the flow

The development checkout contains [the actual DTOs](../../Source/VaRestTests/Private/VaRestHttpTestTypes.h), [GetPlayerProfile and the ProfileMatch test](../../Source/VaRestTests/Private/VaRestIntegrationTest.cpp) and [the local server](../../Tools/testserver/server.py). The production call uses asynchronous completion. Only the test harness pumps the ticker.

| Call | Contract |
| --- | --- |
| GET /profile | 200 with `{"displayName":"Alex Demo","level":27,"online":true}` |
| POST /matches | `{"map":"Alex Demo","maxPlayers":27,"ranked":true}` yields 201 with `{"id":"match-42","status":"Waiting","players":27}` |
| POST /matches with maxPlayers 0 | 422 with an error message. A number in place of a boolean is also rejected. |

This fixture proves transfer of fixed fields. It has no inventory or matchmaking backend.

Run the service check in the development checkout. After building the full checkout in a matching Unreal host, run the second command to exercise the C++ client on the same local routes.

```sh
python3 -I Tools/testserver/selftest.py ServerTest.test_profile_match
Tools/run_tests.sh --no-build --json VaRest.Integration.Http.ProfileMatch
```

Review the game diff and report which layer ran, response statuses, failure details and remaining platform limits. Repeating an unchanged task should leave the source tree unchanged.

# VaRest site

The homepage leads with the [AI-first workflow](https://varest.ufna.dev/#agent). Each prompt pairs a task for a coding agent with the result in Unreal Editor. PsData, native sockets and GraphQL examples follow. The [WebRelay playground](https://varest.ufna.dev/play/) starts with the VaRest browser transport. Only the explicit Launch Unreal link downloads the separate Unreal Engine Shipping build. Both layouts support portrait and landscape.

[Signal Chase](https://varest.ufna.dev/play/duo/) adds two-player WebSocket and WebRTC play. The packaged site includes the [game](../Tools/duo/README.md) when built with `--play`. Keep the [room service](../Tools/duo/server/README.md) running separately on ufna.dev. The two games share a single Shipping executable. Preserve both when publishing homepage changes. Homepage demo clicks share the existing Relay counter. The game pages do not load analytics.

## Release packaging

Run `python3 -I Tools/package_site.py` from the repository root before publishing a release. The static site zip, standalone HTML, three source archives and brand kit are separate files under Artifacts. Extract only the site archive at the web root. The release links point to [GitHub Releases](https://github.com/ufna/VaRest/releases). Run `python3 -IB Tools/check_preview.py` and attach the four archives listed in `SHA256SUMS` plus the checksum file to the corresponding release. The packaging command performs no upload.

A player or developer installing the full plugin can skip release packaging. Extract the VaRest directory into the project's Plugins directory and follow the editor steps on the site. The Python server belongs to the optional sample.

To prepare a custom module set for distribution, use Tools/package_source.py with an unused destination. HTTP and JSON are included by default. Use `--graphql` for queries, mutations and subscriptions. It includes WebSocket. The other options are `--websocket`, `--socketio`, `--webrtc`, `--netdriver`, `--browser` `--sockets`, `--psdata` and `--inspector`.

## Artwork

Brand and platform glyphs for Unreal Engine, GitHub, Windows, Apple, Linux and Android use [Simple Icons](https://simpleicons.org/) paths from VaCuus (CC0). PlayStation, Xbox and Nintendo Switch glyphs come from [Simple Icons 11.15.0](https://www.npmjs.com/package/simple-icons/v/11.15.0). Trademarks belong to their owners. The Verse mark is drawn inline as a simple angular V, alongside the Unreal Engine glyph. The phone, globe and interface symbols are drawn inline. The gold symbol is in docs/brand. fonts/type.css contains self-hosted Latin font subsets and their notices are in fonts/. Keep the hero history tied to VaRest since 2014. The UE6 and Verse lockup describes the design target. Show the UE 5.9 release version and keep the Verse status linked from the hero. Use the same 1280 × 640 capture for preview.png and docs/release/varest2.png. Platform status and test boundaries are in docs/release/validation.md.

To refresh both covers after updating the plugin and homepage versions, install the pinned browser tooling with `npm ci --prefix Tools/testserver/graphql --ignore-scripts`. Run `CHROME="$(command -v google-chrome)" node Tools/browser/capture-cover.cjs` from the repository root. Check the image at 1280 × 640 before packaging.

The [PsData example](https://varest.ufna.dev/#psdata) simulates an accepted and a rejected player update locally. Its links point to the optional [adapter](../Integrations/VaRestPsData/) and [Relay model lab](../Tools/psdata/) for VaRest 2.2. The [PsData wordmark](https://github.com/PushkinStudio/PsData/blob/develop/docs/assets/psdata-wordmark-dark.svg) includes the Pushkin Studio MIT notice in psdata.svg.

The [flight recorder](https://varest.ufna.dev/#sockets) simulates loss and recovery in the browser. The figures come from the [native loopback benchmark](../docs/release/socket-performance.md). Desktop Relay experiments 17–20 open real IPv4 sockets. Each transport links to an Inspector capture from the desktop game. The two captures show the local room announcement and flight data, independently of the loss simulation.

The [Performance chart](https://varest.ufna.dev/#performance) uses the [2.1.0 JSON measurements](../docs/release/json-performance.md). Each size control stores the item count, parse times in ms and retained memory in MiB. Both pairs list Unreal first. Bar lengths are relative to Unreal for the selected size. Keep the hardware, engine version and labels tied to that run when updating the site for another release.

The GraphQL section replays the outcomes of desktop Relay experiments 13–16 in the page. It makes no requests to a GraphQL service. The guide and desktop project links refer to the release tag.

## Production

GitHub Pages serves the root of ufna/VaRest's gh-pages branch at https://varest.ufna.dev/. Keep the CNAME pointing to ufna.github.io in DNS and the custom domain file in the ZIP. Publish only the extracted static site archive to that branch. Keep plugin sources, demo, archives and the standalone HTML outside it. Check the redirect to HTTPS, robots.txt, sitemap.xml, preview.png and the canonical URL after deployment.

The homepage loads Google Analytics and Yandex Metrica only on https://varest.ufna.dev/. Previews, local files, Do Not Track and Global Privacy Control disable all analytics. Keep the Privacy note in index.html in sync with app.js.

The separate first-party counter sends anonymous GETs to ufna.dev/_va/varest/. The server records event time and name with daily rotation and up to 14 rotated files. A view is a page load. GitHub and releases count links, relay counts sample interactions including its release link, inspector counts tabs and enlargements. Events are approximate, can be blocked or forged, and do not measure unique visitors or successful downloads.

GA4 events and Yandex Metrica JavaScript goal IDs share the following names.

- `demo_click` identifies the selected `demo` (`signal_chase` or `web_relay`) and `runtime` (`unreal` or `browser`). It counts an explicit launch click. Game startup and play are outside the measurement.
- `download_click` identifies the release link by `item` (`plugin`, `psdata` or `relay`).
- `inspector_open` covers Inspector tabs and enlargements, `setup_click` counts navigation to the install section, and `github_click` counts project root links.

Custom events use fixed values without full addresses, invite codes or other visitor data.

For authorized operators on hgdev-www the aggregate query is

    sudo sh -c 'gzip -cdf -- /var/log/varest-analytics/events.log*' |
      awk 'NF == 2 { count[$2]++ } END { for (event in count) print event, count[event] }'

## Publishing the browser game

The production homepage links to `/play/`. Include the [combined BC and ASTC WebRelay Shipping build](../Tools/browser/README.md#package-both-gpu-formats) on every full Pages deployment.

```sh
python3 -IB Tools/package_site.py --play "$RUN/Public/Wasm"
python3 -IB Tools/check_preview.py
```

Extract the site zip at the branch root. The default packager without `--play` builds a homepage-only update. Preserve an existing `play/` when applying that update. Keep the Shipping game files on the website branch and the sources on the development branch. The separate native Fab archive contains a Config filter and the Inspector's optional MCP script under Content/Python. Check the [Fab file structure guidance](https://dev.epicgames.com/documentation/fab/asset-file-format-and-structure-requirements-in-fab) before submitting.

## Browser updates

Publish the contents of `Artifacts/VaRest2-site.zip` together. Copying raw HTML or scripts from this directory skips the release checks. GitHub Pages serves the files with a ten-minute cache lifetime. [The packager](../Tools/web_release.py) adds content hashes to local asset URLs and writes a matching release ID into the HTML and `version.json` in each of `/`, `/play/` and `/play/duo/`. A homepage-only change leaves both games alone. The standalone HTML has no update checks.

[The browser](../Tools/web-release.js) checks the ID on load, on return to a tab, on reconnect and every five minutes while visible. A new release refreshes the current URL, keeping the room fragment and game mode. Signal Chase defers replacement while paired. Relay defers during requests, pending saves and active Unreal sessions. A failed check leaves the tab alone. Tabs opened before the first release check need a normal reload.

Unreal checks `wasm-cache.json` and `wasm-manifest.json` separately. Keep the worker URL stable and ship the exact files from the same stage. To verify an upgrade, open a game before deployment, return after deployment and reopen it in the same browser profile with the cache enabled. Check the changed Wasm URL against the manifest and confirm that another launch reuses the downloaded game files. Leave IndexedDB and pending saves intact.

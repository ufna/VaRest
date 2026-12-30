# VaRest site

The homepage leads with the [AI-first workflow](https://varest.ufna.dev/#agent). Each prompt pairs a task for a coding agent with the result in Unreal Editor. PsData, native sockets and GraphQL examples follow. The [WebRelay playground](https://varest.ufna.dev/play/) starts with the VaRest browser transport. Only the explicit Launch Unreal link downloads the separate Unreal Engine Shipping build. Both layouts support portrait and landscape.

[Signal Chase](https://varest.ufna.dev/play/duo/) adds two-player WebSocket and WebRTC play. The packaged site includes the [game](../Tools/duo/README.md) when built with `--play`. Keep the [room service](../Tools/duo/server/README.md) running separately on ufna.dev. The two games share a single Shipping executable. Preserve both when publishing homepage changes. Homepage demo clicks share the existing Relay counter. The game pages do not load analytics.

## Release packaging

Run `python3 -I Tools/package_site.py` from the repository root before publishing a release. The static site zip, standalone HTML, three source archives and brand kit are separate files under Artifacts. Publish only the site archive with the [site installer](../Tools/site/publish.py). The release links point to [GitHub Releases](https://github.com/ufna/VaRest/releases). Run `python3 -IB Tools/check_preview.py` and attach the four archives listed in `SHA256SUMS` plus the checksum file to the corresponding release. The packaging command performs no upload.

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

[varest.ufna.dev](https://varest.ufna.dev/) runs on hgdev-www alongside niv.team. Its Porkbun CNAME points to `ufna.dev` (TTL 600). The [nginx virtual host](../Tools/site/varest.nginx.conf) serves `/var/www/varest.ufna.dev/current` over HTTPS. The dedicated Certbot lineage uses Porkbun DNS-01 and the host's renewal timer.

Every five minutes [varest-site.timer](../Tools/site/varest-site.timer) starts an [isolated service](../Tools/site/varest-site.service). The [publisher](../Tools/site/sync.sh) reads `site/` and `Tools/web-release.js` from public `develop` over HTTPS. It uses locally installed packaging scripts and needs no repository secrets. A homepage update checks the game cache, links the current game into the new release and atomically switches `current`. A failed check leaves the previous release live.

### Media

Keep videos, exported media and packaged game builds outside Git and Git LFS. Small web graphics and source files in this checkout stay in regular Git. Store local exports in ignored `Artifacts/`. The server keeps promo files under `media/` and WebRelay builds under `games/`, independent of homepage releases. Both directories are read-only to the automatic publisher.

To publish a promo, use an operator SSH alias for hgdev-www. The installer verifies the transfer and prints an absolute URL named by the file's SHA-256. Use that URL in the page. Upload a replacement under its new hash before changing links.

```sh
Tools/site/deploy.sh hgdev-www Artifacts/trailer.mp4
```

### Analytics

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

The production homepage links to `/play/`. Include the [combined BC and ASTC WebRelay Shipping build](../Tools/browser/README.md#package-both-gpu-formats) when updating either game. A homepage-only build needs no engine checkout.

```sh
python3 -IB Tools/package_site.py --play "$RUN/Public/Wasm"
python3 -IB Tools/check_preview.py
Tools/site/deploy.sh hgdev-www Artifacts/VaRest2-site.zip
```

Run the upload from a clean checkout of the current production branch. The [installer](../Tools/site/publish.py) checks the page versions, both texture sets and every game file in the cache manifest. It generates a gzip copy of the Wasm executable, retains the original for range reads and switches both games together. The first deployment on an empty host requires a full ZIP. Retain the latest verified ZIP in backed-up artifact storage for disaster recovery.

The separate native Fab archive contains a Config filter and the Inspector's optional MCP script under Content/Python. Check the [Fab file structure guidance](https://dev.epicgames.com/documentation/fab/asset-file-format-and-structure-requirements-in-fab) before submitting.

## Browser updates

Publish the contents of `Artifacts/VaRest2-site.zip` together. Copying raw HTML or scripts from this directory skips the release checks. nginx revalidates unversioned resources, HTML, service workers and manifests. Fingerprinted static assets can be cached for 30 days. [The packager](../Tools/web_release.py) adds content hashes to local asset URLs and writes a matching release ID into the HTML and `version.json` in each of `/`, `/play/` and `/play/duo/`. A homepage-only change leaves both games alone. The standalone HTML has no update checks.

[The browser](../Tools/web-release.js) checks the ID on load, on return to a tab, on reconnect and every five minutes while visible. A new release refreshes the current URL, keeping the room fragment and game mode. Signal Chase defers replacement while paired. Relay defers during requests, pending saves and active Unreal sessions. A failed check leaves the tab alone. Tabs opened before the first release check need a normal reload.

Unreal checks `wasm-cache.json` and `wasm-manifest.json` separately. Keep the worker URL stable and ship the exact files from the same stage. To verify an upgrade, open a game before deployment, return after deployment and reopen it in the same browser profile with the cache enabled. Check the changed Wasm URL against the manifest and confirm that another launch reuses the downloaded game files. Leave IndexedDB and pending saves intact.

## Operations on hgdev-www

The dedicated `varest-site` system account has no login shell. It owns `/var/www/varest.ufna.dev`. Pin the root-owned copies of `Tools/package_site.py`, `Tools/web_release.py`, `Tools/site/publish.py` and executable `Tools/site/sync.sh` in `/usr/local/lib/varest-site/`. Install the two units from `Tools/site/` in `/etc/systemd/system/`. After manual publisher changes, reload systemd, run `systemctl start varest-site.service` and check its journal. Enable `varest-site.timer` after the first full release. To force a refresh with unchanged inputs, remove only the `published` stamp under `/var/lib/varest-site/` before starting the service.

The nginx site is `/etc/nginx/sites-available/static-varest.ufna.dev` with a link in `sites-enabled/`. Serialize Certbot changes with `/run/lock/ufna-static-certbot.lock` and nginx checks and reloads with `/run/lock/ufna-static-nginx.lock`. Check the HTTPS redirect, canonical URL, robots.txt, sitemap.xml, preview.png, range reads and both games after deployment.

To roll back, stop the timer, wait for the service to finish and inspect the previous release and its `play` link. From the site root as `varest-site`, run `ln -s releases/RELEASE_ID next` and `mv -Tf next current`. Keep the referenced game directories. Fix the source, force a refresh and restart the timer after verification.

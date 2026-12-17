// Prepended to Unreal's worker only in the public WebRelay package. Never route
// third-party requests or simulate a successful write to an actual game server.
(() => {
  const pilot = new URL("pilot.json", self.registration.scope);
  const save = new URL("relay-save", self.registration.scope);
  const failed = new Set();
  const reply = (data, status) => Response.json(data, {status, headers: {"Cache-Control": "no-store"}});
  self.addEventListener("fetch", event => {
    const {request} = event;
    const url = new URL(request.url);
    if (url.origin !== pilot.origin) return;
    if (request.mode === "navigate" && ["game.html", "duo/", "duo/index.html"].some(
        page => url.pathname === new URL(page, self.registration.scope).pathname)) {
      event.stopImmediatePropagation();
      event.respondWith(fetch(request, {cache: "no-cache"}).then(response => {
        const headers = new Headers(response.headers);
        headers.set("Cache-Control", "no-store");
        headers.set("Cross-Origin-Embedder-Policy", "require-corp");
        headers.set("Cross-Origin-Opener-Policy", "same-origin");
        return new Response(response.body, {status: response.status, headers});
      }));
      return;
    }
    if (url.href === save.href && request.method === "PUT") {
      event.stopImmediatePropagation();
      event.respondWith(request.json().then(({score}) =>
        Number.isSafeInteger(score) && score > 0 ? reply({score}, 200) : reply({}, 400)
      ).catch(() => reply({}, 400)));
    } else if (url.pathname === pilot.pathname && request.method === "GET") {
      event.stopImmediatePropagation();
      event.respondWith((async () => {
        if (url.searchParams.get("slow") === "1") {
          await new Promise(resolve => setTimeout(resolve, 800));
        }
        const id = url.searchParams.get("run");
        if (url.searchParams.get("retry") === "1" && /^[a-f0-9]{32}$/i.test(id) && !failed.has(id)) {
          if (failed.size >= 128) failed.delete(failed.values().next().value);
          failed.add(id);
          const client = event.clientId && await self.clients.get(event.clientId);
          if (client) client.postMessage({relay503:id});
          return reply({retry: true}, 503);
        }
        return fetch(request);
      })());
    }
  });
})();

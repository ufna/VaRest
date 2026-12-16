# VaRest 2 Developer Preview 1

Use the same C++ client for typed HTTP, retries, caching and offline delivery on desktop and Web. Connect a WebSocket, join Socket.IO or exchange data over WebRTC. Inspect traffic in Unreal Editor, simulate failures and let an AI agent review a sanitized capture through the optional local MCP tools.

**[Play Relay in a browser](https://varest.ufna.dev/play/)** or try all eleven experiments in the Unreal project. The browser game runs locally in WebGPU, reads a profile from this site and uses a simulated score endpoint.

## Choose a download

- **VaRest2-plugin-source.zip** includes the complete source plugin for UE 5.9. Extract VaRest into your project's Plugins folder. Enable it in Unreal Editor and build with the C++ toolchain.
- **VaRest2-Relay-source.zip** includes the same plugin, an Unreal project and a loopback service. See the [Relay instructions](https://github.com/ufna/VaRest/blob/v2.0.0-preview.1/Demo/README.md).
- **VaRest2-brand.zip** contains the artwork. Use **SHA256SUMS** to check the downloads.

This is a breaking source preview for C++ projects. Keep 1.x projects on their existing version until their Blueprint integrations have been ported. Web support is experimental and depends on the browser and the engine's Wasm target. The separate UE6 Verse lab stays outside the plugin.

[First request](https://github.com/ufna/VaRest/blob/v2.0.0-preview.1/docs/dev/first-look.md) / [Network Inspector](https://github.com/ufna/VaRest/blob/v2.0.0-preview.1/docs/dev/inspector.md) / [AI integration](https://github.com/ufna/VaRest/blob/v2.0.0-preview.1/docs/dev/ai-inspector.md)

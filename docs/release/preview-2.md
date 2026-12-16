# VaRest 2 Developer Preview 2

**[Play Relay in your browser](https://varest.ufna.dev/play/)** or install the UE 5.9 C++ source plugin. Connect to HTTP APIs, live lobbies and WebRTC peers, queue writes while offline and trace traffic in Unreal Editor.

## What changed since Preview 1

- VaRest 2 is now on the default branch. The [updated guide](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/README.md) covers installation, AI-assisted debugging, migration and the current Verse limits.
- The [UE6 lab](https://github.com/ufna/VaRest/tree/v2.0.0-preview.2/Tools/verse) now runs in a game world. A delayed HTTP 200 after map travel skips the destroyed actor’s callback. A public Verse function validates the new profile. This experiment is in the repository source archive only.
- The plugin and Relay archives identify Preview 2 and point to Web setup on the default branch. The UE 5.9 runtime code is unchanged from Preview 1.

## Choose a download

| File | What to do |
| --- | --- |
| **VaRest2-plugin-source.zip** | Extract the VaRest folder into your C++ project’s Plugins directory. Enable VaRest in Unreal Editor and rebuild with the UE 5.9 toolchain. |
| **VaRest2-Relay-source.zip** | Run [eleven desktop experiments](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/Demo/README.md) with the same plugin and a local Python service. |
| **VaRest2-brand.zip** | Get the VaRest 2 artwork and icons. |
| **SHA256SUMS** | Verify the three downloadable archives. |

**Using VaRest 1.x Blueprints on UE5?** See [Vengaunt’s maintained fork](https://github.com/vengaunt/VaRest#engine-support). Version 2 requires a C++ port. The Web target is experimental. See [test coverage and limits](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/docs/release/validation.md).

[First request](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/docs/dev/first-look.md) / [Network Inspector](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/docs/dev/inspector.md) / [AI and MCP](https://github.com/ufna/VaRest/blob/v2.0.0-preview.2/docs/dev/ai-inspector.md)

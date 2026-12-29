# wineRT changes

## Unreleased developer preview

This preview targets developers testing packaged Windows software on x86-64
Arch Linux. It builds on [Wine 11.22](https://github.com/Parm-1/wineRT/tree/wine-11.22).
Each future update will identify the Wine release it builds on.

### Compatibility highlights

- **AppX and MSIX** — Read package and bundle manifests, verify signed
  content, resolve framework dependencies and use the registered package
  identity when activating a loose development layout.
- **Windows Runtime and COM** — Activate more runtime classes, marshal
  `IInspectable` and asynchronous string operations across apartments,
  and handle worker cancellation and stale callbacks.
- **Storage and networking** — Persist nested application settings, open
  package files, share in-memory streams, parse XML and JSON, and expose
  HTTP streaming, response, cookie and header APIs.
- **Rendering and input** — Retain DirectComposition surfaces and DXGI
  frames, accelerate separated Direct2D rectangles, route pointer events
  through composition visuals and translate Wayland scrolling.
- **Text and localization** — Extend DirectWrite fallback and font axes,
  resource selection, numeral conversion and date formatting.
- **Media** — Support transport timeline properties and music metadata,
  improve WASAPI device handling and extend PulseAudio rendering.

See the [implementation guide](documentation/winert-implementation.md)
for the comparison revisions, individual API limits and regression tests.

### Before testing

Build from a [full checkout](documentation/w4am-install.md#build-from-source)
and use an isolated test system. The Arch package retains the name
`wine-w4am-candidate` and the `wine-w4am` wrappers. Keep the previous
package and a backup of any closed test profile before upgrading.

Apple Music for Windows is a compatibility target. The clean package still
needs end-to-end testing of installation, sign-in, navigation and playback.
Synthetic audio tests have detected intermittent gaps. See
[validation and known limitations](documentation/w4am-verified-fixes.md)
before interpreting component test results.

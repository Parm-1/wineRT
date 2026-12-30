# wineRT implementation guide

Use this guide to find a Windows API, its Wine implementation and related
regression tests. wineRT tracks upstream releases. For each update, compare
the affected APIs with the new Wine version and check whether upstream now
covers the behavior. Recheck the source paths, build pin, tests and package
evidence when changing the base.

## Comparison snapshot

This inventory compares [upstream Wine 11.22](https://github.com/Parm-1/wineRT/tree/wine-11.22)
(`9f8c4ae4d35c`) with the [source integrated into main](https://github.com/Parm-1/wineRT/tree/a4d7c68475109651d4edf0ed2e8d50974c0a306f)
(`a4d7c684751`). The changes touch **69 DLL directories** and **76 C test
files**, plus Wine server code, headers, programs, shader libraries and tools.
Some changes extend existing implementations or adjust one error path.

The subsystem guide is followed by an [index of integrated changes](#integrated-changes)
with focused tests and source links. See
[validation scope](w4am-verified-fixes.md) for the distinction between an
API test, a package test and a working application.

## Packages and activation

**Trace a launch.** Start with the [manifest](../dlls/appxdeploymentclient/manifest.c),
follow [registration](../dlls/appxdeploymentclient/deployment.c) and the
[shell activation manager](../dlls/shell32/applicationactivation.c), then
check [DLL resolution](../dlls/ntdll/loader.c) and
[package identity](../dlls/windows.applicationmodel/package.c). Opening
an executable directly can miss the package graph chosen at activation.

| Component | Changes in this snapshot |
| --- | --- |
| [appxpackaging](../dlls/appxpackaging) | Read standalone packages and bundles, ZIP parts, manifests, block maps, signature footprints and embedded payloads. Validate member identity and authenticated contents against a held archive. |
| [appxdeploymentclient](../dlls/appxdeploymentclient) and [crypt32](../dlls/crypt32) | Check applicability, dependencies, publisher, signer trust and RFC 3161 timestamps. Stage supported standalone frameworks and record loose registrations, recovery state and LocalState ownership. |
| [kernelbase](../dlls/kernelbase), [ntdll](../dlls/ntdll) and [windows.applicationmodel](../dlls/windows.applicationmodel) | Resolve package names, families, IDs and registered references. Preserve a static graph for ordinary DLL loads and `LoadPackagedLibrary`. Add packaged `AppInstance` discovery and design mode queries. |
| [shell32](../dlls/shell32), [windows.system](../dlls/windows.system/launcher.c) and [twinapi.appcore](../dlls/twinapi.appcore) | Check launch receipts, implement selected `Windows.System.Launcher` operations and restore `CoreApplication` identity. |
| [w4amregister](../programs/w4amregister) and [w4amactivate](../programs/w4amactivate) | Provide command-line entry points for development registration and application activation. |

The checked loose development path supports one active x86-64 package per
prefix. Declared dependencies must each resolve to one registered framework.
Some extensions are recorded as metadata only. Reading an AppX or MSIX file
does not establish Store enrollment, licensing or unrestricted deployment.
See [loose package limits](w4am-distribution.md#loose-development-packages).

**Tests** · [Bundle reader](../dlls/appxpackaging/tests/bundle.c) ·
[Deployment](../dlls/windows.applicationmodel/tests/deployment.c) ·
[App model](../dlls/windows.applicationmodel/tests/model.c) ·
[Launcher](../dlls/windows.system/tests/system.c) ·
[Packaged COM server](../tools/w4am-com-tests)

## WinRT and COM

| Look up | Implementation |
| --- | --- |
| `RoGetActivationFactory`, `RoActivateInstance`, restricted errors | [combase](../dlls/combase) checks class names, manages implicit multithreaded apartment lifetime and implements restricted error creation, transformation, capture and retrieval. |
| COM marshaling and local servers | [ole32](../dlls/ole32), [combase](../dlls/combase/marshal.c), [rpcss](../programs/rpcss) and [rpcrt4](../dlls/rpcrt4) handle interface registration lifetime, standard marshal packets, surrogate registration and NDR32 stub dispatch. |
| `ApiInformation`, `PropertyValue`, `Deferral` | [wintypes](../dlls/wintypes) extends metadata queries, boxed values, array ownership, map iteration and deferrals. A process can select a bounded API contract profile. A reported contract version does not guarantee every member. |
| `DispatcherQueue`, ALPC and message sessions | [coremessaging](../dlls/coremessaging) adds dispatcher queues, thread-owned sessions, endpoints, message ports and input conversations. [Wine server](../server/alpc.c) supplies the underlying local communication primitives. |
| `ThreadPoolTimer` and waits | [threadpoolwinrt](../dlls/threadpoolwinrt), [ntdll](../dlls/ntdll/threadpool.c) and [server](../server) extend timers, wait completion packets, thread creation results and process lifetime tracking. |
| `LoggingChannel` and `LoggingSession` | [winrttracing](../dlls/winrttracing) adds provider options, channel notifications, session membership and filtering. |

**Tests** · [Activation](../dlls/combase/tests/roapi.c) ·
[Errors](../dlls/combase/tests/roerror.c) · [Marshaling](../dlls/ole32/tests/marshal.c) ·
[Values and collections](../dlls/wintypes/tests) ·
[Dispatcher](../dlls/coremessaging/tests/coremessaging.c) ·
[Timers](../dlls/threadpoolwinrt/tests/threadpool.c) · [Tracing](../dlls/winrttracing/tests)

## Storage and networking

| Look up | Implementation |
| --- | --- |
| `Windows.Storage.ApplicationData` | [windows.storage.applicationdata](../dlls/windows.storage.applicationdata) requires package identity for `Current`, exposes LocalState and persists LocalSettings, including UInt32 and DateTime. [ApplicationDataContainer](../dlls/windows.storage.applicationdata/settings.c) creates, reopens and deletes nested local settings containers. Its [Containers view](../dlls/windows.storage.applicationdata/containers.c) supports lookup and iteration. [shell32](../dlls/shell32/shellpath.c) handles package-related known-folder flags. |
| `StorageFile`, `StorageFolder`, `FileIO`, `DataReader` | [windows.storage](../dlls/windows.storage) opens local files, resolves package URIs beneath the registered root, reads sequential streams and buffers, handles cancellation and writes text. It also implements desktop `FileSavePicker` paths. [shcore](../dlls/shcore) changes file stream allocation order. |
| `Windows.Web.Http` | [HttpClient](../dlls/windows.web/http_client.c) passes requests through the [base protocol filter](../dlls/windows.web/http_base_protocol_filter.c) and [wire transport](../dlls/windows.web/http_wire.c) to [winhttp](../dlls/winhttp). Changes include cancellable sends, receive ordering, buffered `TrySendRequestAsync`, `HttpBufferContent` and typed content and cache headers. |
| `Windows.Foundation.Uri` and `Windows.Data.Json` | [iertutil](../dlls/iertutil) adds canonical URI text, `IStringable` and parsed query iteration. [windows.web](../dlls/windows.web) extends JSON parsing, typed defaults, collection traversal, number handling and serialization. |
| XML streams | [xmllite](../dlls/xmllite) handles pending input, namespace scope, expanded names and partial tags. See the [WinRT XML DOM tests](#integrated-changes). |

For a failed `HttpContentHeaderCollection` activation, check both
[registration](../dlls/windows.web/classes.idl) and the
[DLL factory](../dlls/windows.web/main.c). A registered class can still
fail to construct an object. Confirm the requested interface, runtime name
and independent instances before investigating the network.

**Tests** · [Application data](../dlls/windows.storage.applicationdata/tests/data.c) ·
[Folders](../dlls/windows.storage/tests/folder.c) ·
[Known folders](../dlls/shell32/tests/shellpath.c) ·
[HTTP](../dlls/windows.web/tests/http.c) · [JSON](../dlls/windows.web/tests) ·
[URI](../dlls/iertutil/tests/iertutil.c) · [XML](../dlls/xmllite/tests)

## Graphics and input

A visible window can still have a missing frame. Follow the producer
from [DXGI swapchain](../dlls/dxgi/swapchain.c) through the
[composition scene](../dlls/dcomp/scene.c) and
[WineD3D renderer](../dlls/wined3d/composition.c) to the display driver.
Check input delivery separately.

| Component | Changes in this snapshot |
| --- | --- |
| [dcomp](../dlls/dcomp), [dxgi](../dlls/dxgi) and [server](../server/dcomp.c) | Extend DirectComposition and `Windows.UI.Composition` with retained visuals, surfaces, transforms, clips, shared images, commit completion and frame subscriptions. Add queued device completion and adapter-change events. |
| [d2d1](../dlls/d2d1), [d3d11](../dlls/d3d11), [wined3d](../dlls/wined3d) and [opengl32](../dlls/opengl32) | Extend Direct2D geometry, gradients and composition interop. Share Direct3D 11 textures, preserve guarded regions, clip retained images and render ordered layers in a separate GL context. |
| [d3dcompiler_43](../dlls/d3dcompiler_43) and [vkd3d-shader](../libs/vkd3d/libs/vkd3d-shader) | Extend shader module loading, function linking and graph validation. WineD3D also handles GLSL pixel outputs on shader fall-through. |
| [Graphics diagnostics](../dlls/win32u/d3dkmt.c) | Handle the size query and buffer validation for `D3DKMT_ESCAPE_DIAGNOSTICS`. Wine returns an empty report. See the [D3DKMT tests](../dlls/win32u/tests/d3dkmt.c). |
| [Adapter enumeration](../dlls/win32u/sysparams.c) and [adapter type](../dlls/win32u/d3dkmt.c) | Restore display source counts when reloading devices. If Vulkan has no matching device, `D3DKMTQueryAdapterInfo` can identify a rendering adapter by matching its UUID to an [OpenGL renderer](../dlls/win32u/opengl.c) with a working context. |
| [DXGI output timing](../dlls/dxgi/output.c) | `IDXGIOutput::WaitForVBlank` waits for the next simulated vertical blank using the same [WineD3D timing](../dlls/wined3d/directx.c) as raster status. The simulation uses the display mode and performance counter. It does not measure physical scanout. |
| [win32u](../dlls/win32u), [winewayland.drv](../dlls/winewayland.drv) and [winex11.drv](../dlls/winex11.drv) | Add composition planes and texture resource helpers. Handle Wayland child-window ordering and plane removal, plus redirected X11 surfaces and publication after presentation. Keep [X11 bitmap uploads](../dlls/winex11.drv/bitblt.c) from overwriting mapped composition planes during parent repaints. |
| [user32](../dlls/user32), [ninput](../dlls/ninput), [msctf](../dlls/msctf) and [Wine server queues](../server/queue.c) | Preserve wheel messages, signed pointer coordinates and queued motion. Extend interaction contexts, input sink routing, text input notifications, window queries and DPI transforms. |
| [windows.ui](../dlls/windows.ui), [windows.ui.startscreen](../dlls/windows.ui.startscreen), [uxtheme](../dlls/uxtheme) and [aero.msstyles](../dlls/aero.msstyles) | Add `UISettings` event registration, JumpList availability queries, backdrop hints and theme animation properties. |

**Tests** · [DirectComposition](../dlls/dcomp/tests/dcomp.c) ·
[DXGI output](../dlls/dxgi/tests/dxgi.c) ·
[Direct3D 11](../dlls/d3d11/tests/d3d11.c) · [HLSL](../dlls/d3dcompiler_43/tests/hlsl_d3d11.c) ·
[Interactions](../dlls/ninput/tests/ninput.c) · [Pointer wheel](../dlls/user32/tests/mouse_pointer_wheel.c) ·
[UISettings](../dlls/windows.ui/tests/uisettings.c)

## Text and localization

- [dwrite](../dlls/dwrite) extends DirectWrite text analysis, ordered font
  fallback, `IDWriteFontFallback1::MapCharacters` and font axes.
  [gdi32](../dlls/gdi32) and [usp10](../dlls/usp10) expose glyph substitution.
- [windows.globalization](../dlls/windows.globalization) adds language script
  and font selection, manifest languages, `DateTimeFormatter` presets and
  `NumeralSystemTranslator`. [bcp47langs](../dlls/bcp47langs),
  [bcp47mrm](../dlls/bcp47mrm) and [elscore](../dlls/elscore) extend language
  tag handling, MUI lists and script detection.
- [windows.applicationmodel.resources.core](../dlls/windows.applicationmodel.resources.core)
  supplies the main resource provider. [ntdll](../dlls/ntdll/resource.c)
  looks up image resources through associated MUI files.

**Tests** · [Font and layout](../dlls/dwrite/tests) ·
[Globalization](../dlls/windows.globalization/tests) · [Script detection](../dlls/elscore/tests/elscore.c)

## Media and audio

- [windows.media.mediacontrol](../dlls/windows.media.mediacontrol) extends
  `SystemMediaTransportControls` (SMTC) interop and control lifetime.
  [windows.system.power](../dlls/windows.system.power) exposes PowerManager
  status. [kernel32](../dlls/kernel32/powermgnt.c) covers power-query errors.
- [mmdevapi](../dlls/mmdevapi) preserves cached endpoint properties.
  [resampledmo](../dlls/resampledmo/resampler.c) converts packed 24-bit PCM
  through signed 32-bit frames. [winepulse.drv](../dlls/winepulse.drv/pulse.c)
  handles left-aligned 24-bit samples in 32-bit containers and flushes render
  data on reset. These paths alone cannot establish a player's output quality.

**Tests** · [Media controls](../dlls/windows.media.mediacontrol/tests/mediacontrol.c) ·
[Scope of earlier audio and display checks](w4am-verified-fixes.md)

## Security, system services and tooling

- [server](../server), [advapi32](../dlls/advapi32) and [ntdll](../dlls/ntdll)
  extend security descriptor persistence, ACL inheritance, conditional access
  checks and AppX catalog recovery. [userenv](../dlls/userenv) derives
  AppContainer SIDs and [profapi](../dlls/profapi) looks up container registry
  state. This work does not guarantee a complete AppContainer sandbox.
- [cryptowinrt](../dlls/cryptowinrt) implements public buffer conversion and
  hash provider APIs. [efswrt](../dlls/efswrt) exposes data protection manager
  availability. [webauthn](../dlls/webauthn) has limited assertion API support.
- [wow64](../dlls/wow64) and [wow64win](../dlls/wow64win) adapt process,
  synchronization and composition calls. [msvcrt](../dlls/msvcrt) fixes exponent
  parsing overflow with related [ucrtbase tests](../dlls/ucrtbase/tests/string.c).
  The project build target is x86-64.
- [setupapi](../dlls/setupapi), [wineboot](../programs/wineboot) and the
  [managed runtime tool](../tools/w4am-managed) check profile preparation,
  refresh and migration. The [SDK](../tools/w4am-sdk),
  [build script](../tools/w4am-build) and [packager](../tools/w4am-package)
  produce versioned runtime and corresponding source archives with checksums.
- [winedbg](../programs/winedbg/gdbproxy.c) handles partial reads and
  detaches an attached process when the GDB client disconnects.

**Tests** · [Security descriptors](../dlls/advapi32/tests/security.c) ·
[User environment](../dlls/userenv/tests/userenv.c) ·
[Thread pool](../dlls/ntdll/tests/threadpool.c) · [Tooling CI](../.github/workflows/w4am.yml)

<a id="candidate-changes"></a>

## Integrated changes

The following changes landed after the [initial compatibility stack](https://github.com/Parm-1/wineRT/tree/580a5edf4cf985cedc610809edf56c001fc57532).
[Compare the source snapshots](https://github.com/Parm-1/wineRT/compare/580a5edf4cf985cedc610809edf56c001fc57532...a4d7c68475109651d4edf0ed2e8d50974c0a306f).
These tests cover specific API contracts. End-to-end application validation
remains separate.

| Area | Additional implementation | Tests and source at that revision |
| --- | --- | --- |
| XML DOM | `Windows.Data.Xml.Dom.XmlLoadSettings`, `XmlDocument`, parsing and node traversal backed by MSXML6 with MSXML3 node identity support. | [XML tests](https://github.com/Parm-1/wineRT/tree/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/msxml6/tests) |
| COM and workers | Prepare an apartment for its first `IContextCallback`, disconnect stale callbacks when a single-threaded apartment ends and restore worker capacity after cancellation. | [Context](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/combase/tests/context.c) · [Thread pool](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/ntdll/tests/threadpool.c) |
| Package state | Resolve forced AppData paths, implement `LocalCacheFolder`, support weak references and deliver `DataChanged` across processes in a package family. | [Shell paths](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/shell32/tests/shellpath.c) · [Application data](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.storage.applicationdata/tests/data.c) |
| Package registration | Create both `LocalState` and `RoamingState` before the first launch. The roaming directory exists locally. Synchronization across devices is outside this implementation. | [Registration](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/appxdeploymentclient/localstate.c) · [Deployment tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.applicationmodel/tests/deployment.c) |
| Files | Create files with collision options, read buffers, write bytes, return basic property snapshots and rename by handle. | [FileIO](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.storage/tests/file_io.c) · [Folders](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.storage/tests/folder.c) |
| In-memory streams | Expose `InMemoryRandomAccessStream` across COM apartments and synchronize access to its data and position. File streams and HTTP content share an agile `IBuffer` implementation. | [Storage tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.storage/tests/storage.c) · [Byte buffer](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/include/wine/winrt_buffer.h) |
| HTTP | Finish chunk framing before connection reuse. On an orderly close, return the bytes received even when the body is shorter than `Content-Length`. Applications that require a complete download should check its size. Complete `TrySendRequestAsync2` at response headers when `ResponseHeadersRead` is requested and expose response bodies through `ReadAsInputStreamAsync`. | [WinHTTP](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/winhttp/tests/winhttp.c) · [WinRT HTTP](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/tests/http.c) |
| HTTP content and responses | Construct `HttpResponseMessage` with a default or explicit status. `HttpStreamContent` returns the original input stream until buffered. A buffered read caches bytes from the current position through EOF and closes the source. `WriteToStreamAsync` buffers the content in memory before copying it. | [Response](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/http_response.c) · [Stream](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/http_stream.c) · [HTTP tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/tests/http.c) |
| Cookies | Create `HttpCookie` values. Query, replace and delete them with `HttpCookieManager` on `HttpBaseProtocolFilter`. Collection views are snapshots. The process-local store is separate from persistent storage and WinHTTP transport cookies. | [Manager](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/http_cookie_manager.c) · [Collections](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.web/http_cookie_collection.c) |
| URL queries | Activate `Windows.Foundation.WwwFormUrlDecoder` directly and share query parsing with `Uri.QueryParsed`. Preserve empty fields and return `E_INVALIDARG` for missing names. | [Query parser](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/iertutil/query.c) · [Decoder tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/iertutil/tests/iertutil.c) |
| UI and events | Recognize buffered mouse taps and interrupted contacts, read the transparency setting and handle power and closed caption change subscriptions. | [Input](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/ninput/tests/ninput.c) · [UI settings](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.ui/tests/uisettings.c) · [Captions](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.media/tests/media.c) |
| Rendering | Expose Aero animation transforms and timing curves, omit shared edges in stacked Direct2D rectangle outlines and redraw exposed pixels as internal window surfaces grow. | [Themes](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/uxtheme/tests/system.c) · [Outlines](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/d2d1/tests/d2d1.c) · [Window updates](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/win32u/window.c) |
| DirectComposition | Route mouse input to visible nested composition sinks and report the current axis-aligned visual transform through `GetPointerInputTransform`. Respect capture and covering windows, and preserve foreground and keyboard focus when routing a click to an input sink. `DCompositionCreateSurfaceHandle` returns a recoverable error. Shared surface handle creation remains unsupported. Release idle frames when the last composition target is removed. | [Input transforms and surface handles](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/dcomp/tests/dcomp.c) |
| WASAPI and PulseAudio | Keep the notification event alive across handle reuse. Report device loss on restart and end periodic notifications after invalidation. Preserve the last known endpoint state in the registry if a driver scan fails. Serve queued render data when PulseAudio requests it, even if the next timer tick is late. After a render stream stops, cache its clock sample while continuing to signal events and check for device loss. | [Render tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/mmdevapi/tests/render.c) · [Endpoint cache](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/mmdevapi/devenum.c) · [PulseAudio](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/winepulse.drv/pulse.c) |
| Data conversion | Add default `DecimalFormatter` activation and formatting, plus Base64 decoding to WinRT buffers. | [Decimal](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/windows.globalization/tests/decimal.c) · [Buffers](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/dlls/cryptowinrt/tests/crypto.c) |
| Launch and migration | Use the registered in-process shell activation manager, include the WinRT event helper in dependency tracking and admit the previous preview for staged migration. | [Activation fixture](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/tools/w4am-activation-tests) · [Migration tests](https://github.com/Parm-1/wineRT/blob/a4d7c68475109651d4edf0ed2e8d50974c0a306f/tools/w4am-managed-tests) |
| WinRT marshaling | Register COM proxies for `IInspectable`, `IAsyncInfo`, `IAsyncOperation<HSTRING>` and its completion handler so string operations can cross apartments. | [Proxy definitions](../dlls/actxprxy/actxprxy_async.idl) · [Marshaling tests](../dlls/combase/tests/marshal.c) |
| Settings containers | Persist child containers and enumerate them through the `Containers` view. | [Container tests](../dlls/windows.applicationmodel/tests/application.c) |
| Media transport | Activate timeline properties and preserve music metadata across display updater type changes. | [Transport tests](../dlls/windows.media.mediacontrol/tests/mediacontrol.c) |
| Pointer input | Translate continuous Wayland scrolling into wheel events. Use the composition input queue for cursor selection over an input sink. | [Wayland](../dlls/winewayland.drv/wayland_pointer.c) · [Cursor routing](../server/queue.c) · [Wheel tests](../dlls/user32/tests/mouse_pointer_wheel.c) |
| Composition surfaces | Allow GDI updates to BGRA surfaces and retain effect groups and matrix transforms. General 3D projection and effect rendering remain unsupported. | [Composition tests](../dlls/dcomp/tests/dcomp.c) |
| Direct2D paths | Triangulate separated rectangular figures directly. Touching or overlapping figures use general triangulation to preserve shared edges and fill rules. | [Geometry](../dlls/d2d1/geometry.c) · [Rectangle tests](../dlls/d2d1/tests/d2d1.c) |

## Search the source

Use a full clone with the Wine tag. These commands produce a complete
file inventory, show the revision history for one subsystem and locate
a runtime class across declarations, implementations and tests.

```sh
./tools/w4am-fetch-wine-tag
git rev-parse HEAD
base=$(sed -n 's/^Wine version /wine-/p' VERSION)
base="refs/w4am/recovery/$base"
git diff --name-status --find-renames "$base" HEAD
git log --oneline "$base"..HEAD -- dlls/windows.web dlls/winhttp
git grep -n 'HttpContentHeaderCollection' -- include dlls/windows.web
git grep -n -E 'HttpStreamContent|HttpCookieManager' -- include dlls/windows.web
git grep -n 'WwwFormUrlDecoder' -- include dlls/iertutil
git grep -n 'IContextCallback' -- dlls/combase dlls/ole32
```

For a new API, check [IDL declarations](../include), the module's
`classes.idl` or `.spec` exports, its activation factory and its `tests/`
directory. Check [server protocol definitions](../server/protocol.def)
if a handle or process crosses the client/server boundary. A declaration
can still lead to a stub. Record the actual return value and loaded module.

The ordinary GitHub Actions job checks build and packaging tools. Run
the [tooling checks](../CONTRIBUTING.md#run-the-checks) locally with
Python 3.12 or newer.

For runtime tests, use an isolated prefix and display. Report the source
commit, build and package checksums, backend, test name and any skips or
expected failures. A Windows comparison should identify the OS build and
exercise the same input. Never include account or profile data.

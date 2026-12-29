# Validation and known limitations

wineRT is a developer preview for x86-64 Arch Linux. Test results apply to
the named build, backend and fixture. They do not certify every application
that uses an API. See the [implementation guide](https://github.com/Parm-1/wineRT/blob/main/documentation/winert-implementation.md)
for the source and [preview guide](w4am-install.md) for build instructions.

## Application status

| Area | What remains open |
| --- | --- |
| Deployment | Complete the signed Apple Music installation and framework setup from a fresh profile. Loose development registration and archive validation cover only parts of this process. |
| Sign-in and navigation | Verify that the clean package gets past Start Listening, persists a session across restarts and reliably displays Home, Search and library navigation. |
| Rendering and input | Check app-specific icons, hover state, scrolling, resize and pointer routing on both X11 and native Wayland. |
| Playback | Verify catalog playback, pause, resume, seeking, device changes and normal shutdown in the app. |
| Audio quality | Resolve intermittent silence in synthetic output. Verify sustained playback and lossless output separately on physical hardware. |
| Installation and recovery | Repeat installation, managed startup, upgrade, profile reopen and rollback on the exact package selected for distribution. |

## Recorded checks

### Windows Runtime HTTP activation

The [class factory](https://github.com/Parm-1/wineRT/blob/main/dlls/windows.web/main.c) and
[HTTP regression test](https://github.com/Parm-1/wineRT/blob/main/dlls/windows.web/tests/http.c) cover
`Windows.Web.Http.Headers.HttpContentHeaderCollection`. Registering the
name alone left activation failing with `0x80040111`. The implementation
routes activation through the existing collection constructor.

An x64 probe in a multithreaded apartment recorded the following results.

| Tested environment | RoGetActivationFactory | Factory activation | RoActivateInstance |
| --- | --- | --- | --- |
| Earlier Wine build without registration | 0x80040154 | Unavailable | 0x80040154 |
| Wine build with the factory | S_OK | S_OK | S_OK |
| Windows 11 build 10.0.26300.0 | S_OK | S_OK | S_OK |

Both passing environments returned the expected interface, runtime class
name and distinct live instances. The probe exercised class activation
independently of application deployment.

### Arch package tests

The following results cover Wine source
[`d12bfa36c8f8`](https://github.com/Parm-1/wineRT/commit/d12bfa36c8f8feb84c56f9022a78386a17f11414).
The tested Arch package had SHA-256
`4c5a791372ae3af3b4418a41a1ab3f652db0ee3a29cf498d5e0ddcbdf7b5873d`.
Its corresponding source archive had SHA-256
`321d25ecadc2c4b14656e6bc08b9f0e9fc92909f7fd05f3736c493b01913ea75`.

- The selected Wine suites reported 799,927 checks, 855 marked as todo,
  five skips and zero failures. This was a subset of Wine's test suite.
- An isolated installation passed synthetic profile migration and reopen,
  retained-frame and resize comparisons, Wayland wheel delivery, focus and
  input routing. Twelve input and shutdown trials exited normally.
- **Audio continuity failed.** A 48 kHz stereo test recovered all 3,072,000
  numbered frames in order but also captured two inserted spans of 256
  silent frames. A longer pause and resume test also detected discontinuities.
  Successful format negotiation alone cannot establish lossless playback.

### Direct2D and COM

- The [Direct2D rectangle change](https://github.com/Parm-1/wineRT/commit/06713be1c7214e235c160e471b7b72746891129b)
  passed 102 selected geometry assertions and matched the reference in
  24 transformed frames and three outline comparisons under software
  rendering. Touching rectangles keep the general triangulation path.
- The [WinRT proxy change](https://github.com/Parm-1/wineRT/commit/a83e3e885a2d7da68940046691f555dd5fedd566)
  passed 13 marshaling assertions and a separate four-interface
  cross-apartment transport test.

These focused runs used individual rebuilt modules in isolated prefixes.
Validate the installed package independently before carrying these results
forward to another build.

## Reporting results

Include the exact source commit, source archive and package SHA-256 values,
architecture, display and audio backends, profile history and loaded modules.
Record expected failures, skips and unsuccessful attempts alongside passing
checks. See [contributing](https://github.com/Parm-1/wineRT/blob/main/CONTRIBUTING.md) for reporting guidance.

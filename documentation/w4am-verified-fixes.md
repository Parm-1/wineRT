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
| Audio quality | Repeat long-duration continuity tests under load. Verify application decoding and lossless output separately on physical hardware. |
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

### Arch candidate 43957be

An isolated x86-64 installation of
[`43957be561dc`](https://github.com/Parm-1/wineRT/commit/43957be561dc433f24239207c1a52c1eddd20cab)
used Wine 11.22 and the companion at `1aaba7484fd6933f0f2e408420d470a744c7e37f`.
Pacman found no altered files across 3,171 Wine and 27 companion files.
The installed inventory matched the managed manifest.

| Build input or output | SHA-256 |
| --- | --- |
| SDK image | `7e493b5e8eb72e63dd0545f5bd6835d18b51c8ec376349afb3be2182389bb325` |
| Wine source archive | `d8013c75f8aed6b0b4d93aa91c45933e94576e942503543e7fc1d38dc9f0188e` |
| Wine package | `b3292f5f48f204d893467854fb9fac75a9a5967e54b57bee73b39132ba54fc26` |
| Companion source archive | `60a0eeff35f0393ba5dd8005e472c08688cdf2bc9f414deecf84a9e484bd700d` |
| Companion package | `b499ad6fce7f7fd2aca74eca7aed77e317618c3c95f2c0b06284e06c4a80b333` |

**Selected regression tests.** Across 42 Wine test groups, 803,985 checks
reported 795 marked todo, five skips and zero failures. Separate Windows 11
comparisons matched 140 media property observations. Three reference counts
still differed across two error propagation probes.

**Synthetic audio.** Four candidate trials used a numbered 24-bit stereo
signal at 48 kHz, a private PipeWire sink and two simultaneous monitors.
At both 256 and 1,024 frames per cycle, the monitors found no gaps within
played sections or across an active seek. Each ten-second pause was silent
and playback resumed. Stopping or resetting can discard queued frames.
These short trials leave the earlier long-duration failures below open.

**Offline startup.** Apple Music 1.1792.39941.0 opened in a fresh prefix
on Xvfb and reopened after Wine stopped. The observer verified 27 loaded
files on each launch. Both windows answered five checks and closed normally.
No library agent appeared in either run. Starting the agent independently
before launch left it running 48 seconds after the window closed. The tests
stopped before accepting the agreement and used no account.

**Separate graphics tests.** Two later commits changed only the test
executables. With the same installed runtime, the revised
[DXGI tests](https://github.com/Parm-1/wineRT/commit/b1f660213cf9dd96083c53fc210b34ecedf18ace)
passed 10,904 checks on a 39-mode Wine desktop. They reported 29 failures
on single-resolution Xvfb and six with RandR disabled. The revised
[D3DKMT tests](https://github.com/Parm-1/wineRT/commit/bdab47d803b7fe0045afd9e7bec4c52ece84738d)
reported zero failures without Vulkan. With matching Mesa 26.2.7 OpenGL
and lavapipe drivers, ten assertions failed on timeline limits and external
semaphores. Two checks marked todo unexpectedly passed. Mixing Mesa 26.3.1
OpenGL with 26.2.7 lavapipe caused two additional node mask failures.

### Earlier Arch package d12bfa36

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

# Validation scope

Use the source revision and package hash from a validation record to
identify the build it covers. Compatibility depends on the component,
backend, package state, and exact path exercised.

- The earlier Wine 11.22 preview built byte-for-byte on two fresh
  checkouts on one host using the same pinned SDK. That package completed
  isolated Arch dependency installation and a nonroot launch.
- The preview ran a retained-frame test through Wine's native Wayland
  driver and an independent synthetic audio render test. Those
  results cover the generic Wine controls. Apple Music rendering,
  physical audio devices, and native Wayland input remain unverified.
- The managed launcher has scoped package, X11 authority, runtime
  relocation, lifetime, and cold profile checks. The exact rebuilt
  package still needs an integrated desktop launch and profile reopen
  under the delivered user service on stock Arch.
- Apple Music acquisition, authenticated package deployment, sign-in,
  persistence and playback need release validation. No Apple or
  Microsoft proprietary package belongs in the Wine release archive.

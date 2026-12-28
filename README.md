# KiriKit

Shiori's KiriKiri engine: krkr2's core (KiriKiri 2 / KiriKiri Z) with Shiori's own environment, Metal compositor, audio, movies and host glue, for iOS and iPadOS, plus a Mac harness. Part of [Shiori](https://github.com/OWCramer/shiori).

It plays games you own. No game content or game-specific keys are included. The default Hx reader uses schemes built at run time from GARbro’s public database.

## Layout

- `Engine/`: the engine, built with CMake into `ShioriKrkr.framework` (exporting only `shiorikrkr.h`).
- `Sources/CKiriKit`: the C interface and the loader the app opens the framework with.
- `Sources/KiriKit`: the E-mote character player, on [CatSystemKit](https://github.com/OWCramer/CatSystemKit)'s renderer.
- `Scripts/krkr2`: fetch, patches, build and the Mac harness.

## Using it

Add `https://github.com/OWCramer/KiriKit.git` in Xcode or in a `Package.swift`. The engine is prebuilt for iOS and the iOS simulator (arm64), so nothing else is needed.

- `CKiriKit`: the C interface (`shiorikrkr.h`) and the loader (`shiorikrkr_load`).
- `KiriKit`: the E-mote player the engine asks the app for.
- `ShioriKrkr`: the engine, `ShioriKrkr.framework`.

An app that links `ShioriKrkr` loads the whole engine when it launches. Shiori embeds the framework without linking it and opens it with `shiorikrkr_load` when a game starts. Xcode can't do that with a package's library, so Shiori downloads `ShioriKrkr.xcframework.zip` from the [release](https://github.com/OWCramer/KiriKit/releases) itself.

## Building

Only needed to change the engine: the package uses `Vendor/ShioriKrkr.xcframework` instead of the released one when it's there.

Needs Xcode 26 or later, CMake, Ninja, NASM and Bison 3.8 or later. FFmpeg comes built from [shiori-ffmpeg](https://github.com/OWCramer/shiori-ffmpeg); the Mac harness needs a checkout of it beside this one, and `SHIORI_FFMPEG=<checkout>` builds against your own.

```sh
Scripts/krkr2/fetch.sh             # krkr2, krkrsdl3 and wamsoft plug-ins at pinned commits, Shiori's patches, vcpkg dependencies
Scripts/krkr2/build-framework.sh   # Mac harness, simulator and device; Vendor/ShioriKrkr.xcframework
Scripts/krkr2/run-harness.sh <game folder> <work folder>
```

To release, run the Release workflow with a version: it builds the engine, writes its checksum into `Package.swift`, and publishes it with the source it was built from.

## Optional local Hx reader

For a compatible KiriKiri Z release you own, the Mac and iOS builds can also read the original executable as data alongside the XP3 archives. Only use trusted games. The reader accepts a limited set of top-level PE32 layouts and validates the primary Hx index. It cannot run Windows code, process DRM wrappers or search for executables inside launchers. It keeps stream state in memory for the session. The layout checks do not establish ownership.

This option requires Python 3 and a recent stable Rust toolchain on Apple Silicon. After the usual dependency setup, run the following from the repository root.

```sh
rustup target add aarch64-apple-ios aarch64-apple-ios-sim
SHIORIKRKR_LOCAL_HX=1 Scripts/krkr2/build-framework.sh
```

The build fetches a [pinned source revision](https://github.com/xmoezzz/xp3-brute/tree/0bc162ef1e5acc8dc2841d9aabe05a4b6467366a) into Vendor. The preparation script verifies SHA-256 digests and selects only the native index, stream and single-image routines. The desktop application, its build script, executable normalization, emulators and game profiles are excluded. Review the selections and digests together when updating the dependency. Return to the default build by running the regular build command without the environment variable.

The host can look up `shiorikrkr_probe_local_hx` with `dlsym`. Pass the game directory and original executable basename. A result of 1 confirms the primary archive alone. On an explicit local launch pass `-local-hx=1` in the host options with the same executable name. An existing GARbro scheme takes precedence. The local reader uses a 32 MiB limit for executable and index buffers.

After building, run the tests with the following command. The optional second command checks the XP3 files beside a privately supplied game executable and never writes decoded files.

```sh
cargo test --locked --manifest-path Engine/LocalHx/Cargo.toml --target-dir build/local-hx
KIRI_EXE=/path/to/game.exe cargo test --locked --manifest-path Engine/LocalHx/Cargo.toml --target-dir build/local-hx --release local_release -- --ignored
```

## Licences

KiriKit's own code is under the [Mozilla Public License 2.0](LICENSE). It contains no code from AetherKrkr. Upstream code is fetched by `Scripts/krkr2/fetch.sh` and built from `Vendor/` with its own licence headers kept; KiriKit's changes to it are the patches in `Scripts/krkr2/patches`.

| Component | Licence |
|---|---|
| [krkr2](https://github.com/2468785842/krkr2) at `3ac366c` (KiriKiri 2 / Z core and plug-ins) | KiriKiri licence (BSD-style) |
| [wamsoft plug-ins](https://github.com/wamsoft) (AlphaMovie, KAGParserEx, extrans, layerEx*, shrinkCopy) | KiriKiri licence; layerExImage includes CxImage (zlib-style) |
| [krkrsdl3](https://github.com/OWCramer/krkrsdl3) (a copy; the original is gone) plug-ins (PackinOne, lzfs, gfxEffect, LayerExDraw) | KiriKiri licence + krkrsdl3's publish-your-changes term (met by `Scripts/krkr2/patches/krkrsdl3`) |
| [xp3-brute](https://github.com/xmoezzz/xp3-brute/blob/0bc162ef1e5acc8dc2841d9aabe05a4b6467366a/Cargo.toml) native Hx reader (optional) | MIT per upstream manifest, xp3-brute contributors. Rust dependencies are pinned in `Engine/LocalHx/Cargo.lock`. |
| [GARbro](https://github.com/crskycode/GARbro) Cx and Hx algorithms (`Engine/cx_decrypt.*`, `Engine/shiori_hx.*`) | MIT, Copyright (C) 2014-2018 morkt |
| vcpkg dependencies: oniguruma, zlib, libpng, libwebp, libjpeg-turbo, libvorbis, opusfile, FreeType, plutovg, fmt, spdlog, lz4, xxHash, uchardet | BSD / IJG / FTL / MIT / zlib; uchardet used under MPL-1.1 |
| FFmpeg n8.0.3 (built by [shiori-ffmpeg](https://github.com/OWCramer/shiori-ffmpeg)) | LGPL-2.1+, linked statically; rebuild and relink with those scripts |

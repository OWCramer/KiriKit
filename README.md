# KiriKit

Shiori's KiriKiri engine: krkr2's core (KiriKiri 2 / KiriKiri Z) with Shiori's own environment, Metal compositor, audio, movies and host glue, for iOS and iPadOS, plus a Mac harness. Part of [Shiori](https://github.com/OWCramer/shiori).

It plays games you own. No game content, and no game-specific keys, are included: encrypted archives are opened with schemes built at run time from GARbro's public database or, for a KiriKiri Z (Hx) game it doesn't have, from the game's own executable.

## Layout

- `Engine/`: the engine, built with CMake into `ShioriKrkr.framework` (exporting only `shiorikrkr.h`).
- `Engine/HxKeys`: reads an Hx game's parameters from its executable, in Rust.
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

Needs Xcode 26 or later, CMake, Ninja, NASM, Bison 3.8 or later, and Rust with the iOS targets (`rustup target add aarch64-apple-ios aarch64-apple-ios-sim`). FFmpeg comes built from [shiori-ffmpeg](https://github.com/OWCramer/shiori-ffmpeg); the Mac harness needs a checkout of it beside this one, and `SHIORI_FFMPEG=<checkout>` builds against your own.

```sh
Scripts/krkr2/fetch.sh             # krkr2, krkrsdl3 and wamsoft plug-ins at pinned commits, Shiori's patches, vcpkg dependencies
Scripts/krkr2/build-framework.sh   # Mac harness, simulator and device; Vendor/ShioriKrkr.xcframework
Scripts/krkr2/run-harness.sh <game folder> <work folder>
```

To release, run the Release workflow with a version: it builds the engine, writes its checksum into `Package.swift`, and publishes it with the source it was built from.

## Hx games

An Hx archive needs its title's parameters. With a GARbro scheme (`cx_scheme_path`) the engine uses that. Without one it reads the executable named by `exe_name`, beside `data.xp3`, as data: nothing in it is run, and the parameters stay in memory. It has to be an ordinary 32-bit executable of at most 32 MB; one inside a DRM wrapper or a launcher isn't supported. When it doesn't open the archive, `shiorikrkr_start` returns `SHIORIKRKR_ERROR_SCHEME` and the log says why.

```sh
cargo test --locked --manifest-path Engine/HxKeys/Cargo.toml --target-dir build/hx-keys
```

## Licences

KiriKit's own code is under the [Mozilla Public License 2.0](LICENSE). It contains no code from AetherKrkr. Upstream code is fetched by `Scripts/krkr2/fetch.sh` and built from `Vendor/` with its own licence headers kept; KiriKit's changes to it are the patches in `Scripts/krkr2/patches`. The code derived from GARbro and xp3-brute is in `Engine/`.

| Component | Licence |
|---|---|
| [krkr2](https://github.com/2468785842/krkr2) at `3ac366c` (KiriKiri 2 / Z core and plug-ins) | KiriKiri licence (BSD-style) |
| [wamsoft plug-ins](https://github.com/wamsoft) (AlphaMovie, KAGParserEx, extrans, layerEx*, shrinkCopy) | KiriKiri licence; layerExImage includes CxImage (zlib-style) |
| [krkrsdl3](https://github.com/OWCramer/krkrsdl3) (a copy; the original is gone) plug-ins (PackinOne, lzfs, gfxEffect, LayerExDraw) | KiriKiri licence + krkrsdl3's publish-your-changes term (met by `Scripts/krkr2/patches/krkrsdl3`) |
| [GARbro](https://github.com/crskycode/GARbro) Cx and Hx algorithms (`Engine/cx_decrypt.*`, `Engine/shiori_hx.*`) | MIT, Copyright (C) 2014-2018 morkt |
| [xp3-brute](https://github.com/xmoezzz/xp3-brute) at `0bc162e`, executable reader (`Engine/HxKeys/src/recovery.rs`) | MIT (declared in its `Cargo.toml`), the xp3-brute contributors |
| Rust crates in `Engine/HxKeys/Cargo.lock` (RustCrypto, pelite, flate2 and their dependencies) | MIT, most of them alternatively Apache-2.0 |
| vcpkg dependencies: oniguruma, zlib, libpng, libwebp, libjpeg-turbo, libvorbis, opusfile, FreeType, plutovg, fmt, spdlog, lz4, xxHash, uchardet | BSD / IJG / FTL / MIT / zlib; uchardet used under MPL-1.1 |
| FFmpeg n8.0.3 (built by [shiori-ffmpeg](https://github.com/OWCramer/shiori-ffmpeg)) | LGPL-2.1+, linked statically; rebuild and relink with those scripts |

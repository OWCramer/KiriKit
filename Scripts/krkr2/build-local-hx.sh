#!/bin/bash
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, You can obtain one at
# https://mozilla.org/MPL/2.0/.

# Optional local-only Hx reader. The main build has no Rust dependency by default.
set -euo pipefail
cd "$(dirname "$0")/../.."
revision=0bc162ef1e5acc8dc2841d9aabe05a4b6467366a
if [[ ! -d Vendor/xp3-brute ]]; then
    git clone --no-checkout https://github.com/xmoezzz/xp3-brute.git Vendor/xp3-brute
    git -C Vendor/xp3-brute checkout --detach "$revision"
fi
if [[ "$(git -C Vendor/xp3-brute rev-parse HEAD)" != "$revision" ]]; then
    echo "Expected xp3-brute revision $revision in Vendor/xp3-brute" >&2
    exit 1
fi
python3 Scripts/krkr2/prepare-local-hx.py
export CARGO_TARGET_DIR="$PWD/build/local-hx"
export IPHONEOS_DEPLOYMENT_TARGET=17.0 MACOSX_DEPLOYMENT_TARGET=13.0
if [[ $# -eq 0 ]]; then set -- macos simulator device; fi
for slice in "$@"; do
    case "$slice" in
        macos) target=aarch64-apple-darwin ;;
        simulator) target=aarch64-apple-ios-sim ;;
        device) target=aarch64-apple-ios ;;
        *) echo "Unknown local Hx target: $slice" >&2; exit 2 ;;
    esac
    cargo build --locked --manifest-path Engine/LocalHx/Cargo.toml --target "$target" --release
done

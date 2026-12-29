#!/bin/bash
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, You can obtain one at
# https://mozilla.org/MPL/2.0/.
#
# Tests Engine/shiori_hx_keys.cpp on this Mac, with the address and undefined behaviour checkers.
# Needs Vendor/monocypher (fetch.sh).
#
#   Scripts/krkr2/test-hx-keys.sh [damaged games to try [number of the first]]
set -euo pipefail

export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
WORK="$ROOT/build/hx-keys-test"
MONOCYPHER="$ROOT/Vendor/monocypher/src"
FLAGS=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$MONOCYPHER")
mkdir -p "$WORK"
xcrun --sdk macosx clang "${FLAGS[@]}" -c "$MONOCYPHER/monocypher.c" -o "$WORK/monocypher.o"
xcrun --sdk macosx clang++ -std=c++17 -Wall -Wextra "${FLAGS[@]}" "$ROOT/Engine/tests/hx_keys_test.cpp" \
    "$ROOT/Engine/shiori_hx.cpp" "$ROOT/Engine/cx_decrypt.cpp" "$WORK/monocypher.o" -lz -o "$WORK/hx-keys-test"
"$WORK/hx-keys-test" "$@"

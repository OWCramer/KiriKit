#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
# If a copy of the MPL was not distributed with this file, You can obtain one at
# https://mozilla.org/MPL/2.0/.

"""Prepare the pinned native Hx reader without the desktop crate or its build script."""

from hashlib import sha256
from pathlib import Path

root = Path(__file__).resolve().parents[2]
src = root / 'Vendor/xp3-brute/src'
out = root / 'build/local-hx/sources'
out.mkdir(parents=True, exist_ok=True)


def select(file, digest, *ranges):
    # Ranges are inclusive and apply only to this exact revision. Review all
    # selected functions again before changing the dependency.
    data = (src / file).read_bytes()
    if sha256(data).hexdigest() != digest:
        raise SystemExit(f'Unexpected {file}. Check the xp3-brute revision.')
    lines = data.decode().splitlines(keepends=True)
    return ''.join(''.join(lines[first - 1:last]) for first, last in ranges)


# No CLI, GPU, emulation, wrapper handling, profile data or filesystem discovery.
error = select('error.rs', '2c7351e025237a34906f5c2c9f6b336f94e8779efc823cd5ad88fbce465f4706', (1, None))
native = select('hxv4_native.rs', 'bd81a4c9436dbe0c2a5846a38c2aec38fc69ac37596c619849db47163c3dc9f8', (1, None))
# Authenticated index parser, types and hash formatting only.
index = select('hxv4.rs', '20f2bd5d7850de13d0fb041a25551e8365db71aa1b79f1e17a984c091e28f167',
               (17, 17), (26, 27), (30, 30), (35, 44), (54, 60), (148, 197),
               (336, 584), (1425, 1432))
# The reader supplies a single image. Exclude the upstream container scanner,
# file-based entry points, wrapper normalizer and key export helpers.
image = select('krkr_exe.rs', '74b92f0e5245e79c0a4fda1cae58be9857ea38642240cc637420627ae902a34a',
               (13, 22), (24, 88), (190, 457), (574, 621), (644, 1238))
image = image.replace('fn analyze_pe_image(', 'pub(super) fn analyze_pe_image(')
image = image.replace('fn recover_hxv4_keys_from_analysis(', 'pub(super) fn recover_hxv4_keys_from_analysis(')
# Limit allocations before decompressing untrusted metadata.
image = image.replace('if packed != data.len()', 'if unpacked > 32 << 20 || packed != data.len()')
image = image.replace('decoder\n        .read_to_end', 'decoder.by_ref().take(unpacked as u64 + 1)\n        .read_to_end')
index = 'use std::collections::BTreeMap;\n' + index
index = index.replace('256 * 1024 * 1024', '32 * 1024 * 1024')
index = index.replace('decoder\n        .read_to_end', 'decoder.by_ref().take(expected as u64 + 1)\n        .read_to_end')

for name, source in [('error', error), ('hxv4_native', native), ('hxv4', index), ('image', image)]:
    if any(word in source for word in ('pe_normalize', 'steamstub', 'unicorn_engine', 'include_bytes!', 'std::fs')):
        raise SystemExit(f'Unexpected dependency in {name}')
    path = out / f'{name}.rs'
    if not path.exists() or path.read_text() != source:
        path.write_text(source)

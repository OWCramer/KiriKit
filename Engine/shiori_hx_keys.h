/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * https://mozilla.org/MPL/2.0/. */

// Recovers a KiriKiri Z title's Hx parameters from its own executable, for a game GARbro's
// database doesn't have. The executable is read as data, never run; nothing is kept here or
// written anywhere.
#pragma once

#include "cx_decrypt.h"
#include "shiori_hx.h"

#include <string>

namespace shiorikrkr {

enum class HxGame {
    NotHx,     // the archive isn't Hx
    Found,     // the parameters opened it
    Unreadable // it is Hx, but the executable doesn't open it
};

/// Fills `cx` and `hx` for the game in the folder `root` whose startup archive is `archive`, from
/// the executable `exe` beside it. `error` says why when Unreadable.
HxGame hxReadGame(const std::string &root, const std::string &archive, const std::string &exe, CxScheme &cx,
                  HxScheme &hx, std::string &error);

} // namespace shiorikrkr

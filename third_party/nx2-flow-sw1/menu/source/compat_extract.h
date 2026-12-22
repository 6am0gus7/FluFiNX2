// SPDX-License-Identifier: GPL-2.0-or-later

// The console's own modules for Switch games (nnCompatTrampoline, nnCompatThin, nnCompat), taken out of this program's memory to
// sdmc:/nx2-flow/compat/, where the game loader reads them. The console puts them only in the process of a Switch game (a program
// id of 0100...): started over one, the homebrew menu and what it starts have them mapped, never started. It is what the separate
// nx2-compat-extract does (compat_core.c is the same). Nothing is written but the files of the card, and they are the console's
// code: for the user's own card, never to be shared.
#pragma once

#include <string>

namespace CompatExtract {
struct State {
    bool running{}, finished{};
    int percent{};
    std::string error; // Why it wasn't done (finished, and not empty).
};
/// Starts taking them out, on a thread of its own. False, with `error`, when they aren't in this program's memory.
bool Start(std::string& error);
State Look();
/// Once finished: the thread let go.
void Clear();
} // namespace CompatExtract

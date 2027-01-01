// SPDX-License-Identifier: GPL-3.0-only
// The menu's sounds from the player's own Saturn BIOS, as WAV files which menu_sounds.h reads: for the installer's
// tool, not part of the game. The BIOS holds its sound driver, its instruments and its little tunes as one
// compressed block; the driver runs here on satrecomp's sound CPU and chip and plays each tune.
#pragma once

#include <string>

namespace port {

// Returns 0 when all eight were written; stderr says why not
int BiosSounds(const std::string &bios, const std::string &folder);

} // namespace port

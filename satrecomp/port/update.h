// SPDX-License-Identifier: GPL-3.0-only
// Updates of an installed game: GitHub is asked for the latest release (nothing about the player is sent), its installer
// is downloaded when the player says so, checked against the SHA-256 GitHub gives for it, and started once the game is left.
#pragma once

#include <string>

namespace port::update {

enum class State { Idle, Looking, UpToDate, Found, Loading, Ready, Failed };

// Whether this copy of the game can be updated: put there by the installer (installed.txt beside it), of a known version
bool Possible();
// Asks GitHub, on a thread of its own
void Look();
// Downloads the installer found
void Load();
// Starts the installer downloaded, which waits for the game to be gone; false if it could not
bool Start();
State Now();
std::string Version(); // the one found
std::string OwnVersion();
int Percent();         // of the download

} // namespace port::update

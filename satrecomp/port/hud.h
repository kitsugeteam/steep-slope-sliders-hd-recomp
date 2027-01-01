// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// The readout over the picture: what the game's sources set (runtime/game.h: lines of text as small panels,
// a diagram on a panel, circles over the picture) and a note of the port's own.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game.h"
#include "../recomp-common/frame_time.h"

namespace port {

// A line of the port's own, at the top (paused, the speed, a reset point set); empty: none
void SetHudNote(const std::string &text);
// Lines of the port's own besides (an online match's names, ping and delay: frontend_sdl.cpp); empty: none
void SetHudPortLines(const std::vector<satrecomp::HudLine> &lines);
// A panel drawn over everything else (an online match's menu, over the game that goes on: frontend_sdl.cpp), and
// HudPanelChanged when what it draws has changed; an empty function: none
void SetHudPanel(std::function<void(uint32_t *pixels, int width, int height)> panel);
void HudPanelChanged();
// The Frame time graph (the feature "frame_time_graph"; recomp-common/frame_time.h), in the top right corner while
// `graph` is given; told again when it has a new bar. nullptr: none
void SetHudFrameTime(const recomp::FrameTimeGraph *graph);
// The menu's button held (menu_hold.h): the word Settings at the top left, and under it, as wide as it, a bar `filled`
// from the left, both `strength` strong (0 to 1; 0: none)
void SetHudHold(float filled, float strength);
bool HudHoldShown();
// An achievement earned (runtime/game.h), told for a few seconds at the top right with a star, one after the other.
// StepHudToasts: at each frame, for their time and fading. TakeAchievementSound: one has just begun to show.
void AddAchievementToast(const std::string &title, const std::string &text);
// The same for a newer version of the game (port/update.h)
void AddUpdateToast(const std::string &title, const std::string &text);
void StepHudToasts();
bool TakeAchievementSound();
bool HudToastShown();
// (goes up when what is shown changes: the game's part or the note)
uint64_t HudShownSerial();
// Is there anything to show?
bool HudShows();

// Draws it over a picture (32-bit pixels, red in the low byte, alpha in the high one; over a picture that is
// all zeros this gives the readout alone, to be blended over the game's picture by its alpha)
void DrawHud(uint32_t *pixels, int width, int height);

} // namespace port

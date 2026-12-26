// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "LyricsPad.h"
#include "../Project/AppPreferences.h"

void LyricsPad::open()
{
    if (window != nullptr) { window->toFront(true); return; }
    window = std::make_unique<LyricsWindow>(getText(), prefs.lyricsFontSize, prefs.lyricsWindowState, mainScreen);
    window->onClose = [this] { close(); };
    auto& view = *window->getView();
    view.setLocked(prefs.lyricsLocked);
    view.onTextChanged     = [this](const juce::String& text) { onTextChanged(text); };
    view.onFontSizeChanged = [this](int size)                 { prefs.lyricsFontSize = size;   prefs.save(); };
    view.onLockChanged     = [this](bool locked)              { prefs.lyricsLocked   = locked; prefs.save(); };
}

void LyricsPad::close()
{
    if (window == nullptr) return;
    prefs.lyricsWindowState = window->getWindowStateAsString();
    prefs.save();
    window.reset();
}

void LyricsPad::showSong()
{
    if (window != nullptr)
        if (auto* view = window->getView()) view->setTextSilently(getText());
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "FloatingWindows.h"
#include "../Localisation.h"

FloatingWindow::FloatingWindow(const juce::String& title, int buttons, juce::Component& mainScreen)
    : DocumentWindow(title, juce::Colour(0xff1a1a1a), buttons), order(*this, mainScreen)
{
    setUsingNativeTitleBar(true);
}

void FloatingWindow::parentHierarchyChanged()
{
    DocumentWindow::parentHierarchyChanged();
    order.update();
}

void FloatingWindow::visibilityChanged()
{
    DocumentWindow::visibilityChanged();
    order.update();
}

void FloatingWindow::closeButtonPressed()
{
    if (auto close = onClose) close();   // この中で自分が消えるので、写してから呼ぶ
}

bool FloatingWindow::placeAt(const juce::String& savedState)
{
    auto state = savedState.trim();
    if (state.startsWithIgnoreCase("fs")) state = state.fromFirstOccurrenceOf(" ", false, false);   // 最大化の印
    const auto before = getBounds();
    if (state.isEmpty() || !restoreWindowStateFromString(state)) return false;
    if (!isResizable()) setSize(before.getWidth(), before.getHeight());

    auto visible = juce::Desktop::getInstance().getDisplays().getRectangleList(true);
    visible.clipTo(getBounds());
    const auto area = [](juce::Rectangle<int> r) { return (juce::int64) r.getWidth() * r.getHeight(); };
    if (area(visible.getBounds()) * 2 >= area(getBounds())) return true;
    setBounds(before);
    return false;
}

// ── プラグインの画面 ────────────────────────────────────────────────

PluginEditorWindow::PluginEditorWindow(juce::AudioPluginInstance& p, juce::Component& mainScreen)
    : FloatingWindow(p.getName(), closeButton | minimiseButton, mainScreen), plugin(p)
{
    editor = plugin.createEditorAndMakeActive();
    if (editor != nullptr)
    {
        setContentNonOwned(editor, true);
        setConstrainer(&constrainer);
        setResizable(editor->isResizable(), false);   // 固定の大きさの画面は、広げると崩れる
    }
    else
    {
        setResizable(false, false);
        auto note = std::make_unique<juce::Label>(juce::String(), tr(u8"このプラグインは独自エディタを持っていません"));
        note->setSize(360, 80);
        note->setJustificationType(juce::Justification::centred);
        note->setColour(juce::Label::textColourId, juce::Colours::white);
        setContentOwned(note.release(), true);
    }
    centreWithSize(getWidth(), getHeight());
}

PluginEditorWindow::~PluginEditorWindow()
{
    if (auto fn = onWillDestroy) fn(*this);
    if (editor == nullptr) return;
    setContentNonOwned(nullptr, false);
    plugin.editorBeingDeleted(editor);   // 消す前に知らせる決まり
    delete editor;
}

juce::ComponentBoundsConstrainer* PluginEditorWindow::Constrainer::getWrappedConstrainer() const
{
    return window.editor != nullptr ? window.editor->getConstrainer() : nullptr;
}

juce::BorderSize<int> PluginEditorWindow::Constrainer::getAdditionalBorder() const
{
    juce::BorderSize<int> frame;
    if (auto* peer = window.getPeer())
        if (const auto size = peer->getFrameSizeIfPresent()) frame = *size;
    return frame.addedTo(window.getContentComponentBorder());
}

// ── ピアノロール ────────────────────────────────────────────────────

PianoRollWindow::PianoRollWindow(MidiClip& c, const juce::String& name, double bpm, double firstShown, juce::Component& mainScreen)
    : FloatingWindow("Piano Roll - " + name, closeButton | minimiseButton, mainScreen),
      clip(c), editor(std::make_unique<PianoRollEditor>(c, bpm, firstShown))
{
    setResizable(true, false);
    editor->setSize(900, 520);
    setContentNonOwned(editor.get(), true);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    editor->grabKeyboardFocus();   // 一度クリックしなくても、開いてすぐキーが効くように
}

PianoRollWindow::~PianoRollWindow()
{
    setContentNonOwned(nullptr, false);
}

// ── 歌詞パッド ──────────────────────────────────────────────────────

LyricsWindow::LyricsWindow(const juce::String& text, int fontSize, const juce::String& savedState, juce::Component& mainScreen)
    : FloatingWindow(tr(u8"歌詞パッド"), allButtons, mainScreen), view(std::make_unique<LyricsView>(text, fontSize))
{
    setResizable(true, false);
    view->setSize(460, 640);
    setContentNonOwned(view.get(), true);
    setResizeLimits(240, 200, 16384, 16384);
    centreWithSize(getWidth(), getHeight());
    const bool placed = placeAt(savedState);
    setVisible(true);
   #if JUCE_MAC
    juce::ignoreUnused(placed);
   #else
    if (placed && savedState.trim().startsWithIgnoreCase("fs")) setFullScreen(true);
   #endif
}

LyricsWindow::~LyricsWindow()
{
    setContentNonOwned(nullptr, false);
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "InlineNameEditor.h"

void InlineNameEditor::open(juce::Component& parent, juce::Rectangle<int> bounds, const juce::String& text, const Look& look,
                            std::function<void(const juce::String&)> onCommit)
{
    close(true);
    committed = std::move(onCommit);
    editor    = std::make_unique<juce::TextEditor>();
    editor->setBounds(bounds);
    editor->setText(text, juce::dontSendNotification);
    editor->setFont(juce::FontOptions(11.0f));
    editor->setColour(juce::TextEditor::backgroundColourId, look.background);
    editor->setColour(juce::TextEditor::textColourId,       look.text);
    editor->setColour(juce::TextEditor::highlightColourId,  juce::Colour(0xff5a8aaa));
    editor->setColour(juce::TextEditor::outlineColourId,    look.outline);
    editor->setBorder({ 1, 1, 1, 1 });
    editor->onReturnKey = [this] { close(true); };
    editor->onEscapeKey = [this] { close(false); };
    editor->onFocusLost = [this] { close(true); };
    parent.addAndMakeVisible(*editor);
    editor->grabKeyboardFocus();
    editor->selectAll();
}

void InlineNameEditor::close(bool commit)
{
    if (editor == nullptr) return;
    const auto closing = std::exchange(editor, nullptr);   // 決めた後の処理や、消える時のフォーカスの移動で、もう一度呼ばれてもよいように
    const auto done    = std::exchange(committed, nullptr);
    if (commit && done) done(closing->getText());
}

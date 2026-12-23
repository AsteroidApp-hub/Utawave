// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "OpenDialog.h"
#include "../Localisation.h"

// 「Utawave について」: 版の番号と、使っているソフトのライセンス
class AboutDialog : public juce::Component
{
public:
    AboutDialog()
    {
        addLabel(title,     "Utawave",                                              28.0f, juce::Colours::white, juce::Font::bold);
        addLabel(version,   tr(u8"バージョン ") + ProjectInfo::versionString,       13.0f, juce::Colour(0xffb0b6bd));
        addLabel(copyright, tr(u8"© 2025-2026 Utawave"),                            12.0f, juce::Colour(0xff8a9097));
        addLabel(heading,   tr(u8"ライセンス情報 / 利用しているオープンソース"),    13.0f, juce::Colours::white, juce::Font::bold);
        heading.setJustificationType(juce::Justification::centredLeft);

        licenses.setMultiLine(true);
        licenses.setReadOnly(true);
        licenses.setCaretVisible(false);
        licenses.setScrollbarsShown(true);
        licenses.setFont(juce::FontOptions(11.5f));
        licenses.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1c1e22));
        licenses.setColour(juce::TextEditor::textColourId,       juce::Colour(0xffd0d4d8));
        licenses.setColour(juce::TextEditor::outlineColourId,    juce::Colour(0xff3a3d42));
        licenses.setText(licenseText(), juce::dontSendNotification);
        addAndMakeVisible(licenses);

        closeButton.setButtonText(tr(u8"閉じる"));
        closeButton.onClick = [this] { closeDialog(*this); };
        addAndMakeVisible(closeButton);
        setSize(560, 540);
    }

    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2c30)); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16);
        title.setBounds(area.removeFromTop(40));
        version.setBounds(area.removeFromTop(22).withTrimmedTop(2));
        copyright.setBounds(area.removeFromTop(22).withTrimmedTop(2));
        heading.setBounds(area.removeFromTop(36).withTrimmedTop(16));
        closeButton.setBounds(area.removeFromBottom(34).removeFromRight(100));
        licenses.setBounds(area.withTrimmedTop(6).withTrimmedBottom(8));
    }

private:
    void addLabel(juce::Label& l, const juce::String& text, float size, juce::Colour colour, int style = juce::Font::plain)
    {
        l.setText(text, juce::dontSendNotification);
        l.setFont(juce::FontOptions(size, style));
        l.setColour(juce::Label::textColourId, colour);
        l.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(l);
    }

    static juce::String licenseText()
    {
    juce::String t;
    t << tr(u8"Utawave © 2025-2026\n");
    t << tr(u8"本アプリは AGPL v3 ライセンスの下で配布されています。\n")
      << tr(u8"ソースコードは公式サイトで公開しています。\n")
      << "  https://utawave.com\n\n";

    t << tr(u8"── 免責事項 ──\n")
      << tr(u8"本ソフトウェアは無料で「現状のまま」提供されます。万一、使用（または使用できないこと）により損害が生じた場合でも、作者は責任を負いかねます。大切なデータはバックアップしてください。(詳細は AGPL v3 第15条・第16条)\n\n");

    t << tr(u8"開発を応援する (寄付):\n")
      << "  " << tr(u8"https://donate.stripe.com/8x29ATdTI6g07vo49S38404") << "\n\n";

    t << tr(u8"── 利用しているサードパーティ ライブラリ ──\n\n");

    t << "JUCE Framework\n"
      << tr(u8"  Copyright (c) Raw Material Software Limited.\n")
      << tr(u8"  AGPL v3 (非商用 / オープンソース利用)\n\n");

    t << "LAME (libmp3lame)\n"
      << tr(u8"  Copyright (c) The LAME project (http://lame.sourceforge.net/).\n")
      << tr(u8"  GNU LGPL v2.0 or later\n\n");

    t << "r8brain-free-src\n"
      << tr(u8"  Copyright (c) Aleksey Vaneev.  MIT License\n\n");

    t << tr(u8"ASIO Interface Technology  (Windows ビルド時のみ、任意)\n")
      << tr(u8"  ASIO is a trademark and software of\n")
      << tr(u8"  Steinberg Media Technologies GmbH.\n")
      << tr(u8"  デュアルライセンス (Steinberg ASIO License または GPL v3)\n")
      << tr(u8"  本プロジェクトでは GPL v3 の選択肢で利用\n");

        return t;
    }

    juce::Label      title, version, copyright, heading;
    juce::TextEditor licenses;
    juce::TextButton closeButton;
};

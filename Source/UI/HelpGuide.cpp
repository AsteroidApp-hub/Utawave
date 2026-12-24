// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "HelpGuide.h"
#include "Notice.h"
#include "../Localisation.h"

namespace HelpGuide
{
// 日本語だけは、名前に言語が付かない (help.html・サイトの /guide.html)
static bool isJapanese() { return Localisation::getSavedLanguage() == Localisation::Language::Japanese; }

juce::File bundledFile()
{
    const auto app = juce::File::getSpecialLocation(juce::File::currentApplicationFile);
    const juce::File folders[] {
       #if JUCE_MAC
        app.getChildFile("Contents/Resources"),
       #endif
        app.getSiblingFile("Docs"),       // Windows: exe の隣の Docs
        app.getParentDirectory(),         // 以前の置き場所: exe の隣
        app };
    juce::StringArray names { "help.html" };
    if (! isJapanese()) names.insert(0, "help." + Localisation::getSavedLanguageCode() + ".html");

    for (auto& folder : folders)
        for (auto& name : names)
            if (const auto f = folder.getChildFile(name); f.existsAsFile()) return f;
    return {};
}

// ブラウザに渡すファイル
static juce::File fileForBrowser()
{
    const auto guide = bundledFile();
   #if defined(UTAWAVE_MS_STORE)
    // パッケージの中のファイルは、ほかのアプリ (ブラウザ) から読めないことがあるので、一時フォルダへ写したものを開く。
    // 写せなければ元のファイルのまま試す
    juce::MemoryBlock data;
    if (guide.existsAsFile() && guide.loadFileAsData(data))
    {
        const auto copy = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("utawave-" + guide.getFileName());
        if (copy.replaceWithData(data.getData(), data.getSize())) return copy;
    }
   #endif
    return guide;
}

void open(const juce::String& anchor)
{
    const auto guide = fileForBrowser();
    if (! guide.existsAsFile())
    {
        // 同梱のガイドが無い (Windows で zip を展開せずに中の exe を直接起動すると、exe だけが取り出される) 時は、
        // 公式サイトのガイドを開く。同じ anchor は無いので先頭を開く
        const juce::String folder = isJapanese() ? juce::String() : Localisation::getSavedLanguageCode() + "/";
        if (! juce::URL("https://utawave.com/" + folder + "guide.html").launchInDefaultBrowser())
            Notice::warn(tr(u8"使い方ドキュメント"), tr(u8"ドキュメントファイル (help.html) が見つかりませんでした。"));
        return;
    }
    if (anchor.isEmpty()) { guide.startAsProcess(); return; }

    // 「#場所」を付けて OS に渡すと、ファイルとしてブラウザへ渡されて # から後が消える (Mac / Windows とも)。
    // そこで、すぐに移動するだけのページを書いて開き、ブラウザ自身に移動させる
    const auto target = juce::URL(guide).toString(false) + "#" + anchor;
    const auto hop    = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("utawave-help-goto.html");
    const bool written = hop.replaceWithText(
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=" + target + "\">"
        "<title>Utawave Help</title></head>"
        "<body style=\"font-family:sans-serif;background:#222;color:#ddd\">"
        "<p><a style=\"color:#7ab8e8\" href=\"" + target + "\">Open the guide</a></p>"
        "</body></html>");
    (written ? hop : guide).startAsProcess();
}
}

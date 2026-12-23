// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 書き出しダイアログのユニットテスト (画面に載せずに作り、ボタンの onClick を直接呼ぶ)
//   ・トラック書き出し側で外したチェックが、2 ミックスの対象に影響しない

#include <JuceHeader.h>
#include "../Source/Export/ExportDialog.h"
#include "../Source/Export/ExportFileNames.h"
#include "../Source/Localisation.h"

namespace
{

class ExportDialogTests : public juce::UnitTest
{
public:
    ExportDialogTests() : juce::UnitTest("Export dialog") {}

    template <typename T>
    static T* findButton(juce::Component& root, const juce::String& text)
    {
        for (auto* c : root.getChildren())
        {
            if (auto* b = dynamic_cast<T*>(c); b != nullptr && b->getButtonText() == text) return b;
            if (auto* b = findButton<T>(*c, text)) return b;
        }
        return nullptr;
    }

    void runTest() override
    {
        beginTest("tracks unticked for stems stay in the 2-mix");
        ExportDialog::Context ctx;
        ctx.defaultBaseName = "mix";
        ctx.defaultFolder   = juce::File::getSpecialLocation(juce::File::tempDirectory);
        ctx.projectEndSec   = 4.0;
        for (int i : { 0, 2, 3 })
        {
            ExportDialog::TrackInfo t;
            t.index = i;
            t.name  = "Track-" + juce::String(i);
            ctx.tracks.push_back(t);
        }
        ExportDialog dlg(ctx);
        std::vector<int> got;
        int calls = 0;
        dlg.onExport = [&](const ExportEngine::Options& o) { got = o.selectedTrackIndices; ++calls; };

        auto* tick   = findButton<juce::ToggleButton>(dlg, "Track-2");
        auto* mix    = findButton<juce::TextButton>(dlg, tr(u8"ミックスダウン"));
        auto* stems  = findButton<juce::TextButton>(dlg, tr(u8"トラック書き出し"));
        auto* go     = findButton<juce::TextButton>(dlg, tr(u8"書き出し"));
        expect(tick != nullptr && mix != nullptr && stems != nullptr && go != nullptr, "buttons exist");
        if (tick == nullptr || mix == nullptr || stems == nullptr || go == nullptr) return;

        stems->setToggleState(true, juce::sendNotificationSync);
        tick->setToggleState(false, juce::dontSendNotification);
        go->onClick();
        expect(got == std::vector<int> { 0, 3 }, "stems use the ticks");

        mix->setToggleState(true, juce::sendNotificationSync);
        go->onClick();
        expect(got == std::vector<int> { 0, 2, 3 }, "2-mix uses every track");
        expectEquals(calls, 2);
        testAiffDepth();
        testFileNames();
    }

    // 同じ名前のトラックを何度書き出しても、すべて別のファイルになる
    void testFileNames()
    {
        beginTest("file names: tracks with the same name never share a file");
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("UtawaveExportNames", "");
        dir.createDirectory();
        juce::StringArray all;
        for (int pass = 0; pass < 4; ++pass)
        {
            ExportFileNames names(true);
            for (const char* n : { "A", "a", "A (2)", "B", "A" })
            {
                const auto f = names.pick(dir, n, ".wav");
                expect(! f.exists(), "would overwrite " + f.getFileName());
                expect(! all.contains(f.getFileName(), true), "used twice: " + f.getFileName());
                all.add(f.getFileName());
            }
            for (int i = all.size() - 5; i < all.size(); ++i) dir.getChildFile(all[i]).replaceWithText("x");
        }
        expect(all[0] == "A.wav" && all[1] == "a (2).wav" && all[2] == "A (3).wav", all.joinIntoString(" "));

        // 上書きする設定でも、曲で使っている音声と、同じ回の別のトラックは上書きしない
        ExportFileNames over(false);
        over.protect(dir.getChildFile("B.wav"));
        expect(over.pick(dir, "A", ".wav").getFileName() == "A.wav");
        expect(over.pick(dir, "A", ".wav").getFileName() == "A (2).wav");
        expect(over.pick(dir, "b", ".wav").getFileName() == "b (2).wav");
        dir.deleteRecursively();
    }

    // AIFF は 32bit float で書けない → 24bit に切り替わり、WAV に戻すと 32bit に戻る
    void testAiffDepth()
    {
        beginTest("AIFF: 32 bit float is not offered, WAV gets it back");
        ExportDialog::Context ctx;
        ctx.defaultFolder = juce::File::getSpecialLocation(juce::File::tempDirectory);
        ctx.projectEndSec = 4.0;
        ctx.projectBits   = 32;
        ExportDialog::TrackInfo t; t.index = 0; t.name = "A";
        ctx.tracks.push_back(t);
        ExportDialog dlg(ctx);
        ExportEngine::Options got;
        dlg.onExport = [&] (const ExportEngine::Options& o) { got = o; };
        auto* go = findButton<juce::TextButton>(dlg, tr(u8"書き出し"));
        juce::ComboBox *format = nullptr, *depth = nullptr;
        std::function<void(juce::Component&)> visit = [&] (juce::Component& c)
        {
            for (auto* k : c.getChildren())
            {
                if (auto* b = dynamic_cast<juce::ComboBox*>(k))
                {
                    if (b->getNumItems() > 1 && b->getItemText(1) == "AIFF") format = b;
                    if (b->indexOfItemId(24) >= 0 && b->indexOfItemId(32) >= 0) depth = b;
                }
                visit(*k);
            }
        };
        visit(dlg);
        expect(go != nullptr && format != nullptr && depth != nullptr, "controls exist");
        if (go == nullptr || format == nullptr || depth == nullptr) return;

        go->onClick();
        expectEquals(got.bitDepth, 32);
        format->setSelectedId(2, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 24);
        expect(got.dither, "dither is on again for 24 bit");
        expect(! depth->isItemEnabled(32), "32 cannot be picked for AIFF");
        format->setSelectedId(1, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 32);
        expect(! got.dither, "no dither for float");
        format->setSelectedId(2, juce::sendNotificationSync);
        depth->setSelectedId(16, juce::sendNotificationSync);   // 自分で選んだ値は戻さない
        format->setSelectedId(1, juce::sendNotificationSync);
        go->onClick();
        expectEquals(got.bitDepth, 16);
    }
};

static ExportDialogTests exportDialogTests;

} // namespace

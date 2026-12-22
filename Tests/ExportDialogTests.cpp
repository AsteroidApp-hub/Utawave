// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 書き出しダイアログのユニットテスト (画面に載せずに作り、ボタンの onClick を直接呼ぶ)
//   ・トラック書き出し側で外したチェックが、2 ミックスの対象に影響しない

#include <JuceHeader.h>
#include "../Source/Export/ExportDialog.h"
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
    }
};

static ExportDialogTests exportDialogTests;

} // namespace

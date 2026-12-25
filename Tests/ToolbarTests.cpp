// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — ツールバー / マスターパネルのユニットテスト (画面に載せずに作る)
//   ・端数のあるテンポを開いて何も変えずに確定しても、値が丸められない
//   ・マスター音量の読み込みは表示だけを変え、変更の通知を出さない
//   ・折りたたんだマスターパネルでは INS のチップを出さない

#include <JuceHeader.h>
#include "../Source/UI/Toolbar.h"
#include "../Source/UI/MasterPanel.h"
#include "../Source/VST/PluginChain.h"

namespace
{
template <typename Fn>
void forEachChild(juce::Component& root, Fn&& fn)
{
    for (auto* c : root.getChildren()) { fn(*c); forEachChild(*c, fn); }
}

class ToolbarTests : public juce::UnitTest
{
public:
    ToolbarTests() : juce::UnitTest("Toolbar and master panel") {}

    static juce::Label* findLabel(juce::Component& root, const juce::String& suffix)
    {
        juce::Label* found = nullptr;
        forEachChild(root, [&](juce::Component& c)
        {
            if (auto* l = dynamic_cast<juce::Label*>(&c); l != nullptr && l->getText().endsWith(suffix)) found = l;
        });
        return found;
    }

    void runTest() override
    {
        beginTest("confirming the tempo without a change keeps the exact value");
        {
            TransportBar bar;
            std::vector<double> sent;
            bar.onBpmChanged = [&](double b) { sent.push_back(b); };
            bar.setBpm(119.666);
            auto* label = findLabel(bar, "BPM");
            expect(label != nullptr, "tempo label");
            if (label == nullptr) return;
            expectEquals(label->getText(), juce::String("119.67 BPM"));
            label->setText("119.67", juce::sendNotificationSync);
            expect(sent.empty(), "the shown value typed back is not a change");
            expectEquals(label->getText(), juce::String("119.67 BPM"), "the unit is put back");
            label->setText("119.7", juce::sendNotificationSync);
            expect(sent.size() == 1 && std::abs(sent[0] - 119.7) < 1e-9, "a new value is sent");
            label->setText("5", juce::sendNotificationSync);
            expect(sent.size() == 1, "out of range is ignored");
            expectEquals(label->getText(), juce::String("119.7 BPM"), "and the old value is shown again");
            bar.setBpm(120.0);
            expectEquals(label->getText(), juce::String("120 BPM"), "whole numbers have no decimals");
            bar.setBpm(100.0);
            expectEquals(label->getText(), juce::String("100 BPM"), "trailing zeros of a whole number stay");
        }

        beginTest("loading the master volume updates the panel without reporting a change");
        {
            MasterPanel panel;
            int changes = 0;
            double gain = 0.0;
            panel.onMasterGainChanged = [&](double g) { ++changes; gain = g; };
            panel.setGainDb(-7.5);
            expect(findLabel(panel, "-7.5 dB") != nullptr, "the value is shown");
            expectEquals(changes, 0, "no change is reported");
            juce::Slider* fader = nullptr;
            forEachChild(panel, [&](juce::Component& c) { if (auto* s = dynamic_cast<juce::Slider*>(&c)) fader = s; });
            expect(fader != nullptr && std::abs(fader->getValue() + 7.5) < 0.05, "the fader moves");
            if (fader != nullptr) fader->setValue(-6.0, juce::sendNotificationSync);
            expect(changes == 1 && std::abs(gain - 0.5012) < 0.001, "moving the fader reports the gain");
        }

        beginTest("master strip: right fader, full travel, peak reset and compact modes");
        {
            PluginChain chain;
            MasterPanel panel;
            panel.setSize(155, 812);
            panel.setPluginChain(&chain);
            juce::Slider* fader = nullptr;
            juce::TextButton* reset = nullptr;
            forEachChild(panel, [&](juce::Component& c)
            {
                if (auto* s = dynamic_cast<juce::Slider*>(&c)) fader = s;
                if (auto* b = dynamic_cast<juce::TextButton*>(&c); b && b->getButtonText() == "RESET") reset = b;
            });
            expect(fader != nullptr && reset != nullptr);
            if (fader == nullptr || reset == nullptr) return;
            expect(fader->getX() > panel.getWidth() / 2);
            expect(fader->getMinimum() == -60 && fader->getMaximum() == 6);
            expect(fader->getPositionOfValue(6) >= 18 && fader->getPositionOfValue(-60) <= fader->getHeight() - 18);
            expect(fader->isDoubleClickReturnEnabled() && fader->getDoubleClickReturnValue() == 0);
            auto snapshot = [&](const juce::String& name)
            {
                auto image = panel.createComponentSnapshot(panel.getLocalBounds(), true, 2.0f);
                expect(image.isValid());
                const auto dir = juce::SystemStats::getEnvironmentVariable("UTAWAVE_MASTER_IMAGE", {});
                if (dir.isNotEmpty())
                {
                    juce::FileOutputStream out(juce::File(dir).getChildFile(name + ".png"));
                    expect(out.openedOk() && out.setPosition(0) && out.truncate().wasOk()
                           && juce::PNGImageFormat().writeImageToStream(image, out));
                }
                return image;
            };
            snapshot("silent");
            panel.setLevels(-8, -11, -19, -21, -2, -3);
            snapshot("master");
            panel.setGainDb(-6.0);
            panel.setLevels(-8, -11, -19, -21, -0.1f, -3);
            panel.setLevels(-8, -11, -19, -21, 0, -3);
            const auto clip = snapshot("clip");
            int resets = 0;
            panel.onResetPeakHold = [&] { ++resets; };
            reset->onClick();
            const auto cleared = snapshot("cleared");
            expectEquals(resets, 1);
            expect(clip.getPixelAt(18, clip.getHeight() - 36) != cleared.getPixelAt(18, cleared.getHeight() - 36));
            const int previous = fader->getHeight();
            panel.setInsertSlotsVisible(false);
            expect(fader->getHeight() > previous);
            panel.setSize(155, 400);
            panel.setGainDb(6.0);
            snapshot("compact");
            panel.setCollapsed(true);
            panel.setSize(MasterPanel::kCollapsedWidth, 400);
            expect(! fader->isVisible() && ! reset->isVisible());
            snapshot("collapsed");
        }

        beginTest("insert slots stay hidden while the master panel is collapsed");
        {
            PluginChain chain;
            MasterPanel panel;
            panel.setSize(200, 600);
            panel.setPluginChain(&chain);
            auto visibleChips = [&]
            {
                int n = 0;
                forEachChild(panel, [&](juce::Component& c)
                { if (dynamic_cast<juce::TextButton*>(&c) != nullptr && c.isVisible()) ++n; });
                return n;
            };
            panel.setCollapsed(false);
            panel.setInsertSlotsVisible(false);
            const int without = visibleChips();
            panel.setInsertSlotsVisible(true);
            expect(visibleChips() > without, "chips appear in the open panel");
            panel.setInsertSlotsVisible(false);
            panel.setCollapsed(true);
            const int collapsed = visibleChips();
            panel.setInsertSlotsVisible(true);
            expectEquals(visibleChips(), collapsed, "no chips appear while collapsed");
            panel.setCollapsed(false);
            expect(visibleChips() > without, "they appear once the panel is opened");
        }
    }
};

ToolbarTests toolbarTests;
} // namespace

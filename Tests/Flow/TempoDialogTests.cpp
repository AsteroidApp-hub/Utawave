// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// テンポまわりの小さな設定画面 (BPM / 拍子 / メトロノーム) を、本物の画面で開いて操作するテスト

#include "FlowCommon.h"

namespace
{
juce::DialogWindow* dialog(const char* title)
{
    for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* d = dynamic_cast<juce::DialogWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)))
            if (d->isVisible() && d->getName() == juce::String::fromUTF8(title)) return d;
    return nullptr;
}
template <typename T> T* part(juce::DialogWindow* d, int nth = 0)
{
    if (d == nullptr || d->getContentComponent() == nullptr) return nullptr;
    for (auto* c : d->getContentComponent()->getChildren())
        if (auto* t = dynamic_cast<T*>(c); t != nullptr && nth-- == 0) return t;
    return nullptr;
}
void press(juce::DialogWindow* d, const char* text)
{
    for (int i = 0; auto* b = part<juce::TextButton>(d, i); ++i)
        if (b->getButtonText() == juce::String::fromUTF8(text)) { b->triggerClick(); break; }
    settle();
}
constexpr const char* kBpm = u8"BPM の設定"; constexpr const char* kMeter = u8"拍子の設定"; constexpr const char* kClick = u8"メトロノーム設定";
}

class TempoDialogTests : public FlowTest
{
public:
    TempoDialogTests() : FlowTest("tempo dialogs") {}

    void runTest() override
    {
        App a;
        const auto file = projectPath("Tempo");
        expect(a.mc.createNewProject(file, kSr, 24));
        auto& ruler = a.timeline().getRuler();
        auto& s = a.settings();
        auto bpmAt = [&](double sec, double wanted, const char* button)
        {
            ruler.onEditBpm(sec); settle();
            auto* d = dialog(kBpm);
            expect(d != nullptr, "opens"); if (d == nullptr) return 0.0;
            auto* slider = part<juce::Slider>(d);
            const double shown = slider->getValue();
            slider->setValue(wanted); press(d, button);
            expect(dialog(kBpm) == nullptr, "closes");
            return shown;
        };
        auto meterAt = [&](int bar, int n, int d2, const char* button, int insertAtBar = 0)
        {
            ruler.onEditMeter(bar); settle();
            auto* d = dialog(kMeter);
            expect(d != nullptr, "opens"); if (d == nullptr) return juce::String();
            auto* num = part<juce::ComboBox>(d, 0); auto* den = part<juce::ComboBox>(d, 1); auto* at = part<juce::Slider>(d);
            const auto shown = juce::String((int) at->getValue()) + ": " + num->getText() + "/" + den->getText();
            num->setSelectedId(n); den->setSelectedId(d2);
            if (insertAtBar > 0) at->setValue(insertAtBar);
            press(d, button);
            expect(dialog(kMeter) == nullptr, "closes");
            return shown;
        };

        beginTest("tempo of the whole song");
        expectEquals(bpmAt(0.0, 90.0, u8"キャンセル"), 120.0);
        expect(s.initialBpm == 120.0 && ! a.undo().canUndo(), "cancel changes nothing");
        bpmAt(0.0, 90.0, u8"挿入");
        expectEquals(s.initialBpm, 90.0); expect(s.bpmChanges.empty() && a.dirty());
        a.pressUndo(); expectEquals(s.initialBpm, 120.0); a.pressRedo(); expectEquals(s.initialBpm, 90.0);

        beginTest("a tempo change on the way, then changed again at the same place");
        bpmAt(8.0, 140.0, u8"挿入"); bpmAt(4.0, 100.0, u8"挿入");
        expect(s.bpmChanges.size() == 2 && s.bpmChanges[0].timeSec == 4.0 && s.bpmChanges[1].bpm == 140.0, "kept in order");
        expectEquals(bpmAt(8.0, 150.0, u8"挿入"), 140.0, "shows the tempo there");
        expect(s.bpmChanges.size() == 2 && s.bpmChanges[1].bpm == 150.0, "replaced, not added");
        a.pressUndo(); a.pressUndo(); a.pressUndo(); expect(s.bpmChanges.empty()); a.pressRedo(); expectEquals((int) s.bpmChanges.size(), 1);

        beginTest("meter: the first bar is the song's, others are changes");
        expectEquals(meterAt(1, 3, 4, u8"キャンセル"), juce::String("1: 4/4")); expectEquals(s.meterNumerator, 4);
        meterAt(1, 3, 4, u8"挿入"); expect(s.meterNumerator == 3 && s.meterChanges.empty());
        meterAt(9, 5, 8, u8"挿入"); meterAt(9, 7, 8, u8"挿入", 5);
        expect(s.meterChanges.size() == 2 && s.meterChanges[0].barIndex == 4 && s.meterChanges[0].numerator == 7 && s.meterChanges[1].numerator == 5, "in order, at the bar typed in");
        expectEquals(meterAt(9, 6, 8, u8"挿入"), juce::String("9: 5/8")); expectEquals((int) s.meterChanges.size(), 2);
        if (s.meterChanges.size() != 2) return;   // 以下は 2 つあることが前提
        a.pressUndo(); expectEquals(s.meterChanges[1].numerator, 5);
        s.meterChanges[1] = { 8, 13, 32 };   // 一覧に無い拍子 (MIDI 取り込み)
        expectEquals(meterAt(9, 13, 32, u8"キャンセル"), juce::String("9: 13/32"));

        beginTest("while recording: tempo and meter stay as they are");
        auto* t = a.addTrack(); a.arm(t);
        a.pressRecord(); expect(waitFor([&] { return a.recording(); }));
        ruler.onEditBpm(0.0); ruler.onEditMeter(1); settle();
        expect(dialog(kBpm) == nullptr && dialog(kMeter) == nullptr);
        a.pressStop(); expect(waitFor([&] { return ! a.recording(); }));

        beginTest("click settings without a click track go straight to the engine");
        auto& e = a.engine();
        a.toolbar().onMetronomeSettings(); settle();
        auto* d = dialog(kClick); expect(d != nullptr); if (d == nullptr) return;
        part<juce::Slider>(d, 0)->setValue(-12.0, juce::sendNotificationSync); part<juce::Slider>(d, 1)->setValue(-0.5, juce::sendNotificationSync);
        part<juce::ComboBox>(d)->setSelectedId(3, juce::sendNotificationSync); part<juce::ToggleButton>(d)->setToggleState(! e.getMetronome().getAccent(), juce::sendNotificationSync);
        expectWithinAbsoluteError(e.getMetronome().getVolume(), juce::Decibels::decibelsToGain(-12.0f) * 0.5f, 1.0e-4f);
        expect(e.getMetronome().getPan() == -0.5f && e.getMetronome().getSound() == 2);

        beginTest("with a click track both sides follow each other");
        a.headers().onAddClickTrack(); pump(30);
        auto* click = a.tracks().getClickTrack(); expect(click != nullptr); if (click == nullptr) return;
        expectWithinAbsoluteError(part<juce::Slider>(d, 0)->getValue(), -7.0, 0.05, "the window shows the new track's volume");
        part<juce::Slider>(d, 0)->setValue(-20.0, juce::sendNotificationSync); part<juce::Slider>(d, 1)->setValue(0.25, juce::sendNotificationSync); part<juce::ComboBox>(d)->setSelectedId(5, juce::sendNotificationSync);
        const bool accent = ! click->isClickAccent();
        part<juce::ToggleButton>(d)->setToggleState(accent, juce::sendNotificationSync);
        expectWithinAbsoluteError(click->getVolume(), -20.0f, 0.01f);
        expect(click->getPan() == 0.25f && click->getClickSound() == 4 && click->isClickAccent() == accent && e.getMetronome().getSound() == 4);
        click->setVolume(-3.0f); a.headers().onTrackChanged();
        expectWithinAbsoluteError(part<juce::Slider>(d, 0)->getValue(), -3.0, 0.05, "follows the fader");
        d->exitModalState(0); pump(60); expect(dialog(kClick) == nullptr);
        click->setVolume(-4.0f); a.headers().onTrackChanged();   // 閉じた後に触っても落ちない
        a.pressSave();
        expectNoDialog("after the tempo dialogs");
    }
};
static TempoDialogTests tempoDialogTests;

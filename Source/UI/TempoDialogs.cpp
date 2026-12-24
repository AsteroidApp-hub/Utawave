// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TempoDialogs.h"
#include "OpenDialog.h"
#include "../AppSettings.h"
#include "../Edit/MusicEditor.h"
#include "../Localisation.h"

namespace
{
// 小さな設定画面の共通部分 (暗い背景・白い見出し)
struct SmallDialog : juce::Component
{
    void addLabel(juce::Label& l, const juce::String& text)
    {
        l.setText(text, juce::dontSendNotification);
        l.setColour(juce::Label::textColourId, juce::Colours::white);
        addAndMakeVisible(l);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2a2a)); }
};

// 下に「挿入 / キャンセル」が並ぶ画面。どちらを押しても閉じる
struct InsertDialog : SmallDialog
{
    juce::TextButton insertBtn, cancelBtn;

    void addButtons(std::function<void()> insert)
    {
        insertBtn.setButtonText(tr(u8"挿入"));
        cancelBtn.setButtonText(tr(u8"キャンセル"));
        addAndMakeVisible(insertBtn);
        addAndMakeVisible(cancelBtn);
        insertBtn.onClick = [this, insert] { insert(); close(); };
        cancelBtn.onClick = [this] { close(); };
    }
    void layoutButtons(int y)
    {
        const int btnW = 100, btnH = 26, gap = 8;
        const int x = (getWidth() - btnW * 2 - gap) / 2;
        insertBtn.setBounds(x, y, btnW, btnH);
        cancelBtn.setBounds(x + btnW + gap, y, btnW, btnH);
    }
    void close() { closeDialog(*this); }
};

class MetronomeSettings : public SmallDialog
{
public:
    juce::Label  volLabel, panLabel, soundLabel, accentLabel;
    juce::Slider volSlider, panSlider;
    juce::ComboBox soundCombo;
    juce::ToggleButton accentBtn;
    std::function<void(float)> onVol;
    std::function<void(float)> onPan;
    std::function<void(int)>   onSound;
    std::function<void(bool)>  onAccent;

    MetronomeSettings(float curVol, float curPan, int curSound, bool curAccent)
    {
        addLabel(volLabel,    tr(u8"音量"));
        addLabel(panLabel,    tr(u8"パン"));
        addLabel(soundLabel,  tr(u8"音色"));
        addLabel(accentLabel, tr(u8"アクセント"));

        addAndMakeVisible(volSlider);
        volSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        volSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 18);
        // 音量はトラックフェーダーと同じ dB 表記にする (0.22 のような線形値は分かりにくい)。
        // 内部の線形ボリュームとの対応: トラック同期式 metronomeVolume = decibelsToGain(dB)*0.5 の
        // 逆変換で表示 dB = gainToDecibels(metronomeVolume * 2) とし、フェーダーの dB と一致させる。
        volSlider.setRange(-60.0, 6.0, 0.1);
        volSlider.setNumDecimalPlacesToDisplay(1);
        volSlider.setTextValueSuffix(" dB");
        volSlider.setValue(juce::Decibels::gainToDecibels(
                               juce::jmax(1.0e-4f, curVol) * 2.0f, -60.0f),
                           juce::dontSendNotification);
        volSlider.onValueChange = [this] {
            const float v = (float) juce::Decibels::decibelsToGain(
                                volSlider.getValue(), -60.0) * 0.5f;
            if (onVol) onVol(v);
        };

        addAndMakeVisible(panSlider);
        panSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        panSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 18);
        panSlider.setRange(-1.0, 1.0, 0.01);
        panSlider.setValue(curPan);
        panSlider.setDoubleClickReturnValue(true, 0.0);
        panSlider.onValueChange = [this] { if (onPan) onPan((float)panSlider.getValue()); };

        addAndMakeVisible(soundCombo);
        soundCombo.addItem("Beep",    1);
        soundCombo.addItem("Stick",   2);
        soundCombo.addItem("Cowbell", 3);
        soundCombo.addItem("Wood",    4);
        soundCombo.addItem("Tick",    5);
        soundCombo.addItem("Bell",    6);
        soundCombo.setSelectedId(curSound + 1, juce::dontSendNotification);
        soundCombo.onChange = [this] { if (onSound) onSound(soundCombo.getSelectedId() - 1); };

        accentBtn.setButtonText(tr(u8"頭の拍を強くする"));
        accentBtn.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
        accentBtn.setToggleState(curAccent, juce::dontSendNotification);
        accentBtn.onClick = [this] { if (onAccent) onAccent(accentBtn.getToggleState()); };
        addAndMakeVisible(accentBtn);

        setSize(320, 180);
    }
    // 外部 (CLICK トラックのフェーダー等) からの変更をダイアログ表示へ反映する。
    // dontSendNotification なのでコールバックは発火せず無限ループにならない。
    void pullValues(float volLinear, float pan, int sound, bool accent)
    {
        volSlider.setValue(juce::Decibels::gainToDecibels(
                               juce::jmax(1.0e-4f, volLinear) * 2.0f, -60.0f),
                           juce::dontSendNotification);
        panSlider.setValue(pan, juce::dontSendNotification);
        soundCombo.setSelectedId(sound + 1, juce::dontSendNotification);
        accentBtn.setToggleState(accent, juce::dontSendNotification);
    }
    void resized() override
    {
        int y = 10;
        volLabel.setBounds(8, y, 80, 20);
        volSlider.setBounds(90, y, 220, 20); y += 28;
        panLabel.setBounds(8, y, 80, 20);
        panSlider.setBounds(90, y, 220, 20); y += 28;
        soundLabel.setBounds(8, y, 80, 22);
        soundCombo.setBounds(90, y, 220, 22); y += 30;
        accentLabel.setBounds(8, y, 80, 22);
        accentBtn.setBounds(90, y, 220, 22);
    }
};

class BpmDialog : public InsertDialog
{
public:
    juce::Label  timeLabel, bpmLabel;
    juce::Slider bpmSlider;
    std::function<void(double)> onInsert;  // bpm
    BpmDialog(double t0, double bpm0, bool atSongStart)
    {
        int mins = (int)t0 / 60;
        double s = t0 - mins * 60;
        juce::String tt = juce::String::formatted("%d:%06.3f", mins, s);
        addLabel(timeLabel, tr(u8"位置  ") + tt + (atSongStart ? tr(u8"  (曲頭)") : juce::String()));
        addLabel(bpmLabel,  tr(u8"BPM"));

        addAndMakeVisible(bpmSlider);
        bpmSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        bpmSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
        // 範囲外のテンポ (MIDI 取り込み等) を黙って 20〜300 に丸めて書き込まないよう範囲を広げる
        bpmSlider.setRange(juce::jmin(20.0, bpm0), juce::jmax(300.0, bpm0), 0.01);
        bpmSlider.setValue(bpm0);
        bpmSlider.setNumDecimalPlacesToDisplay(2);

        addButtons([this] { if (onInsert) onInsert(bpmSlider.getValue()); });

        setSize(380, 160);
    }
    void resized() override
    {
        int y = 10;
        timeLabel.setBounds(8, y, 360, 22); y += 30;
        bpmLabel.setBounds(8, y, 50, 22);
        bpmSlider.setBounds(60, y, 300, 22); y += 36;
        layoutButtons(y);
    }
};

class MeterDialog : public InsertDialog
{
public:
    juce::Label  barLabel, numLabel, denLabel;
    juce::Slider barSlider;
    juce::ComboBox numCombo, denCombo;
    std::function<void(int, int, int)> onInsert;  // bar, num, den
    MeterDialog(int curBar, int n0, int d0)
    {
        addLabel(barLabel, tr(u8"小節"));
        addLabel(numLabel, tr(u8"分子"));
        addLabel(denLabel, tr(u8"分母"));

        addAndMakeVisible(barSlider);
        barSlider.setSliderStyle(juce::Slider::IncDecButtons);
        barSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 80, 22);
        barSlider.setRange(1, 999, 1);
        barSlider.setValue(curBar);

        addAndMakeVisible(numCombo);
        // 今の拍子が一覧に無い (MIDI 取り込みの 13/8 や 7/32 等) と何も選ばれず、
        // そのまま挿入すると 0 拍子が書き込まれていたため、今の値も一覧に入れる
        for (int i = 1; i <= juce::jmax(12, n0); ++i) numCombo.addItem(juce::String(i), i);
        numCombo.setSelectedId(n0 >= 1 ? n0 : 4, juce::dontSendNotification);

        addAndMakeVisible(denCombo);
        std::vector<int> dens { 1, 2, 4, 8, 16, 32, 64 };
        if (d0 >= 1 && std::find(dens.begin(), dens.end(), d0) == dens.end()) dens.push_back(d0);
        std::sort(dens.begin(), dens.end());
        for (int v : dens) denCombo.addItem(juce::String(v), v);
        denCombo.setSelectedId(d0 >= 1 ? d0 : 4, juce::dontSendNotification);

        addButtons([this]
        {
            if (onInsert) onInsert((int) barSlider.getValue(), numCombo.getSelectedId(), denCombo.getSelectedId());
        });

        setSize(360, 180);
    }
    void resized() override
    {
        int y = 10;
        barLabel.setBounds(8, y, 50, 22);
        barSlider.setBounds(60, y, 280, 22); y += 30;
        numLabel.setBounds(8, y, 50, 22);
        numCombo.setBounds(60, y, 280, 22); y += 30;
        denLabel.setBounds(8, y, 50, 22);
        denCombo.setBounds(60, y, 280, 22); y += 36;
        layoutButtons(y);
    }
};

}

// ── メトロノーム ────────────────────────────────────────────────────

void MetronomeDialog::open(const Click& now)
{
    auto* page = new MetronomeSettings(now.volume, now.pan, now.sound, now.accent);
    page->onVol    = [this](float v) { onVolume(v); };
    page->onPan    = [this](float p) { onPan(p); };
    page->onSound  = [this](int s)   { onSound(s); };
    page->onAccent = [this](bool on) { onAccent(on); };
    shown = page;
    openDialog(page, tr(u8"メトロノーム設定"));
}

void MetronomeDialog::show(const Click& now)
{
    if (auto* page = dynamic_cast<MetronomeSettings*>(shown.getComponent())) page->pullValues(now.volume, now.pan, now.sound, now.accent);
}

// ── テンポと拍子 ────────────────────────────────────────────────────

void TempoDialogs::openBpm(MusicEditor& music, const AppSettings& settings, double at)
{
    if (music.refuseWhileRecording()) return;
    double bpm = settings.bpmAtTime(at);
    for (auto& c : settings.bpmChanges)   // すぐ近くに変化点があれば、それを直す
        if (std::abs(c.timeSec - at) < 0.001) { bpm = c.bpm; break; }

    auto* page = new BpmDialog(at, bpm, /*atSongStart*/ at < 0.001);
    page->onInsert = [&music, at](double newBpm) { music.setBpmAt(at, newBpm); };
    openDialog(page, tr(u8"BPM の設定"));
}

void TempoDialogs::openMeter(MusicEditor& music, const AppSettings& settings, int bar)
{
    if (music.refuseWhileRecording()) return;
    int numerator = settings.meterNumerator, denominator = settings.meterDenominator;
    for (auto& m : settings.meterChanges)   // この小節に変化点があれば、それを直す
        if (m.barIndex == bar - 1) { numerator = m.numerator; denominator = m.denominator; break; }

    auto* page = new MeterDialog(bar, numerator, denominator);
    page->onInsert = [&music](int chosenBar, int n, int d) { music.setMeterAt(chosenBar, n, d); };
    openDialog(page, tr(u8"拍子の設定"));
}

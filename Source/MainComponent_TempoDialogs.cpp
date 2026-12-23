// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// テンポ・拍子・マーカーの変更 (Undo できる) と、小さな設定画面 (メトロノーム / BPM / 拍子)

#include "MainComponent.h"
#include "Localisation.h"
#include <algorithm>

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

    // 画面を開く (dlg は開いた画面が持つ)
    static void open(juce::Component* dlg, const juce::String& title)
    {
        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(dlg);
        opts.dialogTitle = title;
        opts.dialogBackgroundColour = juce::Colour(0xff2a2a2a);
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = false;
        opts.launchAsync();
    }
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
    void close()
    {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState(0);
    }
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

class BpmDlg : public InsertDialog
{
public:
    juce::Label  timeLabel, bpmLabel;
    juce::Slider bpmSlider;
    std::function<void(double)> onInsert;  // bpm
    BpmDlg(double t0, double bpm0, bool atSongStart)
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

class MeterDlg : public InsertDialog
{
public:
    juce::Label  barLabel, numLabel, denLabel;
    juce::Slider barSlider;
    juce::ComboBox numCombo, denCombo;
    std::function<void(int, int, int)> onInsert;  // bar, num, den
    MeterDlg(int curBar, int n0, int d0)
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

// メトロノーム設定: 音量・パン・音色・アクセント
void MainComponent::showMetronomeSettings()
{
    auto* dlg = new MetronomeSettings(
        audioEngine.getMetronomeVolume(),
        audioEngine.getMetronomePan(),
        audioEngine.getMetronomeSound(),
        audioEngine.getMetronomeAccent());

    // CLICK トラックがあれば、ダイアログの変更はトラック側に書き戻して両者を一致させる
    // (トラックのフェーダー (dB) / パン / 音色 / ACC の UI も追従する)。トラックが無い時は
    // 従来どおりエンジンへ直接反映する (CLICK ボタンだけでメトロノームを使うケース)。
    auto apply = [this](auto toTrack, auto toEngine)
    {
        if (auto* ct = trackManager.getClickTrack())
        {
            toTrack(*ct);
            syncClickTrackToEngine();      // エンジン + CLICK ボタン + ダイアログ pull (冪等)
            trackHeaderPanel.refresh();    // フェーダー UI を追従
            markProjectDirty();
        }
        else toEngine();
    };
    dlg->onVol = [this, apply](float v)
    {
        // 線形ボリューム v → トラックの dB (フェーダーと同じスケール: trackDb = gainToDecibels(v*2))
        apply([v](Track& t) { t.setVolume(juce::Decibels::gainToDecibels(juce::jmax(1.0e-4f, v) * 2.0f, -60.0f)); },
              [this, v] { audioEngine.setMetronomeVolume(v); });
    };
    dlg->onPan = [this, apply](float p)
    {
        apply([p](Track& t) { t.setPan(p); }, [this, p] { audioEngine.setMetronomePan(p); });
    };
    dlg->onSound = [this, apply](int sound)
    {
        apply([sound](Track& t) { t.setClickSound(sound); }, [this, sound] { audioEngine.setMetronomeSound(sound); });
    };
    dlg->onAccent = [this, apply](bool on)
    {
        apply([on](Track& t) { t.setClickAccent(on); }, [this, on] { audioEngine.setMetronomeAccent(on); });
    };

    // CLICK トラックのフェーダー等 → ダイアログへの追従経路を登録 (閉じれば SafePointer が no-op 化)
    metronomeDlgPull = [safe = juce::Component::SafePointer<MetronomeSettings>(dlg)]
                       (float v, float p, int s, bool a)
    {
        if (auto* d = safe.getComponent()) d->pullValues(v, p, s, a);
    };

    SmallDialog::open(dlg, tr(u8"メトロノーム設定"));
}

// ルーラーの Tempo 行から開く BPM の設定
void MainComponent::showTempoDialog(double clickedTime)
{
    if (isRecording) { showTempoLockedMessage(); return; }
    // 既存の BPM 変更点があれば編集、なければ新規挿入
    double curBpm = appSettings.bpmAtTime(clickedTime);
    // 厳密一致でなくても近傍の既存変更（±1ms）を編集対象に
    for (auto& bc : appSettings.bpmChanges)
        if (std::abs(bc.timeSec - clickedTime) < 0.001) { curBpm = bc.bpm; break; }

    const bool atSongStart = clickedTime < 0.001;
    auto* dlg = new BpmDlg(clickedTime, curBpm, atSongStart);

    dlg->onInsert = [this, clickedTime, atSongStart](double newBpm)
    {
        if (isRecording) { showTempoLockedMessage(); return; }
        if (! (newBpm > 0.0)) return;
        if (atSongStart) { setSongBpm(newBpm); return; }
        editMusic([=](MusicState& music)
        {
            auto& list = music.bpmChanges;
            const auto same = std::find_if(list.begin(), list.end(), [=](const BpmChange& c) { return std::abs(c.timeSec - clickedTime) < 0.001; });
            if (same != list.end()) same->bpm = newBpm;
            else                    list.push_back({ clickedTime, newBpm });
        });
    };
    SmallDialog::open(dlg, tr(u8"BPM の設定"));
}

// ルーラーの Meter 行から開く拍子の設定
void MainComponent::showMeterDialog(int clickedBar)
{
    if (isRecording) { showTempoLockedMessage(); return; }
    // 拍子設定: クリックした小節 + 分子/分母 + 挿入
    int curN = appSettings.meterNumerator, curD = appSettings.meterDenominator;
    // 既にこの小節に変更が入っていれば、その拍子を初期値に
    for (auto& mc : appSettings.meterChanges)
        if (mc.barIndex == clickedBar - 1) { curN = mc.numerator; curD = mc.denominator; break; }

    auto* dlg = new MeterDlg(clickedBar, curN, curD);
    dlg->onInsert = [this](int bar, int n, int d)
    {
        if (isRecording) { showTempoLockedMessage(); return; }
        if (n < 1 || d < 1) return;
        editMusic([=](MusicState& music)
        {
            const int index = bar - 1;
            if (index <= 0) { music.meterNumerator = n; music.meterDenominator = d; return; }   // 曲の頭
            auto& list = music.meterChanges;
            const auto same = std::find_if(list.begin(), list.end(), [=](const MeterChange& c) { return c.barIndex == index; });
            if (same != list.end()) *same = { index, n, d };
            else                    list.push_back({ index, n, d });
        });
    };
    SmallDialog::open(dlg, tr(u8"拍子の設定"));
}

// ── 変更と Undo ─────────────────────────────────────────────────────

MusicState MainComponent::captureMusicState() const
{
    return MusicState::of(appSettings, timelineView.getMarkers());
}

void MainComponent::applyMusicState(const MusicState& music)
{
    music.writeTo(appSettings);
    bpm = music.initialBpm;
    toolbar.setBpm(bpm);
    timelineView.setBpm(bpm);
    timelineView.setMarkers(music.markers);
    timelineView.setAppSettings(appSettings);
    audioEngine.setMetronomeBpm(bpm);
    audioEngine.setMetronomeBeatsPerBar(appSettings.meterNumerator);
    audioEngine.setAppSettings(appSettings);
    if (! isPlaying) showTime(playPosition);   // 止まっていても、同じ秒の小節番号が変わる
    markProjectDirty();
    timelineView.repaint();   // refresh() だと、追加したばかりのマーカーの名前の入力欄が閉じることがある
}

void MainComponent::pushMusicUndo(const MusicState& before, const MusicState& after, bool newTransaction)
{
    if (before == after) return;
    if (newTransaction) undoManager.beginNewTransaction();
    undoManager.perform(new EditActions::SnapshotAction<MusicState>(before, after, [this](const MusicState& music) { applyMusicState(music); }));
}

void MainComponent::pushMusicUndo(const MusicState& before)
{
    pushMusicUndo(before, captureMusicState());
}

// ルーラーでのドラッグ・削除など。ルーラーの側で反映は済んでいる (曲の頭のテンポと拍子は変わらない)
void MainComponent::pushMusicUndoFromLists(const TimelineRuler::EditLists& before, const TimelineRuler::EditLists& after)
{
    const auto with = [music = captureMusicState()](const TimelineRuler::EditLists& lists)
    {
        auto changed = music;
        changed.bpmChanges   = lists.bpmChanges;
        changed.meterChanges = lists.meterChanges;
        changed.markers      = lists.markers;
        return changed;
    };
    pushMusicUndo(with(before), with(after));
}

void MainComponent::editMusic(const std::function<void(MusicState&)>& change)
{
    const auto before = captureMusicState();
    auto after = before;
    change(after);
    std::sort(after.bpmChanges.begin(), after.bpmChanges.end(), [](const BpmChange& a, const BpmChange& b) { return a.timeSec < b.timeSec; });
    std::sort(after.meterChanges.begin(), after.meterChanges.end(), [](const MeterChange& a, const MeterChange& b) { return a.barIndex < b.barIndex; });
    pushMusicUndo(before, after);
}

// 曲の頭のテンポ (ツールバーの数字 / タップ / テンポの検出)
void MainComponent::setSongBpm(double newBpm)
{
    if (isRecording)
    {
        toolbar.setBpm(bpm);   // 入力した数字を元へ戻す
        showTempoLockedMessage();
        return;
    }
    editMusic([newBpm](MusicState& music) { music.initialBpm = newBpm; });
}

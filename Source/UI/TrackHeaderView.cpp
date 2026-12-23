// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 左のトラック欄の 1 トラック分: 部品の組み立て・値の反映・配置

#include "TrackHeaderView.h"
#include "ActionMenu.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../VST/PluginChain.h"

namespace
{
    void styleButton(juce::TextButton& b, juce::Colour on = AppColours::accent, juce::Colour onText = juce::Colours::white)
    {
        b.setColour(juce::TextButton::buttonColourId,   AppColours::buttonBg);
        b.setColour(juce::TextButton::buttonOnColourId, on);
        b.setColour(juce::TextButton::textColourOffId,  AppColours::textDim);
        b.setColour(juce::TextButton::textColourOnId,   onText);
        b.setWantsKeyboardFocus(false);
    }
    void styleBox(juce::ComboBox& b)
    {
        b.setColour(juce::ComboBox::backgroundColourId, AppColours::buttonBg);
        b.setColour(juce::ComboBox::textColourId,       AppColours::text);
        b.setColour(juce::ComboBox::arrowColourId,      AppColours::textDim);
        b.setColour(juce::ComboBox::outlineColourId,    AppColours::separator);
        b.setWantsKeyboardFocus(false);
    }
    void styleSmallLabel(juce::Label& l, juce::Justification where, juce::Colour colour = AppColours::textDim)
    {
        l.setFont(juce::FontOptions(10.0f));
        l.setColour(juce::Label::textColourId, colour);
        l.setJustificationType(where);
        l.setWantsKeyboardFocus(false);
    }
    // Shift+Option+クリック: 選択中のトラックをまとめて切り替える
    bool batchKeys()
    {
        const auto mods = juce::ModifierKeys::currentModifiers;
        return mods.isShiftDown() && mods.isAltDown();
    }
}

// 部品を足す順番 = 重なりの順番と、キーボード / 読み上げで回る順番
TrackHeaderView::TrackHeaderView(Track& t) : InsertRack(*this, Track::insertSlotCount, insSlotH), track(t)
{
    setOpaque(true);   // 全面を塗るので、下を合成しなくてよい (トラックが多い時の描画が軽くなる)

    buildName();
    buildToggles();
    buildLanesButton();
    buildMix();
    buildInput();

    setRackChain(&track.getPluginChain());
    track.getPluginChain().onChainChanged = [safe = juce::Component::SafePointer<TrackHeaderView>(this)]
    {
        juce::MessageManager::callAsync([safe]
        {
            if (safe == nullptr) return;
            safe->rebuildChips();
            safe->resized();
            safe->repaint();
            safe->changed();   // 入力モニターの返しにも、今のプラグインを通し直す
        });
    };
    rebuildChips();
    buildBadge();

    if (track.isMidiTrack())       buildMidi();
    if (track.isClickTrack())      buildClick();
    if (track.isAppCaptureTrack()) buildApp();
    if (track.isFolderTrack())     buildFolder();
    showValues();
}

// トラックは先に消えていることがあるので、ここで track に触らない
TrackHeaderView::~TrackHeaderView() = default;

void TrackHeaderView::listen(std::initializer_list<juce::Component*> parts)
{
    for (auto* c : parts) c->addMouseListener(this, false);
}

void TrackHeaderView::edit(std::function<void()> change)
{
    if (onEditUndoable) onEditUndoable(std::move(change));
    else                change();
    showValues();
    changed();
}

// ── 組み立て ────────────────────────────────────────────────────────

void TrackHeaderView::buildName()
{
    nameLabel.setFont(juce::FontOptions(13.0f));
    nameLabel.setColour(juce::Label::textColourId, AppColours::textBright);
    nameLabel.setEditable(false, true, false);   // ダブルクリックで編集 (1 回のクリックは選択)
    nameLabel.setWantsKeyboardFocus(false);
    nameLabel.onTextChange = [this]
    {
        const auto name = nameLabel.getText().trim();
        if (name.isEmpty() || name == track.getName())   // 空にしたら元の名前に戻す
            nameLabel.setText(track.getName(), juce::dontSendNotification);
        else
            edit([this, name] { track.setName(name); });
    };
    addAndMakeVisible(nameLabel);
    listen({ &nameLabel });
}

void TrackHeaderView::buildToggles()
{
    const auto add = [this](juce::TextButton& b, juce::Colour on, juce::Colour onText, std::function<void(bool)> click)
    {
        styleButton(b, on, onText);
        b.setClickingTogglesState(true);
        b.onClick = [&b, click = std::move(click)] { click(b.getToggleState()); };
        addAndMakeVisible(b);
        listen({ &b });
    };
    add(muteBtn, juce::Colour(0xffffaa00), juce::Colours::black, [this](bool on)
    {
        if (batchKeys() && onMuteBatch) callCopied(onMuteBatch, on);
        else                            edit([this, on] { track.setMuted(on); });
    });
    add(soloBtn, juce::Colour(0xff44aaff), juce::Colours::black, [this](bool on)
    {
        if (batchKeys() && onSoloBatch) callCopied(onSoloBatch, on);
        else                            edit([this, on] { track.setSoloed(on); });
    });
    add(recBtn, AppColours::recRed, juce::Colours::white, [this](bool on)
    {
        track.setRecArmed(on);
        changed();
    });
    add(monBtn, juce::Colour(0xff44cc88), juce::Colours::white, [this](bool on)
    {
        track.setInputMonitor(on);
        if (onInputMonitorChanged) onInputMonitorChanged(on);
        changed();
    });
}

void TrackHeaderView::buildLanesButton()
{
    styleButton(lanesBtn);
    lanesBtn.setClickingTogglesState(true);
    lanesBtn.setTooltip(tr(u8"テイク（録り直し）レーンの表示 / 非表示。録り直すと前のテイクはここに残ります"));
    lanesBtn.onClick = [this]
    {
        track.setLanesCollapsed(!lanesBtn.getToggleState());
        changed();
    };
    addAndMakeVisible(lanesBtn);
    listen({ &lanesBtn });
}

void TrackHeaderView::buildMix()
{
    const auto add = [this](juce::Slider& s, double lowest, double highest, double step, juce::Colour thumb, juce::Colour line)
    {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        s.setRange(lowest, highest, step);
        s.setDoubleClickReturnValue(true, 0.0);
        s.setColour(juce::Slider::backgroundColourId, AppColours::meterBg);
        s.setColour(juce::Slider::trackColourId,      line);
        s.setColour(juce::Slider::thumbColourId,      thumb);
        s.setWantsKeyboardFocus(false);
        addAndMakeVisible(s);
        listen({ &s });
    };
    add(volSlider, -60.0, 6.0, 0.1,  AppColours::accent,       AppColours::separator);
    add(panSlider, -1.0,  1.0, 0.01, AppColours::textDim,      AppColours::separator);
    add(revSlider,  0.0,  1.0, 0.01, juce::Colour(0xff66aadd), juce::Colour(0xff3a5566));

    // 音量は右に数値を出す (クリックで入力)
    volSlider.setNumDecimalPlacesToDisplay(1);
    volSlider.setTextValueSuffix(" dB");
    volSlider.setTextBoxStyle(juce::Slider::TextBoxRight, /*readOnly*/ false, 50, 12);
    volSlider.setColour(juce::Slider::textBoxTextColourId,       AppColours::text);
    volSlider.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    volSlider.setColour(juce::Slider::textBoxOutlineColourId,    juce::Colours::transparentBlack);
    volSlider.setColour(juce::Slider::textBoxHighlightColourId,  AppColours::accent.withAlpha(0.3f));
    for (auto* child : volSlider.getChildren())
        if (auto* number = dynamic_cast<juce::Label*>(child))
        {
            number->setFont(juce::FontOptions(9.5f));
            number->setWantsKeyboardFocus(false);   // ここにキーが残ると、↑↓ でトラックを選ぶ代わりに音量が変わる
        }

    wireMixSlider(volSlider, [this] { return track.getVolume(); },     [this](float v) { track.setVolume(v); });
    wireMixSlider(panSlider, [this] { return track.getPan(); },        [this](float v) { track.setPan(v); });
    wireMixSlider(revSlider, [this] { return track.getReverbSend(); }, [this](float v) { track.setReverbSend(v); });
}

// 動かしている間は音にだけすぐ反映し、離した時に「最初の値 → 最後の値」を 1 回の Undo にする。
// 数値の入力とダブルクリックは、その場で 1 回の Undo
void TrackHeaderView::wireMixSlider(juce::Slider& s, std::function<float()> get, std::function<void(float)> set)
{
    s.onDragStart = [this, get] { mixDragging = true; mixDragBefore = get(); };
    s.onValueChange = [this, &s, set]
    {
        const float v = (float) s.getValue();
        if (mixDragging) { set(v); changed(); }
        else             edit([set, v] { set(v); });
    };
    s.onDragEnd = [this, get, set]
    {
        mixDragging = false;
        const float after = get();
        if ((float) mixDragBefore == after) return;
        set((float) mixDragBefore);   // 変える前の値を記録できるように、いったん戻す
        edit([set, after] { set(after); });
    };
}

void TrackHeaderView::buildInput()
{
    inputLabel.setText("In:", juce::dontSendNotification);
    styleSmallLabel(inputLabel, juce::Justification::centredRight);
    addAndMakeVisible(inputLabel);

    styleBox(inputChBox);
    inputChBox.setTooltip(tr(u8"このトラックに録音する入力（マイク）を選びます"));
    inputChBox.onChange = [this]
    {
        const int id = inputChBox.getSelectedId();
        if (id <= 0) return;   // 一覧を作り直している途中
        track.setInputChannel(id >= 1000 ? id - 1000 : id - 1);
        changed();
    };
    addAndMakeVisible(inputChBox);
    listen({ &inputLabel, &inputChBox });
}

void TrackHeaderView::buildBadge()
{
    stereoBadge.setText(track.isStereo() ? "stereo" : "mono", juce::dontSendNotification);
    styleSmallLabel(stereoBadge, juce::Justification::centredRight, AppColours::textDim.withAlpha(0.6f));
    stereoBadge.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    addAndMakeVisible(stereoBadge);
    listen({ &stereoBadge });
}

void TrackHeaderView::buildMidi()
{
    const auto add = [this](juce::TextButton& b, std::function<void()> shift)
    {
        styleButton(b);
        b.onClick = [this, shift = std::move(shift)] { edit(shift); };
        addAndMakeVisible(b);
        listen({ &b });
    };
    add(octDownBtn,  [this] { track.setOctaveShift(track.getOctaveShift() - 1); });
    add(octUpBtn,    [this] { track.setOctaveShift(track.getOctaveShift() + 1); });
    add(semiDownBtn, [this] { track.setSemitoneTranspose(track.getSemitoneTranspose() - 1); });
    add(semiUpBtn,   [this] { track.setSemitoneTranspose(track.getSemitoneTranspose() + 1); });

    styleSmallLabel(midiInfoLabel, juce::Justification::centred);
    addAndMakeVisible(midiInfoLabel);
    listen({ &midiInfoLabel });

    styleButton(waveformBtn);
    waveformBtn.onClick = [this]
    {
        if (std::exchange(waveformRightClickHandled, false)) return;
        if (juce::ModifierKeys::currentModifiers.isCommandDown()) toggleSynth();
        else edit([this] { track.setSynthWaveform((track.getSynthWaveform() + 1) % 3); });
    };
    addAndMakeVisible(waveformBtn);
    listen({ &waveformBtn });
}

void TrackHeaderView::toggleSynth()
{
    edit([this] { track.setSynthEnabled(!track.isSynthEnabled()); });
}

void TrackHeaderView::buildClick()
{
    clickSoundBox.addItemList({ "Beep", "Stick", "Cowbell", "Wood", "Tick", "Bell" }, 1);
    styleBox(clickSoundBox);
    clickSoundBox.onChange = [this]
    {
        track.setClickSound(clickSoundBox.getSelectedId() - 1);
        changed();
    };
    addAndMakeVisible(clickSoundBox);

    styleButton(clickAccentBtn);
    clickAccentBtn.setClickingTogglesState(true);
    clickAccentBtn.setTooltip(tr(u8"アクセント (Accent): 小節頭の 1 拍目だけ強めに鳴らす"));
    clickAccentBtn.onClick = [this]
    {
        track.setClickAccent(clickAccentBtn.getToggleState());
        changed();
    };
    addAndMakeVisible(clickAccentBtn);

    // ½ と x2 はどちらか一方だけ。もう一度押すと普通の速さ
    const auto addRate = [this](juce::TextButton& b, int rate)
    {
        styleButton(b);
        b.onClick = [this, rate]
        {
            track.setClickRate(track.getClickRate() == rate ? 0 : rate);
            showClickRate();
            changed();
        };
        addAndMakeVisible(b);
    };
    addRate(clickHalfBtn, 1);
    addRate(clickDoubleBtn, 2);
    listen({ &clickSoundBox, &clickAccentBtn, &clickHalfBtn, &clickDoubleBtn });
}

void TrackHeaderView::buildApp()
{
    appSelectBtn.setColour(juce::TextButton::buttonColourId,  juce::Colour(0xff3a3a3a));
    appSelectBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    appSelectBtn.setTooltip(tr(u8"取り込むアプリを選びます (音を再生中のアプリが表示されます)"));
    appSelectBtn.setWantsKeyboardFocus(false);
    appSelectBtn.onClick = [this] { showAppSelectMenu(); };
    addAndMakeVisible(appSelectBtn);
    listen({ &appSelectBtn });
}

// テイクの代わりに、中のトラックを開閉するボタンにする
void TrackHeaderView::buildFolder()
{
    lanesBtn.setTooltip(tr(u8"フォルダを開閉します (閉じると中のトラックが隠れます)"));
    lanesBtn.onClick = [this]
    {
        track.setFolderOpen(lanesBtn.getToggleState());
        showFolderState();
        changed();
    };
}

// ── 今の値を反映 ────────────────────────────────────────────────────

void TrackHeaderView::refresh()
{
    showValues();
    populateInputChannelBox();
    resized();
    repaint();
}

void TrackHeaderView::showValues()
{
    constexpr auto quiet = juce::dontSendNotification;
    if (!nameLabel.isBeingEdited()) nameLabel.setText(track.getName(), quiet);
    muteBtn.setToggleState(track.isMuted(),       quiet);
    soloBtn.setToggleState(track.isSoloed(),      quiet);
    recBtn .setToggleState(track.isRecArmed(),    quiet);
    monBtn .setToggleState(track.isInputMonitor(), quiet);
    volSlider.setValue(track.getVolume(),     quiet);
    panSlider.setValue(track.getPan(),        quiet);
    revSlider.setValue(track.getReverbSend(), quiet);

    if (track.isFolderTrack()) showFolderState();
    else                       lanesBtn.setToggleState(!track.isLanesCollapsed(), quiet);
    if (track.isMidiTrack())
    {
        showTranspose();
        showWaveform();
    }
    if (track.isClickTrack())
    {
        clickSoundBox.setSelectedId(track.getClickSound() + 1, quiet);
        clickAccentBtn.setToggleState(track.isClickAccent(), quiet);
        showClickRate();
    }
    if (track.isAppCaptureTrack())
        appSelectBtn.setButtonText(track.getAppCaptureExe().isNotEmpty() ? track.getAppCaptureExe() : tr(u8"アプリを選択…"));
}

void TrackHeaderView::showTranspose()
{
    const int total = track.getTotalTransposeSemitones();
    midiInfoLabel.setText((total > 0 ? "+" : "") + juce::String(total), juce::dontSendNotification);
}

void TrackHeaderView::showWaveform()
{
    static constexpr const char* names[] { "Sin", "Saw", "Sqr" };
    const bool on = track.isSynthEnabled();
    waveformBtn.setButtonText(on ? names[juce::jlimit(0, 2, track.getSynthWaveform())] : "Off");
    waveformBtn.setColour(juce::TextButton::textColourOffId, on ? AppColours::accent : AppColours::textDim);
    waveformBtn.setTooltip(platformShortcutText(on
        ? tr(u8"クリック: 波形切替 / 右クリック または Cmd+クリック: 内蔵シンセを OFF")
        : tr(u8"内蔵シンセ OFF 中。右クリック または Cmd+クリックで ON に戻す")));
}

void TrackHeaderView::showClickRate()
{
    clickHalfBtn  .setToggleState(track.getClickRate() == 1, juce::dontSendNotification);
    clickDoubleBtn.setToggleState(track.getClickRate() == 2, juce::dontSendNotification);
}

// 文字は「押すとどうなるか」、点灯は「開いている」
void TrackHeaderView::showFolderState()
{
    lanesBtn.setToggleState(track.isFolderOpen(), juce::dontSendNotification);
    lanesBtn.setButtonText(track.isFolderOpen() ? "Close" : "Open");
}

void TrackHeaderView::populateInputChannelBox()
{
    constexpr auto quiet = juce::dontSendNotification;
    const int channels = juce::jmax(1, getNumInputChannels ? getNumInputChannels() : 2);
    const int current  = track.getInputChannel();
    inputChBox.clear(quiet);

    if (!track.isStereo())
    {
        for (int i = 1; i <= channels; ++i)
            inputChBox.addItem("Input " + juce::String(i), i);
        inputChBox.setSelectedId(current + 1, quiet);
        return;
    }
    // ステレオは 1-2, 3-4 … の組。番号は 1000 + 左のチャンネル
    for (int left = 0; left + 1 < channels; left += 2)
        inputChBox.addItem("Inputs " + juce::String(left + 1) + "-" + juce::String(left + 2), 1000 + left);
    if (inputChBox.getNumItems() > 0)
    {
        inputChBox.setSelectedId(1000 + (current % 2 == 0 ? current : 0), quiet);
        return;
    }
    inputChBox.addItem(tr(u8"Nothing (入力ペア無し)"), 999);
    inputChBox.setItemEnabled(999, false);
    inputChBox.setSelectedId(999, quiet);
}

// ── 配置 ────────────────────────────────────────────────────────────

void TrackHeaderView::showControls()
{
    const auto row    = rows();
    const bool audio  = isAudioTrack();
    const bool player = audio || track.isMidiTrack();

    recBtn     .setVisible(audio || (track.isMidiTrack() && midiRecAvailable));
    monBtn     .setVisible(audio);
    stereoBadge.setVisible(player);
    volSlider  .setVisible(row.vol);
    panSlider  .setVisible(row.pan && showsPan());
    revSlider  .setVisible(row.pan && showsReverb());
    lanesBtn   .setVisible(row.bottom && (audio || track.isFolderTrack()));
    inputLabel .setVisible(row.bottom && audio);
    inputChBox .setVisible(row.bottom && audio);

    for (auto* c : std::initializer_list<juce::Component*> { &octDownBtn, &octUpBtn, &midiInfoLabel, &semiDownBtn, &semiUpBtn, &waveformBtn })
        c->setVisible(row.bottom && track.isMidiTrack());
    for (auto* c : std::initializer_list<juce::Component*> { &clickSoundBox, &clickAccentBtn, &clickHalfBtn, &clickDoubleBtn })
        c->setVisible(row.bottom && track.isClickTrack());
    appSelectBtn.setVisible(row.bottom && track.isAppCaptureTrack());
}

void TrackHeaderView::resized()
{
    showControls();
    const int w = controlsRight();

    // 1 行目: 名前  [stereo] [M][S][R][I]
    constexpr int size = 20, step = size + 2, top = 8, height = 17, badge = 36;
    int x = w - 4 - size;
    for (auto* b : { &monBtn, &recBtn, &soloBtn, &muteBtn })
    {
        b->setBounds(x, top, size, height);
        x -= step;
    }
    x += step;   // M の左端
    if (!track.isClickTrack())
    {
        x -= badge + 2;
        stereoBadge.setBounds(x, top, badge, height);
    }
    nameLabel.setBounds(6, top, x - 10, height);

    // 2・3 行目: Vol / Pan と Rev
    const int pan = (w - 34) / 2, rev = 30 + pan + 30;
    volSlider.setBounds(30, 30, w - 34, 12);
    panSlider.setBounds(30, 44, pan, 12);
    revSlider.setBounds(rev, 44, juce::jmax(20, w - rev - 4), 12);

    // いちばん下の行
    constexpr int y = 80, h = 15, left = 8;
    const int lanes = (w - left - 4) * 2 / 5, input = left + lanes + 4;
    lanesBtn    .setBounds(left, y, lanes, h);
    inputLabel  .setBounds(input, y, 22, h);
    inputChBox  .setBounds(input + 22, y, w - input - 28, h);
    appSelectBtn.setBounds(input, y, w - input - 6, h);
    layoutMidiRow (w - 6);
    layoutClickRow(w - 6);

    if (insertsShown())
        placeChips({ controlsWidth + 4, 0, getWidth() - controlsWidth - 8, insFrameH }, mainHeight());
    else
        hideChips();
}

// [Oct▼][Oct▲][+0][♭][♯]          [Saw]
void TrackHeaderView::layoutMidiRow(int right)
{
    juce::Rectangle<int> row(8, 80, right - 8, 15);
    waveformBtn.setBounds(row.removeFromRight(34));
    const auto next = [&row](juce::Component& c, int width) { c.setBounds(row.removeFromLeft(width)); row.removeFromLeft(2); };
    next(octDownBtn, 30);
    next(octUpBtn, 30);
    next(midiInfoLabel, 28);
    next(semiDownBtn, 18);
    next(semiUpBtn, 18);
}

// [音色        ][½][x2][ACC]
void TrackHeaderView::layoutClickRow(int right)
{
    juce::Rectangle<int> row(8, 80, right - 8, 15);
    const auto next = [&row](juce::Component& c, int width) { c.setBounds(row.removeFromRight(width)); row.removeFromRight(2); };
    next(clickAccentBtn, 30);
    next(clickDoubleBtn, 26);
    next(clickHalfBtn, 22);
    clickSoundBox.setBounds(row);
}

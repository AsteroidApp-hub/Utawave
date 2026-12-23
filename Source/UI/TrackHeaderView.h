// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"
#include "../Tracks/Track.h"
#include "InsertRack.h"

class ActionMenu;

// 左のトラック欄の 1 トラック分。
//   TrackHeaderView.cpp             … ボタンやつまみの組み立て / 値の反映 / 配置
//   TrackHeaderView_Draw.cpp        … 描画とメーター
//   TrackHeaderView_Interaction.cpp … マウス / 右クリックメニュー / ラウドネス合わせ
class TrackHeaderView : public juce::Component,
                        public InsertRack,
                        public juce::TooltipClient
{
public:
    // Vol / Pan / M / S などが入る幅 (固定)。INS の枠はこの右側に足される
    static constexpr int controlsWidth = 240;

    explicit TrackHeaderView(Track& track);
    ~TrackHeaderView() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    juce::String getTooltip() override;   // テイクの ↑ / S は描いただけのボタンなので、位置から説明を返す

    void refresh();   // トラックの今の値を画面に反映する
    void updateInputLevels(float peakL, float peakR, float vuL, float vuR);   // dB

    void setVuReferenceLevel(float dB)     { vuReferenceLevel = dB; repaint(); }
    void setLoudnessTargetLufs(float lufs) { loudnessTargetLufs = lufs; }
    // MIDI キーボードをつないでいる間だけ、MIDI トラックにも R を出す
    void setMidiRecAvailable(bool v)       { midiRecAvailable = v; showControls(); }
    void setSelected(bool s)               { selected = s; repaint(); }
    void setTrackIndex(int idx)            { trackIndex = idx; setRackSource(idx); }

    Track& getTrack()           { return track; }
    int  getTrackIndex() const  { return trackIndex; }
    bool isSelected() const     { return selected; }
    bool isResizing() const     { return resizing != Resize::none; }
    bool isSoloOrMuteButton(const juce::Component* c) const { return c == &soloBtn || c == &muteBtn; }

    std::function<void()>      onChanged;
    // 値の変更を Undo できる形で行う (渡した処理の前後を 1 回分として記録する)
    std::function<void(std::function<void()>)> onEditUndoable;
    std::function<void(int)>   onResizeTo;              // 高さを変えている間の新しい高さ (px)
    std::function<void(bool)>  onInputMonitorChanged;
    std::function<int()>       getNumInputChannels;
    std::function<void(bool)>  onSoloBatch;             // Shift+Option+クリック: 選択中のトラックをまとめて
    std::function<void(bool)>  onMuteBatch;
    std::function<void()>      onDeleteRequest;
    std::function<int()>       getDeleteCount;          // メニューの操作が何本に効くか
    std::function<void(bool)>  onDuplicateRequest;      // テイクも含めるか
    std::function<void(int)>   onLanePromoteRequest;    // テイクの ↑
    std::function<bool(int)>   getLanePromoteEnabled;
    std::function<bool()>      getFolderExtrasVisible;  // フォルダに Pan / Rev を出すか
    std::function<std::vector<std::pair<juce::String, int>>()> getFolderTargets;   // フォルダの名前と番号
    std::function<int()>       getFolderParentIdx;      // 入っているフォルダの番号 (-1 = なし)
    std::function<void(int)>   onMoveToFolder;          // -1 = 出す

private:
    static constexpr int resizeZone { 6 };
    static constexpr int subLaneIndent { 14 };
    static constexpr int insSlotH { 22 };   // 枠の大きさはトラックの高さに関係なく一定
    static constexpr int insFrameH { 14 + insSlotH * Track::insertSlotCount };
    static_assert(insFrameH == Track::maxHeight, "一番高くした時に INS の枠が全部見えること");

    // 高さが足りない行は隠す (半端に切れて見えないように)
    struct Rows { bool vol, pan, meters, bottom; };
    Rows rows() const { const int h = mainHeight(); return { h >= 44, h >= 58, h >= 77, h >= 96 }; }

    bool takesShown() const    { return track.getVisibleLaneCount() > 1; }
    int  mainHeight() const    { return takesShown() ? track.getMainHeight() : getHeight(); }
    int  controlsRight() const { return juce::jmin(getWidth(), controlsWidth); }
    bool insertsShown() const  { return track.isInsertSlotsVisible() && getWidth() > controlsWidth; }
    bool isAudioTrack() const  { return !track.isMidiTrack() && !track.isClickTrack() && !track.isAppCaptureTrack() && !track.isFolderTrack(); }
    bool showsPan() const      { return !track.isFolderTrack() || !getFolderExtrasVisible || getFolderExtrasVisible(); }
    bool showsReverb() const   { return showsPan() && !track.isAppCaptureTrack(); }   // アプリの音はリバーブへ送れない

    // 組み立て
    void buildName();
    void buildToggles();
    void buildLanesButton();
    void buildMix();
    void buildInput();
    void buildBadge();
    void buildMidi();
    void buildClick();
    void buildApp();
    void buildFolder();
    void listen(std::initializer_list<juce::Component*>);   // この上の右クリックでもトラックのメニューを出す
    void wireMixSlider(juce::Slider&, std::function<float()> get, std::function<void(float)> set);

    // 反映と配置
    void changed()             { if (onChanged) onChanged(); }
    void edit(std::function<void()> change);   // Undo できる変更。最後に changed()
    void showControls();       // トラックの種類と高さから、何を出すかを決める (ここだけで決める)
    void showValues();
    void showTranspose();
    void showWaveform();
    void showClickRate();
    void showFolderState();
    void populateInputChannelBox();
    void toggleSynth();
    void layoutMidiRow(int right);
    void layoutClickRow(int right);

    // 描画
    void drawBackground(juce::Graphics&);
    void drawInserts(juce::Graphics&);
    void drawRowLabels(juce::Graphics&);
    void drawMeters(juce::Graphics&);
    void drawTakes(juce::Graphics&);

    // マウス
    enum class Resize { none, track, lanes };
    Resize resizeAt(const juce::MouseEvent&) const;
    enum class TakeButton { none, promote, solo };
    juce::Rectangle<int> takeButtonArea(TakeButton, int lane) const;
    std::pair<TakeButton, int> takeButtonAt(juce::Point<int>) const;   // ボタンとレーンの番号
    bool canPromote(int lane) const { return getLanePromoteEnabled && getLanePromoteEnabled(lane); }
    void toggleTakeSolo(int lane);

    void showTrackMenu();
    void addColours(ActionMenu&);
    void addInsertList(ActionMenu&);
    void addFolderItems(ActionMenu&);
    void addTrackItems(ActionMenu&);
    void showAppSelectMenu();
    void matchLoudness();
    void askLoudness(double measuredLufs);

    Track& track;

    juce::Label      nameLabel;
    juce::TextButton muteBtn { "M" }, soloBtn { "S" }, recBtn { "R" }, monBtn { "I" };
    juce::TextButton lanesBtn { "TList" };       // フォルダでは Open / Close
    juce::Slider     volSlider, panSlider, revSlider;
    juce::Label      inputLabel;
    juce::ComboBox   inputChBox;
    juce::Label      stereoBadge;

    juce::TextButton appSelectBtn;               // アプリケーショントラック: 取り込むアプリ

    juce::ComboBox   clickSoundBox;              // クリックトラック
    juce::TextButton clickAccentBtn { "ACC" }, clickHalfBtn { tr(u8"½") }, clickDoubleBtn { "x2" };

    juce::TextButton octDownBtn { tr(u8"Oct▼") }, octUpBtn { tr(u8"Oct▲") }, semiDownBtn { tr(u8"♭") }, semiUpBtn { tr(u8"♯") };
    juce::Label      midiInfoLabel;              // 今の移調量
    juce::TextButton waveformBtn;                // 内蔵シンセの波形。右クリック / Cmd+クリックでオン / オフ
    bool waveformRightClickHandled { false };    // 右クリックの後に届く onClick で波形を変えない

    bool   mixDragging   { false };              // つまみを動かしている間は Undo に積まず、離した時に 1 回分
    double mixDragBefore { 0.0 };

    bool   selected { false }, midiRecAvailable { false };
    int    trackIndex { -1 };
    Resize resizing { Resize::none };
    int    resizeFromHeight { 0 }, resizeFromY { 0 };

    float inPeakL { -96.0f }, inPeakR { -96.0f }, inVUL { -96.0f }, inVUR { -96.0f };
    float vuReferenceLevel { -18.0f }, loudnessTargetLufs { -24.0f };
    juce::uint32 peakClipUntilMs { 0 };          // 0 dBFS に届いたら、この時刻まで赤を残す
    bool         peakClipShown { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackHeaderView)
};

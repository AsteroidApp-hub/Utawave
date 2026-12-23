// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <set>
#include "../Tracks/TrackManager.h"
#include "TrackHeaderView.h"

// 左のトラック欄全体: 1 トラック分の画面 (TrackHeaderView) を縦に並べ、選択・追加・並べ替えを受け持つ
//   TrackHeaderPanel.cpp         … 組み立て / 選択 / 配置 / メーター
//   TrackHeaderPanel_Reorder.cpp … ドラッグでの並べ替えとフォルダへの出し入れ
class TrackHeaderPanel : public juce::Component
{
public:
    explicit TrackHeaderPanel(TrackManager&);
    ~TrackHeaderPanel() override;

    void paint(juce::Graphics&) override;
    void paintOverChildren(juce::Graphics&) override;   // 落とす場所の印 (トラックの上に描く)
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;

    // トラックの増減・順番に変わりが無ければ値だけを反映し、変わっていれば作り直す
    void refresh();
    // 必ず作り直す。曲を開いた後に使う (トラックの種類は、追加した後で決まるため)
    void forceRebuild() { shownTracks.clear(); refresh(); }
    // 録音待機中のトラックだけを反映する (ループ録音の折り返しで、全部を描き直さないように)
    void refreshRecArmedTracks();
    void repaintHeaders();   // 描き直すだけ (テイクの ↑ が使えるかどうかの表示など)

    void setRulerHeight(int h)  { rulerH = juce::jmax(0, h); resized(); repaint(); }
    void setScrollY(int y)      { scrollY = y; resized(); }
    void setVuReferenceLevel(float dB);
    void setLoudnessTargetLufs(float lufs);
    void setMidiInputAvailable(bool);   // MIDI キーボードをつないでいるか (MIDI トラックの R)
    // 入力の番号 → dB。出力側は下の onGetTrackOut… から取る
    void updateInputLevels(std::function<float(int)> peakOf, std::function<float(int)> vuOf);

    // 選択。最後に選んだトラックを Shift+クリックの起点にする
    void setSelectedTrack(int index);                           // これだけを選ぶ
    void setSelectedTracks(const std::vector<int>& indices);
    void clearTrackSelection()                                  { setSelectedTracks({}); }
    const std::set<int>& getSelectedTrackIndices() const        { return selectedIndices; }

    // トラックの追加
    std::function<void(bool stereo, bool atBottom)> onAddTrackWithMode;
    std::function<void()>    onAddMidiTrack, onAddClickTrack, onAddFolderTrack, onAddAppTrack;
    std::function<bool()>    folderTracksEnabled, appTracksEnabled;   // メニューに出すか
    std::function<bool()>    folderExtrasEnabled;                     // フォルダに Pan / Rev を出すか

    // トラックへの操作。複数のトラックを選んでいて、その中の 1 つを操作した時は全部を渡す
    std::function<void(const std::vector<int>&)>       onTracksDeleteRequest;
    std::function<void(const std::vector<int>&, int)>  onTracksMoveToFolder;      // 先のフォルダ (-1 = 出す)
    std::function<void(int, bool)>                     onTrackDuplicateRequest;   // テイクも含めるか
    std::function<void(int, bool)>                     onTrackSoloBatch, onTrackMuteBatch;
    std::function<void(Track*, std::function<void()>)> onTrackEditUndoable;       // 値の変更を Undo できる形で行う
    std::function<void(int)>                           onTrackSelected;
    std::function<void()>                              onTrackChanged;
    std::function<void(int, int)>                      onLanePromoteRequest;      // トラック, テイク
    std::function<bool(int, int)>                      onCanPromoteLane;

    // 並べ替えが終わった後の知らせ (Undo に積むため)。前の順番・後の順番・動かしたトラック
    std::function<void(std::vector<Track*>, std::vector<Track*>, std::vector<Track*>)> onTracksReordered;
    // フォルダへの出し入れもあった時は、続けて (トラック, 前のフォルダ) と、新しいフォルダ (nullptr = 外)
    std::function<void(std::vector<Track*>, std::vector<Track*>, std::vector<Track*>,
                       std::vector<std::pair<Track*, Track*>>, Track*)> onTracksReorderedToFolder;

    // INS。最初の数はトラックの番号、次は枠の番号
    std::function<void(int, int)>      onPluginAddRequest, onPluginEditRequest, onPluginRemoveRequest, onPluginBypassRequest;
    std::function<void(int, int, int)> onPluginSwapRequest;
    std::function<void(int, int, int, int, bool)> onPluginDropAcrossTracks;   // 元のトラック・枠, 先のトラック・枠, コピーか

    std::function<int()>      onGetNumInputChannels;
    std::function<float(int)> onGetTrackOutPeakL, onGetTrackOutPeakR, onGetTrackOutVUL, onGetTrackOutVUR;

private:
    static constexpr int kChildIndent { 14 };   // フォルダの中のトラックの字下げ

    // 小節の目盛りの横。スクロールしたトラックの上に重なるように、別の部品にしている
    struct RulerHeader : juce::Component { void paint(juce::Graphics&) override; };
    // 全部のトラックの INS の枠を開け閉めするボタン
    struct InsToggleButton : juce::Button
    {
        InsToggleButton() : juce::Button("FX") { setWantsKeyboardFocus(false); }
        void setActive(bool a) { if (active != a) { active = a; repaint(); } }
        void paintButton(juce::Graphics&, bool highlighted, bool down) override;
        bool active { false };
    };

    std::vector<Track*> currentTracks() const;
    std::unique_ptr<TrackHeaderView> makeView(Track&, int index);
    void keepSelection(const std::vector<Track*>& tracks);   // 番号がずれた時に、同じトラックを選んだままにする
    void sendLevels(TrackHeaderView&, int index, const std::function<float(int)>& peakOf, const std::function<float(int)>& vuOf);

    void showAddTrackMenu();
    void showInsertMenu(juce::Point<int> screen);
    void setAllInsertSlots(bool show);
    int  countOpenInserts() const;
    void updateInsToggleState();

    int  trackUnder(const juce::MouseEvent&) const;   // 押した部品が入っているトラック (-1 = なし)
    void clickTrack(int index, juce::ModifierKeys);
    void showSelection();
    std::vector<int> scopeOf(int index) const;        // この操作が効くトラック (選択中の全部か、これだけ)

    // 並べ替え
    void showDropPlace(int y);
    void performReorder(int dropIndex, Track* intoFolder = nullptr);
    std::vector<Track*> tracksToMove() const;
    Track* folderAtGap(int dropIndex, const std::vector<Track*>& moving) const;
    void moveBefore(int dropIndex, const std::vector<Track*>& moving);

    TrackManager& trackManager;
    int  rulerH { 80 }, scrollY { 0 };
    float vuReferenceLevel { -18.0f }, loudnessTargetLufs { -24.0f };
    bool midiInputAvailable { false };

    bool insertsOpen { false };       // FX ボタンの状態
    bool openInsertsNext { false };   // トラックが無い時に押された: 次に足すトラックに効かせる

    juce::TextButton addTrackBtn, addTrackPlus;
    RulerHeader      rulerHeader;
    InsToggleButton  insToggleBtn;

    std::vector<std::unique_ptr<TrackHeaderView>> headerViews;
    std::vector<Track*> shownTracks;   // 今の画面が表しているトラック (比べるためだけに使う)

    std::set<int> selectedIndices;
    int selectionAnchor { -1 };

    // ドラッグでの並べ替え
    int  pressedTrack { -1 };
    bool reordering   { false };
    juce::Point<int> pressedAt;
    int  collapseTo   { -1 };   // 複数選択の 1 つを押した。動かさずに離したら、これだけを選ぶ
    int  dropGap      { -1 };   // 落とす位置 (この番号のトラックの前)
    int  dropFolder   { -1 };   // このフォルダの中へ落とす

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackHeaderPanel)
};

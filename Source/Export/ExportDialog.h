// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include "../Localisation.h"
#include "ExportEngine.h"
#include "ExportTrackList.h"

// 書き出しの画面。選んだ内容を ExportEngine::Options にして onExport へ渡す
class ExportDialog : public juce::Component
{
public:
    using TrackInfo = ExportTrackList::TrackInfo;

    struct Context
    {
        juce::String defaultBaseName;   // mix-down 時のファイル名（拡張子なし）
        juce::File   defaultFolder;     // 出力フォルダ
        double       projectEndSec  { 0.0 };
        double       projectSr      { 48000.0 };
        int          projectBits    { 32 };
        // ルーラー範囲（ループ範囲を兼用）: ルーラー横ドラッグで指定した範囲。
        double       rulerStartSec  { 0.0 };
        double       rulerEndSec    { 0.0 };
        bool         rulerAvailable { false };
        juce::String rulerRangeDesc;                 // 表示用（例: "Bar 5 〜 33"）
        // 小節範囲: 1-based 小節番号 → 開始秒、末尾小節（デフォルト終了値）
        int          projectEndBar  { 1 };
        std::function<double(int)> barToSec;
        std::vector<TrackInfo> tracks;
    };

    explicit ExportDialog(const Context& ctx);
    ~ExportDialog() override;

    std::function<void(const ExportEngine::Options&)> onExport;
    std::function<void()> onCancel;

    void resized() override;
    void paint(juce::Graphics&) override;

private:
    // 画面の部品の準備 (まとまりごと)
    void setUpLabels();
    void setUpRange();
    void setUpFormat();
    void setUpTargets();
    void setUpFolder();

    void updateSummary();
    void confirmReset();
    void resetSettings();
    void formatChanged();
    void bitDepthChanged();
    void showUsedFields();    // 範囲とモードの選択に合わせて、使う欄だけを出す

    // 画面の内容を options へ。使えない内容なら案内を出して false
    void doExport();
    bool readRange (ExportEngine::Options&, bool warn) const;
    bool readFolder(ExportEngine::Options&) const;
    bool readTracks(ExportEngine::Options&) const;
    void readFormat(ExportEngine::Options&) const;
    void chooseFolder();

    Context context;
    std::unique_ptr<juce::LookAndFeel> theme;

    // このダイアログは独立した DialogWindow として表示されるため、MainComponent 側の
    // TooltipWindow は届かない。ダイアログ内の setTooltip を機能させるため自前で持つ。
    juce::TooltipWindow tooltipWindow { this };

    juce::Label      titleLabel, settingsLabel, modeHint, summaryLabel, detailLabel, extensionLabel;
    juce::TextButton resetBtn { tr(u8"リセット") };

    juce::Label      rangeLabel;
    juce::TextButton rangeProjectBtn { tr(u8"プロジェクト全体") };
    juce::TextButton rangeRulerBtn   { tr(u8"ルーラー範囲") };
    juce::TextButton rangeBarsBtn    { tr(u8"小節範囲") };
    juce::Label      rulerRangeLabel;                                  // ルーラー範囲の時: その範囲
    juce::Label      barStartLabel, barRangeSepLabel, barEndLabel;     // 小節範囲の時: 開始 〜 終了
    juce::TextEditor barStartEditor, barEndEditor;

    juce::Label      formatLabel, mp3BitrateLabel, sampleRateLabel, bitDepthLabel;
    juce::TextButton wavBtn { "WAV" }, aiffBtn { "AIFF" }, mp3Btn { "MP3" };
    juce::ComboBox   mp3BitrateBox, sampleRateBox, bitDepthBox;
    bool             floatDepthBeforeAiff = false;   // AIFF を選んで 32bit float から 24bit に変わったか

    juce::ToggleButton ditherBtn      { tr(u8"TPDFディザ (16/24bit)") };
    juce::ToggleButton autoRenameBtn  { tr(u8"同名ファイルがある場合は自動連番") };
    juce::ToggleButton revealAfterBtn { tr(u8"完了後に出力フォルダを開く") };

    juce::Label      modeLabel;
    juce::TextButton modeMixdownBtn { tr(u8"ミックスダウン") };
    juce::TextButton modeTrackBtn   { tr(u8"トラック書き出し") };

    // ミックスダウンの時
    juce::Label      nameLabel, mixChannelsLabel;
    juce::TextEditor nameEditor;
    juce::TextButton mixMonoBtn   { tr(u8"モノ") };
    juce::TextButton mixStereoBtn { tr(u8"ステレオ") };

    // トラック書き出しの時
    juce::Label        tracksLabel;
    juce::ToggleButton masterToggle { tr(u8"すべて選択") };   // 全部にチェックがある時だけオン
    ExportTrackList    trackList;

    juce::Label      folderLabel;
    juce::TextEditor folderEditor;
    juce::TextButton browseBtn { tr(u8"参照...") };

    juce::TextButton exportBtn { tr(u8"書き出し") };
    juce::TextButton cancelBtn { tr(u8"キャンセル") };

    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ExportDialog)
};

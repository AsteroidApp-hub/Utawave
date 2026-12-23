// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ExportDialog.h"
#include "../UI/Notice.h"
#include "../UI/SegmentButtons.h"
#include "../UI/UtawaveLookAndFeel.h"

namespace
{
    // formatBox の項目の番号
    enum FormatId { idWav = 1, idAiff, idMp3 };
    constexpr int idProjectRate = 1;   // sampleRateBox の「プロジェクト」(他の項目の番号は Hz)
    constexpr int kLastBar      = 100000;

    const juce::Colour kLabelColour { 0xffb0b6bd };
}

ExportDialog::ExportDialog(const Context& ctx) : context(ctx), trackList(ctx.tracks)
{
    // アプリは既定の LookAndFeel を設定していないため、ツールチップの窓に直接渡す
    static UtawaveLookAndFeel tooltipLnF;
    tooltipWindow.setLookAndFeel(&tooltipLnF);

    setUpLabels();
    setUpRange();
    setUpFormat();
    setUpTargets();
    setUpFolder();

    exportBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a78ff));
    exportBtn.setColour(juce::TextButton::textColourOnId,  juce::Colours::white);
    exportBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    exportBtn.onClick = [this] { doExport(); };
    cancelBtn.onClick = [this] { if (onCancel) onCancel(); };
    addAndMakeVisible(exportBtn);
    addAndMakeVisible(cancelBtn);

    showUsedFields();
    setSize(560, 600);
}

void ExportDialog::setUpLabels()
{
    titleLabel.setText(tr(u8"書き出し"), juce::dontSendNotification);
    titleLabel.setFont(juce::FontOptions(18.0f, juce::Font::bold));
    titleLabel.setColour(juce::Label::textColourId, juce::Colours::white);
    addAndMakeVisible(titleLabel);

    const auto add = [this](juce::Label& l, const juce::String& text)
    {
        l.setText(text, juce::dontSendNotification);
        l.setFont(juce::FontOptions(12.0f));
        l.setColour(juce::Label::textColourId, kLabelColour);
        addAndMakeVisible(l);
    };
    add(rangeLabel,       tr(u8"範囲"));
    add(barStartLabel,    tr(u8"開始小節"));
    add(barEndLabel,      tr(u8"終了小節"));
    add(formatLabel,      tr(u8"フォーマット"));
    add(mp3BitrateLabel,  tr(u8"MP3 ビットレート"));
    add(sampleRateLabel,  tr(u8"サンプルレート"));
    add(bitDepthLabel,    tr(u8"ビット深度"));
    add(modeLabel,        tr(u8"書き出しモード"));
    add(nameLabel,        tr(u8"ファイル名（拡張子なし）"));
    add(mixChannelsLabel, tr(u8"出力チャンネル"));
    add(tracksLabel,      tr(u8"書き出すトラック"));
    add(folderLabel,      tr(u8"出力フォルダ"));
}

void ExportDialog::setUpRange()
{
    SegmentButtons::setUp({ &rangeProjectBtn, &rangeRulerBtn, &rangeBarsBtn }, 1);
    for (auto* b : { &rangeProjectBtn, &rangeRulerBtn, &rangeBarsBtn })
    {
        b->onClick = [this] { showUsedFields(); };
        addAndMakeVisible(b);
    }
    rangeProjectBtn.setToggleState(true, juce::dontSendNotification);
    rangeRulerBtn.setEnabled(context.rulerAvailable);
    if (! context.rulerAvailable)
        rangeRulerBtn.setTooltip(tr(u8"ルーラー（小節バー）を横ドラッグして範囲を指定してください"));

    rulerRangeLabel.setText(context.rulerRangeDesc, juce::dontSendNotification);
    rulerRangeLabel.setJustificationType(juce::Justification::centredLeft);
    rulerRangeLabel.setColour(juce::Label::textColourId, kLabelColour);
    addAndMakeVisible(rulerRangeLabel);

    barRangeSepLabel.setText(juce::String::fromUTF8(u8"〜"), juce::dontSendNotification);
    barRangeSepLabel.setJustificationType(juce::Justification::centred);
    barRangeSepLabel.setColour(juce::Label::textColourId, kLabelColour);
    addAndMakeVisible(barRangeSepLabel);
    for (auto* ed : { &barStartEditor, &barEndEditor })
    {
        ed->setJustification(juce::Justification::centred);
        ed->setIndents(2, 2);
        ed->setFont(juce::FontOptions(15.0f));
        ed->setInputRestrictions(6, "0123456789");
        ed->setText(juce::String(ed == &barStartEditor ? 1 : juce::jmax(1, context.projectEndBar)), juce::dontSendNotification);
        addAndMakeVisible(ed);
    }
}

void ExportDialog::setUpFormat()
{
    formatBox.addItem("WAV",  idWav);
    formatBox.addItem("AIFF", idAiff);
    formatBox.addItem("MP3",  idMp3);
    formatBox.setSelectedId(idWav, juce::dontSendNotification);

    for (int kbps : { 96, 128, 160, 192, 224, 256, 320 }) mp3BitrateBox.addItem(juce::String(kbps) + " kbps", kbps);
    mp3BitrateBox.setSelectedId(192, juce::dontSendNotification);

    sampleRateBox.addItem(tr(u8"プロジェクト") + " (" + juce::String((int) context.projectSr) + " Hz)", idProjectRate);
    for (int rate : { 44100, 48000, 88200, 96000, 192000 }) sampleRateBox.addItem(juce::String(rate) + " Hz", rate);
    sampleRateBox.setSelectedId(idProjectRate, juce::dontSendNotification);

    bitDepthBox.addItem(tr(u8"16 bit"),       16);
    bitDepthBox.addItem(tr(u8"24 bit"),       24);
    bitDepthBox.addItem(tr(u8"32 bit float"), 32);
    bitDepthBox.setSelectedId(bitDepthBox.indexOfItemId(context.projectBits) >= 0 ? context.projectBits : 24, juce::dontSendNotification);

    for (auto* box : { &formatBox, &mp3BitrateBox, &sampleRateBox, &bitDepthBox }) addAndMakeVisible(box);

    ditherBtn.setTooltip(tr(u8"16/24bit で書き出すときに加える微小なノイズです。量子化で生じる"
                            u8"ざらつき（特にフェードや小音量部の歪み）を聞こえにくい滑らかな"
                            u8"ノイズに変え、より自然な音にします。通常はオンのまま推奨。"
                            u8"32bit float では不要なため自動でオフになります。"));
    for (auto* b : { &ditherBtn, &autoRenameBtn, &revealAfterBtn })
    {
        b->setToggleState(true, juce::dontSendNotification);
        b->setColour(juce::ToggleButton::textColourId, juce::Colours::white);
        addAndMakeVisible(b);
    }

    bitDepthBox.onChange = [this] { bitDepthChanged(); };
    formatBox  .onChange = [this] { formatChanged(); };
    bitDepthChanged();
    formatChanged();
}

void ExportDialog::setUpTargets()
{
    SegmentButtons::setUp({ &modeMixdownBtn, &modeTrackBtn }, 2);
    SegmentButtons::setUp({ &mixMonoBtn, &mixStereoBtn }, 3);
    modeMixdownBtn.setToggleState(true, juce::dontSendNotification);
    mixStereoBtn  .setToggleState(true, juce::dontSendNotification);
    modeMixdownBtn.onClick = modeTrackBtn.onClick = [this] { showUsedFields(); };
    for (auto* b : { &modeMixdownBtn, &modeTrackBtn, &mixMonoBtn, &mixStereoBtn }) addAndMakeVisible(b);

    nameEditor.setText(context.defaultBaseName, juce::dontSendNotification);
    nameEditor.setJustification(juce::Justification::centredLeft);
    nameEditor.setIndents(8, 6);
    addAndMakeVisible(nameEditor);

    masterToggle.setColour(juce::ToggleButton::textColourId, juce::Colours::white);
    masterToggle.setToggleState(trackList.isAllTicked(), juce::dontSendNotification);
    masterToggle.onClick     = [this] { trackList.tickAll(masterToggle.getToggleState()); };
    trackList.onTicksChanged = [this] { masterToggle.setToggleState(trackList.isAllTicked(), juce::dontSendNotification); };
    addAndMakeVisible(masterToggle);
    addAndMakeVisible(trackList);
}

void ExportDialog::setUpFolder()
{
    folderEditor.setText(context.defaultFolder.getFullPathName(), juce::dontSendNotification);
    folderEditor.setJustification(juce::Justification::centredLeft);
    folderEditor.setIndents(8, 6);
    browseBtn.onClick = [this] { chooseFolder(); };
    addAndMakeVisible(folderEditor);
    addAndMakeVisible(browseBtn);
}

// 32bit float にディザは要らない。16/24bit に替えたら自動でオンに戻す (その後で外すのは自由)
void ExportDialog::bitDepthChanged()
{
    floatDepthBeforeAiff = false;
    const bool needed = bitDepthBox.getSelectedId() != 32;
    ditherBtn.setEnabled(true);   // 無効のボタンは setToggleState が効かない
    ditherBtn.setToggleState(needed, juce::dontSendNotification);
    ditherBtn.setEnabled(needed);
}

void ExportDialog::formatChanged()
{
    const int  format = formatBox.getSelectedId();
    const bool isMp3  = format == idMp3, isAiff = format == idAiff;
    mp3BitrateLabel.setVisible(isMp3);
    mp3BitrateBox  .setVisible(isMp3);
    bitDepthLabel.setEnabled(! isMp3);
    bitDepthBox  .setEnabled(! isMp3);

    // AIFF は 32bit float に対応していない → 24bit に切り替え、別の形式に戻したら 32bit に戻す
    bitDepthBox.setItemEnabled(32, ! isAiff);
    if (isAiff && bitDepthBox.getSelectedId() == 32)
    {
        bitDepthBox.setSelectedId(24, juce::sendNotificationSync);
        floatDepthBeforeAiff = true;   // 上の通知で消えるので後に立てる
    }
    else if (! isAiff && floatDepthBeforeAiff)
        bitDepthBox.setSelectedId(32, juce::sendNotificationSync);
    resized();
}

void ExportDialog::showUsedFields()
{
    const bool stems = modeTrackBtn.getToggleState(), bars = rangeBarsBtn.getToggleState();
    rulerRangeLabel.setVisible(rangeRulerBtn.getToggleState());
    for (auto* c : std::initializer_list<juce::Component*> { &barStartLabel, &barStartEditor, &barRangeSepLabel, &barEndLabel, &barEndEditor })
        c->setVisible(bars);
    for (auto* c : std::initializer_list<juce::Component*> { &nameLabel, &nameEditor, &mixChannelsLabel, &mixMonoBtn, &mixStereoBtn })
        c->setVisible(! stems);
    for (auto* c : std::initializer_list<juce::Component*> { &tracksLabel, &masterToggle, &trackList })
        c->setVisible(stems);
    resized();
}

void ExportDialog::resized()
{
    auto r = getLocalBounds().reduced(20);
    const auto field = [](juce::Rectangle<int> area, juce::Label& label, juce::Component& c)
    {
        label.setBounds(area.removeFromTop(16));
        c.setBounds(area.removeFromTop(28));
    };

    titleLabel.setBounds(r.removeFromTop(28));
    r.removeFromTop(8);

    // 範囲
    rangeLabel.setBounds(r.removeFromTop(16));
    SegmentButtons::layOut({ &rangeProjectBtn, &rangeRulerBtn, &rangeBarsBtn }, r.removeFromTop(26));
    r.removeFromTop(8);
    if (rulerRangeLabel.isVisible())
    {
        rulerRangeLabel.setBounds(r.removeFromTop(22));
        r.removeFromTop(8);
    }
    if (barStartEditor.isVisible())
    {
        auto row = r.removeFromTop(26);
        const auto edit = [&row](juce::Label& label, juce::TextEditor& ed)
        {
            label.setBounds(row.removeFromLeft(56));
            ed.setBounds(row.removeFromLeft(52).reduced(0, 2));
        };
        edit(barStartLabel, barStartEditor);
        barRangeSepLabel.setBounds(row.removeFromLeft(16));
        row.removeFromLeft(8);
        edit(barEndLabel, barEndEditor);
        r.removeFromTop(8);
    }

    // 形式
    field(r.removeFromTop(52), formatLabel, formatBox);
    if (mp3BitrateBox.isVisible()) field(r.removeFromTop(52), mp3BitrateLabel, mp3BitrateBox);
    {
        auto row = r.removeFromTop(52);
        field(row.removeFromLeft(row.getWidth() / 2 - 6), sampleRateLabel, sampleRateBox);
        field(row.withTrimmedLeft(12), bitDepthLabel, bitDepthBox);
    }
    for (auto* b : { &ditherBtn, &autoRenameBtn, &revealAfterBtn }) b->setBounds(r.removeFromTop(22));
    r.removeFromTop(8);

    modeLabel.setBounds(r.removeFromTop(16));
    SegmentButtons::layOut({ &modeMixdownBtn, &modeTrackBtn }, r.removeFromTop(28));
    r.removeFromTop(10);

    // 下から: ボタン → 出力フォルダ
    auto buttons = r.removeFromBottom(36);
    exportBtn.setBounds(buttons.removeFromRight(120));
    buttons.removeFromRight(8);
    cancelBtn.setBounds(buttons.removeFromRight(120));
    r.removeFromBottom(12);

    auto folder = r.removeFromBottom(28);
    browseBtn.setBounds(folder.removeFromRight(80));
    folder.removeFromRight(6);
    folderEditor.setBounds(folder);
    folderLabel.setBounds(r.removeFromBottom(16));
    r.removeFromBottom(10);

    // 残り: 選んだモードの欄
    if (trackList.isVisible())
    {
        auto header = r.removeFromTop(22);
        masterToggle.setBounds(header.removeFromRight(120).reduced(0, 3));   // 文字の大きさは高さで決まる
        tracksLabel.setBounds(header);
        r.removeFromTop(6);
        trackList.setBounds(r.expanded(1));
    }
    else
    {
        field(r.removeFromTop(54), nameLabel, nameEditor);
        mixChannelsLabel.setBounds(r.removeFromTop(16));
        auto row = r.removeFromTop(28);
        SegmentButtons::layOut({ &mixMonoBtn, &mixStereoBtn }, row.withWidth(juce::jmin(row.getWidth(), 280)));
    }
}

void ExportDialog::chooseFolder()
{
    // 入力中のフォルダ (無ければその 1 つ上) から選び始める
    const auto typed = folderEditor.getText().trim();
    auto start = juce::File::isAbsolutePath(typed) ? juce::File(typed) : juce::File();
    if (! start.isDirectory()) start = start.getParentDirectory();
    if (! start.isDirectory()) start = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

    fileChooser = std::make_unique<juce::FileChooser>(tr(u8"出力フォルダを選択"), start, "*", true);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f.isDirectory()) folderEditor.setText(f.getFullPathName(), juce::dontSendNotification);
        });
}

void ExportDialog::doExport()
{
    ExportEngine::Options options;
    if (! readRange(options) || ! readFolder(options) || ! readTracks(options)) return;
    readFormat(options);
    if (onExport) onExport(options);
}

bool ExportDialog::readRange(ExportEngine::Options& o) const
{
    const auto wrong = [](const juce::String& why) { Notice::warn(tr(u8"範囲エラー"), why); return false; };
    o.startSec = 0.0;
    o.endSec   = context.projectEndSec;
    if (rangeRulerBtn.getToggleState())
    {
        o.startSec = context.rulerStartSec;
        o.endSec   = context.rulerEndSec;
    }
    else if (rangeBarsBtn.getToggleState())
    {
        const int first = juce::jlimit(1, kLastBar, barStartEditor.getText().getIntValue());
        const int last  = juce::jmin(kLastBar, barEndEditor.getText().getIntValue());
        // 終了 < 開始 を黙って 1 小節に直さない
        if (last < first) return wrong(tr(u8"終了小節は開始小節と同じか、それより後にしてください"));
        o.startSec = context.barToSec(first);
        o.endSec   = context.barToSec(last + 1);   // 終了小節も含める（次の小節頭まで）
        // 小節番号の打ち間違い (桁の多い値) で何日分もの音声を書き出してディスクを埋めないように
        if (o.endSec > context.projectEndSec + 600.0)
            return wrong(tr(u8"書き出し範囲がプロジェクトの終わりより 10 分以上長くなっています。小節番号を確かめてください"));
    }
    return o.endSec > o.startSec || wrong(tr(u8"書き出し範囲が無効です"));
}

bool ExportDialog::readFolder(ExportEngine::Options& o) const
{
    const auto wrong = [](const juce::String& why) { Notice::warn(tr(u8"出力フォルダ未指定"), why); return false; };
    const auto typed = folderEditor.getText().trim();
    if (typed.isEmpty()) return wrong(tr(u8"出力フォルダを指定してください"));
    // 手入力の相対パスはアプリの作業フォルダ (Windows はインストール先) 基準になるので受け付けない
    if (! juce::File::isAbsolutePath(typed)) return wrong(tr(u8"出力フォルダを正しく指定してください (「参照...」から選べます)"));
    o.file = juce::File(typed);
    o.file.createDirectory();
    return true;
}

bool ExportDialog::readTracks(ExportEngine::Options& o) const
{
    o.stems       = modeTrackBtn.getToggleState();
    o.numChannels = mixStereoBtn.getToggleState() ? 2 : 1;
    if (o.stems)
    {
        trackList.writeTo(o);
        if (o.selectedTrackIndices.empty()) Notice::warn(tr(u8"トラック未選択"), tr(u8"書き出すトラックを選択してください"));
    }
    else
    {
        // 2 ミックスは全トラック (トラック書き出しの側で外したチェックは、見えていないので使わない)
        for (auto& t : context.tracks) o.selectedTrackIndices.push_back(t.index);
        if (o.selectedTrackIndices.empty()) Notice::warn(tr(u8"書き出し対象なし"), tr(u8"書き出せるトラックがありません"));
        o.baseName = nameEditor.getText().trim();
        if (o.baseName.isEmpty()) o.baseName = "Export";
    }
    return ! o.selectedTrackIndices.empty();
}

void ExportDialog::readFormat(ExportEngine::Options& o) const
{
    const int format = formatBox.getSelectedId(), rate = sampleRateBox.getSelectedId();
    o.format         = format == idAiff ? ExportEngine::Format::AIFF
                     : format == idMp3  ? ExportEngine::Format::MP3 : ExportEngine::Format::WAV;
    o.bitDepth       = bitDepthBox.getSelectedId();
    o.sampleRate     = rate == idProjectRate ? 0.0 : (double) rate;
    o.dither         = ditherBtn.getToggleState();
    o.mp3BitrateKbps = mp3BitrateBox.getSelectedId();
    o.autoRename     = autoRenameBtn.getToggleState();
    o.revealAfter    = revealAfterBtn.getToggleState();
}

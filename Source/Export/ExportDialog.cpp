// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ExportDialog.h"
#include "../UI/Notice.h"
#include "../UI/SegmentButtons.h"
#include "../UI/UtawaveLookAndFeel.h"

namespace
{
    constexpr int idProjectRate = 1;   // sampleRateBox の「プロジェクト」(他の項目の番号は Hz)
    constexpr int kLastBar      = 100000;

    const juce::Colour kOrange { 0xffff994e }, kMint { 0xff70ddc9 }, kField { 0xff17191e };
    const juce::Colour kLabelColour { 0xffc9ccd4 }, kBorder { 0xff44474f };
    constexpr int kHeader = 62, kFooter = 76, kPad = 24;

    class ExportLookAndFeel final : public UtawaveLookAndFeel
    {
    public:
        ExportLookAndFeel()
        {
            setColour(juce::ComboBox::backgroundColourId, kField);
            setColour(juce::ComboBox::outlineColourId, kBorder);
            setColour(juce::ComboBox::textColourId, juce::Colours::white);
            setColour(juce::TextEditor::backgroundColourId, kField);
            setColour(juce::TextEditor::outlineColourId, kBorder);
            setColour(juce::TextEditor::focusedOutlineColourId, kOrange);
            setColour(juce::TextEditor::textColourId, juce::Colours::white);
        }

        juce::Font getComboBoxFont(juce::ComboBox&) override
        {
            return juce::Font(juce::FontOptions(13.0f));
        }

        void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
        {
            const bool active = b.getToggleState();
            const bool primary = b.getComponentID() == "export" || (active && b.getComponentID() == "mode");
            const auto box = b.getLocalBounds().toFloat().reduced(1.5f);
            auto fill = primary ? kOrange : active ? juce::Colour(0xff342923) : kField;
            if (b.getRadioGroupId() == 0 && ! primary) fill = juce::Colour(0xff303239);
            g.setColour((down ? fill.darker() : over ? fill.brighter(0.1f) : fill).withAlpha(b.isEnabled() ? 1.0f : 0.4f));
            g.fillRoundedRectangle(box, 5);
            g.setColour(b.hasKeyboardFocus(false) ? juce::Colours::white : active || primary ? kOrange : kBorder);
            g.drawRoundedRectangle(box, 5, 1);
        }

        void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override
        {
            const bool primary = b.getComponentID() == "export" || (b.getToggleState() && b.getComponentID() == "mode");
            g.setColour(! b.isEnabled() ? kLabelColour.withAlpha(0.48f) : primary ? kField
                        : b.getToggleState() ? kOrange : kLabelColour);
            g.setFont(juce::FontOptions(b.getHeight() <= 24 ? 12.0f : 14.0f, juce::Font::bold));
            g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(4, 1), juce::Justification::centred, 1);
        }

        void drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
        {
            const float alpha = b.isEnabled() ? 1.0f : 0.45f;
            const bool on = b.getToggleState();
            auto box = juce::Rectangle<float>(14, 14).withCentre({ 10, (float) b.getHeight() / 2 });
            g.setColour((on ? kOrange : kField).withAlpha(alpha));
            g.fillRoundedRectangle(box, 3);
            g.setColour(over || b.hasKeyboardFocus(false) ? juce::Colours::white : on ? kOrange : kBorder);
            g.drawRoundedRectangle(box, 3, 1);
            if (on)
            {
                g.setColour(kField);
                const auto tick = getTickShape(10.0f);
                g.fillPath(tick, tick.getTransformToScaleToFit(box.reduced(2), true));
            }
            g.setColour(b.findColour(juce::ToggleButton::textColourId).withAlpha(alpha));
            g.setFont(juce::FontOptions(13.5f));
            g.drawFittedText(b.getButtonText(), b.getLocalBounds().withTrimmedLeft(24), juce::Justification::centredLeft, 1, 0.88f);
        }
    };
}

ExportDialog::ExportDialog(const Context& ctx) : context(ctx), theme(std::make_unique<ExportLookAndFeel>()), trackList(ctx.tracks)
{
    setLookAndFeel(theme.get());
    tooltipWindow.setLookAndFeel(theme.get());
    setUpLabels();
    setUpRange();
    setUpFormat();
    setUpTargets();
    setUpFolder();

    exportBtn.setComponentID("export");
    resetBtn.onClick = [this] { confirmReset(); };
    addAndMakeVisible(resetBtn);
    exportBtn.onClick = [this] { doExport(); };
    cancelBtn.onClick = [this] { if (onCancel) onCancel(); };
    addAndMakeVisible(exportBtn);
    addAndMakeVisible(cancelBtn);

    showUsedFields();
    setSize(840, 582);
}

ExportDialog::~ExportDialog()
{
    tooltipWindow.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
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
        l.setFont(juce::FontOptions(13.0f));
        l.setColour(juce::Label::textColourId, kLabelColour);
        addAndMakeVisible(l);
    };
    add(settingsLabel, tr(u8"書き出し設定"));
    add(modeHint, {});
    add(summaryLabel, {});
    add(detailLabel, {});
    add(extensionLabel, {});
    summaryLabel.setComponentID("summary");
    summaryLabel.setFont(juce::FontOptions(16.0f, juce::Font::bold));
    extensionLabel.setColour(juce::Label::backgroundColourId, kField);
    extensionLabel.setJustificationType(juce::Justification::centred);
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
    add(tracksLabel, {});
    tracksLabel.setColour(juce::Label::textColourId, kMint);
    tracksLabel.setJustificationType(juce::Justification::centredRight);
    for (auto* l : { &settingsLabel, &modeLabel })
    {
        l->setFont(juce::FontOptions(15.0f, juce::Font::bold));
        l->setColour(juce::Label::textColourId, juce::Colours::white);
    }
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

    barRangeSepLabel.setText("-", juce::dontSendNotification);
    barRangeSepLabel.setJustificationType(juce::Justification::centred);
    barRangeSepLabel.setColour(juce::Label::textColourId, kLabelColour);
    addAndMakeVisible(barRangeSepLabel);
    barEndEditor.setComponentID("endBar");
    for (auto* ed : { &barStartEditor, &barEndEditor })
    {
        ed->setJustification(juce::Justification::centred);
        ed->setIndents(2, 2);
        ed->setFont(juce::FontOptions(15.0f));
        ed->setInputRestrictions(6, "0123456789");
        ed->setText(juce::String(ed == &barStartEditor ? 1 : juce::jmax(1, context.projectEndBar)), juce::dontSendNotification);
        ed->onTextChange = [this] { updateSummary(); };
        addAndMakeVisible(ed);
    }
}

void ExportDialog::setUpFormat()
{
    SegmentButtons::setUp({ &wavBtn, &aiffBtn, &mp3Btn }, 4);
    wavBtn.setToggleState(true, juce::dontSendNotification);
    for (auto* b : { &wavBtn, &aiffBtn, &mp3Btn })
    {
        b->onClick = [this] { formatChanged(); };
        addAndMakeVisible(b);
    }

    for (int kbps : { 96, 128, 160, 192, 224, 256, 320 }) mp3BitrateBox.addItem(juce::String(kbps) + " kbps", kbps);
    mp3BitrateBox.setSelectedId(192, juce::dontSendNotification);

    const auto projectRate = juce::String((int) context.projectSr) + " Hz";
    sampleRateBox.addItem(tr(u8"プロジェクト") + " (" + juce::String(context.projectSr / 1000.0, 1) + "k)", idProjectRate);
    sampleRateBox.setTooltip(tr(u8"プロジェクト") + " (" + projectRate + ")");
    for (int rate : { 44100, 48000, 88200, 96000, 192000 }) sampleRateBox.addItem(juce::String(rate) + " Hz", rate);
    sampleRateBox.setSelectedId(idProjectRate, juce::dontSendNotification);

    bitDepthBox.addItem(tr(u8"16 bit"),       16);
    bitDepthBox.addItem(tr(u8"24 bit"),       24);
    bitDepthBox.addItem(tr(u8"32 bit float"), 32);
    bitDepthBox.setSelectedId(bitDepthBox.indexOfItemId(context.projectBits) >= 0 ? context.projectBits : 24, juce::dontSendNotification);

    for (auto* box : { &mp3BitrateBox, &sampleRateBox, &bitDepthBox }) addAndMakeVisible(box);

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
    sampleRateBox.onChange = mp3BitrateBox.onChange = [this] { updateSummary(); };
    bitDepthChanged();
    formatChanged();
}

void ExportDialog::setUpTargets()
{
    SegmentButtons::setUp({ &modeMixdownBtn, &modeTrackBtn }, 2);
    SegmentButtons::setUp({ &mixMonoBtn, &mixStereoBtn }, 3);
    modeMixdownBtn.setComponentID("mode");
    modeTrackBtn.setComponentID("mode");
    modeMixdownBtn.setToggleState(true, juce::dontSendNotification);
    mixMonoBtn.onClick = mixStereoBtn.onClick = [this] { updateSummary(); };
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
    trackList.onTicksChanged = [this]
    {
        masterToggle.setToggleState(trackList.isAllTicked(), juce::dontSendNotification);
        updateSummary();
    };
    for (int i = 0; i < trackList.getNumRows(); ++i)
    {
        auto& row = trackList.getRow(i);
        row.mono.onClick = row.stereo.onClick = [this] { updateSummary(); };
    }
    addAndMakeVisible(masterToggle);
    addAndMakeVisible(trackList);
}

void ExportDialog::setUpFolder()
{
    folderEditor.setText(context.defaultFolder.getFullPathName(), juce::dontSendNotification);
    folderEditor.setTooltip(folderEditor.getText());
    folderEditor.onTextChange = [this] { folderEditor.setTooltip(folderEditor.getText()); };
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
    updateSummary();
}

void ExportDialog::formatChanged()
{
    const bool isMp3 = mp3Btn.getToggleState(), isAiff = aiffBtn.getToggleState();
    mp3BitrateLabel.setVisible(isMp3);
    mp3BitrateBox  .setVisible(isMp3);
    bitDepthLabel.setVisible(! isMp3);
    bitDepthBox  .setVisible(! isMp3);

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
    updateSummary();
}

void ExportDialog::showUsedFields()
{
    const bool stems = modeTrackBtn.getToggleState(), bars = rangeBarsBtn.getToggleState();
    modeHint.setText(stems ? tr(u8"選んだトラックを1つずつ別のファイルに保存します。")
                           : tr(u8"ミュート中のトラックを除き、1つのファイルにまとめます。"),
                     juce::dontSendNotification);
    rulerRangeLabel.setVisible(rangeRulerBtn.getToggleState());
    for (auto* c : std::initializer_list<juce::Component*> { &barStartLabel, &barStartEditor, &barRangeSepLabel, &barEndLabel, &barEndEditor })
        c->setVisible(bars);
    for (auto* c : std::initializer_list<juce::Component*> { &nameLabel, &nameEditor, &extensionLabel, &mixChannelsLabel, &mixMonoBtn, &mixStereoBtn })
        c->setVisible(! stems);
    for (auto* c : std::initializer_list<juce::Component*> { &tracksLabel, &masterToggle, &trackList })
        c->setVisible(stems);
    resized();
    updateSummary();
}

void ExportDialog::confirmReset()
{
    Notice::ask(tr(u8"リセット"), tr(u8"書き出し設定を初期状態に戻しますか？"), tr(u8"リセット"),
                [safe = juce::Component::SafePointer<ExportDialog>(this)] { if (safe != nullptr) safe->resetSettings(); });
}

void ExportDialog::resetSettings()
{
    rangeProjectBtn.setToggleState(true, juce::dontSendNotification);
    barStartEditor.setText("1", false);
    barEndEditor.setText(juce::String(juce::jmax(1, context.projectEndBar)), false);
    modeMixdownBtn.setToggleState(true, juce::dontSendNotification);
    mixStereoBtn.setToggleState(true, juce::dontSendNotification);
    wavBtn.setToggleState(true, juce::dontSendNotification);
    sampleRateBox.setSelectedId(idProjectRate, juce::dontSendNotification);
    mp3BitrateBox.setSelectedId(192, juce::dontSendNotification);
    bitDepthBox.setItemEnabled(32, true);
    bitDepthBox.setSelectedId(bitDepthBox.indexOfItemId(context.projectBits) >= 0 ? context.projectBits : 24, juce::dontSendNotification);
    autoRenameBtn.setToggleState(true, juce::dontSendNotification);
    revealAfterBtn.setToggleState(true, juce::dontSendNotification);
    nameEditor.setText(context.defaultBaseName, false);
    folderEditor.setText(context.defaultFolder.getFullPathName(), true);
    for (int i = 0; i < trackList.getNumRows(); ++i)
    {
        auto& row = trackList.getRow(i);
        row.pre.setToggleState(true, juce::dontSendNotification);
        (context.tracks[(size_t) i].isStereoByDefault ? row.stereo : row.mono).setToggleState(true, juce::dontSendNotification);
    }
    trackList.tickAll(true);
    bitDepthChanged();
    formatChanged();
    showUsedFields();
}

void ExportDialog::updateSummary()
{
    ExportEngine::Options o;
    readFormat(o);
    const bool stems = modeTrackBtn.getToggleState();
    int count = context.tracks.empty() ? 0 : 1;
    int channels = mixStereoBtn.getToggleState() ? 2 : 1;
    if (stems)
    {
        count = channels = 0;
        for (int i = 0; i < trackList.getNumRows(); ++i)
        {
            auto& row = trackList.getRow(i);
            if (! row.tick.getToggleState()) continue;
            ++count;
            channels += row.stereo.getToggleState() ? 2 : 1;
        }
        tracksLabel.setText(juce::String(count) + " / " + juce::String(trackList.getNumRows()), juce::dontSendNotification);
    }
    const bool valid = readRange(o, false);
    exportBtn.setEnabled(count > 0 && valid);
    exportBtn.setButtonText(count > 0 ? tr(u8"{N}件を書き出す").replace("{N}", juce::String(count)) : tr(u8"書き出し"));
    const auto format = (mp3Btn.getToggleState() ? mp3Btn : aiffBtn.getToggleState() ? aiffBtn : wavBtn).getButtonText();
    extensionLabel.setText("." + format.toLowerCase(), juce::dontSendNotification);
    const double rate = o.sampleRate > 0 ? o.sampleRate : context.projectSr;
    const bool mp3 = o.format == ExportEngine::Format::MP3;
    juce::String details;
    details << format << "   /   " << juce::String((int) rate) << " Hz   /   "
            << (mp3 ? mp3BitrateBox.getText() : bitDepthBox.getText());
    if (! stems) details << "   /   " << (channels == 1 ? mixMonoBtn : mixStereoBtn).getButtonText();
    detailLabel.setText(details, juce::dontSendNotification);

    juce::String summary;
    if (! valid) summary = tr(u8"書き出し範囲が無効です");
    else if (count == 0) summary = stems ? tr(u8"書き出すトラックを選択してください") : tr(u8"書き出せるトラックがありません");
    else
    {
        const double duration = o.endSec - o.startSec;
        const auto seconds = juce::roundToInt(duration);
        // ヘッダー等を除いた概算。MP3 のビットレートはチャンネル単位ではなくファイル単位。
        const double bytes = duration / 8.0 * (mp3 ? 1000.0 * o.mp3BitrateKbps * count : rate * o.bitDepth * channels);
        summary << juce::String(seconds / 60).paddedLeft('0', 2) << ":" << juce::String(seconds % 60).paddedLeft('0', 2)
                << "     " << juce::String::fromUTF8(u8"≈ ") << juce::String(bytes / 1.0e6, 1) << " MB";
    }
    summaryLabel.setColour(juce::Label::textColourId, valid && count > 0 ? kMint : kOrange);
    summaryLabel.setText(summary, juce::dontSendNotification);
}

void ExportDialog::resized()
{
    if (getWidth() == 0) return;
    auto body = getLocalBounds().reduced(kPad, 0);
    titleLabel.setBounds(body.removeFromTop(kHeader).withTrimmedLeft(93));
    auto footer = body.removeFromBottom(kFooter);
    exportBtn.setBounds(footer.removeFromRight(150).withSizeKeepingCentre(146, 42));
    cancelBtn.setBounds(footer.removeFromRight(105).withSizeKeepingCentre(100, 38));
    resetBtn.setBounds(footer.removeFromRight(93).withSizeKeepingCentre(88, 38));
    summaryLabel.setBounds(footer.getX(), footer.getY() + 13, footer.getWidth(), 25);
    detailLabel.setBounds(footer.getX(), footer.getY() + 39, footer.getWidth(), 20);

    body.reduce(0, 16);
    auto left = body.removeFromLeft(getWidth() * 46 / 100 - 2 * kPad);
    auto right = body.withTrimmedLeft(2 * kPad);
    settingsLabel.setBounds(left.removeFromTop(28).withTrimmedLeft(22));
    modeLabel.setBounds(right.removeFromTop(28).withTrimmedLeft(22));
    const auto label = [](juce::Label& l, juce::Rectangle<int>& r) { l.setBounds(r.removeFromTop(21)); };

    left.removeFromTop(5);
    label(rangeLabel, left);
    SegmentButtons::layOut({ &rangeProjectBtn, &rangeRulerBtn, &rangeBarsBtn }, left.removeFromTop(36));
    left.removeFromTop(6);
    if (rulerRangeLabel.isVisible()) rulerRangeLabel.setBounds(left.removeFromTop(30));
    if (barStartEditor.isVisible())
    {
        auto row = left.removeFromTop(30);
        const int half = (row.getWidth() - 20) / 2;
        barStartLabel.setBounds(row.removeFromLeft(half - 65));
        barStartEditor.setBounds(row.removeFromLeft(65));
        barRangeSepLabel.setBounds(row.removeFromLeft(20));
        barEndLabel.setBounds(row.removeFromLeft(half - 65));
        barEndEditor.setBounds(row);
    }
    left.removeFromTop(getHeight() >= 570 ? 13 : 5);
    label(formatLabel, left);
    SegmentButtons::layOut({ &wavBtn, &aiffBtn, &mp3Btn }, left.removeFromTop(36));
    left.removeFromTop(getHeight() >= 570 ? 16 : 10);
    auto row = left.removeFromTop(56);
    auto rate = row.removeFromLeft(row.getWidth() * 59 / 100);
    label(sampleRateLabel, rate);
    sampleRateBox.setBounds(rate.withTrimmedRight(9));
    const bool mp3 = mp3Btn.getToggleState();
    label(mp3 ? mp3BitrateLabel : bitDepthLabel, row);
    (mp3 ? mp3BitrateBox : bitDepthBox).setBounds(row);

    left.removeFromTop(8);
    ditherBtn.setBounds(left.removeFromTop(26));
    left.removeFromTop(12);
    autoRenameBtn.setBounds(left.removeFromTop(26));
    revealAfterBtn.setBounds(left.removeFromTop(26));

    SegmentButtons::layOut({ &modeMixdownBtn, &modeTrackBtn }, right.removeFromTop(40));
    modeHint.setBounds(right.removeFromTop(32));
    right.removeFromTop(5);
    if (trackList.isVisible())
    {
        auto header = right.removeFromTop(25);
        masterToggle.setBounds(header.removeFromLeft(160));
        tracksLabel.setBounds(header);
        right.removeFromTop(4);
        trackList.setBounds(right.removeFromTop(right.getHeight() - 68));
    }
    else
    {
        label(nameLabel, right);
        auto name = right.removeFromTop(36);
        extensionLabel.setBounds(name.removeFromRight(50));
        nameEditor.setBounds(name);
        right.removeFromTop(12);
        label(mixChannelsLabel, right);
        SegmentButtons::layOut({ &mixMonoBtn, &mixStereoBtn }, right.removeFromTop(36));
    }
    right.removeFromTop(12);
    label(folderLabel, right);
    auto folder = right.removeFromTop(35);
    browseBtn.setBounds(folder.removeFromRight(86));
    folderEditor.setBounds(folder.withTrimmedRight(5));
    repaint();
}

void ExportDialog::paint(juce::Graphics& g)
{
    const int divider = getWidth() * 46 / 100, bottom = getHeight() - kFooter;
    g.setGradientFill({ juce::Colour(0xff33353c), 0, 0, juce::Colour(0xff222429), 0, (float) getHeight(), false });
    g.fillAll();
    g.setColour(juce::Colour(0xff181a1f));
    g.fillRect(0, bottom, getWidth(), kFooter);
    g.setColour(juce::Colours::white.withAlpha(0.1f));
    g.fillRect(0, kHeader, getWidth(), 1);
    g.fillRect(0, bottom, getWidth(), 1);
    g.fillRect(divider, kHeader + 18, 1, bottom - kHeader - 36);
    g.fillRect(kPad, ditherBtn.getBottom() + 6, divider - 2 * kPad, 1);
    g.fillRect(103, 20, 1, 22);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    g.drawText("Utawave", kPad, 0, 76, kHeader, juce::Justification::centredLeft);
    g.setColour(kOrange);
    for (int i = 0; i < 3; ++i)
    {
        const int y = settingsLabel.getBounds().getCentreY() - 5 + i * 5;
        g.fillRect(kPad, y, 16, 1);
        g.fillRect(kPad + (i == 1 ? 10 : 4), y - 2, 3, 5);
        const float x = (float) (divider + kPad);
        const float top = (float) (y - 2);
        g.drawLine(x, top, x + 8, top + 4, 1.5f);
        g.drawLine(x + 8, top + 4, x + 16, top, 1.5f);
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
            if (f.isDirectory()) folderEditor.setText(f.getFullPathName(), true);
        });
}

void ExportDialog::doExport()
{
    ExportEngine::Options options;
    if (! readRange(options, true) || ! readFolder(options) || ! readTracks(options)) return;
    readFormat(options);
    if (onExport) onExport(options);
}

bool ExportDialog::readRange(ExportEngine::Options& o, bool warn) const
{
    const auto wrong = [warn](const juce::String& why) { if (warn) Notice::warn(tr(u8"範囲エラー"), why); return false; };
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
        if (! context.barToSec) return wrong(tr(u8"書き出し範囲が無効です"));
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
    const int rate = sampleRateBox.getSelectedId();
    o.format         = aiffBtn.getToggleState() ? ExportEngine::Format::AIFF
                     : mp3Btn.getToggleState()  ? ExportEngine::Format::MP3 : ExportEngine::Format::WAV;
    o.bitDepth       = bitDepthBox.getSelectedId();
    o.sampleRate     = rate == idProjectRate ? 0.0 : (double) rate;
    o.dither         = ditherBtn.getToggleState();
    o.mp3BitrateKbps = mp3BitrateBox.getSelectedId();
    o.autoRename     = autoRenameBtn.getToggleState();
    o.revealAfter    = revealAfterBtn.getToggleState();
}

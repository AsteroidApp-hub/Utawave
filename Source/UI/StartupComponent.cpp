// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "StartupComponent.h"
#include "AudioSettingsPage.h"
#include "Notice.h"
#include "../Localisation.h"
#include "../Project/RecentProjects.h"
#include "../Project/AppPreferences.h"
#include "OpenDialog.h"

ProjectLocationButton::ProjectLocationButton(Action a)
    : juce::TextButton(a == Action::browse ? tr(u8"保存先を参照") : tr(u8"保存先を既定に戻す")), action(a)
{
    setTooltip(getButtonText());
}

void ProjectLocationButton::paintButton(juce::Graphics& g, bool over, bool down)
{
    const bool left = action == Action::browse;
    const auto bounds = getLocalBounds().toFloat();
    // 外側の角だけを丸め、中央は両側の半ピクセルの枠を合わせる。
    juce::Path background;
    background.addRoundedRectangle(left ? 0.5f : 0.0f, 0.5f, bounds.getWidth() - 0.5f, bounds.getHeight() - 1,
                                   6, 6, left, !left, left, !left);
    g.setColour(juce::Colour(down ? 0xff202125 : over ? 0xff3b3e45 : 0xff303239));
    g.fillPath(background);
    g.setColour(SettingsLookAndFeel::border);
    g.strokePath(background, juce::PathStrokeType(1));
    if (hasKeyboardFocus(false))
    {
        g.setColour(SettingsLookAndFeel::orange);
        g.drawRoundedRectangle(bounds.reduced(1), 5, 1);
    }

    juce::Path icon;
    if (left)
    {
        icon.startNewSubPath(2, 6);
        icon.quadraticTo(2, 4, 4, 4);
        icon.lineTo(9, 4);
        icon.lineTo(12, 7);
        icon.lineTo(20, 7);
        icon.quadraticTo(22, 7, 22, 9);
        icon.lineTo(22, 18);
        icon.quadraticTo(22, 20, 20, 20);
        icon.lineTo(4, 20);
        icon.quadraticTo(2, 20, 2, 18);
        icon.closeSubPath();
    }
    else
    {
        icon.startNewSubPath(3, 10.5f);
        icon.lineTo(12, 3);
        icon.lineTo(21, 10.5f);
        icon.startNewSubPath(5, 9);
        icon.lineTo(5, 20.5f);
        icon.lineTo(10, 20.5f);
        icon.lineTo(10, 13.5f);
        icon.lineTo(14, 13.5f);
        icon.lineTo(14, 20.5f);
        icon.lineTo(19, 20.5f);
        icon.lineTo(19, 9);
    }
    const auto centre = bounds.getCentre();
    g.setColour(over || down ? SettingsLookAndFeel::orange : SettingsLookAndFeel::text);
    g.strokePath(icon, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                 juce::AffineTransform::scale(0.75f).translated(centre.x - 9, centre.y - 9));
}

StartupComponent::StartupComponent(bool showAds)
    : adsEnabled(showAds)
{
    theme.setColour(juce::TextEditor::backgroundColourId, theme.field);
    theme.setColour(juce::TextEditor::outlineColourId, theme.border);
    theme.setColour(juce::TextEditor::focusedOutlineColourId, theme.orange);
    theme.setColour(juce::TextEditor::textColourId, juce::Colours::white);
    theme.setColour(juce::TextEditor::highlightColourId, theme.orange.withAlpha(0.38f));
    setLookAndFeel(&theme);
    if (AppPreferences::load().showTooltips)
    {
        tooltipWindow = std::make_unique<juce::TooltipWindow>(this);
        tooltipWindow->setLookAndFeel(&theme);
    }

    setUpHeader();
    setUpNewProject();
    setUpDevice();
    setUpRecents();
    if (adsEnabled)
    {
        addHeading(adsLabel, tr(u8"広告"));
        adPanel = std::make_unique<AdPanel>();
        addAndMakeVisible(*adPanel);
        adPanel->load();
    }
    setSize(adsEnabled ? kWidthWithAds : kWidthNoAds, kHeight);
    startUpdateCheck();
}

void StartupComponent::addLabel(juce::Label& label, const juce::String& text, const juce::FontOptions& font, juce::Colour colour)
{
    label.setBorderSize(juce::BorderSize<int>(0));
    label.setText(text, juce::dontSendNotification);
    label.setFont(font);
    label.setColour(juce::Label::textColourId, colour);
    addAndMakeVisible(label);
}

void StartupComponent::addHeading(juce::Label& label, const juce::String& text)
{
    addLabel(label, text, juce::FontOptions(15.0f, juce::Font::bold), juce::Colours::white);
}

void StartupComponent::setUpHeader()
{
    // アップデートの知らせ (右上)。新しい版が見つかるまで隠しておく
    updateBanner.setColour(juce::HyperlinkButton::textColourId, theme.mint);
    updateBanner.setJustificationType(juce::Justification::centredRight);
    updateBanner.setFont(juce::FontOptions(13.0f, juce::Font::bold), false, juce::Justification::centredRight);
    addChildComponent(updateBanner);
}

// 左: 新しい曲の名前・保存先・形式。保存先と形式は、前に作った時のものを引き継ぐ
void StartupComponent::setUpNewProject()
{
    const auto prefs = AppPreferences::load();
    addHeading(newSectionLabel, tr(u8"新規プロジェクト"));
    const auto addField = [this](juce::Label& label, const juce::String& text)
    {
        addLabel(label, text, juce::FontOptions(13.5f), theme.text);
    };

    addField(nameLabel, tr(u8"プロジェクト名"));
    for (auto* editor : { &nameEditor, &locationEditor })
    {
        editor->setIndents(9, 4);
        editor->setJustification(juce::Justification::centredLeft);
        editor->setFont(juce::FontOptions(editor == &nameEditor ? 16.0f : 13.5f));
    }
    nameEditor.setText("Untitled", juce::dontSendNotification);
    nameEditor.setSelectAllWhenFocused(true);
    addAndMakeVisible(nameEditor);

    addField(locationLabel, tr(u8"保存先"));
    const auto showLocation = [this](const juce::File& folder)
    {
        folder.createDirectory();
        locationEditor.setText(folder.getFullPathName(), juce::dontSendNotification);
    };
    showLocation(juce::File::isAbsolutePath(prefs.lastProjectLocation) ? juce::File(prefs.lastProjectLocation) : defaultProjectLocation());
    addAndMakeVisible(locationEditor);
    browseLocBtn.onClick = [this] { chooseLocation(); };
    addAndMakeVisible(browseLocBtn);
    defaultLocBtn.onClick = [this, showLocation]
    {
        showLocation(defaultProjectLocation());
        persistProjectLocation({});   // 次に起動した時も既定の場所
    };
    addAndMakeVisible(defaultLocBtn);

    // レートの項目は、機器を開いてから、その機器で使えるものだけを並べる (populateSampleRateBox)
    addField(sampleRateLabel, tr(u8"サンプルレート"));
    lastProjectSrPref = prefs.lastProjectSampleRate;
    sampleRateBox.onChange = [this] { srUserPicked = true; };   // 自分で選んだら、以後は機器に合わせて変えない
    addAndMakeVisible(sampleRateBox);

    addField(bitDepthLabel, tr(u8"ビット深度"));
    bitDepthBox.addItem(tr(u8"16 bit"),       16);
    bitDepthBox.addItem(tr(u8"24 bit"),       24);
    bitDepthBox.addItem(tr(u8"32 bit float"), 32);
    bitDepthBox.setSelectedId(prefs.lastProjectBitDepth, juce::dontSendNotification);
    if (bitDepthBox.getSelectedId() == 0) bitDepthBox.setSelectedId(32, juce::dontSendNotification);
    addAndMakeVisible(bitDepthBox);

    createBtn.onClick = [this] { createNewProject(); };
    createBtn.setComponentID("create");
    addAndMakeVisible(createBtn);
}

// 音の機器。設定はメイン画面と同じファイルなので、ここで選んだものがそのまま使われる
void StartupComponent::setUpDevice()
{
    addLabel(deviceLabel, tr(u8"オーディオI/F"), juce::FontOptions(13.5f), theme.text);
    addLabel(deviceSummaryLabel, {}, juce::FontOptions(13.0f), theme.mint);
    deviceSummaryLabel.setBorderSize({ 4, 8, 4, 8 });
    deviceSummaryLabel.setMinimumHorizontalScale(0.8f);
    deviceChangeBtn.onClick = [this] { showDeviceDialog(); };
    addAndMakeVisible(deviceChangeBtn);

    AudioDeviceSettings::initialise(startupDeviceManager, 2, 2);
    startupDeviceManager.addChangeListener(this);
    refreshDeviceLabel();
    populateSampleRateBox();
}

void StartupComponent::setUpRecents()
{
    addHeading(recentsLabel, tr(u8"最近使ったプロジェクト"));
    recentsList.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    recentsList.setRowHeight(56);
    recentsList.setMultipleSelectionEnabled(false);
    addAndMakeVisible(recentsList);
    openBtn.onClick = [this] { browseExisting(); };
    addAndMakeVisible(openBtn);
    refreshRecents();
}

StartupComponent::~StartupComponent()
{
    if (updateCancel != nullptr)
        updateCancel->store(true);   // worker の結果配信を打ち切る
    // 設定画面を開いたまま終了すると、画面側が破棄済みの startupDeviceManager に触れて落ちる
    deviceDialog.deleteAndZero();
    startupDeviceManager.removeChangeListener(this);
    startupDeviceManager.closeAudioDevice();
    tooltipWindow.reset();
    setLookAndFeel(nullptr);
}

void StartupComponent::startUpdateCheck()
{
   #if defined(UTAWAVE_MS_STORE)
    return;   // Store 版は Store が自動更新する (アプリから別の入手先へ案内してはいけない)
   #else
    updateCancel = std::make_shared<std::atomic<bool>>(false);

    juce::Component::SafePointer<StartupComponent> safe(this);
    UpdateChecker::check(UpdateChecker::defaultVersionUrl(),
                         UpdateChecker::defaultDownloadPageUrl(), updateCancel,
        [safe](UpdateInfo info, bool ok) mutable
        {
            if (auto* self = safe.getComponent())
                if (ok && UpdateChecker::isNewerVersion(info.version,
                                                        UpdateChecker::currentAppVersion()))
                    self->showUpdateBanner(info);
        });
   #endif
}

void StartupComponent::showUpdateBanner(const UpdateInfo& info)
{
    updateBanner.setButtonText(tr(u8"アップデートがあります") + "  " + info.tag + "   ↓");
    updateBanner.setURL(juce::URL(info.pageUrl));            // クリックで既定ブラウザがこの URL を開く
    updateBanner.setTooltip(tr(u8"ダウンロードページを開く"));  // setURL がツールチップを上書きするので後に
    updateBanner.setVisible(true);
    updateBanner.toFront(false);
    layoutUpdateBanner();                                    // テキスト幅で右端に再配置
}

void StartupComponent::layoutUpdateBanner()
{
    if (! updateBanner.isVisible() || updateBannerArea.isEmpty())
        return;

    updateBanner.setBounds(updateBannerArea);     // まず領域全体に置いて高さを確定
    updateBanner.changeWidthToFitText();          // 幅をテキストに合わせる (左上基準・+6px)
    const int w = juce::jmin(updateBanner.getWidth(), updateBannerArea.getWidth());
    updateBanner.setBounds(updateBannerArea.getRight() - w, updateBannerArea.getY(),
                           w, updateBannerArea.getHeight());   // 右端へ寄せる
}

void StartupComponent::refreshRecents()
{
    recents = RecentProjects::load();
    recentsList.updateContent();
    recentsList.repaint();
    repaint();
}

StartupComponent::Columns StartupComponent::computeColumns() const
{
    auto band = getLocalBounds().withTrimmedTop(theme.header);
    Columns c;
    if (adsEnabled) c.adCol = band.removeFromRight(kWidthWithAds - kWidthNoAds);
    c.newCol = band.removeFromLeft(band.getWidth() / 2);
    c.recentsCol = band;
    return c;
}

void StartupComponent::paint(juce::Graphics& g)
{
    theme.frame(g, getLocalBounds(), tr(u8"プロジェクトを作成または開く"), /*showFooter=*/ false);
    const auto cols = computeColumns();
    g.setColour(theme.border);
    g.fillRect(cols.recentsCol.getX(), theme.header + 18, 1, cols.recentsCol.getHeight() - 36);
    if (adsEnabled)
    {
        g.setColour(juce::Colour(0xff202228));
        g.fillRect(cols.adCol.withTrimmedTop(1));
    }

    // 新規作成と履歴の見出し
    const int x = newSectionLabel.getX() - 18, y = newSectionLabel.getBounds().getCentreY();
    g.setColour(theme.orange);
    g.fillRect(x - 7, y - 1, 14, 2);
    g.fillRect(x - 1, y - 7, 2, 14);
    const float cx = (float) recentsLabel.getX() - 18, cy = (float) y;
    g.drawEllipse(cx - 7, cy - 7, 14, 14, 1.6f);
    g.drawLine(cx, cy - 4, cx, cy, 1.6f);
    g.drawLine(cx, cy, cx + 3, cy + 2, 1.6f);

    g.setColour(theme.field);
    g.fillRoundedRectangle(deviceSummaryLabel.getBounds().toFloat(), 5);
    const auto list = recentsList.getBounds();
    g.fillRoundedRectangle(list.toFloat(), 6);
    if (recents.isEmpty())
    {
        g.setColour(theme.text);
        g.setFont(juce::FontOptions(14.0f));
        g.drawFittedText(tr(u8"最近使ったプロジェクトはありません"), list.reduced(10), juce::Justification::centred, 2);
    }
    else
    {
        g.setColour(juce::Colour(0xffb9bfcb));
        g.setFont(juce::FontOptions(12.5f));
        g.drawFittedText(tr(u8"ダブルクリックまたは Enter で開く"), list.getX(), list.getBottom() + 2,
                         list.getWidth(), 24, juce::Justification::centredLeft, 1);
    }
}

void StartupComponent::resized()
{
    const auto cols = computeColumns();
    updateBannerArea = juce::Rectangle<int>(cols.recentsCol.getX() + 48, 16,
                                            getWidth() - cols.recentsCol.getX() - 76, 30);
    layoutUpdateBanner();
    // 列ごとに操作ボタンまでを一組にする。
    auto project = cols.newCol.reduced(24, 18).withTrimmedBottom(6);
    auto recent = cols.recentsCol.reduced(24, 18).withTrimmedBottom(6);
    createBtn.setBounds(project.removeFromBottom(40));
    openBtn.setBounds(recent.removeFromBottom(40));
    layoutNewProject(project.withTrimmedBottom(26));
    recentsLabel.setBounds(recent.removeFromTop(28).withTrimmedLeft(26));
    recentsList.setBounds(recent.withTrimmedTop(14).withTrimmedBottom(42));
    if (adPanel != nullptr)
    {
        auto ad = cols.adCol.reduced(20, 18);
        adsLabel.setBounds(ad.removeFromTop(28));
        adPanel->setBounds(ad.withTrimmedTop(10));
    }
}

void StartupComponent::layoutNewProject(juce::Rectangle<int> area)
{
    newSectionLabel.setBounds(area.removeFromTop(28).withTrimmedLeft(26));
    area.removeFromTop(12);
    const auto labelled = [](juce::Label& label, juce::Rectangle<int> place)
    {
        label.setBounds(place.removeFromTop(22));
        return place;
    };
    const int rowGap = (area.getHeight() - 4 * 58) / 3;
    const auto nextRow = [&area, rowGap]
    {
        const auto row = area.removeFromTop(58);
        area.removeFromTop(rowGap);
        return row;
    };

    nameEditor.setBounds(labelled(nameLabel, nextRow()));

    auto location = labelled(locationLabel, nextRow());
    defaultLocBtn.setBounds(location.removeFromRight(39));
    browseLocBtn.setBounds(location.removeFromRight(39));
    location.removeFromRight(6);
    locationEditor.setBounds(location);

    auto format = nextRow();
    sampleRateBox.setBounds(labelled(sampleRateLabel, format.removeFromLeft(format.getWidth() / 2 - 6)));
    format.removeFromLeft(12);
    bitDepthBox.setBounds(labelled(bitDepthLabel, format));

    auto device = labelled(deviceLabel, nextRow());
    deviceChangeBtn.setBounds(device.removeFromRight(80));
    device.removeFromRight(6);
    deviceSummaryLabel.setBounds(device);
}

juce::File StartupComponent::defaultProjectLocation()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Utawave");
}

void StartupComponent::persistProjectLocation(const juce::String& path)
{
    // 保存先を AppPreferences に記憶する (空 = 既定へリセット)。他項目を壊さないよう load→変更→save。
    auto p = AppPreferences::load();
    p.lastProjectLocation = path;
    p.save();
}

void StartupComponent::chooseLocation()
{
    const auto curText = locationEditor.getText().trim();
    juce::File current = juce::File::isAbsolutePath(curText) ? juce::File(curText) : juce::File();
    if (!current.isDirectory())
        current = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

    fileChooser = std::make_unique<juce::FileChooser>(
        tr(u8"保存先フォルダを選択"), current, "*", true);

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                            | juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f.isDirectory())
            {
                locationEditor.setText(f.getFullPathName(), juce::dontSendNotification);
                persistProjectLocation(f.getFullPathName());   // 選んだ保存先を記憶 (次回起動も維持)
            }
        });
}

void StartupComponent::browseExisting()
{
    juce::File startDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                              .getChildFile("Utawave");
    if (!startDir.isDirectory())
        startDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

    fileChooser = std::make_unique<juce::FileChooser>(
        // 新拡張子のみ (ProjectManager::openWildcard と同義。include を増やさないため直書き)
        tr(u8"プロジェクトを開く"), startDir, "*.uta", true);

    fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                            | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (auto chosen = onProjectChosen; chosen && f.existsAsFile())   // 呼ぶとこの画面ごと片付くので、写しを呼ぶ
            {
                startupDeviceManager.closeAudioDevice();
                chosen(f, 0.0, 0, false);
            }
        });
}

void StartupComponent::createNewProject()
{
    // 前後の . と空白は除く ("." や ".." は親/同じフォルダを指し、Windows は末尾の . と空白を
    // 落としてフォルダ名がずれる)。名前はフォルダとファイルの両方に付くので、長すぎると Windows の
    // パスの長さ制限 (260 文字) を超えて保存できない
    constexpr int kMaxNameLength = 80;
    auto name = juce::File::createLegalFileName(nameEditor.getText().trim())
                    .substring(0, kMaxNameLength)
                    .trimCharactersAtStart(". ").trimCharactersAtEnd(". ");
    if (name.isEmpty()) name = "Untitled";

    // 手入力の保存先が相対パスだと、アプリの作業フォルダ (Windows はインストール先 =
    // アンインストールで消える場所) に作られてしまうので受け付けない
    const auto locText = locationEditor.getText().trim();
    if (! juce::File::isAbsolutePath(locText))
    {
        Notice::warn(tr(u8"保存先エラー"), tr(u8"保存先のフォルダを正しく指定してください (右のフォルダのボタンから選べます)"));
        return;
    }
    juce::File loc(locText);
    if (!loc.isDirectory())
    {
        if (!loc.createDirectory())
        {
            Notice::warn(tr(u8"保存先エラー"), tr(u8"保存先フォルダを作成できませんでした"));
            return;
        }
    }

    auto projectDir  = loc.getChildFile(name);
    auto projectFile = projectDir.getChildFile(name + ".uta");

    if (projectDir.exists() && !projectDir.isDirectory())
    {
        Notice::warn(tr(u8"作成できません"), tr(u8"同名のファイルが既に存在します"));
        return;
    }
    if (projectFile.existsAsFile())
    {
        Notice::show(juce::MessageBoxIconType::QuestionIcon, tr(u8"既存のプロジェクト"), tr(u8"同名のプロジェクトが既に存在します。\n別の名前を指定してください。"));
        return;
    }

    // 作れなければここで止める (書き込み権限の無い場所や、Windows で使えない名前 "CON" 等)。
    // 素通しすると、作ったはずのプロジェクトが保存も録音もできない状態で開いてしまう
    if (! projectDir.createDirectory() || ! projectDir.getChildFile("Audio").createDirectory())
    {
        Notice::warn(tr(u8"保存先エラー"), tr(u8"プロジェクトのフォルダを作成できませんでした。別の名前か保存先を指定してください"));
        return;
    }
    projectDir.getChildFile("Cache").createDirectory();

    double sr = (double)juce::jmax(1, sampleRateBox.getSelectedId());
    int    bd = juce::jmax(16, bitDepthBox.getSelectedId());

    // 手入力の保存先も次回へ引き継ぐ (既定と同じなら記憶せず既定扱いのまま)。
    if (loc == defaultProjectLocation())
        persistProjectLocation({});
    else
        persistProjectLocation(loc.getFullPathName());

    if (auto chosen = onProjectChosen)   // 呼ぶとこの画面ごと片付くので、写しを呼ぶ
    {
        startupDeviceManager.closeAudioDevice();
        chosen(projectFile, sr, bd, true);
    }
}

int StartupComponent::getNumRows()
{
    return recents.size();
}

void StartupComponent::paintListBoxItem(int rowNumber, juce::Graphics& g,
                                        int width, int height, bool rowIsSelected)
{
    if (! juce::isPositiveAndBelow(rowNumber, recents.size())) return;
    const auto& file = recents.getReference(rowNumber);
    if (rowIsSelected) g.fillAll(theme.orange.withAlpha(0.13f));
    g.setColour(theme.border);
    constexpr int inset = 12;
    const int textWidth = width - 2 * inset;
    g.fillRect(inset, height - 1, textWidth, 1);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(14.5f, juce::Font::bold));
    g.drawText(file.getFileNameWithoutExtension(), inset, 7, textWidth, 21, juce::Justification::centredLeft, true);
    g.setColour(juce::Colour(0xffadb3bf));
    g.setFont(juce::FontOptions(12.0f));
    auto path = file.getParentDirectory().getFullPathName();
    if (juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), path) > textWidth)
        path = juce::String::fromUTF8(u8"…") + juce::File::getSeparatorString() + file.getParentDirectory().getFileName();
    g.drawText(path, inset, 28, textWidth, 19, juce::Justification::centredLeft, true);
}

juce::String StartupComponent::getTooltipForRow(int row)
{
    return juce::isPositiveAndBelow(row, recents.size()) ? recents.getReference(row).getFullPathName() : juce::String();
}

void StartupComponent::returnKeyPressed(int row) { openRecent(row); }

void StartupComponent::listBoxItemDoubleClicked(int row, const juce::MouseEvent&) { openRecent(row); }

void StartupComponent::openRecent(int row)
{
    if (row < 0 || row >= recents.size()) return;
    auto f = recents.getReference(row);
    if (!f.existsAsFile())
    {
        RecentProjects::remove(f);
        refreshRecents();
        return;
    }
    if (auto chosen = onProjectChosen)   // 呼ぶとこの画面ごと片付くので、写しを呼ぶ
    {
        startupDeviceManager.closeAudioDevice();
        chosen(f, 0.0, 0, false);
    }
}

void StartupComponent::refreshDeviceLabel()
{
    auto s = AudioDeviceSettings::getDeviceSummary(startupDeviceManager);
    deviceSummaryLabel.setTooltip(s);
    deviceSummaryLabel.setText(s.isEmpty()
                                   ? tr(u8"未選択")
                                   : s,
                               juce::dontSendNotification);
}

void StartupComponent::showDeviceDialog()
{
    auto* page = new AudioSettingsPage(startupDeviceManager, AudioSettingsPage::Mode::startup);
    deviceDialog = openDialog(page, tr(u8"オーディオI/F の設定"), juce::Colour(0xff1a1a1a), true);
    deviceDialog->setResizeLimits(500, 320, 16384, 16384);
}

void StartupComponent::populateSampleRateBox()
{
    // 現在のデバイスが対応する SR のみを列挙する。手動選択が残っていれば控えて復元する。
    const int keep = srUserPicked ? sampleRateBox.getSelectedId() : 0;

    juce::Array<double> rates;
    if (auto* dev = startupDeviceManager.getCurrentAudioDevice())
        rates = dev->getAvailableSampleRates();
    if (rates.isEmpty())   // デバイス無し/取得不可はフォールバックの標準リスト
        rates = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    sampleRateBox.clear(juce::dontSendNotification);
    for (auto r : rates)
    {
        const int sr = (int) r;
        if (sr > 0 && sampleRateBox.indexOfItemId(sr) < 0)
            sampleRateBox.addItem(juce::String(sr) + " Hz", sr);
    }

    // 手動選択が新しいリストにも在れば維持、無ければ既定を選び直す (前回SR→デバイスSR→先頭)。
    if (keep > 0 && sampleRateBox.indexOfItemId(keep) >= 0)
    {
        sampleRateBox.setSelectedId(keep, juce::dontSendNotification);
    }
    else
    {
        srUserPicked = false;          // 選べなくなった手動選択は破棄
        syncSampleRateBoxToDevice();   // 前回SR / デバイスSR を既定に
        if (sampleRateBox.getSelectedId() <= 0 && sampleRateBox.getNumItems() > 0)
            sampleRateBox.setSelectedId(sampleRateBox.getItemId(0), juce::dontSendNotification);  // 先頭
    }
}

void StartupComponent::syncSampleRateBoxToDevice()
{
    if (srUserPicked) return;   // 手動選択を尊重
    double deviceRate = startupDeviceManager.getAudioDeviceSetup().sampleRate;
    if (auto* dev = startupDeviceManager.getCurrentAudioDevice())
        if (dev->getCurrentSampleRate() > 0.0) deviceRate = dev->getCurrentSampleRate();

    // 前回作成した曲の SR → この機器で使えなければ、機器が今動いている SR。
    // onChange が srUserPicked を立てないよう dontSendNotification で設定する。
    for (const int sr : { (int) lastProjectSrPref, (int) deviceRate })
        if (sr > 0 && sampleRateBox.indexOfItemId(sr) >= 0)
        {
            sampleRateBox.setSelectedId(sr, juce::dontSendNotification);
            return;
        }
}

void StartupComponent::changeListenerCallback(juce::ChangeBroadcaster*)
{
    AudioDeviceSettings::saveState(startupDeviceManager);
    refreshDeviceLabel();
    populateSampleRateBox();   // デバイス変更で対応 SR リストと既定を更新 (手動選択は可能なら維持)
}

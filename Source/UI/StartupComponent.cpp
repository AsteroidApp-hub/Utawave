// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "StartupComponent.h"
#include "Notice.h"
#include "../Localisation.h"
#include "../Project/RecentProjects.h"
#include "../Project/AppPreferences.h"
#include "UtawaveLookAndFeel.h"
#include "OpenDialog.h"

StartupComponent::StartupComponent(bool showAds)
    : adsEnabled(showAds)
{
    // 起動画面専用の TooltipWindow (無いと setTooltip / TooltipClient が機能しない)。
    // ツールチップは UtawaveLookAndFeel で描く (グローバル既定 LnF が無いため明示適用)。
    // アプリ全体の「ツールチップ表示」設定 (既定 ON) を尊重し、OFF なら作らない。
    if (AppPreferences::load().showTooltips)
    {
        static UtawaveLookAndFeel tooltipLnF;   // 全 TooltipWindow より長生き (関数ローカル static)
        tooltipWindow = std::make_unique<juce::TooltipWindow>(this);
        tooltipWindow->setLookAndFeel(&tooltipLnF);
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
    addLabel(titleLabel, "Utawave", juce::FontOptions(28.0f, juce::Font::bold), juce::Colours::white);
    addLabel(subtitleLabel, tr(u8"プロジェクトを作成または開く"), juce::FontOptions(13.0f), juce::Colour(0xff9aa0a6));

    // アップデートの知らせ (右上)。新しい版が見つかるまで隠しておく
    updateBanner.setColour(juce::HyperlinkButton::textColourId, juce::Colour(0xffff5252));
    updateBanner.setJustificationType(juce::Justification::centredRight);
    updateBanner.setFont(juce::FontOptions(11.5f, juce::Font::bold), false, juce::Justification::centredRight);
    addChildComponent(updateBanner);
}

// 左: 新しい曲の名前・保存先・形式。保存先と形式は、前に作った時のものを引き継ぐ
void StartupComponent::setUpNewProject()
{
    const auto prefs = AppPreferences::load();
    addHeading(newSectionLabel, tr(u8"新規プロジェクト"));
    const auto addField = [this](juce::Label& label, const juce::String& text)
    {
        addLabel(label, text, juce::FontOptions(12.0f), juce::Colour(0xffb0b6bd));
    };

    addField(nameLabel, tr(u8"プロジェクト名"));
    nameEditor.setText("Untitled", juce::dontSendNotification);
    nameEditor.setSelectAllWhenFocused(true);
    addAndMakeVisible(nameEditor);

    addField(locationLabel, tr(u8"保存先"));
    const auto showLocation = [this](const juce::File& folder)
    {
        folder.createDirectory();
        locationEditor.setText(folder.getFullPathName(), juce::dontSendNotification);
    };
    showLocation(prefs.lastProjectLocation.isNotEmpty() ? juce::File(prefs.lastProjectLocation) : defaultProjectLocation());
    addAndMakeVisible(locationEditor);
    browseLocBtn.setButtonText(juce::String::fromUTF8(u8"…"));   // 保存先の欄を広く取るため、記号だけにする
    browseLocBtn.setTooltip(tr(u8"参照..."));
    browseLocBtn.onClick = [this] { chooseLocation(); };
    addAndMakeVisible(browseLocBtn);
    defaultLocBtn.setTooltip(tr(u8"デフォルト"));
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
    createBtn.setColour(juce::TextButton::buttonColourId,  juce::Colour(0xff2a78ff));
    createBtn.setColour(juce::TextButton::textColourOnId,  juce::Colours::white);
    createBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    addAndMakeVisible(createBtn);
}

// 音の機器。設定はメイン画面と同じファイルなので、ここで選んだものがそのまま使われる
void StartupComponent::setUpDevice()
{
    addLabel(deviceLabel, tr(u8"オーディオI/F"), juce::FontOptions(12.0f), juce::Colour(0xffb0b6bd));
    deviceSummaryLabel.setColour(juce::Label::backgroundColourId, juce::Colour(0xff1f1f1f));
    deviceSummaryLabel.setBorderSize({ 4, 8, 4, 8 });
    deviceSummaryLabel.setMinimumHorizontalScale(0.7f);
    addLabel(deviceSummaryLabel, {}, juce::FontOptions(12.0f), juce::Colours::white);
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
    recentsList.setColour(juce::ListBox::backgroundColourId, juce::Colour(0xff202225));
    recentsList.setRowHeight(46);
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
}

StartupComponent::Columns StartupComponent::computeColumns() const
{
    // タイトル / サブタイトル分を上に空けたカード帯
    auto band = getLocalBounds().reduced(28).withTrimmedTop(64);
    const int gap = 22;

    Columns c;
    if (adsEnabled)
    {
        const int newW = 360;
        const int adW  = 244;
        c.newCol = band.removeFromLeft(newW);
        band.removeFromLeft(gap);
        c.adCol = band.removeFromRight(adW);
        band.removeFromRight(gap);
        c.recentsCol = band;
    }
    else
    {
        const int newW = band.getWidth() / 2 - gap / 2;
        c.newCol = band.removeFromLeft(newW);
        band.removeFromLeft(gap);
        c.recentsCol = band;
        c.adCol = {};
    }
    return c;
}

void StartupComponent::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff1a1a1a));

    const auto cols = computeColumns();
    auto card = [&g](juce::Rectangle<int> r)
    {
        if (r.isEmpty()) return;
        g.setColour(juce::Colour(0xff242424));
        g.fillRoundedRectangle(r.toFloat(), 8.0f);
        g.setColour(juce::Colour(0xff2f2f2f));
        g.drawRoundedRectangle(r.toFloat(), 8.0f, 1.0f);
    };
    card(cols.newCol);
    card(cols.recentsCol);
    card(cols.adCol);
}

void StartupComponent::resized()
{
    auto r = getLocalBounds().reduced(28);
    const auto cols = computeColumns();

    // アップデートの知らせは、右の列の左端から画面の右端まで。副題と同じ高さに置く
    updateBannerArea = r.withHeight(54).withLeft(cols.recentsCol.getX()).reduced(0, 9).translated(0, 16);
    layoutUpdateBanner();
    titleLabel.setBounds(r.removeFromTop(34));
    subtitleLabel.setBounds(r.removeFromTop(20));

    layoutNewProject(cols.newCol.reduced(20));

    auto recent = cols.recentsCol.reduced(20);
    recentsLabel.setBounds(recent.removeFromTop(28));
    openBtn.setBounds(recent.removeFromBottom(34));
    recentsList.setBounds(recent.withTrimmedTop(8).withTrimmedBottom(10));

    if (adPanel != nullptr)
    {
        auto ad = cols.adCol.reduced(16);
        adsLabel.setBounds(ad.removeFromTop(28));
        adPanel->setBounds(ad.withTrimmedTop(6));
    }
}

void StartupComponent::layoutNewProject(juce::Rectangle<int> area)
{
    newSectionLabel.setBounds(area.removeFromTop(28));
    area.removeFromTop(8);
    createBtn.setBounds(area.removeFromBottom(40));

    // 見出し (18) の下に欄 (28)。欄の場所を返す
    const auto labelled = [](juce::Label& label, juce::Rectangle<int> place)
    {
        label.setBounds(place.removeFromTop(18));
        return place;
    };
    const auto nextRow = [&area]
    {
        const auto row = area.removeFromTop(46);
        area.removeFromTop(12);
        return row;
    };

    nameEditor.setBounds(labelled(nameLabel, nextRow()));

    auto location = labelled(locationLabel, nextRow());
    defaultLocBtn.setBounds(location.removeFromRight(30));
    location.removeFromRight(6);
    browseLocBtn.setBounds(location.removeFromRight(30));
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
        Notice::warn(tr(u8"保存先エラー"), tr(u8"保存先のフォルダを正しく指定してください (右の「…」ボタンから選べます)"));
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
                                        int width, int /*height*/, bool rowIsSelected)
{
    if (rowNumber < 0 || rowNumber >= recents.size()) return;
    auto& f = recents.getReference(rowNumber);

    if (rowIsSelected)
        g.fillAll(juce::Colour(0xff2a78ff).withAlpha(0.2f));

    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.drawText(f.getFileNameWithoutExtension(),
               12, 4, width - 24, 20,
               juce::Justification::centredLeft, true);

    g.setColour(juce::Colour(0xff8a8f95));
    g.setFont(juce::FontOptions(10.5f));
    g.drawText(f.getParentDirectory().getFullPathName(),
               12, 24, width - 24, 16,
               juce::Justification::centredLeft, true);
}

void StartupComponent::listBoxItemDoubleClicked(int row, const juce::MouseEvent&)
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
    deviceSummaryLabel.setText(s.isEmpty()
                                   ? tr(u8"未選択")
                                   : s,
                               juce::dontSendNotification);
}

void StartupComponent::showDeviceDialog()
{
    auto* sel = new juce::AudioDeviceSelectorComponent(
        startupDeviceManager, 0, 2, 2, 2, false, false, false, false);
    sel->setSize(480, 380);

    deviceDialog = openDialog(sel, tr(u8"オーディオI/F の設定"), juce::Colour(0xff1a1a1a), true);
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

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MainComponent の About / ショートカット / オーディオ設定 / MIDI 書き出しの画面。
// MainComponent_Dialogs.cpp から分割。

#include "MainComponent.h"
#include <set>
#include "Localisation.h"
#include "Audio/AudioDeviceSettings.h"
#include "MIDI/MidiImporter.h"
#include "MIDI/MidiImportDialog.h"
#include "MIDI/MidiExporter.h"

// ─────────────────────────────────────────────────────────────────────────
//  Utawave について ダイアログ (バージョン + OSS ライセンス表記)
// ─────────────────────────────────────────────────────────────────────────
void MainComponent::showAboutDialog()
{
    class AboutDlg : public juce::Component
    {
    public:
        juce::Label       titleLabel, versionLabel, copyrightLabel, licenseHeader;
        juce::TextEditor  licenseText;
        juce::TextButton  closeBtn;

        AboutDlg()
        {

            titleLabel.setText("Utawave", juce::dontSendNotification);
            titleLabel.setFont(juce::FontOptions(28.0f, juce::Font::bold));
            titleLabel.setColour(juce::Label::textColourId, juce::Colours::white);
            titleLabel.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(titleLabel);

            versionLabel.setText(tr(u8"バージョン ") + juce::String(ProjectInfo::versionString),
                                  juce::dontSendNotification);
            versionLabel.setFont(juce::FontOptions(13.0f));
            versionLabel.setColour(juce::Label::textColourId, juce::Colour(0xffb0b6bd));
            versionLabel.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(versionLabel);

            copyrightLabel.setText(
                tr(u8"© 2025-2026 Utawave"),
                juce::dontSendNotification);
            copyrightLabel.setFont(juce::FontOptions(12.0f));
            copyrightLabel.setColour(juce::Label::textColourId, juce::Colour(0xff8a9097));
            copyrightLabel.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(copyrightLabel);

            licenseHeader.setText(tr(u8"ライセンス情報 / 利用しているオープンソース"),
                                   juce::dontSendNotification);
            licenseHeader.setFont(juce::FontOptions(13.0f, juce::Font::bold));
            licenseHeader.setColour(juce::Label::textColourId, juce::Colours::white);
            addAndMakeVisible(licenseHeader);

            // ライセンス本文
            licenseText.setMultiLine(true);
            licenseText.setReadOnly(true);
            licenseText.setCaretVisible(false);
            licenseText.setScrollbarsShown(true);
            licenseText.setFont(juce::FontOptions(11.5f));
            licenseText.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1c1e22));
            licenseText.setColour(juce::TextEditor::textColourId,        juce::Colour(0xffd0d4d8));
            licenseText.setColour(juce::TextEditor::outlineColourId,     juce::Colour(0xff3a3d42));
            licenseText.setText(buildLicenseText(), juce::dontSendNotification);
            addAndMakeVisible(licenseText);

            closeBtn.setButtonText(tr(u8"閉じる"));
            closeBtn.onClick = [this] {
                if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                    dw->exitModalState(0);
            };
            addAndMakeVisible(closeBtn);

            setSize(560, 540);
        }

        static juce::String buildLicenseText()
        {
            juce::String t;
            t << tr(u8"Utawave © 2025-2026\n");
            t << tr(u8"本アプリは AGPL v3 ライセンスの下で配布されています。\n")
              << tr(u8"ソースコードは公式サイトで公開しています。\n")
              << "  https://utawave.com\n\n";

            t << tr(u8"── 免責事項 ──\n")
              << tr(u8"本ソフトウェアは無料で「現状のまま」提供されます。万一、使用（または使用できないこと）により損害が生じた場合でも、作者は責任を負いかねます。大切なデータはバックアップしてください。(詳細は AGPL v3 第15条・第16条)\n\n");

            t << tr(u8"開発を応援する (寄付):\n")
              << "  " << tr(u8"https://donate.stripe.com/8x29ATdTI6g07vo49S38404") << "\n\n";

            t << tr(u8"── 利用しているサードパーティ ライブラリ ──\n\n");

            t << "JUCE Framework\n"
              << tr(u8"  Copyright (c) Raw Material Software Limited.\n")
              << tr(u8"  AGPL v3 (非商用 / オープンソース利用)\n\n");

            t << "LAME (libmp3lame)\n"
              << tr(u8"  Copyright (c) The LAME project (http://lame.sourceforge.net/).\n")
              << tr(u8"  GNU LGPL v2.0 or later\n\n");

            t << "r8brain-free-src\n"
              << tr(u8"  Copyright (c) Aleksey Vaneev.  MIT License\n\n");

            t << tr(u8"ASIO Interface Technology  (Windows ビルド時のみ、任意)\n")
              << tr(u8"  ASIO is a trademark and software of\n")
              << tr(u8"  Steinberg Media Technologies GmbH.\n")
              << tr(u8"  デュアルライセンス (Steinberg ASIO License または GPL v3)\n")
              << tr(u8"  本プロジェクトでは GPL v3 の選択肢で利用\n");

            return t;
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff2a2c30));
        }

        void resized() override
        {
            auto b = getLocalBounds().reduced(16);

            titleLabel.setBounds(b.removeFromTop(40));
            b.removeFromTop(2);
            versionLabel.setBounds(b.removeFromTop(20));
            b.removeFromTop(2);
            copyrightLabel.setBounds(b.removeFromTop(20));
            b.removeFromTop(16);

            licenseHeader.setBounds(b.removeFromTop(20));
            b.removeFromTop(6);

            auto bottomRow = b.removeFromBottom(34);
            closeBtn.setBounds(bottomRow.removeFromRight(100));
            b.removeFromBottom(8);

            licenseText.setBounds(b);
        }
    };

    auto* dlg = new AboutDlg();
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(dlg);
    opts.dialogTitle = tr(u8"Utawave について");
    opts.dialogBackgroundColour = juce::Colour(0xff2a2c30);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = false;
    opts.launchAsync();
}

// ─────────────────────────────────────────────────────────────────────────
//  使い方ドキュメント (同梱 HTML を既定ブラウザで開く)
// ─────────────────────────────────────────────────────────────────────────
juce::File MainComponent::findBundledHelpFile() const
{
    // 同梱した help.html を探す。macOS は .app/Contents/Resources、Windows は実行ファイル隣。
    // (CMake で MACOSX_PACKAGE_LOCATION / POST_BUILD コピーにより配置される)
    const auto appFile = juce::File::getSpecialLocation(juce::File::currentApplicationFile);

    // 現在の言語のヘルプ (ja は基底 help.html)。無ければ ja へフォールバックする。
    juce::String langFile = "help.html";
    switch (Localisation::getSavedLanguage())
    {
        case Localisation::Language::English:            langFile = "help.en.html";      break;
        case Localisation::Language::SimplifiedChinese:  langFile = "help.zh-Hans.html"; break;
        case Localisation::Language::TraditionalChinese: langFile = "help.zh-Hant.html"; break;
        case Localisation::Language::Korean:             langFile = "help.ko.html";      break;
        case Localisation::Language::Japanese:
        default:                                         langFile = "help.html";         break;
    }

    // 検索ディレクトリ (mac=Resources / Win=exe隣の Docs/ → exe隣 / 同階層フォールバック)。
    // 配布 zip / インストーラはドキュメント類を Docs/ サブフォルダへ格納する (多言語 help で
    // ファイル数が増え、zip 直下が散らかるため)。旧配置 (exe 隣) も後方互換で探す。
    juce::Array<juce::File> dirs;
   #if JUCE_MAC
    dirs.add(appFile.getChildFile("Contents/Resources"));
   #endif
    dirs.add(appFile.getParentDirectory().getChildFile("Docs")); // Windows: exe 隣の Docs/
    dirs.add(appFile.getParentDirectory());                      // 旧配置: exe 隣 (後方互換)
    dirs.add(appFile);                                           // 同階層フォールバック

    // 各ディレクトリで「現在言語ファイル → ja の help.html」の順に探す。
    juce::StringArray names;
    names.add(langFile);
    names.addIfNotAlreadyThere("help.html");

    for (auto& d : dirs)
        for (auto& nm : names)
        {
            auto c = d.getChildFile(nm);
            if (c.existsAsFile())
                return c;
        }
    return {};
}

void MainComponent::showDocumentation()
{
    openBundledHelp({});
}

void MainComponent::openBundledHelp(const juce::String& anchor)
{
    const auto f = findBundledHelpFile();
    if (! f.existsAsFile())
    {
        // 同梱ヘルプが無い (Windows で zip を展開せず中の exe を直接起動した = exe だけが一時
        // フォルダへ取り出される等) 場合は、公式サイトの同言語ガイドを開く。サイトのガイドは
        // 同梱ヘルプとアンカーを共有しないので先頭を開く
        juce::String sub;
        switch (Localisation::getSavedLanguage())
        {
            case Localisation::Language::English:            sub = "en/";      break;
            case Localisation::Language::SimplifiedChinese:  sub = "zh-Hans/"; break;
            case Localisation::Language::TraditionalChinese: sub = "zh-Hant/"; break;
            case Localisation::Language::Korean:             sub = "ko/";      break;
            case Localisation::Language::Japanese:
            default:                                         break;
        }
        if (juce::URL("https://utawave.com/" + sub + "guide.html").launchInDefaultBrowser())
            return;

        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"使い方ドキュメント"))
            .withMessage(tr(u8"ドキュメントファイル (help.html) が見つかりませんでした。"))
            .withButton("OK", 0), nullptr);
        return;
    }

    if (anchor.isEmpty())
    {
        f.startAsProcess();   // 既定の HTML ハンドラ (ブラウザ) で開く
        return;
    }

    // #anchor 付きで開く。file:// URL を OS のオープン機構へ直接渡すとフラグメントが
    // 落ちる環境がある (macOS の LaunchServices / Windows の ShellExecute とも、URL でなく
    // ファイルとしてブラウザへ渡され # 以降が失われる)。そこで meta refresh の踏み台 HTML を
    // temp に書いてそれを開き、**ブラウザ自身に** #anchor 付きの遷移をさせる (ブラウザ内の
    // ナビゲーションならフラグメントは確実に効く)。万一 refresh がブロックされる環境向けに
    // 手動リンクも本文に置く
    const juce::String target = juce::URL(f).toString(false) + "#" + anchor;
    auto hop = juce::File::getSpecialLocation(juce::File::tempDirectory)
                   .getChildFile("utawave-help-goto.html");
    const bool ok = hop.replaceWithText(
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=" + target + "\">"
        "<title>Utawave Help</title></head>"
        "<body style=\"font-family:sans-serif;background:#222;color:#ddd\">"
        "<p><a style=\"color:#7ab8e8\" href=\"" + target + "\">Open the guide</a></p>"
        "</body></html>");
    if (ok) hop.startAsProcess();
    else    f.startAsProcess();   // temp に書けない環境はアンカー無しで開く (最悪でも本文には届く)
}

// ─────────────────────────────────────────────────────────────────────────
//  ショートカット一覧 ダイアログ
// ─────────────────────────────────────────────────────────────────────────
void MainComponent::showShortcutsDialog()
{
    // トグル: 既に開いていれば閉じる (ステータスバー / Cmd+/ 再操作で閉じられる)
    if (shortcutsWindow) { shortcutsWindow.reset(); return; }

    struct Entry { const char* key; const char* action; };
    struct Section { const char* title; std::vector<Entry> entries; };

    class ShortcutsView : public juce::Component
    {
    public:
        std::vector<Section> sections;
        explicit ShortcutsView(std::vector<Section> s) : sections(std::move(s)) {}

        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff1c1e22));

            const int padX = 16, padY = 12;
            const int keyW = 180;       // 左カラム (キー) 幅
            int y = padY;


            for (auto& sec : sections)
            {
                // セクションタイトル
                g.setColour(juce::Colour(0xff7aaef0));
                g.setFont(juce::FontOptions(13.5f, juce::Font::bold));
                g.drawText(tr(sec.title), padX, y, getWidth() - padX * 2, 20,
                           juce::Justification::centredLeft);
                y += 22;

                // 区切り線
                g.setColour(juce::Colour(0xff3a3d42));
                g.drawHorizontalLine(y, (float) padX, (float) (getWidth() - padX));
                y += 6;

                // 各エントリ (キー | アクション)
                g.setFont(juce::FontOptions(12.5f));
                for (auto& e : sec.entries)
                {
                    g.setColour(juce::Colour(0xfff0c060));  // キーは黄色寄り
                    g.drawText(platformShortcutText(tr(e.key)), padX + 4, y, keyW, 18,
                               juce::Justification::centredLeft);
                    g.setColour(juce::Colour(0xffd0d4d8));   // アクションは白寄り
                    g.drawText(tr(e.action), padX + keyW + 8, y,
                               getWidth() - padX * 2 - keyW - 8, 18,
                               juce::Justification::centredLeft);
                    y += 20;
                }
                y += 10;
            }

            preferredHeight = y + padY;
        }
        int preferredHeight { 0 };
    };

    class ShortcutsDlg : public juce::Component
    {
    public:
        juce::Viewport      viewport;
        std::unique_ptr<ShortcutsView> view;
        juce::TextButton    closeBtn;

        ShortcutsDlg(std::vector<Section> sections)
        {
            view = std::make_unique<ShortcutsView>(std::move(sections));
            // 1 度 paint させて preferredHeight を確定
            view->setSize(620, 1200);
            {
                juce::Image dummy(juce::Image::ARGB, 1, 1, true);
                juce::Graphics g(dummy);
                view->paint(g);
            }
            view->setSize(620, juce::jmax(400, view->preferredHeight));

            viewport.setViewedComponent(view.get(), false);
            viewport.setScrollBarsShown(true, false);
            addAndMakeVisible(viewport);

            closeBtn.setButtonText(tr(u8"閉じる"));
            closeBtn.onClick = [this] {
                // 非モーダルの保持窓なので closeButtonPressed 経由で閉じる (onClose → member reset)
                if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>())
                    dw->closeButtonPressed();
            };
            addAndMakeVisible(closeBtn);

            setSize(640, 600);
        }
        void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2c30)); }
        void resized() override
        {
            auto b = getLocalBounds().reduced(8);
            auto bottom = b.removeFromBottom(34);
            closeBtn.setBounds(bottom.removeFromRight(100));
            b.removeFromBottom(6);
            viewport.setBounds(b);
            if (view) view->setSize(viewport.getMaximumVisibleWidth(),
                                     juce::jmax(viewport.getHeight(), view->preferredHeight));
        }
    };

    std::vector<Section> sections = {
        { u8"トランスポート", {
            { u8"Space",                  u8"再生 / 停止" },
            { u8"S",                      u8"停止" },
            { u8"R",                      u8"録音 開始 / 停止 (パンチイン対応)" },
            { u8"Q",                      u8"録音中: テイクを破棄して録り直し (リテイク)" },
            // Cmd+Shift+R (遡及録音を確定) はキーバインドとして残しているが、初心者が
            // 迷わないよう一覧からは非表示 (要望次第で復活)。実装は MainComponent_Commands.cpp
            { u8"L",                      u8"ループ再生 ON / OFF" },
            { u8"Option+C",               u8"メトロノーム (CLICK) ON / OFF" },
            { u8"P",                      u8"範囲選択/選択クリップをルーラー範囲に設定" },
            { u8"[ / ]",                  u8"選択トラックの縦幅 (最大↔標準 / 最小↔標準)" },
            { u8"Shift+Enter",            u8"曲頭〜再生位置を範囲選択" },
            { u8"Home / 0 / Return",      u8"先頭へ戻る" },
        }},
        { u8"ファイル", {
            { u8"Cmd+O",                  u8"プロジェクトを開く" },
            { u8"Cmd+S",                  u8"保存" },
            { u8"Cmd+Shift+S",            u8"別名で保存" },
            { u8"Cmd+I",                  u8"オーディオファイル取り込み" },
            { u8"Cmd+E",                  u8"書き出し" },
            { u8"Cmd+,",                  u8"環境設定" },
        }},
        { u8"編集", {
            { u8"Cmd+Z / Cmd+Shift+Z (Cmd+Y)", u8"取り消し / やり直し" },
            { u8"Cmd+A",                  u8"クリップ全選択" },
            { u8"Cmd+C / Cmd+X / Cmd+V",  u8"コピー / カット / ペースト" },
            { u8"Cmd+D",                  u8"複製" },
            { u8"Delete / Backspace",     u8"選択クリップ / 範囲内の波形 / クロスフェード削除" },
            { u8"← / →",                  u8"クリップを左右にナッジ" },
            { u8"Shift+← / →",            u8"クリップを大きくナッジ" },
            { u8"F",                      u8"選択範囲で fade-in / fade-out" },
            { u8"X",                      u8"選択範囲でクロスフェード" },
            { u8"Alt+クリック",           u8"クリップ分割 (波形 / MIDI のカット)" },
            { u8"Cmd+ドラッグ",           u8"クリップ移動を左右固定 (上下=トラック移動のみ)" },
            { u8"Cmd+端ドラッグ",         u8"リサイズ中グリッドスナップを一時解除" },
            { u8"Cmd+クリック",           u8"プラグインをバイパス (INS チップ)" },
        }},
        { u8"トラック", {
            { u8"Shift+R",                u8"録音アーム トグル" },
            { u8"Shift+S",                u8"ソロ トグル" },
            { u8"Shift+M",                u8"ミュート トグル" },
            { u8"Shift+Option+クリック",   u8"S / M ボタンで選択トラックを一括ソロ/ミュート" },
            { u8"Shift+I",                u8"入力モニター トグル" },
            { u8"Shift+T",                u8"テイクレーン (TList) 表示切替" },
            { u8"↑ / ↓",                  u8"選択トラックを上 / 下へ移動" },
            { u8"Option+↑ / ↓",           u8"選択範囲のフォーカスレーンを移動" },
            { u8"Shift+↑",                u8"テイクから Lane 0 へ採用" },
        }},
        { u8"マーカー / ナビゲーション", {
            { u8"N / B",                  u8"1 小節 進む / 戻る" },
            { u8"+ / −",                  u8"再生バーを進む / 戻る" },
            { u8"Shift+N / Shift+B",      u8"次 / 前のマーカーへジャンプ" },
        }},
        { u8"グリッド (スナップ)", {
            { u8"Shift+0",                u8"グリッド Off" },
            { u8"Shift+1",                u8"1/1 (小節)" },
            { u8"Shift+2",                u8"1/2 (二分音符)" },
            { u8"Shift+3",                u8"1/4 (四分音符)" },
            { u8"Shift+4",                u8"1/8 (八分音符)" },
            { u8"Shift+5",                u8"1/16 (十六分音符)" },
            { u8"Shift+6",                u8"1/32 (三十二分音符)" },
            { u8"Shift+7",                u8"1/4 三連" },
            { u8"Shift+8",                u8"1/8 三連" },
            { u8"Shift+9",                u8"1/16 三連" },
        }},
        { u8"表示・ナビゲーション", {
            { u8"Cmd+スクロール",         u8"横ズーム (再生バー中央 / マウス位置)" },
            { u8"Shift+Option+スクロール",u8"波形振幅 縦ズーム" },
            { u8"Shift+F",                u8"プロジェクト全体ビューに合わせる" },
        }},
        { u8"ルーラー", {
            { u8"Cmd+クリック (テンポ列)",   u8"テンポ変更を挿入" },
            { u8"Cmd+クリック (拍子列)",     u8"拍子変更を挿入" },
            { u8"Cmd+ホールド + ルーラー",   u8"ペンシルツール (記入準備)" },
            { u8"右クリック (マーカー / テンポ / 拍子上)", u8"該当の削除メニュー" },
        }},
        { u8"ヘルプ", {
            { u8"Cmd+/",                  u8"このショートカット一覧を表示" },
        }},
    };

    // 非モーダルの窓で表示し member で保持する。これにより (1) ステータスバーの「ショートカット」
    // 再クリックでトグルして閉じられ、(2) 一覧を見ながら本体を操作できる。閉じる経路 (OS の×/
    // 「閉じる」ボタン/Escape) はすべて closeButtonPressed → onClose → reset に集約する。
    class ShortcutsWin : public juce::DialogWindow
    {
    public:
        std::function<void()> onClose;
        ShortcutsWin()
            : juce::DialogWindow(tr(u8"ショートカット一覧"), juce::Colour(0xff2a2c30),
                                 /*escapeKeyCloses*/ true, /*addToDesktop*/ true) {}
        void closeButtonPressed() override { if (onClose) onClose(); }
        // 既定の escapeKeyPressed は setVisible(false) するだけで member が残りトグルがズレる。
        // Escape も他の閉じる経路 (× / 閉じるボタン) と同じく closeButtonPressed → reset に通す。
        bool escapeKeyPressed() override { closeButtonPressed(); return true; }
    };

    auto* w = new ShortcutsWin();
    w->setContentOwned(new ShortcutsDlg(std::move(sections)), true);
    w->setUsingNativeTitleBar(true);
    w->setResizable(true, false);
    w->centreWithSize(w->getWidth(), w->getHeight());
    w->onClose = [this] { shortcutsWindow.reset(); };  // 全ての閉じる経路を member reset に集約
    w->setVisible(true);
    shortcutsWindow.reset(w);
}

void MainComponent::showAudioSettings()
{
    auto sel = std::make_unique<juce::AudioDeviceSelectorComponent>(
        audioEngine.getDeviceManager(), 0, 2, 2, 2, false, false, false, false);
    sel->setSize(480, 380);

    // プロジェクトのサンプリングレートが設定されている場合は、
    // ダイアログ内の Sample rate コンボボックスを非活性化（プロジェクトに追従させるため）
    auto lockSampleRateUi = [](juce::Component* root)
    {
        if (root == nullptr) return;
        std::function<void(juce::Component*)> walk = [&](juce::Component* c)
        {
            // Sample rate コンボボックスは項目が "<rate> Hz" 形式
            if (auto* cb = dynamic_cast<juce::ComboBox*>(c))
            {
                for (int i = 0; i < cb->getNumItems(); ++i)
                {
                    if (cb->getItemText(i).endsWithIgnoreCase("hz"))
                    {
                        cb->setEnabled(false);
                        cb->setTooltip(tr(
                            u8"サンプリングレートはプロジェクト設定により固定されています"));
                        break;
                    }
                }
            }
            // "Sample rate:" ラベルもグレーアウト
            if (auto* lbl = dynamic_cast<juce::Label*>(c))
            {
                if (lbl->getText().containsIgnoreCase("sample rate"))
                    lbl->setColour(juce::Label::textColourId,
                                   juce::Colours::grey.withAlpha(0.6f));
            }
            for (int i = 0; i < c->getNumChildComponents(); ++i)
                walk(c->getChildComponent(i));
        };
        walk(root);
    };

    // セレクタをホルダで包み、ダイアログを閉じた時にプロジェクト SR をデバイスへ再適用する。
    // デバイスを切り替えられても projectSampleRate == 実デバイス SR に揃え直す安全網
    // (SR コンボはロック済みだが、デバイス切替で SR が変わる経路を塞ぐ)。
    class Holder : public juce::Component
    {
    public:
        std::unique_ptr<juce::AudioDeviceSelectorComponent> sel;
        std::function<void()> onDestroy;
        explicit Holder(std::unique_ptr<juce::AudioDeviceSelectorComponent> s) : sel(std::move(s))
        {
            addAndMakeVisible(sel.get());
            setSize(sel->getWidth(), sel->getHeight());
        }
        ~Holder() override
        {
            sel.reset();               // 先にセレクタを破棄 (デバイスリスナーを外す)
            if (onDestroy) onDestroy(); // その後で SR を再適用
        }
        void resized() override { if (sel) sel->setBounds(getLocalBounds()); }
    };
    auto* holder = new Holder(std::move(sel));
    holder->onDestroy = [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (auto* self = safe.getComponent(); self != nullptr && ! self->shuttingDown)
        {
            self->applyProjectSampleRateToDevice();
            // 機器を替えた結果、音声ファイルとレートが合わなくなっていれば警告する
            self->checkAudioSampleRateMismatch();
        }
    };

    if (appSettings.projectSampleRate > 0.0)
    {
        // ComboBox は構築直後に項目が populated されないことがあるため、
        // 同期で 1 回試した後、非同期でも 1 回試す
        lockSampleRateUi(holder);
        juce::Component::SafePointer<juce::Component> safe(holder);
        juce::MessageManager::callAsync([safe, lockSampleRateUi]
        {
            if (auto* c = safe.getComponent()) lockSampleRateUi(c);
        });
    }

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(holder);
    opts.dialogTitle                  = "Audio Settings";
    opts.dialogBackgroundColour       = AppColours::panelBg;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar            = true;
    opts.resizable                    = true;
    audioSettingsWindow = opts.launchAsync();
}


// ─────────────────────────────────────────────────────────────────────────
//  MIDI (SMF) 書き出し ダイアログ
//  設定 (環境設定) で「MIDI を書き出すメニューを表示」を ON にした時だけ使われる。
//  歌い手用途では多用しない想定のため、保存先を選ぶだけのシンプルなフローにする。
// ─────────────────────────────────────────────────────────────────────────
void MainComponent::showMidiExportDialog()
{
    // 書き出せる MIDI ノートが 1 つも無ければ、空ファイルを作らずに案内して終了
    int midiNoteCount = 0;
    for (int ti = 0; ti < trackManager.getTrackCount(); ++ti)
    {
        auto* track = trackManager.getTrack(ti);
        if (!track || !track->isMidiTrack()) continue;
        for (int ci = 0; ci < track->getMidiClipCount(); ++ci)
        {
            auto* clip = track->getMidiClip(ci);
            if (!clip) continue;
            const auto& seq = clip->getSequence();
            for (int i = 0; i < seq.getNumEvents(); ++i)
                if (seq.getEventPointer(i)->message.isNoteOn()) ++midiNoteCount;
        }
    }
    if (midiNoteCount == 0)
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::InfoIcon)
            .withTitle(tr(u8"MIDI を書き出す"))
            .withMessage(tr(u8"書き出せる MIDI ノートがありません"))
            .withButton("OK", 0), nullptr);
        return;
    }

    const juce::String stem = currentProjectFile.existsAsFile()
                                  ? currentProjectFile.getFileNameWithoutExtension()
                                  : juce::String("Export");
    auto folder = getProjectExportFolder();
    folder.createDirectory();
    const auto defaultFile = folder.getChildFile(stem + ".mid");

    fileChooser = std::make_unique<juce::FileChooser>(tr(u8"MIDI を書き出す"), defaultFile, "*.mid");
    const auto flags = juce::FileBrowserComponent::saveMode
                     | juce::FileBrowserComponent::canSelectFiles
                     | juce::FileBrowserComponent::warnAboutOverwriting;
    fileChooser->launchAsync(flags, [this](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File()) return;   // キャンセル
        if (file.getFileExtension().isEmpty())
            file = file.withFileExtension("mid");

        const auto result = MidiExporter::save(file, trackManager, appSettings);
        if (result.ok)
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::InfoIcon)
                .withTitle(tr(u8"書き出し完了"))
                .withMessage(tr(u8"書き出しが完了しました:\n") + file.getFullPathName())
                .withButton("OK", 0), nullptr);
        }
        else
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle(tr(u8"書き出し失敗"))
                .withMessage(result.error.isNotEmpty() ? result.error : tr(u8"書き出しに失敗しました"))
                .withButton("OK", 0), nullptr);
        }
    });
}



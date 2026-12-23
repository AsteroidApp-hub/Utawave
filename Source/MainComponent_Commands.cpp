// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MainComponent のメニュー・コマンドターゲット・キーボードショートカット実装。
// MainComponent.cpp が肥大化したため分割。クラス本体は MainComponent.h で宣言されている。

#include "MainComponent.h"
#include "Localisation.h"
#include "UI/AboutDialog.h"
#include "UI/AudioSettingsPage.h"
#include "UI/HelpGuide.h"
#include "UI/OpenDialog.h"
#include "UI/ShortcutsWindow.h"

// ── メニューバー ──────────────────────────────────────────────────────
juce::StringArray MainComponent::getMenuBarNames()
{
    return {
        tr(u8"ファイル"),
        tr(u8"ヘルプ")
    };
}

juce::PopupMenu MainComponent::getMenuForIndex(int topLevelMenuIndex, const juce::String& /*menuName*/)
{
    auto addItem = [](juce::PopupMenu& menu, int id, const juce::String& text, const juce::String& shortcut)
    {
        juce::PopupMenu::Item item;
        item.itemID                  = id;
        item.text                    = text;
        item.shortcutKeyDescription  = shortcut;
        menu.addItem(item);
    };

    juce::PopupMenu m;
    if (topLevelMenuIndex == 0)  // ファイル
    {
        addItem(m, 1, tr(u8"新規プロジェクト..."), "");
        addItem(m, 2, tr(u8"開く..."),                platformMenuShortcut(juce::String::fromUTF8(u8"⌘O")));
        m.addSeparator();
        addItem(m, 3, tr(u8"保存"),                    platformMenuShortcut(juce::String::fromUTF8(u8"⌘S")));
        addItem(m, 4, tr(u8"別名で保存..."),         platformMenuShortcut(juce::String::fromUTF8(u8"⇧⌘S")));
        {
            // プロジェクトの保存先フォルダを Finder / Explorer で開く。未保存 (保存先が無い) は非活性。
            juce::PopupMenu::Item item;
            item.itemID    = 11;
            item.text      = tr(u8"プロジェクトフォルダを開く");
            item.isEnabled = currentProjectFile.existsAsFile();
            m.addItem(item);
        }
        m.addSeparator();
        addItem(m, 9, tr(u8"オーディオを読み込む..."), platformMenuShortcut(juce::String::fromUTF8(u8"⌘I")));
        addItem(m, 8, tr(u8"MIDI を読み込む..."),     "");
        m.addSeparator();
        addItem(m, 6, tr(u8"書き出し..."),           platformMenuShortcut(juce::String::fromUTF8(u8"⌘E")));
        // 設定で ON のときだけ表示する MIDI 書き出し (普段使わない想定の機能)。
        // MIDI トラックが 1 つも無ければ非活性にする (メニューは開く度に再構築されるため
        // トラック追加/削除に追従する)。
        if (appPrefs.showMidiExportMenu)
        {
            juce::PopupMenu::Item item;
            item.itemID    = 10;
            item.text      = tr(u8"MIDI を書き出す...");
            item.isEnabled = trackManager.hasMidiTrack();
            m.addItem(item);
        }
        {
            juce::PopupMenu::Item item;
            item.itemID    = 12;
            item.text      = tr(u8"使われていない音声ファイルを整理...");
            item.isEnabled = ! isRecording;
            m.addItem(item);
        }
        m.addSeparator();
        addItem(m, 200, tr(u8"歌詞パッドを表示..."), "");
        m.addSeparator();
        addItem(m, 7, tr(u8"プラグインを管理..."),  "");
        m.addSeparator();
        addItem(m, 5, tr(u8"プロジェクトを閉じる"), "");
    }
    else if (topLevelMenuIndex == 1)  // ヘルプ
    {
        addItem(m, 102, tr(u8"使い方ドキュメント..."), "");
        addItem(m, 101, tr(u8"ショートカット一覧..."), platformMenuShortcut(juce::String::fromUTF8(u8"⌘/")));
        m.addSeparator();
        addItem(m, 103, tr(u8"開発を支援する (寄付)..."), "");
        addItem(m, 100, tr(u8"Utawave について..."), "");
    }
    return m;
}

void MainComponent::menuItemSelected(int menuItemID, int /*topLevelMenuIndex*/)
{
    // 書き出し中はメニュー操作を無視する。macOS のメインメニューショートカット (Cmd+O 等) は
    // モーダル中も発火し得るため、「開く/閉じる」でのプロジェクト差し替え → トラック破棄 →
    // 書き出しスレッドの UAF を塞ぐ (MainComponent.h の exportInProgress 参照)
    if (isModalTaskBusy() || isAnyModalOpen()) return;
    switch (menuItemID)
    {
        case 1: confirmCloseIfDirty([this] { if (onNewProject)   onNewProject(); });   break;
        case 2: confirmCloseIfDirty([this] { openProject(); });                       break;
        case 3: saveProject();       break;
        case 4: saveProjectAs();     break;
        case 5: confirmCloseIfDirty([this] { if (onCloseProject) onCloseProject(); }); break;
        case 6: showExportDialog(); break;
        case 7: showPluginManager(); break;
        case 8: showImportMidiDialog(); break;
        case 9: showImportDialog(); break;
        case 10: showMidiExportDialog(); break;
        case 11:  // プロジェクトの保存先フォルダを開く。メニューの非活性化と同じ条件 (保存済み) で
                  // ガードし、未保存時に内部の untitled/temp フォルダを開かないようにする。
            if (currentProjectFile.existsAsFile())
                if (auto dir = getProjectFolder(); dir.isDirectory())
                    dir.startAsProcess();
            break;
        case 12: cleanUpUnusedAudio(); break;
        case 100: showAboutDialog(); break;
        case 101: showShortcutsDialog(); break;
        case 102: HelpGuide::open(); break;
        case 200: openLyricsWindow(); break;
        case 103: juce::URL(tr(u8"https://donate.stripe.com/8x29ATdTI6g07vo49S38404")).launchInDefaultBrowser(); break;
        default: break;
    }
}

// ── ApplicationCommandTarget ─────────────────────────────────────────
void MainComponent::getAllCommands(juce::Array<juce::CommandID>& commands)
{
    commands.add(cmdPlayPause);
    commands.add(cmdStop);
    commands.add(cmdRecord);
    commands.add(cmdExport);
    commands.add(cmdSave);
    commands.add(cmdOpen);
}

void MainComponent::getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& info)
{
    switch (commandID)
    {
        case cmdPlayPause:
            info.setInfo(tr(u8"再生/停止"), tr(u8"トランスポートの再生切替"), "Transport", 0);
            info.addDefaultKeypress(juce::KeyPress::spaceKey, 0);
            break;
        case cmdStop:
            info.setInfo(tr(u8"停止"), tr(u8"停止"), "Transport", 0);
            info.addDefaultKeypress('s', 0);
            break;
        case cmdRecord:
            info.setInfo(tr(u8"録音"), tr(u8"録音切替"), "Transport", 0);
            info.addDefaultKeypress('r', 0);
            break;
        case cmdExport:
            info.setInfo(tr(u8"書き出し..."), tr(u8"書き出し"), "File", 0);
            info.addDefaultKeypress('e', juce::ModifierKeys::commandModifier);
            break;
        case cmdSave:
            info.setInfo(tr(u8"保存"), tr(u8"プロジェクト保存"), "File", 0);
            info.addDefaultKeypress('s', juce::ModifierKeys::commandModifier);
            break;
        case cmdOpen:
            info.setInfo(tr(u8"開く..."), tr(u8"プロジェクトを開く"), "File", 0);
            info.addDefaultKeypress('o', juce::ModifierKeys::commandModifier);
            break;
        default: break;
    }
}

bool MainComponent::perform(const InvocationInfo& info)
{
    // 書き出し中は transport / ファイル操作を無視する (MainComponent.h の exportInProgress 参照)
    if (isModalTaskBusy()) return true;
    switch (info.commandID)
    {
        case cmdPlayPause: togglePlay();        return true;
        case cmdStop:      stopTransport();     return true;
        case cmdRecord:
            // プラグインの画面で R を押しても録音しない (文字入力欄で打った R で録音が始まらないように)
            if (info.invocationMethod == InvocationInfo::fromKeyPress && isPluginEditorWindowActive())
                return false;
            toggleRecord();
            return true;
        case cmdExport:    showExportDialog();  return true;
        case cmdSave:      saveProject();       return true;
        case cmdOpen:      confirmCloseIfDirty([this] { openProject(); }); return true;
        default: return false;
    }
}

// ── メニューから開く窓 ──────────────────────────────────────────────

void MainComponent::showAboutDialog() { openDialog(new AboutDialog(), tr(u8"Utawave について"), juce::Colour(0xff2a2c30)); }

// 開いていれば閉じる
void MainComponent::showShortcutsDialog()
{
    if (shortcutsWindow != nullptr) { shortcutsWindow.reset(); return; }
    auto window = std::make_unique<ShortcutsWindow>();
    window->onClose = [this] { shortcutsWindow.reset(); };
    shortcutsWindow = std::move(window);
}

void MainComponent::showAudioSettings()
{
    auto* page = new AudioSettingsPage(audioEngine.getDeviceManager(), [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (safe == nullptr || safe->shuttingDown) return;
        // 機器を替えた結果、曲や音声ファイルのレートと合わなくなっていることがある
        safe->applyProjectSampleRateToDevice();
        safe->checkAudioSampleRateMismatch();
    });
    audioSettingsWindow = openDialog(page, "Audio Settings", AppColours::panelBg, true);
}

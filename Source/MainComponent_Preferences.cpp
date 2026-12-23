// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MainComponent の環境設定ダイアログ (showPreferences) と、配信ミラー / MIDI 入力の設定の反映。

#include "MainComponent.h"
#include "Localisation.h"
#include "Audio/StreamMirrorOutput.h"
#include "UI/PreferencesView.h"

// 環境設定の中身。1 項目 = 1 回の呼び出しで、表示する文字・どの設定か・変えた時に効かせる処理を
// まとめて書く。読み込み・保存・「デフォルトに戻す」はここから自動で付くので、項目を足す時は
// 1 か所に書けばよい (Tests/Flow/PreferencesTests.cpp の一覧にも足すこと)。
//   song… = 曲の設定 (.uta に保存・変えると未保存になる)
//   app…  = アプリ全体の設定 (すぐファイルへ保存する)
struct MainComponent::PreferencesPage : PreferencesView
{
    using Action = std::function<void()>;

    explicit PreferencesPage(MainComponent& owner) : mc(owner)
    {
        addGeneral();
        addEditing();
        addRecording();
        addStreaming();
        addMidiInput();
        addSavingAndLevels();
        addExport();
        addStartup();
        alsoReset(mc.appSettings, &AppSettings::retrospectiveEnabled);   // 画面には出していない (常に ON で使う)

        onResetDefaults = [this] { resetAll(); };
        syncFromModel();
        setSize(520, 560);
    }

private:
    MainComponent& mc;
    std::vector<Action> toDefaults;   // 「デフォルトに戻す」で値を戻す処理
    std::vector<Action> applies;      // 値を戻した後に効かせる処理

    // ── 設定との結び付け ──
    template <typename Model, typename T>
    void alsoReset(Model& model, T Model::* member, Action apply = {})
    {
        toDefaults.push_back([&model, member] { model.*member = Model{}.*member; });
        if (apply) applies.push_back(std::move(apply));
    }

    template <typename T> std::function<void(T)> songSetter(T AppSettings::* member, Action apply = {})
    {
        alsoReset(mc.appSettings, member, apply);
        return [this, member, apply](T v) {
            mc.appSettings.*member = v;
            if (apply) apply();
            mc.markProjectDirty();
        };
    }

    template <typename T> std::function<void(T)> appSetter(T AppPreferences::* member, Action apply = {})
    {
        alsoReset(mc.appPrefs, member, apply);
        return [this, member, apply](T v) {
            mc.appPrefs.*member = v;
            mc.appPrefs.save();
            if (apply) apply();
        };
    }

    void songToggle(const juce::String& text, bool AppSettings::* member, Action apply = {})
    {
        addToggle(text, [this, member] { return mc.appSettings.*member; }, songSetter(member, std::move(apply)));
    }

    void appToggle(const juce::String& text, bool AppPreferences::* member, Action apply = {}, const juce::String& tooltip = {})
    {
        addToggle(text, [this, member] { return mc.appPrefs.*member; }, appSetter(member, std::move(apply)), tooltip);
    }

    void songChoice(const juce::String& title, const Choices& choices, int AppSettings::* member, Action apply = {})
    {
        addChoice(title, choices, [this, member] { return mc.appSettings.*member; }, songSetter(member, std::move(apply)));
    }

    // 選択肢は「-◯ dB」の形なので、値は dB を整数にしたもの
    void songLevelChoice(const juce::String& title, const Choices& choices, float AppSettings::* member, Action apply)
    {
        addChoice(title, choices, [this, member] { return juce::roundToInt(mc.appSettings.*member); },
                  [set = songSetter(member, std::move(apply))](int dB) { set((float) dB); });
    }

    void resetAll()
    {
        for (auto& f : toDefaults) f();
        mc.appPrefs.save();
        for (auto& f : applies) f();
        syncFromModel();
        mc.markProjectDirty();
    }

    Action updateTimeline() { return [this] { mc.timelineView.setAppSettings(mc.appSettings); }; }

    // ── 一般 ──
    void addGeneral()
    {
        // 言語名はその言語の表記のまま (翻訳しない)。「デフォルトに戻す」では変えない
        using Lang = Localisation::Language;
        addChoice(tr(u8"言語 (Language)  ※再起動で反映"),
                  { { juce::String::fromUTF8(u8"日本語"),   (int) Lang::Japanese },
                    { "English",                            (int) Lang::English },
                    { juce::String::fromUTF8(u8"简体中文"), (int) Lang::SimplifiedChinese },
                    { juce::String::fromUTF8(u8"繁體中文"), (int) Lang::TraditionalChinese },
                    { juce::String::fromUTF8(u8"한국어"),   (int) Lang::Korean } },
                  [] { return (int) Localisation::getSavedLanguage(); },
                  [](int id) {
                      Localisation::saveLanguage((Lang) id);
                      juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                          .withIconType(juce::MessageBoxIconType::InfoIcon)
                          .withTitle(tr(u8"言語設定"))
                          .withMessage(tr(u8"言語の変更は次回起動時に反映されます。"))
                          .withButton("OK", 0), nullptr);
                  });

        // 一度も選んでいない間は、画面の大きさから自動で決めた倍率を表示する
        addChoice(tr(u8"画面の表示倍率 (文字やボタンが小さすぎる/大きすぎる時に調整)"),
                  { { "80%", 80 }, { "90%", 90 }, { tr(u8"100% (等倍)"), 100 }, { "110%", 110 },
                    { "125%", 125 }, { "150%", 150 }, { "175%", 175 }, { "200%", 200 } },
                  [this] { return juce::roundToInt(mc.appPrefs.resolvedUiScale() * 100.0); },
                  [this, set = appSetter(&AppPreferences::uiScale, [this] {
                      juce::Desktop::getInstance().setGlobalScaleFactor((float) mc.appPrefs.resolvedUiScale());
                  })](int percent) {
                      mc.appPrefs.uiScaleUserSet = true;   // これ以降は自動で決めない
                      set(juce::jlimit(AppPreferences::minUiScale, AppPreferences::maxUiScale, percent / 100.0));
                  });
        alsoReset(mc.appPrefs, &AppPreferences::uiScaleUserSet);

        songChoice(tr(u8"インポート時のリサンプル出力"), { { "32-bit float", 32 }, { "24-bit", 24 } },
                   &AppSettings::resampleOutputBits);
        songToggle(tr(u8"インポート時に不要なタグを削除する (テンポ等の埋め込み情報)"), &AppSettings::stripImportedMetadata);
    }

    void addEditing()
    {
        addHeading(tr(u8"編集動作"));
        songToggle(tr(u8"再生バーを選択先頭に追従させる (Insertion Follows Selection)"),
                   &AppSettings::playheadFollowsSelection, updateTimeline());
        songToggle(tr(u8"停止時に再生開始位置へ戻る (Return To Zero)"), &AppSettings::returnToStartOnStop);
        songToggle(platformShortcutText(tr(u8"Cmd+スクロール拡大の起点をマウス位置にする (OFF: 再生バー中央)")),
                   &AppSettings::zoomToMousePosition, updateTimeline());
        songToggle(tr(u8"クロスフェードをゼロクロス点でつなぐ"), &AppSettings::zeroCrossingFade, updateTimeline());
        appToggle(tr(u8"MIDI 編集の再生バーがビュー外へ出たら自動でページ送りする"), &AppPreferences::midiPagingEnabled,
                  [this] { mc.applyMidiPagingToOpenEditors(); });
        appToggle(tr(u8"ボタンの上にマウスを乗せたとき説明 (ツールチップ) を表示する"), &AppPreferences::showTooltips,
                  [this] { mc.applyTooltipVisibility(); });
        appToggle(tr(u8"波形の下側の角をドラッグしてタイムストレッチできるようにする"), &AppPreferences::enableTimeStretch,
                  [this] { mc.timelineView.setTimeStretchEnabled(mc.appPrefs.enableTimeStretch); });
        // 「+ トラック追加」のメニューは開くたびに作り直すので、保存するだけでよい
        appToggle(tr(u8"フォルダトラックを追加できるようにする"), &AppPreferences::enableFolderTracks);
        appToggle(tr(u8"Pan・Rev をフォルダトラックに表示する"), &AppPreferences::showFolderPanRev,
                  [this] { mc.trackHeaderPanel.refresh(); });
    }

    void addRecording()
    {
        addHeading(tr(u8"録音フロー"));

        const Action updateRecComp = [this] {
            mc.audioEngine.setRecordingLatencyComp(mc.appPrefs.recLatencyAutoComp, mc.appPrefs.recLatencyManualMs);
        };
        const double shiftMs = (mc.audioEngine.getDeviceRoundTripLatencySecs()
                                + mc.audioEngine.getPlaybackLatencySecs()) * 1000.0;   // 実際にずらす量
        appToggle(tr(u8"録音をデバイスのレイテンシ分だけ自動で手前にずらす") + juce::String::formatted(" (%.1f ms)", shiftMs),
                  &AppPreferences::recLatencyAutoComp, updateRecComp);
        addSlider(tr(u8"追加の録音補正 (ms, +で手前へ)"), { -300.0, 300.0 }, 1.0, " ms",
                  [this] { return mc.appPrefs.recLatencyManualMs; },
                  appSetter(&AppPreferences::recLatencyManualMs, updateRecComp), tr(u8"ダブルクリックで数値を入力"));

        appToggle(tr(u8"Q (リテイク) で録り直す前のテイクをテイクリストに残す"), &AppPreferences::retakeKeepsTake);
        appToggle(tr(u8"テイクリスト上をドラッグした範囲をそのまま採用する (スワイプで選ぶ)"), &AppPreferences::swipeComping,
                  [this] { mc.timelineView.setSwipeCompEnabled(mc.appPrefs.swipeComping); },
                  tr(u8"ON の間、テイクリストのクリップはドラッグで動かせません (Lane 0 では従来どおり動かせます)"));
        appToggle(tr(u8"テイクリストで採用中の部分を強調表示する"), &AppPreferences::highlightUsedTakes,
                  [this] { mc.applyUsedTakeHighlightFromPrefs(); },
                  tr(u8"メインのレーンで使われている部分を緑の枠で示します"));
        appToggle(tr(u8"入力モニター中、トラックの INS (インサート FX) を返し音にも通す"), &AppPreferences::monitorThroughInserts,
                  [this] { mc.syncInputMonitorStateToEngine(); });
        appToggle(tr(u8"ディスクストリーミングを使う (再生の読み込みを先読みして音切れを防ぐ)"), &AppPreferences::diskStreaming,
                  [this] { mc.audioEngine.setDiskStreamingEnabled(mc.appPrefs.diskStreaming); });
        appToggle(tr(u8"オーディオをマルチコアで処理する (多トラック/重いプラグインで軽くなる)"), &AppPreferences::multicoreAudio,
                  [this] { mc.audioEngine.setMulticoreAudioEnabled(mc.appPrefs.multicoreAudio); });
    }

    void addStreaming()
    {
        // 同梱の使い方ドキュメントの配信の章を開く (ドキュメントが無い環境ではリンクを出さない)
        addHeading(tr(u8"配信"), tr(u8"(配信ソフト連携の手順を見る)"),
                   mc.findBundledHelpFile().existsAsFile() ? Action([this] { mc.openBundledHelp("streaming"); }) : Action());

        DeviceSwitch mirror;
        mirror.text        = tr(u8"配信ミラー出力を使う (いま聞こえている音を別の出力デバイスへも同時に流す)");
        mirror.tooltip     = tr(u8"配信ソフトが音を拾えない環境 (ASIO 等) 向け。ミラー側の音は配信ソフトのアプリ音声キャプチャや仮想デバイス経由で拾えます。録音や書き出しには影響しません。");
        mirror.deviceTitle = tr(u8"ミラーの出力先デバイス (メインと同じデバイスを選ぶと二重に聞こえます)");
        mirror.devices     = mirrorCandidates();
        addAppDeviceSwitch(std::move(mirror), &AppPreferences::streamMirrorEnabled, &AppPreferences::streamMirrorDevice,
                           [this] { mc.applyStreamMirrorFromPrefs(/*showErrors*/ true); });

        // 対応している環境 (Windows) だけに出す。OFF でも既にあるアプリケーショントラックは動く
        if (AppAudioCapture::releaseUnlocked && AppAudioCapture::isSupported())
            appToggle(tr(u8"アプリケーショントラックを追加できるようにする (ブラウザ等の音をトラックとして混ぜる)"),
                      &AppPreferences::enableAppCaptureTracks, {},
                      tr(u8"選んだアプリ (ブラウザやカラオケアプリ) の音をトラックとして取り込み、いま聞こえている音と配信に混ぜます。仮想ケーブルは不要です。録音や書き出しには入りません。"));
        else
            alsoReset(mc.appPrefs, &AppPreferences::enableAppCaptureTracks);
    }

    // メインの出力と同じ機器は候補から外す (二重に聞こえるだけなので)。名前で同じと分かるのは
    // 同じ方式どうしの時だけで、メインが ASIO だと名前が別物なので外せない (項目名の注意書きで補う)
    juce::StringArray mirrorCandidates() const
    {
        auto names = StreamMirrorOutput::getOutputDeviceNames();
        auto& dm = mc.audioEngine.getDeviceManager();
        if (auto* mainDev = dm.getCurrentAudioDevice())
        {
           #if JUCE_MAC
            const bool comparable = true;
           #else
            const bool comparable = dm.getCurrentAudioDeviceType().startsWith("Windows Audio");
           #endif
            if (comparable) names.removeString(mainDev->getName());
        }
        return names;
    }

    // チャンネルは選ばせない (初心者には難しいため全チャンネルを受ける)
    void addMidiInput()
    {
        addHeading(tr(u8"MIDI入力"));
        DeviceSwitch keyboard;
        keyboard.text           = tr(u8"MIDIキーボードを使用する (弾いた音を選択中の MIDI トラックで鳴らす)");
        keyboard.tooltip        = tr(u8"接続した MIDI キーボードで、選択中の MIDI トラックの音源 (内蔵シンセ / INS のプラグイン音源) をそのまま演奏できます。MIDI チャンネルは全て受信します。ピアノロールのステップ入力にも使えます。");
        keyboard.deviceTitle    = tr(u8"MIDIキーボードのデバイス");
        keyboard.pickOnlyDevice = true;
        for (const auto& d : juce::MidiInput::getAvailableDevices()) keyboard.devices.add(d.name);
        addAppDeviceSwitch(std::move(keyboard), &AppPreferences::midiInputEnabled, &AppPreferences::midiInputDevice,
                           [this] { mc.applyMidiInputFromPrefs(/*showErrors*/ true); });
    }

    void addAppDeviceSwitch(DeviceSwitch spec, bool AppPreferences::* on, juce::String AppPreferences::* device, Action apply)
    {
        spec.isOn      = [this, on] { return mc.appPrefs.*on; };
        spec.setOn     = appSetter(on);
        spec.device    = [this, device] { return mc.appPrefs.*device; };
        spec.setDevice = [set = appSetter(device)](const juce::String& name) { set(name); };
        spec.apply     = apply;
        applies.push_back(apply);
        addDeviceSwitch(std::move(spec));
    }

    void addSavingAndLevels()
    {
        addSectionGap();
        // 選択肢に無い短い間隔 (1〜4 分) は、「無効」ではなく 5 分と表示する
        addChoice(tr(u8"自動保存"),
                  { { tr(u8"無効"), 0 }, { tr(u8"5 分"), 5 }, { tr(u8"10 分"), 10 }, { tr(u8"15 分"), 15 },
                    { tr(u8"20 分"), 20 }, { tr(u8"25 分"), 25 }, { tr(u8"30 分"), 30 } },
                  [this] { const int m = mc.appSettings.autoSaveIntervalMinutes; return m <= 0 ? 0 : juce::jmax(5, m); },
                  songSetter(&AppSettings::autoSaveIntervalMinutes, [this] { mc.restartAutoSaveTimer(); }));
        songChoice(tr(u8"バックアップを残す数 (古い世代から自動削除)"),
                   { { tr(u8"5 個"), 5 }, { tr(u8"10 個"), 10 }, { tr(u8"20 個"), 20 },
                     { tr(u8"30 個"), 30 }, { tr(u8"50 個"), 50 }, { tr(u8"100 個"), 100 } },
                   &AppSettings::maxBackups);
        // 規格や配信サービスの名前は付けない (書き出しの基準と誤解されるため、数値だけ)
        songLevelChoice(tr(u8"VU メータ基準レベル (0 VU)"),
                        { { "-14 dBFS", -14 }, { "-18 dBFS", -18 }, { "-20 dBFS", -20 }, { "-24 dBFS", -24 } },
                        &AppSettings::vuReferenceLevel, [this] {
                            mc.masterPanel.setVuReferenceLevel(mc.appSettings.vuReferenceLevel);
                            mc.trackHeaderPanel.setVuReferenceLevel(mc.appSettings.vuReferenceLevel);
                        });
        songLevelChoice(tr(u8"ラウドネス自動調整ターゲット"),
                        { { "-14 LUFS", -14 }, { "-16 LUFS", -16 }, { "-18 LUFS", -18 }, { "-23 LUFS", -23 },
                          { "-24 LUFS", -24 }, { "-26 LUFS", -26 }, { "-28 LUFS", -28 } },
                        &AppSettings::loudnessTargetLufs, [this] {
                            mc.trackHeaderPanel.setLoudnessTargetLufs(mc.appSettings.loudnessTargetLufs);
                            mc.timelineView.setAppSettings(mc.appSettings);
                        });
        songToggle(tr(u8"インポート時にラウドネスを上記ターゲットへ自動調整"), &AppSettings::autoNormalizeOnImport);
    }

    void addExport()
    {
        addHeading(tr(u8"書き出し"));
        songToggle(tr(u8"ピーク超過時に内部で減衰させて書き出す (クリッピング防止)"), &AppSettings::exportPeakGuard);
        appToggle(tr(u8"書き出し完了後にダイアログを表示する"), &AppPreferences::showExportCompleteDialog);
        appToggle(tr(u8"「MIDI を書き出す」をファイルメニューに表示"), &AppPreferences::showMidiExportMenu,
                  [this] { mc.menuItemsChanged(); });
    }

    // 広告を入れてビルドした時だけ出す
    void addStartup()
    {
        if (! AppPreferences::adsCompiledIn()) { alsoReset(mc.appPrefs, &AppPreferences::showAds); return; }
        addHeading(tr(u8"起動画面"));
        appToggle(tr(u8"起動画面に広告を表示する (OFF で通信しません。次回起動で反映)"), &AppPreferences::showAds);
    }
};

void MainComponent::showPreferences()
{
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(new PreferencesPage(*this));
    opts.dialogTitle = tr(u8"環境設定");
    opts.dialogBackgroundColour = juce::Colour(0xff2a2a2a);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = false;
    opts.launchAsync();
}

// 配信ミラー出力の開始/停止を appPrefs に同期させる (起動時と環境設定変更時に呼ぶ)。
// 開始に失敗した場合は設定を OFF に戻さない (デバイスを繋ぎ直して再起動すれば復帰する)
void MainComponent::applyStreamMirrorFromPrefs(bool showErrors)
{
    // 配信中に黙って止まったままにならないように知らせる。作業を止めない所に出す
    streamMirror.onLost    = [this] { statusBar.setMessage(tr(u8"配信ミラー出力の機器が止まりました。つなぎ直すと自動で再開します"), 15000); };
    streamMirror.onResumed = [this] { statusBar.setMessage(tr(u8"配信ミラー出力を再開しました"), 5000); };

    // 出力先が未選択の間は開始しない (「既定の出力デバイス」廃止後の未選択状態。エラーにはしない
    // — 旧設定の「既定」(空) が残っているユーザーも起動時に黙って停止し、設定画面で選び直させる)
    if (!appPrefs.streamMirrorEnabled || appPrefs.streamMirrorDevice.isEmpty())
    {
        streamMirror.stop(audioEngine);
        return;
    }

    const juce::String err = streamMirror.start(appPrefs.streamMirrorDevice, audioEngine);
    if (err.isNotEmpty())
    {
        DBG("StreamMirror start failed: " << err);
        if (showErrors)
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle(tr(u8"配信ミラー出力"))
                .withMessage(tr(u8"配信ミラー出力を開始できませんでした。") + "\n" + err)
                .withButton("OK", 0), nullptr);
    }
}

// MIDI キーボード入力の開閉を appPrefs に同期させる (起動時・環境設定変更時・デバイス抜き差し時)。
// デバイスは名前で照合する (streamMirrorDevice と同じ作法。identifier は OS/再接続で変わりうる)
void MainComponent::applyMidiInputFromPrefs(bool showErrors)
{
    if (midiKeyboardInput != nullptr)
    {
        midiKeyboardInput.reset();   // 既存を閉じる (OFF / デバイス変更 / 開き直しの共通経路)
        // 閉じた後に届かなくなる note-off の代わりに、押さえていた音を止める
        for (int ch = 1; ch <= 16; ++ch)
            audioEngine.pushLiveMidi(juce::MidiMessage::allNotesOff(ch));
    }
    if (appPrefs.midiInputEnabled && appPrefs.midiInputDevice.isNotEmpty())
    {
        for (const auto& d : juce::MidiInput::getAvailableDevices())
        {
            if (d.name != appPrefs.midiInputDevice) continue;
            midiKeyboardInput = juce::MidiInput::openDevice(d.identifier, &midiKeyboardCallback);
            break;
        }
        if (midiKeyboardInput != nullptr)
            midiKeyboardInput->start();
        else if (showErrors)
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle(tr(u8"MIDI入力"))
                .withMessage(tr(u8"MIDIキーボードを開けませんでした。デバイスの接続を確認してください。"))
                .withButton("OK", 0), nullptr);
    }
    // 接続中だけ MIDI トラックに R (録音アーム) ボタンを出す
    trackHeaderPanel.setMidiInputAvailable(midiKeyboardInput != nullptr);
    // 開いているピアノロールのステップ入力ボタンも接続状態に追従させる
    // (切断時はステップ入力中でも解除される)
    for (auto* w : pianoRollWindows)
        if (w != nullptr)
            if (auto* ed = w->getEditor())
                ed->setMidiInputAvailable(midiKeyboardInput != nullptr);
    updateLiveMidiTarget();
}

// ライブ MIDI の出力先トラックをエンジンへ publish する。優先順: (1) ステップ入力中の
// ピアノロールの編集対象トラック (置くクリップとモニタ音源を一致させる)、(2) 選択中の
// トラックが MIDI トラックならそこ、(3) 最初の MIDI トラック (1 本ならどこを選んでいても
// 鳴る)。デバイスが開いていない間は -1 (無効)。ついでにステップ入力の有無フラグ
// (stepInputWanted・MIDI スレッドの callAsync 事前判定) もここで更新する
void MainComponent::updateLiveMidiTarget()
{
    int  target     = -1;
    bool stepWanted = false;
    // dispatchStepInputNote と同じ順 (pianoRollWindows 先頭から) で最初のステップ入力中
    // エディタを探し、そのクリップを持つ MIDI トラックを解決する
    for (auto* w : pianoRollWindows)
    {
        if (w == nullptr) continue;
        auto* ed = w->getEditor();
        if (ed == nullptr || !ed->isStepInputActive()) continue;
        stepWanted = true;
        if (auto* clip = w->getClip())
            for (int i = 0; i < trackManager.getTrackCount() && target < 0; ++i)
                if (auto* t = trackManager.getTrack(i); t != nullptr && t->isMidiTrack())
                    for (int c = 0; c < t->getMidiClipCount(); ++c)
                        if (t->getMidiClip(c) == clip) { target = i; break; }
        break;
    }
    stepInputWanted.store(stepWanted);

    if (midiKeyboardInput == nullptr)
    {
        audioEngine.setLiveMidiTargetTrack(-1);
        return;
    }
    // Rec アーム済みの MIDI トラックがあればそこを優先する (録音先とモニタ音源を一致させる。
    // アーム = 「このトラックを弾く」意思表示なので、選択がどこにあっても鳴らす)
    // MIDI 録音中は録音開始時に決めた配置先を鳴らす (録音中にアームを変えても録音先は変わらない)
    if (target < 0 && midiCaptureActive.load())
        for (auto* t : midiCaptureTracks)
            if (const int ti = trackManager.indexOf(t); ti >= 0) { target = ti; break; }
    if (target < 0)
        for (int i = 0; i < trackManager.getTrackCount(); ++i)
            if (auto* t = trackManager.getTrack(i);
                t != nullptr && t->isMidiTrack() && !t->isClickTrack() && t->isRecArmed())
            {
                target = i;
                break;
            }
    if (target < 0)
    {
        auto* sel = (selectedTrackIndex >= 0 && selectedTrackIndex < trackManager.getTrackCount())
                        ? trackManager.getTrack(selectedTrackIndex) : nullptr;
        if (sel != nullptr && sel->isMidiTrack())
            target = selectedTrackIndex;
        else
            for (int i = 0; i < trackManager.getTrackCount(); ++i)
                if (auto* t = trackManager.getTrack(i); t != nullptr && t->isMidiTrack())
                {
                    target = i;
                    break;
                }
    }
    audioEngine.setLiveMidiTargetTrack(target);
    // 停止中に新規追加した MIDI トラック等は activeSnapshot にまだ synth が無い
    // (停止中の編集は playbackDirty を立てるだけで再構築しない)。ターゲットの synth を
    // その場で用意して、クリップが無くてもキーボード入力で鳴るようにする (要望 2026-07)。
    // 20Hz で呼ばれるが synth が既にあれば no-op なので毎 tick の再構築は起きない。
    // 書き出し等の進捗ウィンドウ中は作り直さない (書き出しスレッドが処理中のチェーンを
    // preparePlayback が prepare し直すと、同じプラグインを 2 つのスレッドから触ることになる)
    if (target >= 0 && ! isModalTaskBusy())
        audioEngine.ensureLiveMidiTargetPrepared(trackManager, target);
}

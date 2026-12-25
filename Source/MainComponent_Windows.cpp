// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 別に開く窓: プラグインの画面・ピアノロール・設定・一覧など

#include "MainComponent.h"
#include "Audio/builtin/BuiltInFactory.h"
#include "UI/AboutDialog.h"
#include "UI/AudioSettingsPage.h"
#include "UI/Notice.h"
#include "UI/OpenDialog.h"
#include "UI/PluginManagerDialog.h"
#include "UI/ShortcutsWindow.h"

// ── プラグイン ──────────────────────────────────────────────────────

// 一覧のメニューから選んで挿す。slot が負なら末尾へ
void MainComponent::choosePluginFor(int track, int slot)
{
    const auto chain = inserts.chainAt(track);
    if (chain() == nullptr) return;
    restorer.finishNow();   // まだ読み込んでいないプラグインの枠を、空きと見なさない
    // メニューの番号は一覧の並びで決まる。開いている間に検索が進んでも違うものを挿さないよう、一覧を控える
    const auto known = pluginManager.getKnownPluginListRW().getTypes();

    juce::PopupMenu menu, builtIn;
    BuiltInFactory::appendMenu(builtIn);
    menu.addSubMenu("Utawave", builtIn);
    menu.addSeparator();
    juce::KnownPluginList::addToMenu(menu, known, juce::KnownPluginList::sortByManufacturer);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<MainComponent>(this), chain, slot, known](int chosen)
    {
        if (chosen <= 0 || safe == nullptr) return;
        auto instance = BuiltInFactory::createFromMenuId(chosen);
        if (instance == nullptr)
        {
            const int index = juce::KnownPluginList::getIndexChosenByMenu(known, chosen);
            if (index < 0) return;
            juce::String error;
            instance = safe->inserts.create(known[index], error);
            if (instance == nullptr) { Notice::warn(tr(u8"プラグインの読込に失敗"), error); return; }
        }
        auto* target = chain();   // メニューを開いている間に、トラックが消えていることがある
        if (target == nullptr) return;
        auto& plugin = *instance;
        safe->inserts.place(chain, slot >= 0 ? slot : target->getNumPlugins(), std::move(instance));
        safe->pluginWindows.open(plugin);
    });
}

void MainComponent::openPluginEditor(int track, int slot)
{
    if (auto* chain = inserts.chainAt(track)())
        if (auto* plugin = chain->getPlugin(slot)) pluginWindows.open(*plugin);
}

// 別のトラックへドラッグした時
void MainComponent::dropPlugin(int fromTrack, int fromSlot, int toTrack, int toSlot, bool copy)
{
    const auto from = inserts.chainAt(fromTrack), to = inserts.chainAt(toTrack);
    if (! copy) inserts.move(from, fromSlot, to, toSlot);
    else if (const auto error = inserts.copy(from, fromSlot, to, toSlot); error.isNotEmpty())
        Notice::warn(tr(u8"プラグインのコピーに失敗"), error);
}

void MainComponent::showPluginManager()
{
    auto* page = new PluginManagerDialog(pluginManager);
    page->setSize(800, 540);
    pluginManagerWindow = openDialog(page, tr(u8"プラグイン管理"), juce::Colour(0xff181a1e), true);
}

// Melodyne などの画面。前に閉じた時の位置と大きさで開く (どのトラックでも共通)
void MainComponent::openAraEditor(Track* track, AudioClip* clip)
{
    syncAra();   // 適用した直後は、まだ用意されていないことがある
    auto* plugin = araHost.getEditorInstance(track);
    if (plugin == nullptr) return;
    pluginWindows.closeFor(plugin);
    if (auto* window = pluginWindows.open(*plugin))
    {
        window->placeAt(appPrefs.araEditorWindowState);
        window->onWillDestroy = [this](PluginEditorWindow& closing)
        {
            appPrefs.araEditorWindowState = closing.getWindowStateAsString();
            appPrefs.save();
        };
    }
    araHost.selectForEditor(track, clip);
}

// ── ピアノロール ────────────────────────────────────────────────────

void MainComponent::pianoRollEdited()
{
    markProjectDirty();
    pianoRollEditedSincePlay = true;
    timelineView.repaint();
}

void MainComponent::openPianoRollFor(MidiClip* clip, Track* track)
{
    if (clip == nullptr || track == nullptr) return;
    auto* opened = pianoRolls.open(*clip, clip->getName().isNotEmpty() ? clip->getName() : track->getName(), music.getBpm(), transport.getPosition());
    if (opened == nullptr) return;
    auto& editor = *opened;

    // 編集と Undo (メイン画面と同じ履歴に積む)
    auto& notes = editor.getNotes();
    notes.setUndoManager(&undoManager);
    notes.onStored      = [this] { pianoRollEdited(); };
    notes.onReload      = [this](MidiClip* changed) { pianoRolls.reload(changed); pianoRollEdited(); };
    notes.nextClipStart = [this, clip] { return nextMidiClipStart(clip); };
    editor.undoAllowed  = [this] { return ! transport.isRecording() && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown(); };
    editor.onUndoRedo   = [this] { timelineView.clearSelectionsAfterExternalEdit(); };   // 消えたクリップを選んだままにしない

    // 再生と位置
    editor.setTiming(appSettings);
    editor.onTogglePlay  = [this] { transport.toggle(); };
    editor.onSeek        = [this, clip](double inClipSecs) { transport.seek(clip->getStartPosition() + inClipSecs); };
    editor.onPreviewNote = [this, track](int note, float velocity, bool on)
    {
        const int index = trackManager.indexOf(track);   // 開いた後に並びが変わるので、鳴らす時に調べる
        if (index < 0) return;
        if (on) audioEngine.ensureLiveMidiTargetPrepared(trackManager, index);
        audioEngine.getLiveMidi().preview(index, note, velocity, on);
    };

    // アプリの設定 (窓の中で変えたら保存する)
    editor.setPagingEnabled(appPrefs.midiPagingEnabled);
    editor.setTooltipsEnabled(appPrefs.showTooltips);
    editor.setVelocityAreaHeight(appPrefs.pianoRollVelocityH);
    editor.setMidiInputAvailable(midiKeyboard.isConnected());
    editor.onFollowToggled = [this](bool on)
    {
        appPrefs.midiPagingEnabled = on;
        appPrefs.save();
        pianoRolls.forEach([on](PianoRollEditor& e, MidiClip&) { e.setPagingEnabled(on); });
    };
    editor.onVelocityAreaResized = [this](int height)
    {
        appPrefs.pianoRollVelocityH = height;
        appPrefs.save();
    };
}

// 同じトラックで、このクリップより後ろに始まる最初のクリップの位置 (ピアノロールが自動で延ばせる限界)
double MainComponent::nextMidiClipStart(const MidiClip* clip) const
{
    double next = std::numeric_limits<double>::infinity();
    if (auto* track = trackManager.trackOf(clip))
        for (int i = 0; i < track->getMidiClipCount(); ++i)
            if (auto* other = track->getMidiClip(i); other != clip && other->getStartPosition() >= clip->getEndPosition() - 1.0e-6)
                next = juce::jmin(next, other->getStartPosition());
    return next;
}

// ── メトロノーム ────────────────────────────────────────────────────

// CLICK トラックがあれば、変更はトラックへ書く (フェーダーなども追従する)。無い時はエンジンへ直接
void MainComponent::openMetronomeDialog()
{
    const auto apply = [this](auto toTrack, auto toEngine)
    {
        auto* click = trackManager.getClickTrack();
        if (click == nullptr) { toEngine(); return; }
        toTrack(*click);
        syncClickTrack();
        trackHeaderPanel.refresh();
        markProjectDirty();
    };
    metronomeDialog.onVolume = [this, apply](float v)
    {
        // 音の倍率 → トラックの dB (フェーダーと同じ目盛り)
        apply([v](Track& t) { t.setVolume(juce::Decibels::gainToDecibels(juce::jmax(1.0e-4f, v) * 2.0f, -60.0f)); },
              [this, v] { audioEngine.getMetronome().setVolume(v); });
    };
    metronomeDialog.onPan    = [this, apply](float p) { apply([p](Track& t) { t.setPan(p); },           [this, p] { audioEngine.getMetronome().setPan(p); }); };
    metronomeDialog.onSound  = [this, apply](int s)   { apply([s](Track& t) { t.setClickSound(s); },    [this, s] { audioEngine.getMetronome().setSound(s); }); };
    metronomeDialog.onAccent = [this, apply](bool on) { apply([on](Track& t) { t.setClickAccent(on); }, [this, on] { audioEngine.getMetronome().setAccent(on); }); };
    metronomeDialog.open({ audioEngine.getMetronome().getVolume(), audioEngine.getMetronome().getPan(), audioEngine.getMetronome().getSound(), audioEngine.getMetronome().getAccent() });
}

// ── 設定と一覧 ──────────────────────────────────────────────────────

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
    auto* page = new AudioSettingsPage(audioEngine.getDeviceManager(), AudioSettingsPage::Mode::project, [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (safe == nullptr || safe->shuttingDown) return;
        // 機器を替えた結果、曲や音声ファイルのレートと合わなくなっていることがある
        safe->sampleRate.matchDeviceToSong();
        safe->sampleRate.warnIfMismatched();
    });
    audioSettingsWindow = openDialog(page, tr(u8"オーディオI/F の設定"), AppColours::panelBg, true);
    audioSettingsWindow->setResizeLimits(500, 320, 16384, 16384);
}

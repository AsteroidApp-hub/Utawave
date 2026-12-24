// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// ピアノロールと歌詞パッドの窓を開いて、曲の内容とつなぐ

#include "MainComponent.h"

// ── 開いているピアノロール ──────────────────────────────────────────

void MainComponent::forEachPianoRoll(const std::function<void(PianoRollEditor&, MidiClip&)>& fn)
{
    for (auto* w : pianoRollWindows) fn(*w->getEditor(), *w->getClip());
}

void MainComponent::closePianoRollFor(const MidiClip* clip)
{
    for (int i = pianoRollWindows.size(); --i >= 0;)
        if (pianoRollWindows[i]->getClip() == clip) pianoRollWindows.remove(i);
}

// クリップの中身がピアノロールの外で変わった時 (Undo やタイムラインでのクォンタイズ)
void MainComponent::reloadPianoRollFor(const MidiClip* clip)
{
    forEachPianoRoll([clip](PianoRollEditor& editor, MidiClip& shown) { if (&shown == clip) editor.reloadNotesFromClip(); });
}

void MainComponent::propagatePlayheadToPianoRolls(double seconds)
{
    forEachPianoRoll([seconds](PianoRollEditor& editor, MidiClip& clip) { editor.setPlayheadPosition(seconds - clip.getStartPosition()); });
}

void MainComponent::applyMidiPagingToOpenEditors()
{
    forEachPianoRoll([this](PianoRollEditor& editor, MidiClip&) { editor.setPagingEnabled(appPrefs.midiPagingEnabled); });
}

// 再生中は 20Hz の定期処理がまとめて再生へ反映する (ドラッグのたびに作り直すと重い)
void MainComponent::midiNotesEdited()
{
    markProjectDirty();
    midiEditedSincePlay = true;
    timelineView.repaint();
}

// ── ピアノロールを開く ──────────────────────────────────────────────

void MainComponent::openPianoRollFor(MidiClip* clip, Track* track)
{
    if (clip == nullptr || track == nullptr) return;
    for (auto* w : pianoRollWindows)
        if (w->getClip() == clip) { w->toFront(true); return; }

    // 再生バーがクリップの中にあればそこを、無ければクリップの頭を見せる
    const double inClip = playPosition - clip->getStartPosition();
    auto* window = pianoRollWindows.add(new PianoRollWindow(*clip, clip->getName().isNotEmpty() ? clip->getName() : track->getName(), bpm,
                                                            inClip >= 0.0 && inClip <= clip->getDuration() ? inClip : 0.0));
    window->onClose = [this, window] { pianoRollWindows.removeObject(window); };
    auto& editor = *window->getEditor();

    // 編集と Undo (メイン画面と同じ履歴に積む)
    auto& notes = editor.getNotes();
    notes.setUndoManager(&undoManager);
    notes.onStored      = [this] { midiNotesEdited(); };
    notes.onReload      = [this](MidiClip* changed) { reloadPianoRollFor(changed); midiNotesEdited(); };
    notes.nextClipStart = [this, clip] { return nextMidiClipStart(clip); };
    editor.undoAllowed  = [this] { return !isRecording && !juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown(); };
    editor.onUndoRedo   = [this] { timelineView.clearSelectionsAfterExternalEdit(); };   // 消えたクリップを選んだままにしない

    // 再生と位置
    editor.setTiming(appSettings);
    editor.onTogglePlay  = [this] { togglePlay(); };
    editor.onSeek        = [this, clip](double inClipSecs) { seekTo(clip->getStartPosition() + inClipSecs); };
    editor.onPreviewNote = [this, track](int note, float velocity, bool on)
    {
        const int index = trackManager.indexOf(track);   // 開いた後に並びが変わるので、鳴らす時に調べる
        if (index < 0) return;
        if (on) audioEngine.ensureLiveMidiTargetPrepared(trackManager, index);
        audioEngine.previewMidiNote(index, note, velocity, on);
    };

    // アプリの設定 (窓の中で変えたら保存する)
    editor.setPagingEnabled(appPrefs.midiPagingEnabled);
    editor.setTooltipsEnabled(appPrefs.showTooltips);
    editor.setVelocityAreaHeight(appPrefs.pianoRollVelocityH);
    editor.setMidiInputAvailable(midiKeyboardInput != nullptr);
    editor.onFollowToggled = [this](bool on)
    {
        appPrefs.midiPagingEnabled = on;
        appPrefs.save();
        applyMidiPagingToOpenEditors();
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

// ── 歌詞パッド ──────────────────────────────────────────────────────

void MainComponent::openLyricsWindow()
{
    if (lyricsWindow != nullptr) { lyricsWindow->toFront(true); return; }
    lyricsWindow = std::make_unique<LyricsWindow>(juce::String::fromUTF8(appSettings.lyrics.c_str()), appPrefs.lyricsFontSize, appPrefs.lyricsWindowState);
    lyricsWindow->onClose = [this] { closeLyricsWindow(); };
    auto& view = *lyricsWindow->getView();
    view.setLocked(appPrefs.lyricsLocked);
    view.onTextChanged     = [this](const juce::String& text) { appSettings.lyrics = text.toStdString(); markProjectDirty(); };
    view.onFontSizeChanged = [this](int size)                 { appPrefs.lyricsFontSize = size;          appPrefs.save(); };
    view.onLockChanged     = [this](bool locked)              { appPrefs.lyricsLocked = locked;          appPrefs.save(); };
}

void MainComponent::toggleLyricsWindow()
{
    if (lyricsWindow != nullptr) closeLyricsWindow();
    else                         openLyricsWindow();
}

void MainComponent::closeLyricsWindow()
{
    if (lyricsWindow == nullptr) return;
    appPrefs.lyricsWindowState = lyricsWindow->getWindowStateAsString();
    appPrefs.save();
    lyricsWindow.reset();
}

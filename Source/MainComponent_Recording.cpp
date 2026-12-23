// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 録音の開始 / 停止 / 録り直し (声と MIDI キーボード)。ファイルへの書き込みとクリップの配置は RecordingManager

#include "MainComponent.h"
#include "MIDI/MidiRecorder.h"
#include "UI/Notice.h"

// ── 録音の前の確認 ──────────────────────────────────────────────────

// 録音に使える「空のオーディオトラック」。選んでいるトラックを優先する。オケなどクリップのあるトラックは選ばない
Track* MainComponent::findEmptyRecordTrack()
{
    const auto usable = [](const Track* t)
    {
        if (t == nullptr || t->isMidiTrack() || t->isClickTrack() || t->isFolderTrack() || t->isAppCaptureTrack()) return false;
        for (int li = 0; li < t->getLaneCount(); ++li)
            if (!t->getLane(li)->clips.empty()) return false;
        return true;
    };
    if (usable(selectedTrack())) return selectedTrack();
    const auto tracks = trackManager.getTracks();
    const auto it = std::find_if(tracks.begin(), tracks.end(), usable);
    return it != tracks.end() ? *it : nullptr;
}

// R が点いたトラックが無いまま録音しようとした時。空のトラックがあればそこへ録るか聞く。
// 無ければ、トラックの追加をうながすだけにする (勝手に足して録り始めない)
void MainComponent::promptRecordingSetup()
{
    auto* t = findEmptyRecordTrack();
    if (t == nullptr)
    {
        Notice::info(tr(u8"録音の準備"), tr(u8"録音できる空のトラックがありません。\n新規トラックを追加してください。"));
        return;
    }
    Notice::ask(tr(u8"録音の準備"), tr(u8"このトラックを録音状態にして録音を開始しますか？") + "\n\n" + t->getName(), tr(u8"録音する"),
        [safe = juce::Component::SafePointer<MainComponent>(this), t]
        {
            if (safe == nullptr || !safe->trackStillExists(t)) return;
            t->setRecArmed(true);
            safe->syncInputMonitorStateToEngine();
            safe->trackHeaderPanel.refresh();
            safe->startRecording();
        });
}

// 録音するトラックの入力が、今の機器に無い時に知らせて true (機器を替えた後など。黙って別の入力を録らないように)
bool MainComponent::warnAboutMissingInputs(const std::vector<Track*>& armed)
{
    juce::StringArray missing;
    for (auto* t : armed)
        if (!t->isMidiTrack() && !t->isFolderTrack() && !t->isAppCaptureTrack() && t->getInputChannel() >= audioEngine.getNumInputChannels())
            missing.add(t->getName());
    if (missing.isEmpty()) return false;
    Notice::warn(tr(u8"録音を開始できません"),
                 tr(u8"次のトラックの入力が、今のオーディオ機器にありません。\nトラックの入力 (In:) を選び直してください。\n\n") + missing.joinIntoString("\n"));
    return true;
}

std::vector<Track*> MainComponent::armedTracks() const
{
    auto tracks = trackManager.getTracks();
    tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [](const Track* t) { return !t->isRecArmed(); }), tracks.end());
    return tracks;
}

// ── 開始 ────────────────────────────────────────────────────────────

void MainComponent::toggleRecord()
{
    if (isRecording) stopRecording();
    else             startRecording();   // 再生中なら、そこから録り始める (パンチイン)
}

// カウントインとプリロールの分だけ手前。再生したまま録り始める時は、その場から
double MainComponent::leadInStart(double recordFrom) const
{
    double lead = juce::jmax(0.0, appSettings.preRollSecs);
    if (const int bars = appSettings.countInBars; bars > 0)
    {
        // 途中のテンポと拍子に合わせて、ルーラーの小節で数える
        const auto& ruler = timelineView.getRuler();
        const int   bar   = ruler.barAtTime(recordFrom);
        lead += bar > bars ? ruler.barStartSecs(bar) - ruler.barStartSecs(bar - bars) : recordFrom;
    }
    return juce::jmax(0.0, recordFrom - lead);
}

void MainComponent::startRecording()
{
    if (isRecording) return;
    const auto armed = armedTracks();
    if (armed.empty()) { promptRecordingSetup(); return; }
    if (warnAboutMissingInputs(armed)) return;

    const bool   fromStop   = !isPlaying;
    const double recordFrom = audioEngine.getCurrentPositionSeconds();
    const double playFrom   = fromStop ? leadInStart(recordFrom) : recordFrom;
    // ループの中 (または手前) から録り始めたら、1 周ごとに 1 テイクを録る
    const bool   looping    = loopActive && loopEndSecs > loopStartSecs + 0.05 && recordFrom < loopEndSecs + 0.001;
    // 遡及録音は、ループでなければそのまま同じファイルに録り続ける (RecordingManager)
    if (looping && recordingMgr.hasRetrospective()) recordingMgr.stopRetrospective(false, recordFrom);

    if (fromStop)
    {
        playStartPos = recordFrom;   // 止めた時に戻るのは、カウントインの頭ではなく R を押した所
        audioEngine.setPosition(playFrom);
        audioEngine.preparePlayback(trackManager);
    }
    audioEngine.resetLoopWrapCount();
    lastLoopWrapCount = 0;

    const bool audio = recordingMgr.startRecording(recordFrom, playFrom, looping, loopStartSecs, loopEndSecs);
    const bool midi  = beginMidiCapture(recordFrom);
    if (fromStop)   // ファイルの用意が済んでから動かす (先に動かすと、用意が済むまでの音が録れない)
    {
        isPlaying = true;
        audioEngine.play();
        toolbar.setPlaying(true);
    }
    isRecording          = audio || midi;
    lastRecordingWasLoop = audio && looping;
    recordingInto.clear();   // MIDI は停止した時にクリップを置く所で Undo に積む
    for (auto* t : armed)
        if (isRecording && !t->isMidiTrack()) recordingInto.push_back(t);
    timelineView.setMidiRecordingIndicator(midi, recordFrom);
    toolbar.setRecording(isRecording);
    warnAboutRecordingFiles(audio);

    if (!isRecording) return;
    refreshViews();
    if (fromStop) timelineView.setPlayheadPosition(playFrom);
}

// 録音ファイルを作れなかったトラックと、ディスクの残りの少なさを知らせる (録れている分は止めない)
void MainComponent::warnAboutRecordingFiles(bool recordingAudio)
{
    if (const auto& failed = recordingMgr.getLastStartFailures(); !failed.isEmpty())
        Notice::warn(tr(u8"録音を開始できないトラックがあります"),
                     tr(u8"以下のトラックの録音ファイルを作成できませんでした。\nディスクの空き容量と書き込み権限を確認してください。\n\n") + failed.joinIntoString("\n"));
    if (!recordingAudio) return;
    if (const auto left = recordingMgr.getRecordingsFolder().getBytesFreeOnVolume(); left > 0 && left < (juce::int64) 500 * 1024 * 1024)
        statusBar.setMessage(tr(u8"ディスクの空き容量が少なくなっています"), 8000);
}

// ── 録音中の見張り (20Hz) ───────────────────────────────────────────

void MainComponent::checkAudioHealth()
{
    using Problem = RecordingManager::WriteProblem;
    if (isRecording)
    {
        const auto problem = recordingMgr.getWriteProblem();
        if (problem == Problem::diskError) { stopTransport(); return; }   // 続けても録れない。案内は stopRecording が出す
        if (problem == Problem::samplesDropped) statusBar.setMessage(tr(u8"録音データの書き込みが間に合っていません"), 3000);
    }

    DeviceWatchdog::Input in;
    in.active        = isPlaying || isRecording;
    in.recording     = isRecording;
    in.settingsOpen  = audioSettingsWindow != nullptr;
    in.callbackCount = audioEngine.getCallbackCount();
    if (auto* device = in.active ? audioEngine.getDeviceManager().getCurrentAudioDevice() : nullptr)
    {
        in.hasDevice = true;
        in.deviceId  = device->getTypeName() + "/" + device->getName() + "/" + juce::String(device->getCurrentSampleRate());
    }
    const auto event = deviceWatchdog.tick(in);
    if (event == DeviceWatchdog::Event::none) return;

    stopTransport();
    Notice::warn(tr(u8"オーディオ機器が停止しました"), event == DeviceWatchdog::Event::changed
        ? tr(u8"録音中にオーディオ機器が切り替わったため、録音を停止しました。\nここまでの録音は残しています。")
        : tr(u8"オーディオ機器からの応答がなくなったため、停止しました。\n機器の接続とオーディオ設定を確認してください。"));
}

void MainComponent::reportRecordingProblems(bool recordedAudio)
{
    using Problem = RecordingManager::WriteProblem;
    if (const auto problem = recordingMgr.getWriteProblem(); problem != Problem::none)
        Notice::warn(tr(u8"録音データに問題があります"), problem == Problem::diskError
            ? tr(u8"録音データをディスクに書き込めませんでした。\nディスクの空き容量と接続を確認してください。\n\n書き込めたところまでは残しています。")
            : tr(u8"ディスクへの書き込みが間に合わず、録音の一部が欠けた可能性があります。\n録音した音を確認してください。"));

    // 1 秒以上録ってずっと無音なら、マイクの使用許可が無いか、入力の選び違い
    if (recordedAudio && audioEngine.getRecordedSampleCount() > (juce::int64) audioEngine.getSampleRate() && audioEngine.getRecordingPeak() < 1.0e-4f)
        statusBar.setMessage(tr(u8"録音した音が無音でした。マイクの使用許可と、トラックの入力 (In:) を確認してください"), 12000);
}

// ── 停止 ────────────────────────────────────────────────────────────

void MainComponent::stopRecording(bool takesOnly)
{
    // 録音を置くと元のクリップが消えることがある。ドラッグの途中なら打ち切って、消えたクリップを触らせない
    if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) timelineView.abortMouseDragForExternalEdit();
    if (!isRecording) return;

    const double stoppedAt     = audioEngine.getCurrentPositionSeconds();
    const bool   recordedAudio = recordingMgr.isRecording();
    const auto   before        = lanesBeforeRecording();
    recordingMgr.stopRecording(stoppedAt, takesOnly);
    reportRecordingProblems(recordedAudio);
    // MIDI にはテイクが無いので、「テイクだけ残す」時は捨てる (置いても、続けて録り直した分で消える)
    const bool placedMidi = finalizeMidiRecording(stoppedAt, /*discard*/ takesOnly);

    isRecording = false;
    markProjectDirty();
    toolbar.setRecording(false);
    refreshViews();
    scheduleWaveformRefresh();
    pushRecordingUndo(before, placedMidi);
}

// 止める直前の、録音したトラックの全レーン。ループで既に置いたテイクは除く。
// 録り始めた時の状態を使わないのは、録音中にした編集がそれぞれ履歴に積まれているため (戻すと同じクリップが二重になる)
std::vector<MainComponent::LaneBefore> MainComponent::lanesBeforeRecording() const
{
    const auto placed = recordingMgr.getRealtimeClips();
    std::vector<LaneBefore> lanes;
    for (auto* t : recordingInto)
    {
        if (!trackStillExists(t)) continue;
        for (int li = 0; li < t->getLaneCount(); ++li)
        {
            LaneBefore lane { t, li, {} };
            for (auto& c : t->getLane(li)->clips)
                if (std::find(placed.begin(), placed.end(), c.get()) == placed.end()) lane.clips.push_back(ClipState::of(c.get()));
            lanes.push_back(std::move(lane));
        }
    }
    return lanes;
}

// 普段の録音は 1 回の Undo で録る前に戻る。ループ録音は、新しいテイクから 1 つずつ戻る
// (同時に録ったトラックは同じ周回をまとめる。最後に Lane 0)。録音ファイルは消さない
void MainComponent::pushRecordingUndo(const std::vector<LaneBefore>& before, bool joinMidi)
{
    struct Change { Track* track; int laneIdx; std::vector<ClipState> before; };
    std::vector<Change> main;
    std::vector<std::vector<Change>> takes;   // [何番目のテイクか][トラック]
    for (auto* t : std::exchange(recordingInto, {}))
    {
        if (!trackStillExists(t)) continue;
        size_t take = 0;
        for (int li = 0; li < t->getLaneCount(); ++li)
        {
            const auto was = std::find_if(before.begin(), before.end(), [&](const LaneBefore& b) { return b.track == t && b.laneIdx == li; });
            Change change { t, li, was != before.end() ? was->clips : std::vector<ClipState>() };
            const auto now = ClipState::allOf(t->getLane(li));
            if (std::equal(now.begin(), now.end(), change.before.begin(), change.before.end(), [](auto& a, auto& b) { return !a.differsFrom(b); }))
                continue;
            if (li == 0) { main.push_back(std::move(change)); continue; }
            if (takes.size() <= take) takes.emplace_back();
            takes[take++].push_back(std::move(change));
        }
    }

    const auto push = [this](std::vector<Change>& changes)
    {
        for (auto& c : changes) pushLaneUndo(c.track->getLane(c.laneIdx), std::move(c.before));
    };
    if (!joinMidi) undoManager.beginNewTransaction();   // 一緒に弾いた MIDI は、同じ 1 回で戻す
    push(main);
    for (auto& take : takes)
    {
        if (lastRecordingWasLoop) undoManager.beginNewTransaction();
        push(take);
    }
}

// レーンの今の中身を「変えた後」として Undo に積む
void MainComponent::pushLaneUndo(Lane* lane, std::vector<ClipState> before)
{
    undoManager.perform(new EditActions::LaneSnapshotAction(
        lane, std::move(before), ClipState::allOf(lane), trackManager.getFormatManager(), trackManager.getThumbnailCache(),
        [this]
        {
            markProjectDirty();
            refreshViews();
            scheduleWaveformRefresh();   // クリップを作り直すので、波形も読み直す
            audioEngine.preparePlayback(trackManager);
        },
        [this](std::vector<std::unique_ptr<AudioClip>>&& clips) { audioEngine.deferClipDestruction(std::move(clips)); }));
}

// ── 録り直し (Q) ────────────────────────────────────────────────────

void MainComponent::retakeRecording()
{
    if (!isRecording) return;
    // R を押した位置へ戻る。MIDI だけの録音は、声の録音の側に位置が無い
    const double from = recordingMgr.getActiveRecordStartPos(midiCaptureActive.load() ? midiCaptureStartPos : playPosition);
    if (appPrefs.retakeKeepsTake) stopRecording(/*takesOnly*/ true);
    else
    {
        recordingMgr.discardRecording();   // 置いたテイクも録音ファイルも残さない。Undo にも積まない
        finalizeMidiRecording(0.0, /*discard*/ true);
        isRecording = false;
        recordingInto.clear();
        toolbar.setRecording(false);
    }
    haltPlayback();
    seekTo(from);
    refreshViews();
    startRecording();   // 止まった所からなので、カウントインとプリロールもまた付く
}

// ── 遡及録音の確定 (Cmd+Shift+R) ────────────────────────────────────

void MainComponent::commitRetrospective()
{
    auto* track = recordingMgr.getRetrospectiveTrack();
    if (isRecording || !trackStillExists(track)) return;   // 録音中は、録音が同じファイルを使っている
    auto* lane = track->getLane(0);
    if (lane == nullptr) return;
    auto before = ClipState::allOf(lane);
    if (!recordingMgr.stopRetrospective(true, audioEngine.getCurrentPositionSeconds())) return;
    undoManager.beginNewTransaction();
    pushLaneUndo(lane, std::move(before));
    timelineView.clearSelectionsAfterExternalEdit();
}

// ── MIDI キーボードの録音 ───────────────────────────────────────────
// 弾いた音は MIDI のスレッド (MidiKeyboardCallback) が capturedMidi に積む。ここでは始めと終わりだけ

bool MainComponent::beginMidiCapture(double recStart)
{
    midiCaptureTracks.clear();
    if (midiKeyboardInput == nullptr) return false;
    // 置く先は、始めた時に R が点いていたトラック (録音中に R を変えても変わらない。声の録音と同じ)
    for (auto* t : armedTracks())
        if (t->isMidiTrack() && !t->isClickTrack()) midiCaptureTracks.push_back(t);
    if (midiCaptureTracks.empty()) return false;

    {
        const juce::ScopedLock sl(midiCaptureLock);
        capturedMidi.clear();
    }
    midiCaptureStartPos = recStart;
    midiCaptureActive.store(true);
    updateLiveMidiTarget();   // 録るトラックの音で、すぐ鳴るようにする
    return true;
}

// クリップを置いたら true (Undo の 1 回分を始めてある。一緒に録った声もそこへ入れる)
bool MainComponent::finalizeMidiRecording(double stopPos, bool discard)
{
    timelineView.setMidiRecordingIndicator(false, 0.0);
    if (!midiCaptureActive.exchange(false)) return false;
    std::vector<juce::MidiMessage> events;
    {
        const juce::ScopedLock sl(midiCaptureLock);
        events.swap(capturedMidi);
    }
    const auto targets = std::exchange(midiCaptureTracks, {});
    if (discard || events.empty()) return false;
    MidiRecorder::closeNotesAtLoopWrap(events, loopActive ? loopStartSecs : 0.0, loopActive ? loopEndSecs : 0.0, stopPos);

    bool placed = false;
    for (auto* t : targets)
        if (trackStillExists(t) && t->isMidiTrack())
            placed = timelineView.placeRecordedMidiClip(t, events, stopPos, /*newTransaction*/ !placed) || placed;
    return placed;
}

// ── 入力モニターとクリックを、今のトラックの設定に合わせる ───────────

void MainComponent::syncInputMonitorStateToEngine()
{
    Track* main = nullptr;   // 返しの INS・左右・音量を決めるトラック (入力モニター中の先頭)
    float  reverb = 0.0f;    // いちばん大きい Rev
    bool   armed  = false;
    for (auto* t : trackManager.getTracks())
    {
        if (t->isRecArmed() && !t->isMidiTrack()) armed = true;   // MIDI の録音は、声の入力を使わない
        // 声の入力が無いトラックは、I が点いたままでも鳴らさない (マイクの音が VST の音源へ流れ込むのを防ぐ)
        if (!t->isInputMonitor() || t->isMidiTrack() || t->isClickTrack() || t->isFolderTrack() || t->isAppCaptureTrack()) continue;
        if (main == nullptr) main = t;
        reverb = juce::jmax(reverb, t->getReverbSend());
    }
    audioEngine.setInputMonitoringActive(main != nullptr);
    audioEngine.setAnyTrackRecArmed(armed);
    audioEngine.setMonitorReverbSend(Track::reverbSendGain(reverb));   // 再生と同じ効き方にする
    auto* chain = main != nullptr && appPrefs.monitorThroughInserts ? &main->getPluginChain() : nullptr;
    if (main != nullptr) audioEngine.setMonitorChain(chain, main->getInputChannel(), main->isStereo(), main->getPan(), main->getVolume());
    else                 audioEngine.setMonitorChain(nullptr, 0, false, 0.0f, 0.0f);
}

// CLICK トラックが無い時は触らない (ツールバーの CLICK ボタンだけで鳴らせる)
void MainComponent::syncClickTrackToEngine()
{
    auto* t = trackManager.getClickTrack();
    if (t == nullptr) return;
    const float volume = juce::Decibels::decibelsToGain(t->getVolume()) * 0.5f;
    audioEngine.setMetronomeVolume(volume);
    audioEngine.setMetronomePan(t->getPan());
    audioEngine.setMetronomeEnabled(!t->isMuted());
    audioEngine.setMetronomeSound(t->getClickSound());
    audioEngine.setMetronomeAccent(t->isClickAccent());
    audioEngine.setMetronomeRateMul(t->getClickRate() == 1 ? 0.5f : t->getClickRate() == 2 ? 2.0f : 1.0f);
    toolbar.setMetronomeActive(!t->isMuted());
    if (metronomeDlgPull) metronomeDlgPull(volume, t->getPan(), t->getClickSound(), t->isClickAccent());   // 開いている設定画面
}

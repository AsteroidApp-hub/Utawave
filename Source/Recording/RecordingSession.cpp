// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RecordingSession.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/Transport.h"
#include "../Edit/EditActions.h"
#include "../Localisation.h"
#include "../MIDI/MidiKeyboard.h"
#include "../MIDI/MidiRecorder.h"
#include "../Project/AppPreferences.h"
#include "../UI/Notice.h"

RecordingSession::RecordingSession(AudioEngine& e, TrackManager& t, RecordingManager& r, MidiKeyboard& k, Transport& tr,
                                   const AppSettings& s, const AppPreferences& p, juce::UndoManager& u)
    : engine(e), tracks(t), recorder(r), keyboard(k), transport(tr), settings(s), prefs(p), undo(u) {}

// ── 録音の前の確認 ──────────────────────────────────────────────────

std::vector<Track*> RecordingSession::armedTracks() const
{
    auto armed = tracks.getTracks();
    armed.erase(std::remove_if(armed.begin(), armed.end(), [](const Track* t) { return ! t->isRecArmed(); }), armed.end());
    return armed;
}

// 録音に使える「空のオーディオトラック」。選んでいるトラックを優先する。オケなどクリップのあるトラックは選ばない
Track* RecordingSession::findEmptyTrack() const
{
    const auto usable = [](const Track* t)
    {
        if (t == nullptr || ! t->isAudioTrack()) return false;
        for (int li = 0; li < t->getLaneCount(); ++li)
            if (! t->getLane(li)->clips.empty()) return false;
        return true;
    };
    if (auto* selected = getSelectedTrack(); usable(selected)) return selected;
    const auto all = tracks.getTracks();
    const auto it = std::find_if(all.begin(), all.end(), usable);
    return it != all.end() ? *it : nullptr;
}

// R が点いたトラックが無いまま録音しようとした時。空のトラックがあればそこへ録るか聞く。
// 無ければ、トラックの追加をうながすだけにする (勝手に足して録り始めない)
void RecordingSession::offerToArm()
{
    auto* t = findEmptyTrack();
    if (t == nullptr)
    {
        Notice::info(tr(u8"録音の準備"), tr(u8"録音できる空のトラックがありません。\n新規トラックを追加してください。"));
        return;
    }
    Notice::ask(tr(u8"録音の準備"), tr(u8"このトラックを録音状態にして録音を開始しますか？") + "\n\n" + t->getName(), tr(u8"録音する"),
        [safe = juce::WeakReference<RecordingSession>(this), t]
        {
            if (safe == nullptr || ! safe->exists(t)) return;
            t->setRecArmed(true);
            safe->onArmedByUs();
            safe->start();
        });
}

// 録音するトラックの入力が、今の機器に無い時に知らせて true (機器を替えた後など。黙って別の入力を録らないように)
bool RecordingSession::warnAboutMissingInputs(const std::vector<Track*>& armed) const
{
    juce::StringArray missing;
    for (auto* t : armed)
        if (! t->isMidiTrack() && ! t->isFolderTrack() && ! t->isAppCaptureTrack() && t->getInputChannel() >= engine.getNumInputChannels())
            missing.add(t->getName());
    if (missing.isEmpty()) return false;
    Notice::warn(tr(u8"録音を開始できません"),
                 tr(u8"次のトラックの入力が、今のオーディオ機器にありません。\nトラックの入力 (In:) を選び直してください。\n\n") + missing.joinIntoString("\n"));
    return true;
}

// ── 開始 ────────────────────────────────────────────────────────────

void RecordingSession::toggle()
{
    if (transport.isRecording()) stop();
    else                         start();
}

// カウントインとプリロールの分だけ手前。再生したまま録り始める時は、その場から
double RecordingSession::leadInStart(double recordFrom) const
{
    double lead = juce::jmax(0.0, settings.preRollSecs);
    if (settings.countInBars > 0) lead += lengthOfBarsBefore(recordFrom, settings.countInBars);
    return juce::jmax(0.0, recordFrom - lead);
}

void RecordingSession::start()
{
    if (transport.isRecording()) return;
    const auto armed = armedTracks();
    if (armed.empty()) { offerToArm(); return; }
    if (warnAboutMissingInputs(armed)) return;

    const auto&  loop       = transport.getLoop();
    const bool   fromStop   = ! transport.isPlaying();
    const double recordFrom = engine.getCurrentPositionSeconds();
    const double playFrom   = fromStop ? leadInStart(recordFrom) : recordFrom;
    // ループの中 (または手前) から録り始めたら、1 周ごとに 1 テイクを録る
    const bool   inLoop     = loop.active && loop.end > loop.start + 0.05 && recordFrom < loop.end + 0.001;
    // 遡及録音は、ループでなければそのまま同じファイルに録り続ける (RecordingManager)
    if (inLoop && recorder.hasRetrospective()) recorder.stopRetrospective(false, recordFrom);

    if (fromStop) transport.startFrom(playFrom, /*returnTo*/ recordFrom);   // 止めた時に戻るのは、カウントインの頭ではなく R を押した所
    transport.resetLoopCount();

    const bool audio = recorder.startRecording(recordFrom, playFrom, inLoop, loop.start, loop.end);
    const bool midi  = startMidi();
    transport.setRecording(audio || midi);
    looping     = audio && inLoop;
    startedFrom = recordFrom;
    into.clear();   // MIDI は停止した時にクリップを置く所で Undo に積む
    if (transport.isRecording())
        for (auto* t : armed)
            if (! t->isMidiTrack()) into.push_back(t);
    if (fromStop) transport.roll();   // ファイルの用意が済んでから動かす (先に動かすと、用意が済むまでの音が録れない)

    onStarted(playFrom, midi, fromStop);
    warnAboutFiles(audio);
}

// 録音ファイルを作れなかったトラックと、ディスクの残りの少なさを知らせる (録れている分は止めない)
void RecordingSession::warnAboutFiles(bool recordingAudio) const
{
    if (const auto& failed = recorder.getLastStartFailures(); ! failed.isEmpty())
        Notice::warn(tr(u8"録音を開始できないトラックがあります"),
                     tr(u8"以下のトラックの録音ファイルを作成できませんでした。\nディスクの空き容量と書き込み権限を確認してください。\n\n") + failed.joinIntoString("\n"));
    if (! recordingAudio) return;
    if (const auto left = recorder.getRecordingsFolder().getBytesFreeOnVolume(); left > 0 && left < (juce::int64) 500 * 1024 * 1024)
        onStatus(tr(u8"ディスクの空き容量が少なくなっています"), 8000);
}

// ── 録音中の見張り ──────────────────────────────────────────────────

bool RecordingSession::followLoop() { return transport.isRecording() && recorder.followLoop(); }

void RecordingSession::watchDevice()
{
    using Problem = RecordingManager::WriteProblem;
    if (transport.isRecording())
    {
        const auto problem = recorder.getWriteProblem();
        if (problem == Problem::diskError) { transport.stop(); return; }   // 続けても録れない。案内は stop が出す
        if (problem == Problem::samplesDropped) onStatus(tr(u8"録音データの書き込みが間に合っていません"), 3000);
    }

    DeviceWatchdog::Input in;
    in.active        = transport.isRunning();
    in.recording     = transport.isRecording();
    in.settingsOpen  = isChoosingDevice();
    in.callbackCount = engine.getCallbackCount();
    if (auto* device = in.active ? engine.getDeviceManager().getCurrentAudioDevice() : nullptr)
    {
        in.hasDevice = true;
        in.deviceId  = device->getTypeName() + "/" + device->getName() + "/" + juce::String(device->getCurrentSampleRate());
    }
    const auto event = watchdog.tick(in);
    if (event == DeviceWatchdog::Event::none) return;

    transport.stop();
    Notice::warn(tr(u8"オーディオ機器が停止しました"), event == DeviceWatchdog::Event::changed
        ? tr(u8"録音中にオーディオ機器が切り替わったため、録音を停止しました。\nここまでの録音は残しています。")
        : tr(u8"オーディオ機器からの応答がなくなったため、停止しました。\n機器の接続とオーディオ設定を確認してください。"));
}

void RecordingSession::warnAboutResult(bool recordedAudio) const
{
    using Problem = RecordingManager::WriteProblem;
    if (const auto problem = recorder.getWriteProblem(); problem != Problem::none)
        Notice::warn(tr(u8"録音データに問題があります"), problem == Problem::diskError
            ? tr(u8"録音データをディスクに書き込めませんでした。\nディスクの空き容量と接続を確認してください。\n\n書き込めたところまでは残しています。")
            : tr(u8"ディスクへの書き込みが間に合わず、録音の一部が欠けた可能性があります。\n録音した音を確認してください。"));

    // 1 秒以上録ってずっと無音なら、マイクの使用許可が無いか、入力の選び違い
    if (recordedAudio && engine.getRecordingFeed().getSampleCount() > (juce::int64) engine.getSampleRate() && engine.getRecordingFeed().getPeak() < 1.0e-4f)
        onStatus(tr(u8"録音した音が無音でした。マイクの使用許可と、トラックの入力 (In:) を確認してください"), 12000);
}

// ── 停止 ────────────────────────────────────────────────────────────

void RecordingSession::stop(bool takesOnly)
{
    beforePlacingClips();
    if (! transport.isRecording()) return;

    const double stoppedAt     = engine.getCurrentPositionSeconds();
    const bool   recordedAudio = recorder.isRecording();
    const auto   before        = lanesBeforePlacing();
    recorder.stopRecording(stoppedAt, takesOnly);
    warnAboutResult(recordedAudio);
    // MIDI にはテイクが無いので、「テイクだけ残す」時は捨てる (置いても、続けて録り直した分で消える)
    const bool placedMidi = finishMidi(stoppedAt, /*discard*/ takesOnly);

    transport.setRecording(false);
    onStopped();
    pushUndo(before, placedMidi);
}

// 置く直前の、録音したトラックの全レーン。ループで既に置いたテイクは除く。
// 録り始めた時の状態を使わないのは、録音中にした編集がそれぞれ履歴に積まれているため (戻すと同じクリップが二重になる)
std::vector<RecordingSession::LaneBefore> RecordingSession::lanesBeforePlacing() const
{
    const auto placed = recorder.getRealtimeClips();
    std::vector<LaneBefore> lanes;
    for (auto* t : into)
    {
        if (! exists(t)) continue;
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
void RecordingSession::pushUndo(const std::vector<LaneBefore>& before, bool joinMidi)
{
    std::vector<LaneBefore> main;
    std::vector<std::vector<LaneBefore>> takes;   // [何番目のテイクか][トラック]
    for (auto* t : std::exchange(into, {}))
    {
        if (! exists(t)) continue;
        size_t take = 0;
        for (int li = 0; li < t->getLaneCount(); ++li)
        {
            const auto was = std::find_if(before.begin(), before.end(), [&](const LaneBefore& b) { return b.track == t && b.lane == li; });
            LaneBefore change { t, li, was != before.end() ? was->clips : std::vector<ClipState>() };
            const auto now = ClipState::allOf(t->getLane(li));
            if (std::equal(now.begin(), now.end(), change.clips.begin(), change.clips.end(), [](auto& a, auto& b) { return ! a.differsFrom(b); }))
                continue;
            if (li == 0) { main.push_back(std::move(change)); continue; }
            if (takes.size() <= take) takes.emplace_back();
            takes[take++].push_back(std::move(change));
        }
    }

    const auto push = [this](std::vector<LaneBefore>& changes)
    {
        for (auto& c : changes) pushLane(c.track->getLane(c.lane), std::move(c.clips));
    };
    if (! joinMidi) undo.beginNewTransaction();   // 一緒に弾いた MIDI は、同じ 1 回で戻す
    push(main);
    for (auto& take : takes)
    {
        if (looping) undo.beginNewTransaction();
        push(take);
    }
}

// レーンの今の中身を「変えた後」として Undo に積む
void RecordingSession::pushLane(Lane* lane, std::vector<ClipState> before)
{
    undo.perform(new EditActions::LaneSnapshotAction(
        lane, std::move(before), ClipState::allOf(lane), tracks.getFormatManager(), tracks.getThumbnailCache(), onClipsReplaced,
        [this](std::vector<std::unique_ptr<AudioClip>>&& clips) { engine.deferClipDestruction(std::move(clips)); }));
}

// ── 録り直し ────────────────────────────────────────────────────────

void RecordingSession::retake()
{
    if (! transport.isRecording()) return;
    const double from = recorder.getActiveRecordStartPos(startedFrom);   // ループの頭から録れていれば、そこ
    if (prefs.retakeKeepsTake) stop(/*takesOnly*/ true);
    else
    {
        recorder.discardRecording();   // 置いたテイクも録音ファイルも残さない。Undo にも積まない
        finishMidi(0.0, /*discard*/ true);
        transport.setRecording(false);
        into.clear();
    }
    transport.halt();
    transport.seek(from);
    onDiscarded();
    start();   // 止まった所からなので、カウントインとプリロールもまた付く
}

// ── 遡及録音 ────────────────────────────────────────────────────────

bool RecordingSession::commitRetrospective()
{
    auto* track = recorder.getRetrospectiveTrack();
    if (transport.isRecording() || ! exists(track)) return false;   // 録音中は、録音が同じファイルを使っている
    auto* lane = track->getLane(0);
    if (lane == nullptr) return false;
    auto before = ClipState::allOf(lane);
    if (! recorder.stopRetrospective(true, engine.getCurrentPositionSeconds())) return false;
    undo.beginNewTransaction();
    pushLane(lane, std::move(before));
    return true;
}

void RecordingSession::playbackStarted(double from)
{
    if (settings.retrospectiveEnabled && ! transport.isRecording() && ! recorder.hasRetrospective())
        recorder.startRetrospectiveOnArmedTrack(from);
}

void RecordingSession::playbackStopping()
{
    if (transport.isRecording()) stop();
    if (recorder.hasRetrospective()) recorder.stopRetrospective(false, engine.getCurrentPositionSeconds());   // 採用されなかったので捨てる
}

// ファイルは「始めた位置から途切れず再生した音」として置くので、位置が飛んだら録り直す
void RecordingSession::playheadJumped(double to)
{
    if (transport.isRecording() || ! recorder.hasRetrospective()) return;
    recorder.stopRetrospective(false, to);
    if (transport.isPlaying() && settings.retrospectiveEnabled) recorder.startRetrospectiveOnArmedTrack(to);
}

// ── MIDI キーボードの録音 ───────────────────────────────────────────

Track* RecordingSession::getMidiTarget() const
{
    if (keyboard.isRecording())
        for (auto* t : midiInto)
            if (exists(t)) return t;
    return nullptr;
}

bool RecordingSession::startMidi()
{
    midiInto.clear();
    if (! keyboard.isConnected()) return false;
    for (auto* t : armedTracks())
        if (t->isMidiTrack() && ! t->isClickTrack()) midiInto.push_back(t);
    if (midiInto.empty()) return false;
    keyboard.startRecording();
    return true;
}

// クリップを置いたら true (Undo の 1 回分を始めてある。一緒に録った声もそこへ入れる)
bool RecordingSession::finishMidi(double stopPos, bool discard)
{
    if (! keyboard.isRecording()) return false;
    auto played = keyboard.stopRecording();
    const auto targets = std::exchange(midiInto, {});
    if (discard || played.empty()) return false;
    const auto& loop = transport.getLoop();
    MidiRecorder::closeNotesAtLoopWrap(played, loop.active ? loop.start : 0.0, loop.active ? loop.end : 0.0, stopPos);

    bool placed = false;
    for (auto* t : targets)
        if (exists(t) && t->isMidiTrack()) placed = placeMidi(*t, played, stopPos, /*newTransaction*/ ! placed) || placed;
    return placed;
}

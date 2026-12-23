// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "RecordingManager.h"
#include "CheckedAudioWriter.h"
#include "../Audio/AudioEngine.h"
#include "../RacePoint.h"
#include <set>
#include <utility>

RecordingManager::RecordingManager(AudioEngine& eng, TrackManager& tracks,
                                   juce::AudioFormatManager& fmt)
    : audioEngine(eng), trackManager(tracks), formatManager(fmt)
{
    backgroundThread.startThread();
    getRecordingsFolder().createDirectory();
}

RecordingManager::~RecordingManager()
{
    stopRecording(0.0);
    stopRetrospective(false, 0.0);
    backgroundThread.stopThread(2000);
}

RecordingManager::WriteProblem RecordingManager::getWriteProblem() const
{
    if (recWriteFailed->load() || (sessionUsesRetro && retroWriteFailed->load()))
        return WriteProblem::diskError;
    if (audioEngine.getRecordingDroppedBlocks() != recDroppedBase
        || (sessionUsesRetro && audioEngine.getRetroDroppedBlocks() != retroDroppedBase))
        return WriteProblem::samplesDropped;
    return WriteProblem::none;
}

juce::File RecordingManager::getRecordingsFolder() const
{
    if (getAudioFolder) return getAudioFolder();
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
               .getChildFile("Utawave").getChildFile("Recordings");
}

juce::File RecordingManager::createRecordingFile(const juce::String& trackName) const
{
    auto folder = getRecordingsFolder();
    folder.createDirectory();
    auto ts   = juce::Time::getCurrentTime();
    auto name = juce::File::createLegalFileName(   // 長いトラック名は切る (Windows のパスの長さ制限)
        trackName.substring(0, 60) + "_" + ts.formatted("%Y%m%d_%H%M%S") + ".wav");
    // タイムスタンプは秒精度なので、同じ秒内に録音を始め直す (Q リテイクの即時再録音等) と
    // 同一パスになる。既存ファイルは前のテイクが参照している可能性があり、FileOutputStream で
    // 開くと追記されて壊れるため、存在する場合は連番を足して必ず新規ファイルにする
    return folder.getChildFile(name).getNonexistentSibling(false);
}

bool RecordingManager::startRecording(double recStartSec, double playFromSec,
                                       bool loopRecording,
                                       double loopStart, double loopEnd)
{
    if (recording) return false;
    lastStartFailures.clear();
    recWriteFailed = std::make_shared<std::atomic<bool>>(false);
    recDroppedBase = audioEngine.getRecordingDroppedBlocks();
    sessionUsesRetro = false;
    loopRounds = 0;

    // 録音開始時点の補正量を確定 (停止時のクリップ配置で使う)
    activeLatencyComp = audioEngine.getRecordingLatencyCompSecs();

    // 遡及録音アクティブ + そのトラックがアーム中なら、Punch From Retro モードへ。
    // 既存の retro writer をそのまま使い続け、stop 時に 1 つのクリップ（offset付き）として
    // 配置する。他にアーム中のトラックがあれば下の通常ループで R 位置からの writer を作り
    // 同時録音する (旧実装は retroTrack だけで early return しており、再生中のパンチインでは
    // 2 本目以降のアームトラックが無警告で録音されない不具合があった)
    if (retroActive && retroTrack != nullptr && retroTrack->isRecArmed()
        && !loopRecording)
    {
        punchFromRetro = true;
        sessionUsesRetro = true;
        punchInRecStart = recStartSec;
        // R 押下時点からライブ波形オーバーレイを表示開始。lead に補正量を含めることで
        // 確定クリップ (fileOffset に retroLatencyComp が乗る) と同じ位置に描かれ、
        // 確定した瞬間に波形が左へずれて見えない
        retroTrack->startLiveRecording(recStartSec, retroLatencyComp);
        audioEngine.setRetrospectiveLiveBuffer(&retroTrack->getLiveBuffer());
    }

    // カウントイン/プリロール区間も遡及的に録る: 書き込みは再生開始位置 (playFromSec) から
    // 始め、クリップは recStartSec に fileOffset 付きで置く (左端を伸ばすとブレスを復元できる)
    const double writeFrom = juce::jmin(recStartSec, playFromSec);

    // ループ再生中に R を押した時は、ファイルを用意している間に先頭へ折り返すことがある (歌い手が狙うのは
    // ちょうどループの頭なので珍しくない)。書き始める位置を「R の位置」で待つと、次に末尾へ来るまでの
    // 1 周がまるごと録れない。位置では待たず、用意ができ次第書く
    const bool punchInLoop = loopRecording && audioEngine.isCurrentlyPlaying() && playFromSec >= recStartSec;

    const double sampleRate = audioEngine.getSampleRate();
    juce::WavAudioFormat wavFormat;
    const int bits = recordingBitDepth;
    const auto sampleFormat = (bits >= 32)
        ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
        : juce::AudioFormatWriterOptions::SampleFormat::integral;

    std::vector<AudioEngine::RecordingTarget> targets;
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
    {
        auto* track = trackManager.getTrack(i);
        if (!track->isRecArmed()) continue;
        // MIDI トラックの録音は音声 writer でなく MIDI キャプチャ
        // (MainComponent::beginMidiCapture) が担当する
        if (track->isMidiTrack()) continue;
        if (punchFromRetro && track == retroTrack) continue;   // retro writer が担当

        auto file   = createRecordingFile(track->getName());
        auto stream = std::make_unique<juce::FileOutputStream>(file);
        if (!stream->openedOk())
        {
            // ディスク満杯/権限などで開けない → 黙ってスキップせず呼び出し側へ報告
            stream.reset();
            file.deleteFile();
            lastStartFailures.add(track->getName());
            continue;
        }

        const int numCh = track->isStereo() ? 2 : 1;
        auto opts = juce::AudioFormatWriterOptions{}
                        .withSampleRate(sampleRate)
                        .withNumChannels((juce::uint32) numCh)
                        .withBitsPerSample(bits)
                        .withSampleFormat(sampleFormat);
        std::unique_ptr<juce::OutputStream> outStream = std::move(stream);
        auto writer = wavFormat.createWriterFor(outStream, opts);
        if (writer == nullptr)
        {
            outStream.reset();
            file.deleteFile();
            lastStartFailures.add(track->getName());
            continue;
        }

        // オーバーレイ表示は R 押下位置から。カウントイン/プリロールの先行録音分 +
        // レイテンシ補正量をリード (非表示) としてバッファ先頭から読み飛ばす。
        // 確定クリップの fileOffset (= preRecDur + comp) と同じスキップ量なので、
        // 録音中の表示と確定後の波形位置が一致する (確定時の左ズレ見えを防ぐ)
        track->startLiveRecording(recStartSec,
                                  recStartSec - writeFrom + activeLatencyComp);

        auto tw = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
            new CheckedAudioWriter(std::move(writer), recWriteFailed), backgroundThread, kWriteFifoSamples);
        // ループ録音時はラップ毎にクリップを作成・読み出すため定期 flush を有効化
        if (loopRecording)
            tw->setFlushInterval((int)(sampleRate * 0.1));  // 100ms 毎にディスクへ反映

        targets.push_back({ tw.get(), &track->getLiveBuffer(), track->getInputChannel(), track->isStereo() });

        ActiveRecording ar;
        ar.track         = track;
        ar.file          = file;
        ar.startPosition = recStartSec;
        ar.fileStartPos  = writeFrom;
        ar.writer        = std::move(tw);
        ar.loopRec       = loopRecording;
        ar.punchIn       = punchInLoop;
        ar.loopStart     = loopStart;
        ar.loopEnd       = loopEnd;
        // テイクのレーンは配置時に findFreeTakeLaneIndex で決める (通常録音の
        // backupToTakeLane と同じく、空いている既存テイクレーンを再利用してから新規作成)
        ar.takesAddedRealtime = 0;
        activeRecordings.push_back(std::move(ar));
        // 全 Rec アーム済みトラックを順に登録 (break なし)
    }

    // パンチイン録音開始時刻 (ミュート位置) と書き込み開始位置を AudioEngine に通知
    UTAWAVE_RACE_POINT("record.ready");
    if (!activeRecordings.empty() || punchFromRetro)
        audioEngine.setRecordingActive(true, punchInLoop ? juce::jmin(recStartSec, loopStart) : recStartSec,
                                             punchInLoop ? juce::jmin(writeFrom, loopStart)   : writeFrom);
    // 全トラックのファイルを用意し終えてから、まとめて書き始める (同じブロックから始まる)
    UTAWAVE_RACE_POINT("record.targets");
    if (! targets.empty())
        audioEngine.setRecordingTargets(std::move(targets));

    recording = punchFromRetro || !activeRecordings.empty();
    return recording;
}

void RecordingManager::stopRecording(double endPositionSeconds, bool takesOnly)
{
    if (!recording) return;
    audioEngine.setRecordingActive(false);

    // 新しい録音に覆われて消えるクリップ。再生中の音声処理がまだ読んでいるので破棄を遅らせる
    RemovedClips removed;

    // 裏で録っていたファイルを使う 1 トラックと、R を押してから録り始めたトラックが混ざることがある
    if (punchFromRetro) finishPunchFromRetro(endPositionSeconds, takesOnly, removed);

    audioEngine.setRecordingTarget(nullptr, nullptr);
    settleLoopStart();
    for (auto& ar : activeRecordings)
    {
        ar.writer.reset(); // フラッシュ・クローズ（ファイルが完全に書き終わる）
        if (ar.loopRec) finishLoopRecording(ar, takesOnly, removed);
        else            finishRecording(ar, endPositionSeconds, takesOnly, removed);
    }

    if (! removed.empty())
        audioEngine.deferClipDestruction(std::move(removed));

    activeRecordings.clear();
    recording = false;
}

// 再生中のパンチイン (Punch From Retro): 裏で録っていたファイルをそのまま使い、R を押した位置から見せる
void RecordingManager::finishPunchFromRetro(double endPos, bool takesOnly, RemovedClips& removed)
{
    audioEngine.setRetrospectiveTarget(nullptr);
    retroWriter.reset();  // フラッシュ・クローズ

    auto* track     = std::exchange(retroTrack, nullptr);
    const auto file = std::exchange(retroFile, juce::File());
    retroActive     = false;
    punchFromRetro  = false;
    if (track == nullptr) return;

    const double fileStart = audioEngine.getRetroFirstWritePosSecs(retroPlayStart);
    placeRecording(*track, file, punchInRecStart, endPos, fileStart, retroLatencyComp, takesOnly, removed);
    track->cancelLiveRecording();  // ライブ波形オーバーレイを消す
}

// 普通の録音
void RecordingManager::finishRecording(ActiveRecording& ar, double endPos, bool takesOnly, RemovedClips& removed)
{
    // 書き込みが R 位置より後から始まった時 (カウントイン無しでファイルの用意が遅れた) は、
    // 左端をファイルの先頭へ寄せる (fileOffset は負にできない)
    const double fileStart = audioEngine.getRecordingFirstWritePosSecs(ar.fileStartPos);
    placeRecording(*ar.track, ar.file, juce::jmax(ar.startPosition, fileStart), endPos, fileStart,
                   activeLatencyComp, takesOnly, removed);
    ar.track->cancelLiveRecording();
}

// start 〜 endPos に歌った 1 回分を、メインのレーンとテイクレーンへ置く。
// fileStart = ファイルの先頭の、タイムライン上の位置。カウントインなどで start より前から録れている分は
// fileOffset に入るので、左端を伸ばすとブレスを復元できる
void RecordingManager::placeRecording(Track& track, const juce::File& file, double start, double endPos, double fileStart,
                                      double latency, bool takesOnly, RemovedClips& removed)
{
    if (! file.existsAsFile() || endPos - start <= kMinTakeSecs) return;   // R を続けて 2 回押した等
    const auto p = compensateLatency(start, endPos - start, juce::jmax(0.0, start - fileStart), latency, start);
    if (p.dur <= kMinClipSecs) return;

    if (! takesOnly)
        track.finishLiveRecording(file, p.start, p.dur, p.fileOffset, &removed);   // テイクレーンにも置かれる
    else if (auto* take = track.backupToTakeLane(file, p.start, p.dur, p.fileOffset))
        take->refreshThumbnail();
}

// メインのレーンへ置き、重なる波形はそこで切って短いクロスフェードでつなぐ
void RecordingManager::placeOnMainLane(Track& track, const juce::File& file, const ClipPlacement& p, RemovedClips& removed)
{
    auto* clip = addClip(track, 0, file, p);
    if (clip == nullptr) return;
    clip->refreshThumbnail();   // 録音直後のファイルはキャッシュが古い/未完なので必ず再読込
    track.trimAndCrossfadeOnLane0(clip, p.start, p.dur, &removed);
}

AudioClip* RecordingManager::addClip(Track& track, int laneIdx, const juce::File& file, const ClipPlacement& p)
{
    auto* lane = track.getLane(laneIdx);
    auto* clip = lane != nullptr ? lane->addClip(file, p.start, p.dur, track.getFormatManager(), track.getThumbnailCache()) : nullptr;
    if (clip != nullptr) clip->setFileOffset(p.fileOffset);
    return clip;
}

// ── ループ録音: 1 つのファイルを周回ごとに区切り、1 周 = 1 テイクとして上から下へ置く ──

// 書き始める前に先頭へ折り返していたら、1 周目の始まりは R の位置ではなく、書き始めた位置になる
void RecordingManager::settleLoopStart()
{
    const double fileStart = audioEngine.getRecordingFirstWritePosSecs(-1.0);
    if (fileStart < 0.0) return;   // まだ書いていない
    for (auto& ar : activeRecordings)
        if (ar.punchIn && fileStart < ar.startPosition)
        {
            ar.startPosition = fileStart;
            ar.track->setRecordingStartPos(fileStart);   // 録音中の波形も、そこから描く
        }
}

// pass 周目 (0 始まり) のテイクを、空いているテイクレーンへ置く。sung = その周で録れた長さ (歌い切った周は省く)
AudioClip* RecordingManager::placeLoopTake(ActiveRecording& ar, int pass, double sung)
{
    const double fileStart = audioEngine.getRecordingFirstWritePosSecs(ar.fileStartPos);
    const auto slice = loopTakeSlice(pass, ar.startPosition, fileStart, ar.loopStart, ar.loopEnd);
    const double dur = juce::jmin(slice.dur, sung);
    if (dur <= kMinTakeSecs) return nullptr;   // 末尾の直前に R を押した時の、一瞬だけの 1 周目
    const auto p = compensateLatency(slice.pos, dur, slice.fileOffset, activeLatencyComp, slice.pos);
    if (p.dur <= kMinClipSecs) return nullptr;

    // 前のテイクより下から探すので、必ず下へ積まれる (停止後の Undo は上から下 = 古い順を前提にしている)
    const int laneIdx = ar.track->findFreeTakeLaneIndex(p.start, p.start + p.dur, ar.lastTakeLaneIdx + 1);
    auto* clip = addClip(*ar.track, laneIdx, ar.file, p);
    if (clip != nullptr) ar.lastTakeLaneIdx = laneIdx;
    return clip;
}

void RecordingManager::finishLoopRecording(ActiveRecording& ar, bool takesOnly, RemovedClips& removed)
{
    ar.track->cancelLiveRecording();

    // 録音中に置いたテイクは、ファイルがまだ伸びている途中だったので波形を読み直す (録音中に消されたものは除く)
    std::set<const AudioClip*> present;
    for (int li = 0; li < ar.track->getLaneCount(); ++li)
        for (auto& c : ar.track->getLane(li)->clips) present.insert(c.get());
    AudioClip* last = nullptr;   // いちばん新しいテイク
    for (auto* clip : ar.realtimeClips)
        if (present.count(clip) > 0) { clip->refreshThumbnail(); last = clip; }

    const double loopDur = ar.loopEnd - ar.loopStart;
    if (loopDur < kMinTakeSecs || !ar.file.existsAsFile()) return;

    // 録れた長さは書き込んだサンプル数で数える (再生位置はループで戻り、時計は OS の補正やスリープでずれる)
    const double rate      = audioEngine.getSampleRate() > 0.0 ? audioEngine.getSampleRate() : 48000.0;
    const double written   = (double) audioEngine.getRecordedSampleCount() / rate;
    const double fileStart = audioEngine.getRecordingFirstWritePosSecs(ar.fileStartPos);
    const double sung      = written - juce::jmax(0.0, ar.startPosition - fileStart);   // カウントインの分を除く
    const double firstPass = loopTakeSlice(0, ar.startPosition, fileStart, ar.loopStart, ar.loopEnd).dur;

    // まだ置いていない周回 (最後の途中の周回と、画面側が気づく前に止められた周回)
    if (written >= kMinTakeSecs)
        for (int pass = ar.takesAddedRealtime; ; ++pass)
        {
            const double left = pass == 0 ? sung : sung - firstPass - (pass - 1) * loopDur;
            if (pass > 0 && left < kMinTakeSecs) break;
            if (auto* clip = placeLoopTake(ar, pass, left))
            {
                clip->refreshThumbnail();
                last = clip;
            }
        }

    // 最後のテイクはメインのレーンにも置く (止めてすぐ聴けるように・要望 2026-07)。別のテイクは Shift+↑ で採用できる
    if (! takesOnly && last != nullptr && last->getDuration() > kMinClipSecs)
        placeOnMainLane(*ar.track, ar.file, { last->getStartPosition(), last->getDuration(), last->getFileOffset() }, removed);
}

void RecordingManager::discardRecording()
{
    if (!recording) return;

    audioEngine.setRecordingActive(false);

    // Punch From Retro: retro キャプチャごと破棄 (retro ファイルは R 押下前の
    // 遡及区間も含むが、リテイクでは丸ごと録り直すので残さない)
    if (punchFromRetro)
    {
        audioEngine.setRetrospectiveTarget(nullptr);
        retroWriter.reset();
        if (retroTrack) retroTrack->cancelLiveRecording();
        if (retroFile.existsAsFile()) retroFile.deleteFile();
        retroTrack     = nullptr;
        retroFile      = juce::File();
        retroActive    = false;
        punchFromRetro = false;
    }

    // teardown バリア (audio が旧 config を手放すまで待つ) を通してから writer を破棄する
    audioEngine.setRecordingTarget(nullptr, nullptr);

    std::vector<std::unique_ptr<AudioClip>> discarded;
    for (auto& ar : activeRecordings)
    {
        ar.writer.reset();   // フラッシュ・クローズ
        if (!ar.track) continue;

        ar.track->cancelLiveRecording();

        // ループ録音でリアルタイム配置済みのテイクをレーンから所有権ごと外す
        for (auto* clip : ar.realtimeClips)
        {
            if (!clip) continue;
            bool found = false;
            for (int li = 0; li < ar.track->getLaneCount() && !found; ++li)
            {
                auto* lane = ar.track->getLane(li);
                if (!lane) continue;
                for (auto it = lane->clips.begin(); it != lane->clips.end(); ++it)
                    if (it->get() == clip)
                    {
                        discarded.push_back(std::move(*it));
                        lane->clips.erase(it);
                        found = true;
                        break;
                    }
            }
        }

        // 録音ファイルは残さない (best-effort: サムネイルが開いたままの環境では
        // 削除に失敗し得るが、クリップ参照は無いので孤児 WAV が残るだけで無害)
        if (ar.file.existsAsFile()) ar.file.deleteFile();
    }

    // 再生スナップショットが生参照している可能性があるため即破棄せず遅延破棄へ
    if (!discarded.empty())
        audioEngine.deferClipDestruction(std::move(discarded));

    activeRecordings.clear();
    recording = false;
}

void RecordingManager::onLoopWrap()
{
    if (!recording) return;
    for (auto& ar : activeRecordings)
    {
        if (!ar.loopRec || !ar.writer || !ar.track) continue;
        if (ar.loopEnd - ar.loopStart < kMinTakeSecs) continue;

        if (auto* clip = placeLoopTake(ar, ar.takesAddedRealtime))
            ar.realtimeClips.push_back(clip);
        ++ar.takesAddedRealtime;

        // 2 周目以降のライブ波形オーバーレイ (録音バー) はループ頭から表示する。
        // liveBuffer は AudioEngine がラップ時に reset 済みなので、表示開始位置だけ進める。
        // カウントインのリードは 1 周目だけのものなので落とすが、レイテンシ補正分は残す
        // (ラップ直後のバッファ先頭 comp 秒は前の周回の歌い終わりで、確定テイクの
        //  fileOffset にも comp が乗るため、隠すのが確定後の波形と一致する表示)
        ar.track->setRecordingStartPos(ar.loopStart);
        ar.track->setLiveBufferLeadSecs(activeLatencyComp);
    }
}

bool RecordingManager::followLoop()
{
    settleLoopStart();
    const int before = loopRounds;
    for (const int now = audioEngine.getRecordedLoopWraps(); loopRounds < now; ++loopRounds) onLoopWrap();
    return loopRounds != before;
}

bool RecordingManager::startRetrospectiveOnArmedTrack(double playStartSec)
{
    for (int i = 0; i < trackManager.getTrackCount(); ++i)
    {
        auto* t = trackManager.getTrack(i);
        if (t != nullptr && t->isRecArmed() && ! t->isMidiTrack() && ! t->isClickTrack()
            && ! t->isFolderTrack() && ! t->isAppCaptureTrack())
            return startRetrospective(t, playStartSec);
    }
    return false;
}

bool RecordingManager::startRetrospective(Track* targetTrack, double playStartSec)
{
    if (retroActive) return false;
    if (!targetTrack || targetTrack->isMidiTrack()) return false;

    const double sampleRate = audioEngine.getSampleRate();
    juce::WavAudioFormat wavFormat;
    const int bits = recordingBitDepth;
    const auto sampleFormat = (bits >= 32)
        ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
        : juce::AudioFormatWriterOptions::SampleFormat::integral;

    auto file   = createRecordingFile(targetTrack->getName() + "_retro");
    auto stream = std::make_unique<juce::FileOutputStream>(file);
    if (!stream->openedOk()) return false;

    retroWriteFailed = std::make_shared<std::atomic<bool>>(false);
    retroDroppedBase = audioEngine.getRetroDroppedBlocks();
    const int numCh = targetTrack->isStereo() ? 2 : 1;
    auto opts = juce::AudioFormatWriterOptions{}
                    .withSampleRate(sampleRate)
                    .withNumChannels((juce::uint32) numCh)
                    .withBitsPerSample(bits)
                    .withSampleFormat(sampleFormat);
    std::unique_ptr<juce::OutputStream> outStream = std::move(stream);
    auto writer = wavFormat.createWriterFor(outStream, opts);
    if (writer == nullptr)
    {
        outStream.reset();
        file.deleteFile();
        return false;
    }

    auto tw = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
        new CheckedAudioWriter(std::move(writer), retroWriteFailed), backgroundThread, kWriteFifoSamples);

    // R 押下までは波形を表示しない（liveBuffer 無し）。書き出しのみ裏で行う。
    audioEngine.setRetrospectiveTarget(tw.get(),
                                       /*liveBuf*/ nullptr,
                                       targetTrack->getInputChannel(),
                                       targetTrack->isStereo());

    retroTrack       = targetTrack;
    retroFile        = file;
    retroPlayStart   = playStartSec;
    retroStereo      = targetTrack->isStereo();
    retroLatencyComp = audioEngine.getRecordingLatencyCompSecs();
    retroWriter      = std::move(tw);
    retroActive      = true;
    return true;
}

bool RecordingManager::stopRetrospective(bool commit, double playEndSec)
{
    if (!retroActive || (recording && punchFromRetro)) return false;
    bool placed = false;

    audioEngine.setRetrospectiveTarget(nullptr);
    retroWriter.reset();  // フラッシュ・クローズ

    // ライブ波形オーバーレイをクリア
    if (retroTrack) retroTrack->cancelLiveRecording();

    if (commit && retroTrack && retroFile.existsAsFile())
    {
        // ファイル先頭 = 実書き込み開始位置 (登録遅れ対策・クリップ左端もそこへ置く)
        const double fileStart = audioEngine.getRetroFirstWritePosSecs(retroPlayStart);
        const double dur = playEndSec - fileStart;
        const auto p = compensateLatency(fileStart, dur, 0.0, retroLatencyComp,
                                         fileStart);
        if (dur > kMinTakeSecs && p.dur > kMinClipSecs)
        {
            RemovedClips removed;
            placeOnMainLane(*retroTrack, retroFile, p, removed);
            if (! removed.empty()) audioEngine.deferClipDestruction(std::move(removed));
            placed = true;
        }
    }
    if (! placed && retroFile.existsAsFile()) retroFile.deleteFile();

    retroTrack    = nullptr;
    retroFile     = juce::File();
    retroActive   = false;
    return placed;
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include "RecordingManager.h"
#include "../Audio/DeviceWatchdog.h"
#include "../Tracks/ClipState.h"

class AppPreferences;
class MidiKeyboard;
class Transport;
struct AppSettings;

/** 録音の流れ (声と MIDI キーボード): 始める前の確認 → 録る → 止めて Undo に積む / 録り直す / 裏で録った分を採用する。
    ファイルへの書き込みとクリップの配置は RecordingManager が行う。 */
class RecordingSession
{
public:
    RecordingSession(AudioEngine&, TrackManager&, RecordingManager&, MidiKeyboard&, Transport&,
                     const AppSettings&, const AppPreferences&, juce::UndoManager&);

    // ── 使う側が用意するもの ──
    std::function<Track*()>                            getSelectedTrack;
    std::function<double(double at, int bars)>         lengthOfBarsBefore;   // at の手前の小節の長さ (秒)
    std::function<bool(Track&, const std::vector<juce::MidiMessage>&, double stopPos, bool newTransaction)> placeMidi;   // 置いたら true
    std::function<bool()>                              isChoosingDevice;     // オーディオ設定の画面を開いているか

    // ── 知らせる先 ──
    std::function<void()>                              onArmedByUs;          // R をこちらで点けた
    std::function<void(double from, bool midi, bool rolledFromStop)> onStarted;   // from = 再生を始めた位置
    std::function<void()>                              beforePlacingClips;   // 掴んでいるクリップが消えることがある
    std::function<void()>                              onStopped;            // クリップを置いた後
    std::function<void()>                              onDiscarded;          // 捨てた後
    std::function<void()>                              onClipsReplaced;      // Undo に積んだ時と、元に戻した / やり直した時
    std::function<void(const juce::String& text, int ms)> onStatus;

    // ── 録音 ──
    void toggle();
    void start();                          // 再生中なら、そこから録り始める (パンチイン)
    void stop(bool takesOnly = false);     // takesOnly = テイクだけに残す (録り直す前のテイク)
    void retake();                         // 今のテイクをやめて、R を押した位置から録り直す
    double getStart() const { return startedFrom; }

    // ── 遡及録音 (再生中の声を裏で録っておき、後から採用する) ──
    bool commitRetrospective();            // 採用したら true

    // ── Transport から ──
    void playbackStarted(double from);
    void playbackStopping();
    void playheadJumped(double to);

    // ── 定期処理 (20Hz) ──
    void watchDevice();                    // 機器が止まった / 書き込めなくなった時に止めて知らせる
    bool followLoop();                     // 1 周ごとにテイクを 1 つ置く。置いたら true

    // 弾いた音を録る先 (録り始めた時に決める。途中で R を変えても変わらない)。録っていなければ nullptr
    Track* getMidiTarget() const;

private:
    struct LaneBefore { Track* track; int lane; std::vector<ClipState> clips; };

    bool exists(const Track* t) const { return tracks.indexOf(t) >= 0; }
    std::vector<Track*> armedTracks() const;
    Track* findEmptyTrack() const;
    void   offerToArm();
    bool   warnAboutMissingInputs(const std::vector<Track*>& armed) const;
    double leadInStart(double recordFrom) const;
    void   warnAboutFiles(bool recordingAudio) const;
    void   warnAboutResult(bool recordedAudio) const;
    std::vector<LaneBefore> lanesBeforePlacing() const;
    void   pushUndo(const std::vector<LaneBefore>& before, bool joinMidi);
    void   pushLane(Lane*, std::vector<ClipState> before);
    bool   startMidi();
    bool   finishMidi(double stopPos, bool discard);

    AudioEngine&          engine;
    TrackManager&         tracks;
    RecordingManager&     recorder;
    MidiKeyboard&         keyboard;
    Transport&            transport;
    const AppSettings&    settings;
    const AppPreferences& prefs;
    juce::UndoManager&    undo;

    std::vector<Track*> into, midiInto;    // 録音中のトラック (声 / MIDI)
    bool                looping { false };
    double              startedFrom { 0.0 };
    DeviceWatchdog      watchdog;
    JUCE_DECLARE_WEAK_REFERENCEABLE(RecordingSession)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RecordingSession)
};

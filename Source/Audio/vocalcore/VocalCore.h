#pragma once

// VocalCore: 歌声 (モノフォニック) の音程解析・音符分け・音程編集の合成エンジン。
// JUCE 非依存 (C++17 のみ)。PitchCore と同じく単体で切り出せるようにしておく。
//
//   analyze() : YIN で f0 を求め、有声区間にピッチマーク (1 周期ごとの基準位置) を置き、音符に分ける
//   render()  : 音符ごとの編集 (音程の移動 / まっすぐにする) を TD-PSOLA で合成する。
//               編集の無い有声区間と無声区間は入力をそのままコピーする (ビット同一)

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace vocalcore
{
    struct Frame
    {
        double timeSec    = 0.0;   // フレーム中心
        float  f0Hz       = 0.0f;  // 無声は 0
        float  cents      = 0.0f;  // MIDI ノート番号 × 100 (無声は 0)
        float  periodicity = 1.0f; // CMNDF の値 (小さいほど周期的)
        bool   voiced     = false;
        int    note       = -1;    // 属する音符 (無声は -1)
    };

    struct Note
    {
        int    firstFrame = 0;
        int    lastFrame  = 0;      // 含む
        double startSec   = 0.0;
        double endSec     = 0.0;
        float  centerCents = 0.0f;  // 中心音程 (フレームの中央値)
    };

    struct VoicedRun
    {
        std::int64_t start = 0;     // サンプル位置 (含む)
        std::int64_t end   = 0;     // 含まない
        std::vector<std::int64_t> marks;   // ピッチマーク (昇順)
    };

    struct Analysis
    {
        double sampleRate = 0.0;
        int    hop        = 0;      // フレーム間隔 (サンプル)
        std::int64_t numSamples = 0;
        std::vector<Frame>     frames;
        std::vector<Note>      notes;
        std::vector<VoicedRun> runs;

        // 指定時刻の f0 (Hz・無声は 0)。フレーム間は線形補間
        float f0AtSample(double samplePos) const;
    };

    // 進捗 (0..1)。false を返すと中断
    using ProgressFn = std::function<bool(float)>;

    // mono: 解析する信号 (ステレオは呼び出し側で和を取る)。中断時は frames が空の結果を返す
    Analysis analyze(const float* mono, std::int64_t numSamples, double sampleRate,
                     const ProgressFn& onProgress = {});

    struct NoteEdit
    {
        float shiftCents = 0.0f;   // 音程の移動量 (セント)
        float flatten    = 0.0f;   // 0 = そのまま / 1 = 中心音程へ完全にまっすぐ
        bool isIdentity() const { return shiftCents == 0.0f && flatten == 0.0f; }
    };

    // フレームごとの目標の音程差 (セント・編集の無いフレームは 0)
    std::vector<float> targetDeltaCents(const Analysis& a, const std::vector<NoteEdit>& edits);

    // in/out はチャンネルごとの配列 (numSamples 長)。out は in と同じでもよい (in-place 可)。
    // edits は a.notes と同じ数 (不足分は編集なし扱い)
    void render(const float* const* in, float* const* out, int numChannels, const Analysis& a,
                const std::vector<NoteEdit>& edits);
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <atomic>
#include <JuceHeader.h>
#include <memory>

// クリップゲインのブレークポイント（時間, dB値）
struct GainPoint
{
    double time { 0.0 };  // クリップ開始からの秒数
    float  dB   { 0.0f }; // dB値
};

enum class FadeCurve { Linear, Logarithmic, EqualPower, SCurve };

// タイムストレッチ情報。伸縮したクリップは「元ファイルの一区間を (ratio 倍の尺 + semitones の
// キー変更) で 1 回レンダーしたファイル」を参照する。再ストレッチ / 100% 戻しは常に source から
// 作り直す (劣化を重ねない)。現ファイルの t=0 は source の srcStart 秒目に対応するので、
// source 上の位置 = srcStart + fileOffset / ratio。ratio == 1 のクリップは非ストレッチ
struct ClipStretch
{
    double     ratio     { 1.0 };
    juce::File source;
    double     srcStart  { 0.0 };
    double     semitones { 0.0 };

    bool isActive() const { return std::abs(ratio - 1.0) > 1.0e-6 && source != juce::File(); }
    bool operator==(const ClipStretch& o) const
    {
        return ratio == o.ratio && source == o.source
            && srcStart == o.srcStart && semitones == o.semitones;
    }
    bool operator!=(const ClipStretch& o) const { return !(*this == o); }
};

// ARA (Melodyne 等) をこのクリップに適用しているか。pluginId は KnownPluginList の
// createIdentifierString (空 = 非適用)。bypass 中は Utawave が元ファイルで鳴らす (修正は保持)。
// 分割/コピー/複製の片は引き継ぐ (同じファイルなら同じ修正を共有する)。
struct ClipAra
{
    juce::String pluginId;
    bool         bypass { false };

    bool isActive()   const { return pluginId.isNotEmpty(); }
    bool isRendered() const { return isActive() && ! bypass; }   // プラグインが鳴らすか
    bool operator==(const ClipAra& o) const { return pluginId == o.pluginId && bypass == o.bypass; }
    bool operator!=(const ClipAra& o) const { return !(*this == o); }
};

// ファイル内容 (ファイル名 + サイズ + 更新日時) から算出するサムネイルキャッシュ用ハッシュ。
// 同一パスでも内容が差し替わるとハッシュが変わるので、AudioThumbnailCache がそのファイル
// だけ自動的にミス → 再デコードする (ファイル単位の stale 判定)。逆に「同一内容の確定済み
// ファイル」は常に同じハッシュになるため、それを参照する複数クリップ (録音の lane0 +
// テイク退避など) は同一キャッシュエントリを共有し、必ず同じ波形になる。
// キーは絶対パスでなく「ファイル名」を使う: 音声は全て <projectFolder>/Audio/ 直下で
// ファイル名が一意なので衝突せず、プロジェクトフォルダの移動/リネームでもディスク
// キャッシュ (thumbnails.bin) がヒットし続ける (絶対パスだと全ミス = 毎回フルデコード)。
inline juce::int64 contentHashForFile(const juce::File& f)
{
    return (f.getFileName() + ":" + juce::String(f.getSize()) + ":"
            + juce::String(f.getLastModificationTime().toMilliseconds())).hashCode64();
}

// サムネイルキャッシュ用の InputSource。標準の FileInputSource はパスのみのハッシュなので、
// 同一パスに別内容が書かれても古い波形がヒットしてしまう。内容ハッシュでそれを防ぐ。
struct ContentHashedFileSource : juce::FileInputSource
{
    explicit ContentHashedFileSource(const juce::File& f)
        : juce::FileInputSource(f), theFile(f) {}
    juce::int64 hashCode() const override { return contentHashForFile(theFile); }
    // 通常のファイル以外 (フォルダ等) は開かない。フォルダをストリームとして開くと、拡張子を
    // 見ずに全形式で読もうとして FLAC の読み込みが終わらず固まる (壊れた .uta で file 属性が空 →
    // プロジェクトフォルダを指すクリップで発生)
    juce::InputStream* createInputStream() override
    {
        return theFile.existsAsFile() ? juce::FileInputSource::createInputStream() : nullptr;
    }
    juce::File theFile;
};

// 波形の作成を複数スレッドへ分ける補助キャッシュ (TrackManager が所有)。JUCE の波形キャッシュは
// 1 つにつきスレッド 1 本で 1 ファイルずつ順に作るため、別々のファイルが多いと遅い (13 ステムで
// 約 5 秒)。新しい波形を補助キャッシュへ振り分けて並行に作り、作り終えたら本体のキャッシュにも
// 入れる (保存ファイル thumbnails.bin は本体側にまとまる)。手元に無い波形は本体を探しに行くので、
// 前回保存した波形もそのまま使える。ロックの向きは補助 → 本体のみ (逆は無い)
class ThumbnailShardCache : public juce::AudioThumbnailCache
{
public:
    explicit ThumbnailShardCache(juce::AudioThumbnailCache& mainCache)
        : juce::AudioThumbnailCache(8), main(mainCache)
    {
        // JUCE は低い優先度で起動する。Apple Silicon では低優先度のスレッドが省電力コアへ回され、
        // 並行にしても伸びないため通常の優先度で起動し直す (音声のスレッドはさらに上なので影響しない)
        getTimeSliceThread().stopThread(1000);
        getTimeSliceThread().startThread(juce::Thread::Priority::normal);
    }

protected:
    void saveNewlyFinishedThumbnail(const juce::AudioThumbnailBase& t, juce::int64 hash) override
    {
        main.storeThumb(t, hash);
    }
    bool loadNewThumb(juce::AudioThumbnailBase& t, juce::int64 hash) override
    {
        return main.loadThumb(t, hash);
    }

private:
    juce::AudioThumbnailCache& main;
};

class AudioClip
{
public:
    // 本体のキャッシュに対応する補助キャッシュを登録する (TrackManager の構築/破棄で呼ぶ)。
    // 登録が無いキャッシュ (テストで単独に作ったもの等) は本体のスレッドだけで作る
    static void registerThumbnailShards(juce::AudioThumbnailCache& mainCache,
                                        std::vector<juce::AudioThumbnailCache*> shards);
    static void unregisterThumbnailShards(juce::AudioThumbnailCache& mainCache);

    AudioClip(const juce::File& file, double startPos, double durationSecs,
              juce::AudioFormatManager& fmtMgr, juce::AudioThumbnailCache& cache);

    // クリップの通し番号。録音やテイク採用の Undo/Redo はレーンのクリップを作り直すが、同じクリップと
    // して番号を引き継ぐ (adoptUid)。Undo 履歴はポインタでなくこの番号でクリップを探す
    juce::int64          getUid()           const { return uid; }
    void                 adoptUid(juce::int64 u)  { if (u != 0) uid = u; }

    const juce::File&    getFile()          const { return file; }
    double               getStartPosition() const { return startPosition; }
    double               getDuration()      const { return duration; }
    double               getEndPosition()   const { return startPosition + duration; }
    float                getGain()          const { return gain.load(std::memory_order_relaxed); }
    const juce::String&  getName()          const { return name; }
    juce::Colour         getColour()        const { return colour; }
    juce::AudioThumbnail& getThumbnail()          { return *thumbnail; }

    // 2 クリップが「同一の連続した音声」か (= Alt+Click 分割など)。同一ファイルかつ
    // タイムライン↔ファイル の対応 (fileOffset - startPosition) が一致する場合のみ true。
    // この場合だけクロスフェードを抑止する (重ねるとコーム/二重再生になるため #I2)。
    // テイク (同一ファイルでも別リージョン = 別の対応) は通常のクロスフェードを許可する。
    static bool isSameContinuousAudio(const AudioClip& a, const AudioClip& b)
    {
        if (a.getFile() != b.getFile()) return false;
        const double anchorA = a.getFileOffset() - a.getStartPosition();
        const double anchorB = b.getFileOffset() - b.getStartPosition();
        return std::abs(anchorA - anchorB) < 0.010;  // 10ms 以内なら同一連続音声
    }

    // サンプルレベル描画用: ファイルを開いたままにしてサンプルを直接読み出す
    juce::AudioFormatReader* getOrCreateReader()
    {
        if (!cachedReader && formatManager != nullptr)
        {
            cachedReader.reset(formatManager->createReaderFor(file));
            if (cachedReader) cachedSampleRate = cachedReader->sampleRate;
        }
        return cachedReader.get();
    }
    double getCachedSampleRate() const { return cachedSampleRate; }
    void   closeReader() { cachedReader.reset(); }
    // ファイル末尾が伸びた後にサムネイルを再読込（録音中に作られたクリップ用）。
    // ハッシュは内容ベース (contentHashForFile)。録音中に書かれた古い (短い) ファイルとは
    // サイズ/更新日時が違うので確実にキャッシュをバイパスして再デコードする一方、確定後の
    // 同一ファイルを参照する別クリップ (lane0 + テイク退避) は同じハッシュでキャッシュを
    // 共有するため、必ず同一の波形になる。
    // (旧実装は毎回ユニーク値で、クリップごとに別デコード → キャッシュ逼迫時に片方だけ
    //  未完成のまま表示され「テイクだけ波形が違う」不具合があった。ユニーク値は使い捨て
    //  エントリでキャッシュも汚染していた)
    void refreshThumbnail()
    {
        if (formatManager == nullptr) return;
        if (auto* reader = formatManager->createReaderFor(file))
        {
            const juce::int64 hash = contentHashForFile(file);
            // 波形は同じファイルのクリップ間で共有している。録音の確定では lane0 とテイクの両方が
            // 呼ぶので、相方が既に新しい内容で読み直していれば二重に読まない
            if (thumbnail->getHashCode() != hash)
                thumbnail->setReader(reader, hash);
            else
                delete reader;
        }
        // 波形が変わったのでキャッシュも破棄
        waveformCache.width = -1;
        // サンプルレベル描画用の cachedReader も破棄する。録音確定やテイクバックアップで
        // 同一パスのファイル内容・長さが変わるため、古いリーダーを使い続けると拡大表示が
        // 古い末尾長のままになる (次回 getOrCreateReader で開き直させる)。
        cachedReader.reset();
        cachedSampleRate = 0.0;
    }

    void setStartPosition(double pos)   { startPosition = pos; }
    void setDuration(double d)
    {
        duration = juce::jmax(0.0, d);
        // 既存フェードを新しい長さに再クランプする。これをしないとリサイズや
        // クロスフェード解除で fadeIn+fadeOut > duration となり、再生時に
        // クリップ全体が誤ったフェードになる (描画と実音の乖離も防ぐ)。
        fadeInSecs  = juce::jmin(fadeInSecs,  duration * 0.5);
        fadeOutSecs = juce::jmin(fadeOutSecs, duration * 0.5);
    }
    void setGain(float g)               { gain.store(g, std::memory_order_relaxed); }
    void setName(const juce::String& n) { name = n; }
    void setColour(juce::Colour c)      { colour = c; customColour = true; }
    // ファイルパスを変更（プロジェクト Audio フォルダへの移行用）。サムネイル再読込も行う
    void setFile(const juce::File& f)
    {
        file = f;
        thumbnail = acquireThumbnail(f);   // 共有中の波形は書き換えず、新しいファイルの波形へ付け替える
        cachedReader.reset();
        cachedSampleRate = 0.0;
    }
    // 編集で音声ファイルを差し替える (キー変更・タイムストレッチ・元に戻す)。波形も描き直す
    void replaceFile(const juce::File& f)
    {
        setFile(f);
        invalidateWaveformCache();
        refreshThumbnail();
    }
    // 頭を by 秒詰める (負なら伸ばす)。音と音量の線の位置は動かさない
    void trimStart(double by)
    {
        gainPoints = trimmedEnvelope(gainPoints, by);
        startPosition += by;
        setFileOffset(fileOffset + by);
        setDuration(duration - by);
    }
    bool hasCustomColour() const        { return customColour; }
    void restoreColour(juce::Colour c, bool custom) { colour = c; customColour = custom; }   // Undo 用 (トラック色に従う状態へも戻せる)

    const ClipStretch& getStretch() const          { return stretch; }
    void setStretch(const ClipStretch& st)         { stretch = st.isActive() ? st : ClipStretch{}; }
    const ClipAra& getAra() const                  { return ara; }
    void setAra(const ClipAra& a)                  { ara = a.isActive() ? a : ClipAra{}; }
    void resetColour()                   { customColour = false; }

    // フェード
    double getFadeInSecs()  const { return fadeInSecs; }
    double getFadeOutSecs() const { return fadeOutSecs; }
    void   setFadeInSecs(double s)  { fadeInSecs  = juce::jmax(0.0, juce::jmin(s, duration * 0.5)); }
    void   setFadeOutSecs(double s) { fadeOutSecs = juce::jmax(0.0, juce::jmin(s, duration * 0.5)); }

    // ファイル内オフセット（分割クリップで使用）
    double getFileOffset() const        { return fileOffset; }
    void   setFileOffset(double offset) { fileOffset = juce::jmax(0.0, offset); }

    // フェードカーブ
    FadeCurve getFadeInCurve()  const { return fadeInCurve.load(std::memory_order_relaxed); }
    FadeCurve getFadeOutCurve() const { return fadeOutCurve.load(std::memory_order_relaxed); }
    void setFadeInCurve(FadeCurve c)  { fadeInCurve.store(c, std::memory_order_relaxed); }
    void setFadeOutCurve(FadeCurve c) { fadeOutCurve.store(c, std::memory_order_relaxed); }

    // 0.0〜1.0 の進行度から実際のゲインを返す（フェードイン用：0で無音、1で最大）
    static float applyFadeCurve(float t, FadeCurve curve)
    {
        t = juce::jlimit(0.0f, 1.0f, t);
        switch (curve)
        {
            case FadeCurve::Linear:      return t;
            case FadeCurve::Logarithmic: return std::sqrt(t);              // +3dB at midpoint
            case FadeCurve::EqualPower:  return std::sin(t * juce::MathConstants<float>::halfPi);  // -3dB at midpoint
            case FadeCurve::SCurve:      return 0.5f - 0.5f * std::cos(t * juce::MathConstants<float>::pi);
        }
        return t;
    }

    // クリップゲインエンベロープ (ブレークポイント方式)
    const std::vector<GainPoint>& getGainPoints() const { return gainPoints; }
    std::vector<GainPoint>&       getGainPointsRW()     { return gainPoints; }
    void clearGainPoints() { gainPoints.clear(); }
    bool hasGainEnvelope() const { return !gainPoints.empty(); }

    // 時刻 t (クリップ内秒数) におけるエンベロープのdBを返す（線形補間）
    // ポイントがない場合は 0dB（= 倍率なし）
    float getEnvelopeDBAt(double timeInClip) const { return envelopeDBAt(gainPoints, timeInClip); }

    static float envelopeDBAt(const std::vector<GainPoint>& pts, double t)
    {
        if (pts.empty()) return 0.0f;
        if (t <= pts.front().time) return pts.front().dB;
        if (t >= pts.back().time)  return pts.back().dB;
        for (size_t i = 0; i + 1 < pts.size(); ++i)
        {
            const auto& a = pts[i];
            const auto& b = pts[i + 1];
            if (t >= a.time && t <= b.time)
            {
                const double x = (t - a.time) / juce::jmax(1e-6, b.time - a.time);
                return a.dB + (float) (x * (b.dB - a.dB));
            }
        }
        return pts.back().dB;
    }

    // クリップの左端を start 秒だけ詰めた (負なら伸ばした) 後のエンベロープ。ポイントはクリップ先頭
    // からの秒なので、ずらさないと音に対してカーブの位置が動いてしまう
    static std::vector<GainPoint> trimmedEnvelope(const std::vector<GainPoint>& pts, double start)
    {
        std::vector<GainPoint> out;
        if (pts.empty()) return out;
        if (start > 0.0) out.push_back({ 0.0, envelopeDBAt(pts, start) });
        for (const auto& p : pts)
            if (p.time > start || start <= 0.0)
                out.push_back({ p.time - start, p.dB });
        return out;
    }

private:
    static juce::int64 nextUid()
    {
        static std::atomic<juce::int64> counter { 0 };
        return ++counter;
    }
    juce::int64               uid { nextUid() };
    juce::AudioFormatManager* formatManager { nullptr };
    juce::File           file;
    double               startPosition { 0.0 };
    double               duration      { 0.0 };
    // gain とフェードカーブは再生中に音声処理側が直接読むため atomic (編集中のデータ競合防止)
    std::atomic<float>   gain          { 1.0f };
    juce::String         name;
    juce::Colour         colour        { juce::Colour(0xff3a6ea5) };
    bool                 customColour  { false };
    double fadeInSecs  { 0.010 };  // プチノイズ防止用デフォルト 10ms
    double fadeOutSecs { 0.010 };
    double fileOffset  { 0.0 };  // ファイル内の開始オフセット（秒）
    std::atomic<FadeCurve> fadeInCurve  { FadeCurve::Linear };
    std::atomic<FadeCurve> fadeOutCurve { FadeCurve::Linear };

    std::vector<GainPoint> gainPoints;  // クリップゲインエンベロープ
    ClipStretch stretch;
    ClipAra     ara;

    // 波形 (全体の縮小データ)。同じファイル (場所と内容が同じ) のクリップ間で 1 つを共有する。
    // 分割クリップやテイクがクリップごとにファイル全体を読み直さないように (計測で、ファイル数が
    // 同じでもクリップ数に比例して読み込みが遅くなっていた)
    juce::AudioThumbnailCache*               thumbCache { nullptr };
    std::shared_ptr<juce::AudioThumbnail>    thumbnail;
    std::shared_ptr<juce::AudioThumbnail>    acquireThumbnail(const juce::File& f);
    std::unique_ptr<juce::AudioFormatReader> cachedReader;
    double                                   cachedSampleRate { 0.0 };

public:
    // 波形描画キャッシュ。同じ条件なら drawChannels を再実行せず Image を blit するだけ。
    struct WaveformCache
    {
        juce::Image image;
        int    width      { 0 };
        int    height     { 0 };
        double fileOffset { -1.0 };
        double duration   { -1.0 };
        float  gain       { -1.0f };
        double vZoom      { -1.0 };
        juce::uint32 colourARGB { 0 };
        // サムネイルの非同期デコード進捗。これをキーに含めないと、デコード途中で
        // 部分波形の Image を作ってキャッシュした後、完了しても再生成されず部分波形が固定される。
        juce::int64 samplesFinished { -1 };
        // 物理ピクセル倍率 (Retina = 2.0)。倍率が変わったら作り直す (ディスプレイ間移動)
        float pixelScale { 0.0f };

        // ── 巨大クリップ用 (キャッシュ上限超え scaledW>8192) の「可視範囲+マージン帯」キャッシュ ──
        // 以前は useCache=false の clip を毎ペイント fillPath で描き直していたが、JUCE の CALayer は
        // drawsAsynchronously のため CA::Transaction::commit がその描画完了をメインスレッドで待ち、
        // 重い波形 fillPath でメッセージスレッドが数百 ms 固まる (再生バー/UI のカクツキ)。
        // 可視範囲に左右マージンを付けた帯を 1 枚キャッシュし、blit の平行移動で描く。スクロールが
        // マージン内に収まる限りは再生成せず blit のみ (横スクロールのもたつき解消)。帯は scrollX を
        // 含まない「絶対ピクセル座標」(= time_sec * pxPerSec) で保持するので、再生バー移動でもキー不変。
        juce::Image  bigImage;
        double       bigBandL { 0.0 };         // 帯の左端 (絶対 px = time_sec * pxPerSec)
        double       bigBandR { -1.0 };        // 帯の右端 (絶対 px)。R<L で無効
        // 帯生成時のクリップ開始位置 (秒)。クリップの Move (fileOffset 不変) では帯の内容は
        // 変わらないため再生成せず、描画側が (現在の開始位置 − これ) だけ帯を平行移動して
        // blit する (これが無いと移動後も帯が旧位置に描かれて波形が枠から剥がれる)
        double       bigStartPos { 0.0 };
        int          bigHeight { 0 };
        double       bigPixelsPerBeat { -1.0 };
        double       bigBpm { -1.0 };
        double       bigFileOffset { -1.0 };
        float        bigGain { -1.0f };
        double       bigVZoom { -1.0 };
        juce::uint32 bigColourARGB { 0 };
        juce::int64  bigSamplesFinished { -1 };
        float        bigPixelScale { 0.0f };

        // メモリ上限 (WaveformImageBudget) 用: 最後に描いた時刻と、持っている画像のバイト数
        juce::uint32 lastDrawnMs { 0 };
        size_t imageBytes() const
        {
            auto sz = [](const juce::Image& im)
            { return im.isValid() ? (size_t) im.getWidth() * (size_t) im.getHeight() * 4 : (size_t) 0; };
            return sz(image) + sz(bigImage);
        }
        // 画像を捨てる (次に描くとき作り直される)
        void releaseImages()
        {
            image = juce::Image();
            width = -1;
            bigImage = juce::Image();
            bigBandR = -1.0;
        }
    };
    WaveformCache& getWaveformCache() { return waveformCache; }
    // width=-1 で useCache 経路を、bigBandR=-1 + bigImage 解放で巨大クリップ経路を無効化する。
    void invalidateWaveformCache()
    {
        waveformCache.width = -1;
        waveformCache.bigBandR = -1.0;
        waveformCache.bigImage = juce::Image();
    }

private:
    WaveformCache waveformCache;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioClip)
};

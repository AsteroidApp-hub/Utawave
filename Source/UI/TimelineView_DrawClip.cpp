// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形クリップ 1 つの描画。drawClip が下の関数を順に呼ぶ (後から描くものが手前に見える)

#include "TimelineView.h"
#include "TimelineDrawParts.h"
#include "../AppColours.h"
#include "TextImageCache.h"

static const juce::Colour kStretchOrange { 0xffffa040 };

void TimelineView::drawClip(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> laneBounds,
                            juce::Colour trackColour, bool isSelected, Lane* ownerLane)
{
    const juce::Rectangle<int> rect { clipLeftX(clip), laneBounds.getY() + 1, clipWidthPx(clip), laneBounds.getHeight() - 2 };

    // 画面外 / 部分 repaint の範囲外は描かない
    if (! rect.intersects(getLocalBounds()) || ! rect.intersects(g.getClipBounds())) return;

    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(laneBounds);  // 隣レーンへの滲み出しを防ぐ

    // 移動中の選択クリップは半透明
    const float alpha = (dragMode == DragMode::Move && isSelected) ? 0.45f : 1.0f;
    // 個別色が明示設定されていればそれを使う、それ以外はトラック色
    const ClipPaint p { clip, rect, clip.hasCustomColour() ? clip.getColour() : trackColour, isSelected };

    g.setColour(p.colour.withAlpha(0.55f * alpha));
    g.fillRoundedRectangle(rect.toFloat(), 2.0f);

    drawClipWaveImage(g, p, alpha);

    // ドラッグ中は、掴んでいるクリップ以外のフェードとその三角を隠す (微調整を見やすく)
    const bool dragging = dragMode == DragMode::Move || dragMode == DragMode::ResizeLeft || dragMode == DragMode::ResizeRight;
    if (! dragging || isSelected)
    {
        drawClipFades(g, p, ownerLane);
        drawFadeHandles(g, p);
    }
    drawStretchCorners(g, p);
    drawClipBadges(g, p);
    if (appSettings.showClipGain) drawClipGainLine(g, p);
    drawClipGainValue(g, p);
    drawClipGripsAndName(g, p);
    drawClipFrame(g, p);
}

//==============================================================================
// 波形。1 枚の画像に描いておき、条件が同じ間は貼るだけにする (fileOffset 対応、ゲイン × 波形ズームで振幅をスケール)
// 既定 (waveformZoom=1.0・gain=1.0) では ピーク 0dB がレーン全高まで届き、超えた分は平らな天井になる
void TimelineView::drawClipWaveImage(juce::Graphics& g, const ClipPaint& p, float alpha)
{
    if (p.clip.getThumbnail().getTotalLength() <= 0.0) return;

    WaveLook look;
    look.rect       = p.rect.reduced(0, 4);
    look.colour     = p.colour.brighter(0.9f).withAlpha(0.9f * alpha);
    look.zoom       = juce::jlimit(0.05f, 4.0f, 1.0f * p.clip.getGain() * (float) waveformZoom);
    // Retina (高 DPI) では物理ピクセル密度で描いて初めてシャープになる。
    // 倍率はメモリ保護のため 2.0 で頭打ち (一般的な Retina をカバー)。
    look.pixelScale = juce::jlimit(1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());

    const int scaledW = juce::jmax(1, juce::roundToInt(look.rect.getWidth()  * look.pixelScale));
    const int scaledH = juce::jmax(1, juce::roundToInt(look.rect.getHeight() * look.pixelScale));

    p.clip.getWaveformCache().lastDrawnMs = juce::Time::getMillisecondCounter();
    if (look.rect.getWidth() > 0 && look.rect.getHeight() > 0 && scaledW <= 8192 && scaledH <= 512)
        drawWholeWaveImage(g, p.clip, look, scaledW, scaledH);
    else
        drawWaveBand(g, p.clip, look);
}

// クリップ全体を 1 枚に収めた画像
void TimelineView::drawWholeWaveImage(juce::Graphics& g, AudioClip& clip, const WaveLook& look, int scaledW, int scaledH)
{
    const int    needW = look.rect.getWidth(), needH = look.rect.getHeight();
    const double fo    = clip.getFileOffset();
    auto& cache = clip.getWaveformCache();
    const juce::uint32 colourArgb  = look.colour.getARGB();
    const juce::int64  samplesDone = clip.getThumbnail().getNumSamplesFinished();

    // 連続ズーム中 (zoomActive) は再生成を抑止し、既存キャッシュを新しい幅へ拡縮 blit
    // するだけにする (全クリップを毎イベント再描画するもたつきを防ぐ)。ズームが止まると
    // タイマーが zoomActive を下げて綺麗に再描画する。有効キャッシュが無ければ通常生成。
    const bool skipRegen = zoomActive && cache.image.isValid();
    if (! skipRegen
        && (cache.width != needW || cache.height != needH
            || cache.fileOffset != fo || cache.duration != clip.getDuration()
            || cache.gain != clip.getGain() || cache.vZoom != waveformZoom
            || cache.colourARGB != colourArgb || cache.samplesFinished != samplesDone
            || cache.pixelScale != look.pixelScale || ! cache.image.isValid()))
    {
        cache.width      = needW;
        cache.height     = needH;
        cache.fileOffset = fo;
        cache.duration   = clip.getDuration();
        cache.gain       = clip.getGain();
        cache.vZoom      = waveformZoom;
        cache.colourARGB = colourArgb;
        cache.samplesFinished = samplesDone;
        cache.pixelScale = look.pixelScale;
        // 物理ピクセルサイズで Image を確保 → Retina でも 1:1 でシャープ
        cache.image      = juce::Image(juce::Image::ARGB, scaledW, scaledH, true);
        waveImagesGrew   = true;

        juce::Graphics ig(cache.image);
        drawClipWaveform(ig, clip, { 0, 0, scaledW, scaledH }, fo, clip.getDuration(), look.zoom, look.colour);
    }

    // 横は「丸めた矩形」ではなく、クリップ開始/尺から計算した端数の絶対位置・絶対幅で貼る。波形が
    // 絶対タイムライングリッドに揃い、分割/トリムで矩形 (丸め) が変わっても ±1px ずれて見えない。
    // キャッシュ内容はクリップ相対 [0,scaledW]→[fileOffset,+duration] のままなのでスクロールでは作り直さない
    const double pxPerSec = pixelsPerBeat * (bpm / 60.0);
    pasteWave(g, cache.image, look.rect, clip.getStartPosition() * pxPerSec - scrollX,
              juce::jmax(1.0, clip.getDuration() * pxPerSec));
}

// 1 枚に収まらない長いクリップ (キャッシュ上限超え): 毎ペイント fillPath で描き直すと、JUCE の CALayer は
// drawsAsynchronously のため CA::Transaction::commit がメインスレッドでその完了を待ち、
// 重い波形描画で数百 ms 固まる (再生バーのカクツキ)。可視範囲の帯を画像に持って貼り、
// スクロール/ズーム/内容が変わった時だけ作り直す。可視範囲は画面の全幅で決める
// (プレイヘッド帯 g.getClipBounds() では無い) ので、再生バーが動いても貼るだけで済む。
void TimelineView::drawWaveBand(juce::Graphics& g, AudioClip& clip, const WaveLook& look)
{
    const auto comp = getLocalBounds();
    const int vx0 = juce::jmax(look.rect.getX(),     comp.getX());
    const int vx1 = juce::jmin(look.rect.getRight(), comp.getRight());
    if (vx1 <= vx0) return;

    auto& cache = clip.getWaveformCache();
    const int    needH       = look.rect.getHeight();
    const double fo          = clip.getFileOffset();
    const double beatsPerSec = bpm / 60.0;

    // 帯は scrollX を含まない絶対ピクセル座標 (= time_sec * pxPerSec) で扱う。
    // 可視絶対範囲 [visAbsL, visAbsR] に左右マージン (1 ビューポート幅) を足し、
    // クリップの絶対ピクセル範囲でクランプして帯を決める。スクロールが帯内に
    // 収まる限り再生成せず、blit の平行移動だけで描く (横スクロールのもたつき解消)。
    const double clipAbsL = look.rect.getX()     + scrollX;
    const double clipAbsR = look.rect.getRight() + scrollX;
    const double visAbsL  = vx0 + scrollX;
    const double visAbsR  = vx1 + scrollX;
    const double margin   = (double) (vx1 - vx0); // 片側 1 ビューポート幅
    const juce::uint32 colourArgb  = look.colour.getARGB();
    const juce::int64  samplesDone = clip.getThumbnail().getNumSamplesFinished();

    // 内容 (ズーム以外) が不変か。pixelsPerBeat / bpm は別扱いにする:
    // 連続ズーム中 (zoomActive) は ppb が変わっても再生成せず、下の時刻写像で
    // stale 帯を拡縮 blit し、止まった後にタイマーがシャープに再描画する。
    const bool contentSame =
           cache.bigImage.isValid()
        && cache.bigBandR > cache.bigBandL
        && cache.bigHeight == needH
        && cache.bigFileOffset == fo
        && cache.bigGain == clip.getGain()
        && cache.bigVZoom == waveformZoom
        && cache.bigColourARGB == colourArgb
        && cache.bigSamplesFinished == samplesDone
        && cache.bigPixelScale == look.pixelScale;
    const bool zoomSame = cache.bigPixelsPerBeat == pixelsPerBeat && cache.bigBpm == bpm;
    // クリップ Move (fileOffset 不変) では帯を再生成せず平行移動で追従させる。
    // 帯は生成時の開始位置基準の絶対 px なので、開始位置の差分だけずらして
    // カバレッジ判定と blit を行う (contentSame の時のみ意味を持つ)
    const double bandShiftPx = (clip.getStartPosition() - cache.bigStartPos) * pixelsPerBeat * beatsPerSec;
    // 可視範囲が帯に収まっているか (ppb 不変前提の絶対座標比較)
    const bool covered = contentSame && zoomSame
        && visAbsL >= cache.bigBandL + bandShiftPx - 0.5
        && visAbsR <= cache.bigBandR + bandShiftPx + 0.5;
    // ズーム中 / 高速スクロール中は内容一致なら再生成を抑止し、stale 帯を時刻写像で
    // 拡縮 blit する (重い fillPath を走らせず滑らかに流す。止まるとタイマーで鮮明化)。
    const bool reuseDeferred = contentSame && (zoomActive || deferBigClipRegen);

    if (! covered && ! reuseDeferred)
    {
        const double bandL = juce::jmax(clipAbsL, visAbsL - margin);
        const double bandR = juce::jmin(clipAbsR, visAbsR + margin);
        const double bandW = juce::jmax(1.0, bandR - bandL);
        const int sW = juce::jmax(1, juce::roundToInt(bandW * look.pixelScale));
        const int sH = juce::jmax(1, juce::roundToInt(needH * look.pixelScale));
        cache.bigBandL = bandL; cache.bigBandR = bandR; cache.bigHeight = needH;
        cache.bigStartPos = clip.getStartPosition();
        cache.bigPixelsPerBeat = pixelsPerBeat; cache.bigBpm = bpm;
        cache.bigFileOffset = fo; cache.bigGain = clip.getGain(); cache.bigVZoom = waveformZoom;
        cache.bigColourARGB = colourArgb; cache.bigSamplesFinished = samplesDone;
        cache.bigPixelScale = look.pixelScale;
        cache.bigImage = juce::Image(juce::Image::ARGB, sW, sH, true);
        waveImagesGrew = true;
        juce::Graphics ig(cache.bigImage);
        // 帯 [bandL, bandR] (絶対 px) に対応するファイル時刻範囲を Image 全体に描く
        const double pxPerSec     = pixelsPerBeat * (bpm / 60.0);
        const double fileStartVis = fo + (bandL / juce::jmax(1e-9, pxPerSec) - clip.getStartPosition());
        const double durVis       = (pxPerSec > 0.0) ? (bandW / pxPerSec) : clip.getDuration();
        drawClipWaveform(ig, clip, { 0, 0, sW, sH }, fileStartVis, durVis, look.zoom, look.colour);
    }

    // 帯が表す「タイムライン秒」範囲 (描画時 ppb 基準) を現在の ppb でコンポーネント
    // 座標へ写す。ppb 不変なら bandL - scrollX に一致し、ズーム中は stale 帯が拡縮される。
    // クリップ Move の分は開始位置の差分 (秒) で平行移動する。
    const double cachedPxSec  = juce::jmax(1e-9, cache.bigPixelsPerBeat * (cache.bigBpm / 60.0));
    const double moveShiftSec = clip.getStartPosition() - cache.bigStartPos;
    const double secL     = cache.bigBandL / cachedPxSec + moveShiftSec;
    const double secR     = cache.bigBandR / cachedPxSec + moveShiftSec;
    const double curPxSec = juce::jmax(1e-9, pixelsPerBeat * beatsPerSec);
    pasteWave(g, cache.bigImage, look.rect, secL * curPxSec - scrollX, juce::jmax(1.0, (secR - secL) * curPxSec));
}

// 波形の画像を left から width の幅へ拡げて貼る。クリップの今の矩形からはみ出させない: 端数の位置で貼ると
// 最大 0.5px はみ出し、右端を縮めた後の帯は縮める前の末尾まで含む (削除した区間に波形の残像が残っていた)
void TimelineView::pasteWave(juce::Graphics& g, const juce::Image& image, juce::Rectangle<int> rect, double left, double width)
{
    // 倍率は実際の画像サイズ基準にする (ズーム中は作り直さないので、画像が古い大きさのことがある)
    const int imgW = juce::jmax(1, image.getWidth());
    const int imgH = juce::jmax(1, image.getHeight());
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(rect);
    g.drawImageTransformed(image, juce::AffineTransform::scale((float) (width / imgW), (float) rect.getHeight() / (float) imgH)
                                      .translated((float) left, (float) rect.getY()));
}

void TimelineView::drawClipWaveform(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> area,
                                    double fileStart, double durationSecs, float verticalZoom,
                                    juce::Colour colour)
{
    auto& thumb = clip.getThumbnail();
    const int numCh = juce::jmax(1, thumb.getNumChannels());
    const int w = area.getWidth();
    const int h = area.getHeight();
    if (w <= 0 || h <= 0 || durationSecs <= 0.0) return;

    // 計算するのは可視範囲の列だけ (巨大クリップを g 直描画するときも画面幅で頭打ちになる。
    // キャッシュ Image へ描くときは ig のクリップ = Image 全体なので全列が対象)
    const auto clipB = g.getClipBounds();
    const int cx0 = juce::jmax(area.getX(),     clipB.getX());
    const int cx1 = juce::jmin(area.getRight(), clipB.getRight());
    if (cx0 >= cx1) return;
    const int cols = cx1 - cx0;

    g.setColour(colour);
    auto& top = waveTopScratch;
    auto& bot = waveBotScratch;
    top.resize((size_t) cols);
    bot.resize((size_t) cols);

    for (int ch = 0; ch < numCh; ++ch)
    {
        // drawChannels と同じ等分割ジオメトリ。正規化値 [-1,1] → ピクセルは
        // drawChannels の vscale (= vz * stripH / 256 を int8 値[-128..127]に掛ける) と等価:
        //   offset = v * vz * stripH / 2
        const float topY  = (float)(area.getY() + juce::roundToInt((double)(ch       * h) / numCh));
        const float botY  = (float)(area.getY() + juce::roundToInt((double)((ch + 1) * h) / numCh));
        const float midY  = (topY + botY) * 0.5f;
        const float scale = verticalZoom * (botY - topY) * 0.5f;

        for (int i = 0; i < cols; ++i)
        {
            const int    x  = cx0 + i;
            const double t0 = fileStart + ((double)(x - area.getX())       / w) * durationSecs;
            const double t1 = fileStart + ((double)(x - area.getX() + 1.0) / w) * durationSecs;
            float mn = 0.0f, mx = 0.0f;
            thumb.getApproximateMinMax(t0, t1, ch, mn, mx);
            top[(size_t) i] = juce::jlimit(topY, botY, midY - mx * scale);
            bot[(size_t) i] = juce::jlimit(topY, botY, midY - mn * scale);
        }

        // 塗りつぶしシルエット: 上辺 (max) を左→右、下辺 (min) を右→左で閉じる。
        // フロート Path なのでフチがアンチエイリアスされ、櫛状のギザギザが消える。
        // 256 列ずつに区切って塗る: CoreGraphics のアンチエイリアス塗りは頂点の多い 1 つの図形で
        // 急に重くなり (幅の 2 乗程度)、数分のクリップ全体を 1 枚に描くと 1 回 0.5 秒固まっていた
        // (UtawaveBench で発見)。区切りは整数の x なので境目に隙間も重なりも出ない
        constexpr int kChunkCols = 256;
        for (int c0 = 0; c0 < cols - 1 || c0 == 0; c0 += kChunkCols)
        {
            const int c1 = juce::jmin(cols - 1, c0 + kChunkCols);
            juce::Path silhouette;
            silhouette.startNewSubPath((float) (cx0 + c0), top[(size_t) c0]);
            for (int i = c0 + 1; i <= c1; ++i)
                silhouette.lineTo((float)(cx0 + i), top[(size_t) i]);
            for (int i = c1; i >= c0; --i)
                silhouette.lineTo((float)(cx0 + i), bot[(size_t) i]);
            silhouette.closeSubPath();
            g.fillPath(silhouette);
            if (c1 >= cols - 1) break;
        }
    }
}

//==============================================================================
// フェード。クロスフェードになっている側は drawCrossfadeOverlay が描くので、ここでは描かない (二重線の防止)
void TimelineView::drawClipFades(juce::Graphics& g, const ClipPaint& p, const Lane* lane)
{
    const auto& clip = p.clip;
    bool crossIn = false, crossOut = false;
    if (lane != nullptr)
        for (const auto& other : lane->clips)
        {
            if (other.get() == &clip) continue;
            const double overlap = juce::jmin(clip.getEndPosition(), other->getEndPosition())
                                 - juce::jmax(clip.getStartPosition(), other->getStartPosition());
            if (overlap <= 0.001) continue;
            // どちらかのフェードが意図的な長さなら、その側はクロスフェード (小さな既定のフェード同士は個別に描く)
            if (other->getStartPosition() < clip.getStartPosition())
                crossIn  = crossIn  || juce::jmax(clip.getFadeInSecs(),  other->getFadeOutSecs()) >= kCrossfadeFadeMinSecs;
            else
                crossOut = crossOut || juce::jmax(clip.getFadeOutSecs(), other->getFadeInSecs())  >= kCrossfadeFadeMinSecs;
        }

    auto draw = [&](double secs, bool isFadeIn, FadeCurve curve)
    {
        if (secs <= 0.0) return;
        // 幅は float のまま扱う (整数に丸めると、ズームで 0↔1px を跨ぐたびに全高の縦線が点滅する)
        const float w = juce::jmin((float) (secs * (bpm / 60.0) * pixelsPerBeat), (float) p.rect.getWidth());
        // 幅 3px 以下は非表示、14px で全表示まで滑らかに濃くする (掴む位置は角の三角が示す)
        const float vis = juce::jlimit(0.0f, 1.0f, (w - 3.0f) / 11.0f);
        if (w <= 0.5f || vis <= 0.001f) return;

        const float top = (float) p.rect.getY(), bottom = (float) p.rect.getBottom();
        const float x   = isFadeIn ? (float) p.rect.getX() : (float) p.rect.getRight() - w;
        juce::Path shade;   // 薄い暗化 (波形が透けるよう控えめに)
        shade.addTriangle(x, top, x + w, top, isFadeIn ? x : x + w, bottom);
        g.setColour(juce::Colours::black.withAlpha(0.30f * vis));
        g.fillPath(shade);
        TimelineDraw::fadeCurve(g, x, w, bottom, bottom - top, isFadeIn, curve, 0.85f * vis);
    };
    if (! crossIn)  draw(clip.getFadeInSecs(),  true,  clip.getFadeInCurve());
    if (! crossOut) draw(clip.getFadeOutSecs(), false, clip.getFadeOutCurve());
}

// フェードを掴む三角 (上側の角)。多数のクリップで常に出すと煩わしいので、マウスが載ったクリップだけに出す
void TimelineView::drawFadeHandles(juce::Graphics& g, const ClipPaint& p)
{
    if (&p.clip != hoveredClip) return;
    const float top = (float) p.rect.getY() + 1.0f, l = (float) p.rect.getX(), r = (float) p.rect.getRight();
    // 位置はフェードの曲線と同じ float の計算で求め、1px もずらさない
    const auto  width = [&](double secs) { return (float) (secs * (bpm / 60.0) * pixelsPerBeat); };
    TimelineDraw::cornerHandle(g, juce::jlimit(l, r, l + width(p.clip.getFadeInSecs())),  top,  1.0f, 1.0f,
                               juce::Colours::white, 0.9f, hoveredHandle == DragMode::FadeIn);
    TimelineDraw::cornerHandle(g, juce::jlimit(l, r, r - width(p.clip.getFadeOutSecs())), top, -1.0f, 1.0f,
                               juce::Colours::white, 0.9f, hoveredHandle == DragMode::FadeOut);
}

// タイムストレッチを掴む三角 (下側の角・マウスが載った時だけ。フェードの三角とは色で区別する)
void TimelineView::drawStretchCorners(juce::Graphics& g, const ClipPaint& p)
{
    if (! timeStretchEnabled || &p.clip != hoveredClip || stretchActive || p.rect.getWidth() < 24 || p.rect.getHeight() < 24) return;
    const float bottom = (float) p.rect.getBottom() - 1.0f;
    TimelineDraw::cornerHandle(g, (float) p.rect.getX(),     bottom,  1.0f, -1.0f, kStretchOrange, 0.85f, hoveredHandle == DragMode::StretchLeft);
    TimelineDraw::cornerHandle(g, (float) p.rect.getRight(), bottom, -1.0f, -1.0f, kStretchOrange, 0.85f, hoveredHandle == DragMode::StretchRight);
}

//==============================================================================
// 右下: 伸縮の倍率と ARA の印 (左下のゲイン値と重ならないように)
void TimelineView::drawClipBadges(juce::Graphics& g, const ClipPaint& p)
{
    const auto& clip = p.clip;
    if (p.rect.getHeight() < 28) return;

    // 伸縮済みクリップは倍率を小さく表示する (100% に戻せることが分かるように)
    const bool stretched = clip.getStretch().isActive() && p.rect.getWidth() >= 60;
    if (stretched)
        TextImageCache::getInstance().drawText(g, juce::String(juce::roundToInt(clip.getStretch().ratio * 100.0)) + "%",
            p.rect.withTrimmedRight(14).withTrimmedBottom(2).removeFromBottom(14),
            TimelineDraw::nameFont(), kStretchOrange.withAlpha(0.9f), juce::Justification::bottomRight);

    if (! clip.getAra().isActive() || p.rect.getWidth() < 36) return;
    const int rightPad = stretched ? 52 : 4;
    // 解析中はその旨と進み具合を添える (幅が足りなければ "ARA" のみ)
    juce::String text = "ARA";
    int textW = 30;
    if (auto it = araAnalysing.find(clip.getFile().getFullPathName()); it != araAnalysing.end())
    {
        juce::String full = "ARA " + tr(u8"解析中");
        full << (it->second >= 0.0f ? " " + juce::String(juce::roundToInt(it->second * 100.0f)) + "%"
                                    : juce::String::fromUTF8(u8"…"));
        const int w = juce::GlyphArrangement::getStringWidthInt(TimelineDraw::smallFont(), full) + 4;
        if (p.rect.getWidth() >= w + rightPad + 40) { text = full; textW = w; }
    }
    // ゲイン値と同じ控えめな文字 (バイパス中はさらに薄く)
    g.setColour(p.colour.brighter(0.9f).withAlpha(clip.getAra().bypass ? 0.25f : 0.55f));
    g.setFont(TimelineDraw::smallFont());
    g.drawText(text, p.rect.withTrimmedRight(rightPad).withTrimmedBottom(3).removeFromBottom(13).removeFromRight(textW),
               juce::Justification::centredRight);
}

// 音量の線 (GAIN ON のとき)。実際に聞こえる音量 = クリップゲイン + ポイント
void TimelineView::drawClipGainLine(juce::Graphics& g, const ClipPaint& p)
{
    const auto&  pts    = p.clip.getGainPoints();
    const float  baseDB = juce::Decibels::gainToDecibels(p.clip.getGain(), -60.0f);
    const int    midY   = p.rect.getCentreY();
    const int    halfH  = p.rect.getHeight() / 2 - 2;
    const int    left   = p.rect.getX(), right = p.rect.getRight();
    const auto   y      = [&](float dB) { return midY - (int) (gainLineNorm(dB) * halfH); };
    const auto   x      = [&](double t) { return juce::jlimit(left, right, left + (int) (t * (bpm / 60.0) * pixelsPerBeat)); };

    g.setColour(juce::Colour(0xffffaa44).withAlpha(0.85f));
    if (pts.empty())
    {
        g.drawHorizontalLine(y(baseDB), (float) (left + 4), (float) (right - 4));
        return;
    }
    // 折れ線。最初の点の前と最後の点の後は水平
    int prevX = left, prevY = y(baseDB + pts.front().dB);
    for (const auto& pt : pts)
    {
        const int px = x(pt.time), py = y(baseDB + pt.dB);
        g.drawLine((float) prevX, (float) prevY, (float) px, (float) py, 1.5f);
        prevX = px; prevY = py;
    }
    g.drawLine((float) prevX, (float) prevY, (float) right, (float) prevY, 1.5f);
    for (const auto& pt : pts)
        g.fillEllipse((float) (x(pt.time) - 4), (float) (y(baseDB + pt.dB) - 4), 8.0f, 8.0f);
}

// 左下: クリップゲインの dB (操作もここで行う)。多数のクリップに常に出るので、波形と同系の控えめな色にする
void TimelineView::drawClipGainValue(juce::Graphics& g, const ClipPaint& p)
{
    if (p.rect.getWidth() < 70 || p.rect.getHeight() < 30) return;
    const juce::Rectangle<int> box { p.rect.getX() + 4, p.rect.getBottom() - 14, 56, 12 };
    g.setColour(juce::Colours::black.withAlpha(0.38f));
    g.fillRoundedRectangle(box.toFloat(), 2.0f);
    // 既定 (0 dB) は更に控えめ、実際に調整された時だけ少しはっきりさせて変更に気付けるようにする
    const float dB = juce::Decibels::gainToDecibels(p.clip.getGain(), -60.0f);
    const bool isDefault = (dB > -0.05f && dB < 0.05f);
    g.setColour(p.colour.brighter(0.9f).withAlpha(isDefault ? 0.55f : 0.95f));
    g.setFont(TimelineDraw::smallFont());
    g.drawText(juce::String::formatted("%+.1f dB", dB), box, juce::Justification::centred);
}

// 左右端のグリップ (縦線 2 本ずつ) とクリップ名
void TimelineView::drawClipGripsAndName(juce::Graphics& g, const ClipPaint& p)
{
    if (p.rect.getWidth() >= 20)
    {
        const int h   = juce::jmin(20, p.rect.getHeight() / 2);
        const int top = p.rect.getCentreY() - h / 2;
        g.setColour(juce::Colours::white.withAlpha(0.45f));
        for (const int x : { p.rect.getX() + 3, p.rect.getX() + 5, p.rect.getRight() - 5, p.rect.getRight() - 3 })
            g.drawLine((float) x, (float) top, (float) x, (float) (top + h), 1.5f);
    }
    // 名前は画像にして貼る。描き直す範囲と交わる時だけ
    const auto nameRect = p.rect.withTrimmedLeft(8).withTrimmedTop(1).withHeight(juce::jmin(14, p.rect.getHeight()));
    if (nameRect.intersects(g.getClipBounds()))
        TextImageCache::getInstance().drawText(g, p.clip.getName(), nameRect, TimelineDraw::nameFont(),
                                               juce::Colours::white.withAlpha(0.9f), juce::Justification::topLeft);
}

// 枠線 (選択中はオレンジ) と、上半分 = 範囲選択 / 下半分 = 移動 の境目の点線 (選択中は少し濃く)
void TimelineView::drawClipFrame(juce::Graphics& g, const ClipPaint& p)
{
    g.setColour(p.selected ? juce::Colour(0xffff8800).withAlpha(0.9f) : p.colour.brighter(0.4f).withAlpha(0.8f));
    g.drawRoundedRectangle(p.rect.toFloat(), 2.0f, p.selected ? 2.0f : 1.0f);

    if (p.rect.getHeight() < 30) return;
    const float midY = (float) p.rect.getCentreY();
    g.setColour(juce::Colours::white.withAlpha(p.selected ? 0.18f : 0.08f));
    // 描き直す範囲だけ描く (6px 間隔の位置はクリップ左端基準のまま = 見た目は不変)。
    // 旧実装はクリップの全長を描いており、数分のクリップは拡大すると数万〜数百万本の線になって
    // 再生中の再生バー付近の描き直しだけで 1 フレーム 18ms かかっていた (UtawaveBench で発見)
    const auto  cb     = g.getClipBounds();
    const float x0     = (float) p.rect.getX() + 4.0f;
    const float xEnd   = (float) juce::jmin(p.rect.getRight() - 4, cb.getRight() + 1);
    const float xFirst = x0 + 6.0f * juce::jmax(0.0f, std::floor(((float) cb.getX() - 3.0f - x0) / 6.0f));
    for (float x = xFirst; x < xEnd; x += 6.0f)
        g.drawLine(x, midY, x + 3.0f, midY, 0.6f);
}

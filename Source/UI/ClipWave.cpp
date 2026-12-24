// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ClipWave.h"
#include "WaveformImageBudget.h"

float ClipWave::heightOf(const TimelineScene& scene, const AudioClip& clip)
{
    return juce::jlimit(0.05f, 4.0f, clip.getGain() * (float) scene.waveformZoom);
}

// サムネイルの最小 / 最大を小数の座標の図形で塗り、整数の四角で描いた時の櫛のようなギザギザを無くす
void ClipWave::draw(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> area,
                    double fileStart, double secs, float height, juce::Colour colour)
{
    auto& thumb = clip.getThumbnail();
    const int w = area.getWidth(), h = area.getHeight();
    if (w <= 0 || h <= 0 || secs <= 0.0 || thumb.getTotalLength() <= 0.0) return;

    // 計算するのは描く範囲の列だけ (長いクリップを直接描く時も、画面の幅で頭打ちになる)
    const auto visible = g.getClipBounds();
    const int  from = juce::jmax(area.getX(), visible.getX()), to = juce::jmin(area.getRight(), visible.getRight());
    if (from >= to) return;
    const int cols = to - from;

    static std::vector<float> top, bottom;   // 描くたびに確保しないように使い回す (画面のスレッドだけ)
    top.resize((size_t) cols);
    bottom.resize((size_t) cols);
    g.setColour(colour);

    const int channels = juce::jmax(1, thumb.getNumChannels());
    for (int ch = 0; ch < channels; ++ch)
    {
        const float hi     = (float) (area.getY() + juce::roundToInt((double) (ch * h) / channels));
        const float lo     = (float) (area.getY() + juce::roundToInt((double) ((ch + 1) * h) / channels));
        const float middle = (hi + lo) * 0.5f, scale = height * (lo - hi) * 0.5f;
        for (int i = 0; i < cols; ++i)
        {
            const int    x  = from + i;
            const double t0 = fileStart + ((double) (x - area.getX()) / w) * secs;
            const double t1 = fileStart + ((double) (x - area.getX() + 1.0) / w) * secs;
            float least = 0.0f, most = 0.0f;
            thumb.getApproximateMinMax(t0, t1, ch, least, most);
            top[(size_t) i]    = juce::jlimit(hi, lo, middle - most * scale);
            bottom[(size_t) i] = juce::jlimit(hi, lo, middle - least * scale);
        }

        // 256 列ずつに区切って塗る: macOS の塗りは頂点の多い 1 つの図形で急に重くなり (幅の 2 乗程度)、
        // 数分のクリップを 1 枚に描くと 0.5 秒固まる。区切りは整数の x なので、境目に隙間も重なりも出ない
        constexpr int kChunk = 256;
        for (int c0 = 0;; c0 += kChunk)
        {
            const int c1 = juce::jmin(cols - 1, c0 + kChunk);
            juce::Path shape;   // 上辺を左から右へ、下辺を右から左へ
            shape.startNewSubPath((float) (from + c0), top[(size_t) c0]);
            for (int i = c0 + 1; i <= c1; ++i) shape.lineTo((float) (from + i), top[(size_t) i]);
            for (int i = c1; i >= c0; --i)     shape.lineTo((float) (from + i), bottom[(size_t) i]);
            shape.closeSubPath();
            g.fillPath(shape);
            if (c1 >= cols - 1) break;
        }
    }
}

//==============================================================================
// 画像を left から width の幅へ拡げて貼る。クリップの今の四角からはみ出させない: 小数の位置で貼ると最大 0.5px
// はみ出し、右端を縮めた後の帯は縮める前の末尾まで含む (削除した区間に波形が残って見える)
static void paste(juce::Graphics& g, const juce::Image& image, juce::Rectangle<int> box, double left, double width)
{
    // 倍率は実際の画像の大きさから (拡大している間は作り直さないので、古い大きさのことがある)
    const int w = juce::jmax(1, image.getWidth()), h = juce::jmax(1, image.getHeight());
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    juce::Graphics::ScopedSaveState saved(g);
    g.reduceClipRegion(box);
    g.drawImageTransformed(image, juce::AffineTransform::scale((float) (width / w), (float) box.getHeight() / (float) h)
                                      .translated((float) left, (float) box.getY()));
}

void ClipWaveImages::draw(juce::Graphics& g, AudioClip& clip, juce::Rectangle<int> box, juce::Colour colour)
{
    if (clip.getThumbnail().getTotalLength() <= 0.0 || box.isEmpty()) return;
    // 高精細の画面では、実際の画素の細かさで描いて初めてはっきり見える。メモリを守るため 2 倍まで
    const Look look { box, colour, ClipWave::heightOf(scene, clip),
                      juce::jlimit(1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor()) };
    const int pixelW = juce::jmax(1, juce::roundToInt(box.getWidth()  * look.pixelScale));
    const int pixelH = juce::jmax(1, juce::roundToInt(box.getHeight() * look.pixelScale));

    clip.getWaveformCache().lastDrawnMs = juce::Time::getMillisecondCounter();
    if (pixelW <= 8192 && pixelH <= 512) drawWhole(g, clip, look, pixelW, pixelH);
    else                                 drawBand(g, clip, look);
}

void ClipWaveImages::drawWhole(juce::Graphics& g, AudioClip& clip, const Look& look, int pixelW, int pixelH)
{
    auto& cache = clip.getWaveformCache();
    const auto done = clip.getThumbnail().getNumSamplesFinished();   // 読み込みの途中で描いたら、進んだ時に描き直す
    const bool same = cache.image.isValid()
        && cache.width == look.box.getWidth()          && cache.height == look.box.getHeight()
        && cache.fileOffset == clip.getFileOffset()    && cache.duration == clip.getDuration()
        && cache.gain == clip.getGain()                && cache.vZoom == scene.waveformZoom
        && cache.colourARGB == look.colour.getARGB()   && cache.samplesFinished == done
        && cache.pixelScale == look.pixelScale;
    if (! same && ! (zooming && cache.image.isValid()))
    {
        cache.width      = look.box.getWidth();
        cache.height     = look.box.getHeight();
        cache.fileOffset = clip.getFileOffset();
        cache.duration   = clip.getDuration();
        cache.gain       = clip.getGain();
        cache.vZoom      = scene.waveformZoom;
        cache.colourARGB = look.colour.getARGB();
        cache.samplesFinished = done;
        cache.pixelScale = look.pixelScale;
        cache.image      = juce::Image(juce::Image::ARGB, pixelW, pixelH, true);
        grew             = true;
        juce::Graphics ig(cache.image);
        ClipWave::draw(ig, clip, { 0, 0, pixelW, pixelH }, clip.getFileOffset(), clip.getDuration(), look.height, look.colour);
    }

    // 横は丸めた四角ではなく、開始と長さから計算した小数の位置に貼る。分割や端の移動で四角が変わっても、
    // 波形が ±1px ずれて見えない
    const double pxPerSec = scene.layout.pixelsPerBeat * (scene.layout.bpm / 60.0);
    paste(g, cache.image, look.box, clip.getStartPosition() * pxPerSec - scene.layout.scrollX,
          juce::jmax(1.0, clip.getDuration() * pxPerSec));
}

// 1 枚に収まらない長いクリップ。毎回描き直すと、macOS が描画の終わりを画面のスレッドで待つので数百 ms 固まる。
// 見える所の左右に画面 1 つ分の余裕を足した帯を持ち、その中で動く間は貼るだけにする。帯の位置は、スクロールを
// 含まない px (= 秒 × 1 秒の幅) で覚える
void ClipWaveImages::drawBand(juce::Graphics& g, AudioClip& clip, const Look& look)
{
    const int x0 = juce::jmax(look.box.getX(), screen.getX()), x1 = juce::jmin(look.box.getRight(), screen.getRight());
    if (x1 <= x0) return;

    auto& cache = clip.getWaveformCache();
    const auto&  layout      = scene.layout;
    const double beatsPerSec = layout.bpm / 60.0;
    const double left  = x0 + layout.scrollX, right = x1 + layout.scrollX;   // 見えている所
    const auto   done  = clip.getThumbnail().getNumSamplesFinished();

    const bool sameWave = cache.bigImage.isValid() && cache.bigBandR > cache.bigBandL
        && cache.bigHeight == look.box.getHeight()        && cache.bigFileOffset == clip.getFileOffset()
        && cache.bigGain == clip.getGain()                && cache.bigVZoom == scene.waveformZoom
        && cache.bigColourARGB == look.colour.getARGB()   && cache.bigSamplesFinished == done
        && cache.bigPixelScale == look.pixelScale;
    const bool sameZoom = cache.bigPixelsPerBeat == layout.pixelsPerBeat && cache.bigBpm == layout.bpm;
    // クリップを動かしただけなら帯の中身は同じなので、動いた分だけずらして使う
    const double movedPx = (clip.getStartPosition() - cache.bigStartPos) * layout.pixelsPerBeat * beatsPerSec;
    const bool covered = sameWave && sameZoom && left >= cache.bigBandL + movedPx - 0.5 && right <= cache.bigBandR + movedPx + 0.5;

    if (! covered && ! (sameWave && (zooming || scrolling)))
    {
        const double margin = (double) (x1 - x0);
        cache.bigBandL = juce::jmax(look.box.getX() + layout.scrollX, left - margin);
        cache.bigBandR = juce::jmin(look.box.getRight() + layout.scrollX, right + margin);
        cache.bigHeight = look.box.getHeight();
        cache.bigStartPos = clip.getStartPosition();
        cache.bigPixelsPerBeat = layout.pixelsPerBeat;
        cache.bigBpm = layout.bpm;
        cache.bigFileOffset = clip.getFileOffset();
        cache.bigGain = clip.getGain();
        cache.bigVZoom = scene.waveformZoom;
        cache.bigColourARGB = look.colour.getARGB();
        cache.bigSamplesFinished = done;
        cache.bigPixelScale = look.pixelScale;

        const double width = juce::jmax(1.0, cache.bigBandR - cache.bigBandL);
        const juce::Rectangle<int> pixels { juce::jmax(1, juce::roundToInt(width * look.pixelScale)),
                                            juce::jmax(1, juce::roundToInt(cache.bigHeight * look.pixelScale)) };
        cache.bigImage = juce::Image(juce::Image::ARGB, pixels.getWidth(), pixels.getHeight(), true);
        grew = true;
        juce::Graphics ig(cache.bigImage);
        const double pxPerSec = juce::jmax(1.0e-9, layout.pixelsPerBeat * beatsPerSec);
        ClipWave::draw(ig, clip, pixels, clip.getFileOffset() + (cache.bigBandL / pxPerSec - clip.getStartPosition()),
                       width / pxPerSec, look.height, look.colour);
    }

    // 帯の範囲を秒に直してから、今の拡大率の位置へ貼る。拡大している間は古い帯が伸び縮みする
    const double bandPxPerSec = juce::jmax(1.0e-9, cache.bigPixelsPerBeat * (cache.bigBpm / 60.0));
    const double pxPerSec     = juce::jmax(1.0e-9, layout.pixelsPerBeat * beatsPerSec);
    const double movedSecs    = clip.getStartPosition() - cache.bigStartPos;
    const double from = cache.bigBandL / bandPxPerSec + movedSecs, to = cache.bigBandR / bandPxPerSec + movedSecs;
    paste(g, cache.bigImage, look.box, from * pxPerSec - layout.scrollX, juce::jmax(1.0, (to - from) * pxPerSec));
}

void ClipWaveImages::trimIfGrown()
{
    if (! std::exchange(grew, false)) return;
    std::vector<WaveformImageBudget::Entry> entries;
    std::vector<AudioClip::WaveformCache*>  caches;
    scene.tracks.forEachAudioClip([&](AudioClip& c)
    {
        auto& cache = c.getWaveformCache();
        if (const auto bytes = cache.imageBytes(); bytes > 0)
        {
            entries.push_back({ cache.lastDrawnMs, bytes });
            caches.push_back(&cache);
        }
        return true;
    });
    for (const auto i : WaveformImageBudget::chooseEvictions(entries, budgetBytes, juce::Time::getMillisecondCounter()))
        caches[i]->releaseImages();
}

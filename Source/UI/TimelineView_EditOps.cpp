// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// TimelineView の重い編集操作 (結合/無音カット) (TimelineView_Edit.cpp から分割)。

#include "TimelineView.h"
#include "../Localisation.h"
#include "../AppColours.h"
#include "../Tracks/MidiClip.h"
#include "../Edit/SilenceDetector.h"
#include "../Edit/ClipMixdown.h"
#include "TextImageCache.h"
#include <set>
#include <map>
#include <algorithm>

void TimelineView::consolidateSelectedClips()
{
    pruneStaleClipSelections();
    std::vector<ClipRef> all;
    if (selectedClip.valid()) all.push_back(selectedClip);
    for (auto& r : extraSelections) all.push_back(r);
    if (all.size() < 2) return;

    // 同一トラック / 同一レーン内のクリップのみを対象とする
    Track* track = all.front().track;
    Lane*  lane  = all.front().lane;
    for (auto& r : all)
        if (r.track != track || r.lane != lane) return;
    // 重なりの前後関係を再生と合わせるため、レーンの並び順にする (選んだ順ではなく)
    auto laneIndex = [lane](AudioClip* c)
    {
        size_t i = 0;
        while (i < lane->clips.size() && lane->clips[i].get() != c) ++i;
        return i;
    };
    std::sort(all.begin(), all.end(), [&](const ClipRef& a, const ClipRef& b)
              { return laneIndex(a.clip) < laneIndex(b.clip); });

    auto fail = [](const juce::String& message)
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(tr(u8"クリップを結合できませんでした"))
            .withMessage(message)
            .withButton("OK", 0), nullptr);
    };

    // 範囲と、音声ファイルの形式を確かめる (1 つでも扱えなければ何も変えない)
    auto& fmt = track->getFormatManager();
    std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;
    double minStart = all.front().clip->getStartPosition();
    double maxEnd   = all.front().clip->getEndPosition();
    int numCh = 1;
    for (auto& r : all)
    {
        if (r.clip->getAra().isRendered())
            return fail(tr(u8"ARA を使っているクリップは結合できません。先に右クリックの「レンダー」で音声ファイルにしてください。"));
        readers.emplace_back(fmt.createReaderFor(r.clip->getFile()));
        auto* rd = readers.back().get();
        if (rd == nullptr || rd->sampleRate <= 0.0 || rd->numChannels <= 0)
            return fail(tr(u8"元の音声ファイルが見つかりませんでした。"));
        if (std::abs(rd->sampleRate - readers.front()->sampleRate) > 0.5)
            return fail(tr(u8"サンプリングレートの違う音声は結合できません。"));
        numCh    = juce::jmax(numCh, juce::jmin(2, (int) rd->numChannels));
        minStart = juce::jmin(minStart, r.clip->getStartPosition());
        maxEnd   = juce::jmax(maxEnd,   r.clip->getEndPosition());
    }
    const double sr = readers.front()->sampleRate;
    const double durationSecs = maxEnd - minStart;
    if (durationSecs < 0.05) return;
    if (durationSecs * sr > 1.0e9) return;

    // 全クリップを読み込んでミックスする。範囲が長いと数 GB になり、確保に失敗すると
    // 例外でアプリごと落ちるため、確保できなければ案内して止める
    juce::AudioBuffer<float> mixBuf;
    try
    {
        mixBuf.setSize(numCh, (int) std::ceil(durationSecs * sr) + 1);
    }
    catch (const std::bad_alloc&)
    {
        return fail(tr(u8"結合する範囲が長すぎて、メモリが足りませんでした。結合するクリップを減らしてください。"));
    }
    mixBuf.clear();
    std::vector<AudioClip*> ordered;
    for (auto& r : all) ordered.push_back(r.clip);
    ClipMixdown::mix(ordered, readers, sr, minStart, mixBuf);
    readers.clear();

    // プロジェクトの Audio フォルダへ書く (外に置くと、プロジェクトを移した時に音が出なくなる)
    auto folder = getAudioFolder ? getAudioFolder() : juce::File();
    if (folder == juce::File()) folder = all.front().clip->getFile().getParentDirectory();
    folder.createDirectory();
    const auto outFile = folder.getChildFile("Consolidated_"
        + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S") + ".wav").getNonexistentSibling(false);
    bool written = false;
    {
        std::unique_ptr<juce::OutputStream> os = outFile.createOutputStream();
        if (os != nullptr)
        {
            auto writer = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}
                .withSampleRate(sr).withNumChannels(numCh).withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            written = writer != nullptr && writer->writeFromAudioSampleBuffer(mixBuf, 0, mixBuf.getNumSamples());
        }
    }
    if (! written)
    {
        outFile.deleteFile();
        return fail(tr(u8"音声ファイルを書き出せませんでした。ディスクの空き容量を確認してください。"));
    }

    // 元クリップを削除して、新クリップを追加（Undo 1 トランザクション）
    if (undoManager) undoManager->beginNewTransaction();
    for (auto& r : all)
    {
        if (undoManager)
            undoManager->perform(new EditActions::ClipDeleteAction(r.lane, r.clip, editChangeCb));
    }
    if (undoManager)
    {
        EditActions::ClipParams p;
        p.file       = outFile;
        p.startPos   = minStart;
        p.duration   = durationSecs;
        p.fileOffset = 0.0;
        p.fadeIn     = 0.010;
        p.fadeOut    = 0.010;
        p.gain       = 1.0f;
        p.name       = "Consolidated";
        p.colour     = track->getColour();
        undoManager->perform(new EditActions::ClipAddAction(
            lane, p, track->getFormatManager(), track->getThumbnailCache(), editChangeCb));
    }
    clearAllSelections();
    repaint();
}

void TimelineView::showStripSilenceDialog(const ClipRef& ref)
{
    if (!ref.valid()) return;

    class StripDlg : public juce::Component
    {
    public:
        juce::Label thresholdLabel, minSilenceLabel, padBeforeLabel, padAfterLabel, fadeLabel;
        juce::Slider thresholdSlider, minSilenceSlider, padBeforeSlider, padAfterSlider, fadeSlider;
        juce::TextButton applyBtn, cancelBtn;
        std::function<void(float thrDb, double minSilenceMs,
                           double padBeforeMs, double padAfterMs, double fadeMs)> onApply;

        StripDlg()
        {
            auto setupLabel = [this](juce::Label& l, juce::String txt) {
                l.setText(txt, juce::dontSendNotification);
                l.setColour(juce::Label::textColourId, juce::Colours::white);
                l.setFont(juce::FontOptions(12.0f));
                addAndMakeVisible(l);
            };
            auto setupSlider = [this](juce::Slider& s, double minV, double maxV, double interval,
                                       double init, const juce::String& suffix) {
                s.setRange(minV, maxV, interval);
                s.setValue(init, juce::dontSendNotification);
                s.setTextValueSuffix(suffix);
                s.setSliderStyle(juce::Slider::LinearHorizontal);
                s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 22);
                s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff3a3a3a));
                s.setColour(juce::Slider::textBoxTextColourId,       juce::Colours::white);
                s.setColour(juce::Slider::textBoxOutlineColourId,    juce::Colour(0xff555555));
                s.setColour(juce::Slider::trackColourId,             juce::Colour(0xff6a90c0));
                addAndMakeVisible(s);
            };
            setupLabel(thresholdLabel,  tr(u8"閾値 (dB)"));
            setupLabel(minSilenceLabel, tr(u8"最短無音時間"));
            setupLabel(padBeforeLabel,  tr(u8"前パディング"));
            setupLabel(padAfterLabel,   tr(u8"後パディング"));
            setupLabel(fadeLabel,       tr(u8"境界フェード"));
            setupSlider(thresholdSlider,  -60.0,  -20.0,  1.0,  -40.0, " dB");
            setupSlider(minSilenceSlider, 100.0, 2000.0, 50.0, 300.0, " ms");
            setupSlider(padBeforeSlider,    0.0,  500.0, 10.0,  50.0, " ms");
            setupSlider(padAfterSlider,     0.0,  500.0, 10.0,  50.0, " ms");
            setupSlider(fadeSlider,         0.0,   50.0,  1.0,   5.0, " ms");

            applyBtn.setButtonText(tr(u8"適用"));
            applyBtn.onClick = [this] {
                if (onApply)
                    onApply((float)thresholdSlider.getValue(),
                            minSilenceSlider.getValue(),
                            padBeforeSlider.getValue(),
                            padAfterSlider.getValue(),
                            fadeSlider.getValue());
                if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                    dw->exitModalState(1);
            };
            addAndMakeVisible(applyBtn);

            cancelBtn.setButtonText(tr(u8"キャンセル"));
            cancelBtn.onClick = [this] {
                if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                    dw->exitModalState(0);
            };
            addAndMakeVisible(cancelBtn);

            setSize(440, 280);
        }
        void resized() override
        {
            const int labelW = 110;
            int y = 14;
            auto row = [&](juce::Label& l, juce::Slider& s) {
                l.setBounds(14, y, labelW, 24);
                s.setBounds(14 + labelW, y, getWidth() - 28 - labelW, 24);
                y += 30;
            };
            row(thresholdLabel,  thresholdSlider);
            row(minSilenceLabel, minSilenceSlider);
            row(padBeforeLabel,  padBeforeSlider);
            row(padAfterLabel,   padAfterSlider);
            row(fadeLabel,       fadeSlider);
            cancelBtn.setBounds(getWidth() - 220, getHeight() - 40, 100, 28);
            applyBtn .setBounds(getWidth() - 114, getHeight() - 40, 100, 28);
        }
        void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2a2a2a)); }
    };

    auto* dlg = new StripDlg();
    dlg->onApply = [this, origRef = ref](float thrDb, double minMs,
                                          double padBeforeMs, double padAfterMs, double fadeMs)
    {
        ClipRef ref = origRef;
        if (!ref.valid()) return;
        // ダイアログを開いている間もグローバルキー (R の録音 = パンチインのトリム等) や
        // 自動処理でクリップが消える/別のレーンへ移ることがある。今の所在を引き直し、
        // 無ければ何もしない (消えたクリップを触らない)
        {
            ClipRef now;
            for (int ti = 0; ti < trackManager.getTrackCount() && ! now.valid(); ++ti)
                if (auto* t = trackManager.getTrack(ti))
                    for (int li = 0; li < t->getLaneCount() && ! now.valid(); ++li)
                        if (auto* l = t->getLane(li))
                            for (auto& cp : l->clips)
                                if (cp.get() == ref.clip)
                                {
                                    now.track = t; now.lane = l; now.clip = ref.clip;
                                    now.trackIdx = ti; now.laneIdx = li;
                                    break;
                                }
            if (! now.valid()) return;
            ref = now;
        }
        const double padBefore = padBeforeMs / 1000.0;
        const double padAfter  = padAfterMs  / 1000.0;
        const double fadeSecs  = fadeMs      / 1000.0;
        const double minSilence = minMs      / 1000.0;
        const float  thrLinear = juce::Decibels::decibelsToGain(thrDb);

        auto silence = SilenceDetector::detect(ref.clip->getFile(),
                                                ref.clip->getFileOffset(),
                                                ref.clip->getDuration(),
                                                thrLinear, minSilence,
                                                ref.track->getFormatManager());
        if (silence.empty())
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::InfoIcon)
                .withTitle(tr(u8"無音区間なし"))
                .withMessage(tr(u8"指定条件で無音区間は見つかりませんでした。"))
                .withButton("OK", 0), nullptr);
            return;
        }
        auto keep = SilenceDetector::regionsToKeep(silence, ref.clip->getDuration(),
                                                    padBefore, padAfter);
        if (keep.empty())
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle(tr(u8"全体が無音"))
                .withMessage(tr(u8"クリップ全体が無音と判定されました。実行を中止します。"))
                .withButton("OK", 0), nullptr);
            return;
        }

        std::vector<EditActions::StripSilenceAction::Segment> segs;
        segs.reserve(keep.size());
        for (auto& r : keep) segs.push_back({ r.start, r.end });

        auto runAction = [this, ref, segs = std::move(segs), fadeSecs]() mutable
        {
            if (undoManager)
            {
                undoManager->beginNewTransaction();
                undoManager->perform(new EditActions::StripSilenceAction(
                    ref.lane, ref.clip, std::move(segs), fadeSecs,
                    ref.track->getFormatManager(),
                    ref.track->getThumbnailCache(),
                    editChangeCb, editBeforeChangeCb));
            }
            clearAllSelections();
            repaint();
        };

        runAction();
    };

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(dlg);
    opts.dialogTitle = tr(u8"無音区間をカット");
    opts.dialogBackgroundColour = juce::Colour(0xff2a2a2a);
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = false;
    opts.launchAsync();
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "TimelineView.h"
#include "../AppColours.h"
#include "../Audio/ImportFormats.h"
#include "../Edit/MidiClipCommands.h"
#include "../Localisation.h"
#include "../Tracks/MidiClip.h"
#include "RulerRangeMath.h"
#include <set>

TimelineView::TimelineView(TrackManager& tm) : scene(tm)
{
    setOpaque(true);   // paint が全部を塗る
    layout.area = [this]
    {
        return getLocalBounds().withTrimmedTop(ruler.getDesiredHeight()).withTrimmedRight(kBarSpace).withTrimmedBottom(kBarSpace);
    };
    scene.repaint      = [this] { repaint(); };
    scene.tracksChanged = [this] { refresh(); };
    scene.beatsInBar   = [this](int bar1) { int beats = 4, unit = 4; ruler.getMeterAtBar1(bar1, beats, unit); return beats; };

    selection.onChanged = [this] { if (onSelectionChanged) onSelectionChanged(); };
    selection.onCleared = [this]   // 消えたクリップを指したままにしない。次にマウスが動いた時に決め直す
    {
        scene.hoveredClip = nullptr;
        scene.hoveredGrip = ClipGrip::None;
    };
    edit.onRedraw            = [this] { repaint(); };
    edit.onFilesChanged      = [this] { if (onWaveformRefreshNeeded) onWaveformRefreshNeeded(); };
    edit.onMidiWillBeRemoved = [this](MidiClip* c) { if (onMidiClipWillBeRemoved) onMidiClipWillBeRemoved(c); };
    edit.onMidiNotesChanged  = [this](MidiClip* c) { if (onMidiClipContentChanged) onMidiClipContentChanged(c); };
    edit.onMidiReplaced      = [this] { selection.refreshMidi(); };

    ruler.onSeek = [this](double secs)
    {
        setPlayheadPosition(secs);
        if (onSeek) onSeek(secs);
    };
    ruler.onZoomDragged = [this](double pixelsPerBeat, double secs, int x)
    {
        zoomAround(pixelsPerBeat, secs, x);
        deferWavesWhileZooming();
    };
    addAndMakeVisible(ruler);

    for (auto* bar : { &hScrollBar, &vScrollBar })
    {
        bar->setColour(juce::ScrollBar::backgroundColourId, AppColours::panelBg);
        bar->setColour(juce::ScrollBar::thumbColourId,      AppColours::separator);
        bar->addListener(this);
        addAndMakeVisible(bar);
    }

    const auto addButton = [this](juce::TextButton& b, const juce::String& tip, std::function<void()> action)
    {
        b.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
        b.setColour(juce::TextButton::textColourOffId, AppColours::text);
        b.setWantsKeyboardFocus(false);
        b.setTooltip(tip);
        b.onClick = std::move(action);
        addAndMakeVisible(b);
    };
    addButton(hZoomOutBtn,   tr(u8"横方向を縮小 (再生バー中心)"),   [this] { zoomByButton(-1.0); });
    addButton(hZoomInBtn,    tr(u8"横方向を拡大 (再生バー中心)"),   [this] { zoomByButton(+1.0); });
    addButton(hZoomResetBtn, tr(u8"横ズームをリセット (全体表示)"), [this] { zoomToFitAll(); });
    addButton(vZoomOutBtn,   tr(u8"波形振幅を縮小"),               [this] { zoomWaves(-1.0); });
    addButton(vZoomInBtn,    tr(u8"波形振幅を拡大"),               [this] { zoomWaves(+1.0); });
    addButton(vZoomResetBtn, tr(u8"波形振幅をリセット"),           [this] { resetWaveZoom(); });
}

TimelineView::~TimelineView()
{
    hScrollBar.removeListener(this);
    vScrollBar.removeListener(this);
}

//==============================================================================
void TimelineView::setAppSettings(const AppSettings& s)
{
    scene.settings = s;
    ruler.setUseMarkerColors(s.useMarkerColors);
    ruler.setMeter(s.meterNumerator, s.meterDenominator);
    ruler.setMeterChanges(s.meterChanges);
    ruler.setBpmChanges(s.bpmChanges);
    repaint();
}

void TimelineView::setBpm(double bpm)
{
    layout.bpm = bpm;
    ruler.setBpm(bpm);
    ruler.setPlayheadX(layout.widthOf(scene.playheadSecs));   // ルーラーは再生バーを px で持つので、渡し直す
    repaint();
}

void TimelineView::setTimeStretchEnabled(bool on)
{
    scene.timeStretch = on;
    if (! on && (scene.heldGrip == ClipGrip::StretchLeft || scene.heldGrip == ClipGrip::StretchRight)) hold(nullptr);
    repaint();
}

void TimelineView::refresh()
{
    selection.refresh();
    selection.refreshMidi();
    vScrollBar.setRangeLimits(0.0, (double) scrollableHeight());
    vScrollBar.setCurrentRange(layout.scrollY, getHeight() - ruler.getDesiredHeight() - kBarSpace);
    repaint();
}

void TimelineView::clearSelectionsAfterExternalEdit()
{
    clipName.close(false);
    selection.clear();
    repaint();
}

void TimelineView::abortMouseDragForExternalEdit()
{
    hold(nullptr);
    clearSelectionsAfterExternalEdit();
}

void TimelineView::setMidiRecordingIndicator(bool active, double from)
{
    scene.midiRecordingFrom = active ? std::optional<double>(from) : std::nullopt;
    repaint();
}

void TimelineView::setAraAnalysing(std::map<juce::String, float> progress)
{
    const auto shown = [](const std::map<juce::String, float>& m)   // 画面に出る形 (整数の %)
    {
        std::map<juce::String, int> percents;
        for (auto& [file, done] : m) percents[file] = done < 0.0f ? -1 : juce::roundToInt(done * 100.0f);
        return percents;
    };
    const bool changed = shown(progress) != shown(scene.araAnalysing);
    scene.araAnalysing = std::move(progress);
    if (changed) repaint();
}

//==============================================================================
void TimelineView::setSelectionRange(double start, double end, bool active)
{
    range.start  = start;
    range.end    = end;
    range.active = active;
    if (range.exists()) selection.setMidi(range.midiInside());   // 範囲を縮めれば外れる
    repaint();
    selection.notify();
}

bool TimelineView::moveSelectionFocusLane(int delta)
{
    if (! range.moveRow(delta)) return false;
    repaint();
    return true;
}

bool TimelineView::getRangeForRulerFromSelection(double& start, double& end) const
{
    return RulerRangeMath::rangeForRuler(range.exists(), range.start, range.end, selection.spans(), start, end);
}

std::vector<int> TimelineView::getInvolvedTrackIndices() const
{
    std::set<int> found;
    for (auto& r : selection.clips()) found.insert(r.trackIdx);
    for (auto& r : selection.midi())  found.insert(scene.tracks.indexOf(r.track));
    int first = 0, last = 0;
    if (range.exists() && range.trackSpan(first, last))
        for (int t = first; t <= last; ++t) found.insert(t);
    found.erase(-1);
    return { found.begin(), found.end() };
}

//==============================================================================
void TimelineView::mergeSelectedMidiClips(Track& track) { MidiClipCommands::merge(session, track); }

void TimelineView::quantizeMidiClip(MidiClip& clip)
{
    if (scene.hasGrid()) MidiClipCommands::quantize(session, clip, [this](double secs) { return scene.snap(secs); });
}

bool TimelineView::placeRecordedMidiClip(Track* track, const std::vector<juce::MidiMessage>& events, double stopPos, bool newTransaction)
{
    // 先頭 = 最初のノートを含む小節の頭、末尾 = 最後のノートの終わりを含む小節の次の頭 (境目ちょうどはそのまま)
    const auto barsAround = [this](double from, double to)
    {
        const double start = ruler.barStartSecs(ruler.barAtTime(from));
        return std::make_pair(start, ruler.barStartSecs(ruler.barAtTime(juce::jmax(start, to) - 1e-6) + 1));
    };
    return track != nullptr && MidiClipCommands::placeRecorded(session, *track, events, stopPos, barsAround,
                                                               newTransaction ? ClipEditor::Step::New : ClipEditor::Step::Same);
}

//==============================================================================
void TimelineView::setPlayheadPosition(double secs)
{
    if (std::abs(secs - scene.playheadSecs) < 1e-4) return;
    const int before = (int) layout.xOf(scene.playheadSecs), now = (int) layout.xOf(secs);
    scene.playheadSecs = secs;
    ruler.setPlayheadX(layout.widthOf(secs));
    const int left = juce::jmin(before, now) - 2;
    repaint(left, 0, juce::jmax(before, now) + 3 - left, getHeight());   // 前と今の位置を覆う縦の帯だけ
}

void TimelineView::repaintTimeRange(double from, double to)
{
    const int a = (int) layout.xOf(from) - 2, b = (int) layout.xOf(to) + 3, left = juce::jmin(a, b);
    repaint(left, 0, juce::jmax(1, juce::jmax(a, b) - left), getHeight());
}

void TimelineView::repaintInRow(int trackIdx, double from, double to)
{
    const auto area = layout.area();
    const auto row  = layout.trackSpan(trackIdx);
    const int  left = juce::jmax(area.getX(), (int) layout.xOf(from) - 2), right = juce::jmin(area.getRight(), (int) layout.xOf(to) + 6);
    if (right > left && row.height > 0) repaint(left, row.top, right - left, row.height);
}

void TimelineView::repaintRecordingArea()
{
    for (int i = 0; i < scene.tracks.getTrackCount(); ++i)
    {
        auto& t = *scene.tracks.getTrack(i);
        if (t.hasLiveRecording())   // 溜まった長さも見る (補正の向きによっては、再生バーより先まで描く)
        {
            const double start = t.getRecordingStartPos();
            const double filled = t.getLiveBuffer().getDurationSeconds(scene.sampleRate) - t.getLiveBufferLeadSecs();
            repaintInRow(i, start, start + juce::jmax(0.0, scene.playheadSecs - start, filled));
        }
        if (scene.midiRecordingFrom && t.isMidiTrack() && t.isRecArmed())
            repaintInRow(i, *scene.midiRecordingFrom, scene.playheadSecs);
    }
}

// 1 秒に 20 回の repaintRecordingArea だけだと、滑らかに進む再生バーに波形の先端がカクついて付いてくる。
// 幅は、遅れの補正 (手動 ±300ms + 機器の往復) と 20 回分の間隔を余裕を持って覆う
void TimelineView::repaintLiveLeadingEdge()
{
    constexpr double kEdgeSecs = 0.5;
    for (int i = 0; i < scene.tracks.getTrackCount(); ++i)
        if (const auto& t = *scene.tracks.getTrack(i); t.hasLiveRecording())
        {
            const double start = t.getRecordingStartPos(), end = juce::jmax(start, scene.playheadSecs);
            repaintInRow(i, juce::jmax(start, end - kEdgeSecs), end);
        }
}

void TimelineView::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::trackBg);
    painter.paint(g, getLocalBounds(), gesture.get());

    if (const auto area = layout.area(); cutLineX && area.contains(*cutLineX, area.getCentreY()))
    {
        const float x = (float) *cutLineX, top = (float) area.getY();
        g.setColour(juce::Colour(0xffffe066).withAlpha(0.9f));
        g.drawLine(x, top, x, (float) area.getBottom(), 1.5f);
        g.fillEllipse(x - 3.0f, top + 4.0f, 6.0f, 6.0f);
    }
    if (gesture != nullptr) gesture->paintOnTop(g);
}

void TimelineView::resized()
{
    constexpr int kBar = 12, kButton = kBarSpace;
    auto b = getLocalBounds();
    ruler.setBounds(b.removeFromTop(ruler.getDesiredHeight()).withTrimmedRight(kButton));

    auto right   = b.removeFromRight(kButton);
    auto buttons = right.removeFromBottom(kButton * 3 + kBar).withTrimmedBottom(kBar);
    for (auto* button : { &vZoomInBtn, &vZoomOutBtn, &vZoomResetBtn }) button->setBounds(buttons.removeFromTop(kButton));
    vScrollBar.setBounds(right);

    auto bottom = b.removeFromBottom(kButton);
    buttons = bottom.removeFromRight(kButton * 3);
    for (auto* button : { &hZoomOutBtn, &hZoomInBtn, &hZoomResetBtn }) button->setBounds(buttons.removeFromLeft(kButton));
    hScrollBar.setBounds(bottom.withSizeKeepingCentre(bottom.getWidth(), kBar));

    ruler.setPixelsPerBeat(layout.pixelsPerBeat);
    ruler.setPlayheadX(layout.widthOf(scene.playheadSecs));
    ruler.setScrollX(layout.scrollX);

    // 横に動かせるのは、曲の終わりから 30 秒先まで。短い曲でも 5 分は動かせる
    hScrollBar.setRangeLimits(0.0, layout.widthOf(juce::jmax(300.0, scene.tracks.getContentEndSeconds() + 30.0)));
    hScrollBar.setCurrentRange(layout.scrollX, b.getWidth());
    vScrollBar.setRangeLimits(0.0, (double) scrollableHeight());
    vScrollBar.setCurrentRange(layout.scrollY, b.getHeight());
}

//==============================================================================
bool TimelineView::isInterestedInFileDrag(const juce::StringArray& files)
{
    return std::any_of(files.begin(), files.end(), [](auto& f) { return ImportFormats::isAudioFile(f) || ImportFormats::isMidiFile(f); });
}

void TimelineView::filesDropped(const juce::StringArray& files, int x, int y)
{
    // 音声を置けるトラックの上でなければ、新しいトラックにする。小節バーの上もそうする (縦にスクロールしていると、
    // 小節バーの裏に隠れたトラックに入ってしまう)
    const auto area = layout.area();
    const auto row  = y >= area.getY() && y < area.getBottom() ? layout.rowAt(y) : std::nullopt;
    const auto* track = row ? scene.tracks.getTrack(row->track) : nullptr;
    const int  target = track != nullptr && ! track->isFolderTrack() && ! track->isAppCaptureTrack() ? row->track : -1;
    const double secs = scene.snap(juce::jmax(0.0, layout.timeAt(x)));

    juce::Array<juce::File> audio;   // まとめて渡す (変換の窓を 1 つにする)。取り込めないファイルは黙って除く
    for (const juce::File file : files)
    {
        if (! file.existsAsFile()) continue;
        if (ImportFormats::isMidiFile(file.getFullPathName()))       { if (onImportMidi) onImportMidi(file, secs); }
        else if (ImportFormats::isAudioFile(file.getFullPathName())) audio.add(file);
    }
    if (! audio.isEmpty() && onImportAudioFiles) onImportAudioFiles(audio, secs, target);
    repaint();
}

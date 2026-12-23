// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#pragma once
#include <JuceHeader.h>
#include <vector>
#include "../AppSettings.h"
#include "../Tracks/Marker.h"

// タイムラインの上の目盛り。上から マーカー / テンポ / 拍子 / 小節番号 / 時刻 の 5 行。
// マーカー・テンポ変更・拍子変更の一覧はここで直接編集し、曲への反映と Undo の記録は持ち主 (MainComponent) に任せる。
class TimelineRuler : public juce::Component
{
public:
    TimelineRuler();

    // ── 表示する内容 ──
    void setBpm(double bpm)              { currentBpm = bpm;       repaint(); }
    void setMeter(int num, int den)      { firstMeter = { num, den }; repaint(); }
    void setBpmChanges(const std::vector<BpmChange>& list)     { bpmChanges = list;   repaint(); }
    void setMeterChanges(const std::vector<MeterChange>& list) { meterChanges = list; repaint(); }
    void setMarkers(const std::vector<Marker>&);   // 時刻順に並べ直して持つ
    const std::vector<Marker>& getMarkers() const { return markers; }
    void setUseMarkerColors(bool on)     { useMarkerColors = on;   repaint(); }
    void setLoopRange(double startSecs, double endSecs, bool active);

    // ── 表示する場所 ──
    void   setPixelsPerBeat(double ppb)  { pixelsPerBeat = ppb;    repaint(); }
    void   setScrollX(double x)          { scrollX = x;            repaint(); }
    void   setPlayheadX(double newX);
    double getPlayheadX() const          { return playheadX; }

    // ── 行の表示 (小節番号と時刻は隠せる) ──
    void setTimeRowVisible(bool on)      { timeRowVisible = on;    repaint(); }
    void setBarsRowVisible(bool on)      { barsRowVisible = on;    repaint(); }
    bool isTimeRowVisible() const        { return timeRowVisible; }
    bool isBarsRowVisible() const        { return barsRowVisible; }
    int  getDesiredHeight() const        { return rowSpan(Row::time).bottom(); }

    // ── 小節と時刻 (小節番号は 1 から) ──
    void   getMeterAtBar1(int bar1, int& outNum, int& outDen) const;
    double barStartSecs(int bar1) const;
    int    barAtTime(double secs) const;   // その時刻を含む小節
    double bpmAt(double secs) const;

    // ── Undo の記録 ──
    // begin と commit の間の変更を 1 回分として、前後の一覧を持ち主に渡す (ドラッグは押してから離すまで)
    struct EditLists
    {
        std::vector<Marker>      markers;
        std::vector<BpmChange>   bpmChanges;
        std::vector<MeterChange> meterChanges;
    };
    void beginMusicEdit();
    void commitMusicEdit();
    std::function<void(const EditLists& before, const EditLists& after)> onMusicEditCommitted;

    // ── 操作の知らせ ──
    std::function<void(double)>          onSeek;
    std::function<void(double newPixelsPerBeat, double centreSecs, int centreX)> onZoomDragged;
    std::function<void(double, double)>  onSetLoopRange;
    std::function<void()>                onClearLoop;

    std::function<void(double)>          onAddMarker;
    std::function<void(int)>             onEditMarkerName;
    std::function<void()>                onClearMarkers;
    std::function<void(bool)>            onToggleMarkerColors;

    std::function<void(double)>          onEditBpm;     // Cmd+クリック (スナップ後の時刻)
    std::function<void(int)>             onEditMeter;   // Cmd+クリック (小節番号)
    std::function<void(const std::vector<BpmChange>&)>   onBpmChangesUpdated;
    std::function<void(const std::vector<MeterChange>&)> onMeterChangesUpdated;

    std::function<void(bool)>            onTimeRowVisibilityChanged;
    std::function<void(bool)>            onBarsRowVisibilityChanged;

    // ── 持ち主への問い合わせ ──
    std::function<double(double)>        onSnapTime;
    // テンポの旗のスナップ。拍の位置は渡した一覧で決める (旗を動かす時は、動かしている旗自身を除いて渡す)
    std::function<double(double, const std::vector<BpmChange>&)> onSnapTimeForBpm;
    std::function<bool()>                isTempoLocked;   // true の間 (録音中) はテンポと拍子を変えない

    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseEnter(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;

private:
    // ── 位置の計算 (描画とクリックの判定で共通) ──
    enum class Row { marker, tempo, meter, bars, time };
    struct Span { int y, h; int bottom() const { return y + h; } bool has(int py) const { return py >= y && py < bottom(); } };
    Span   rowSpan(Row) const;
    double timeToX(double secs) const;
    double xToSeconds(int x) const;
    double snapped(double secs) const { return onSnapTime ? onSnapTime(secs) : secs; }

    // クリックした所にある旗。kind = 何の一覧の、index = 何番目
    enum class FlagKind { none, marker, tempo, meter };
    struct Flag { FlagKind kind { FlagKind::none }; int index { -1 }; bool hit() const { return kind != FlagKind::none; } };
    Flag flagAt(int x, int y) const;
    int  loopHandleAt(int x, int y) const;   // 1 = 左端 / 2 = 右端 / 0 = 外

    // ── 描画 (1 行 = 1 関数) ──
    void drawRowLines(juce::Graphics&) const;
    void drawBars(juce::Graphics&) const;
    void drawBarsRow(juce::Graphics&, int bar, double x, double width, const std::vector<double>& beatTimes) const;
    void drawTempoRow(juce::Graphics&) const;
    void drawMeterRow(juce::Graphics&) const;
    void drawLoopRange(juce::Graphics&) const;
    void drawMarkerRow(juce::Graphics&) const;

    // ── メニュー ──
    void showMenuAt(int x, int y);
    void showMarkerMenu(int index);
    template <typename Change> void showDeleteMenu(const juce::String& text, std::vector<Change>& list, int index,
                                                   std::function<void(const std::vector<Change>&)>& updated);
    void showCommonMenu(double secs);

    // ── ドラッグ ──
    // undecided = 押しただけ。縦に動けば zoom、横なら loop、動かさずに離せばその位置へ再生位置を移す
    // (押した時に移すと、拡大縮小のつもりのドラッグで再生中の位置が飛ぶ)
    enum class Drag { none, undecided, zoom, loop, flag, loopStart, loopEnd };
    void beginSeekDrag(const juce::MouseEvent&);
    void addAt(const juce::MouseEvent&);   // Cmd+クリック
    void dragFlag(int x);
    void dragTempoFlag(int x);
    void dragMeterFlag(int x);
    void dragMarker(int x);
    void dropOthersUnderFlag();
    bool tempoLocked() const { return isTempoLocked && isTempoLocked(); }

    Drag             drag { Drag::none };
    Flag             held;                    // drag == flag の時、動かしている旗
    juce::Point<int> pressedAt;
    bool             pastJitter { false };    // クリックの手ぶれより大きく動かした
    double           pressedSecs { 0.0 };     // スナップした後
    double           zoomFromPpb { 80.0 }, zoomCentreSecs { 0.0 };

    struct Meter { int num { 4 }, den { 4 }; };
    double                   currentBpm { 120.0 };   // 曲頭のテンポ。横の位置はこれだけで決まる
    Meter                    firstMeter;
    std::vector<BpmChange>   bpmChanges;
    std::vector<MeterChange> meterChanges;
    std::vector<Marker>      markers;
    bool   useMarkerColors { true }, timeRowVisible { true }, barsRowVisible { true };
    double pixelsPerBeat { 80.0 }, scrollX { 0.0 }, playheadX { 0.0 };
    double loopStart { 0.0 }, loopEnd { 0.0 };
    bool   loopActive { false };

    EditLists editLists() const { return { markers, bpmChanges, meterChanges }; }
    std::optional<EditLists> beforeEdit;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineRuler)
};

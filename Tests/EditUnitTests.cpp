// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 編集の部品 (位置の計算・範囲選択・クリップの選択・テンポと拍子の変更) のユニットテスト。
// 画面を作らずに、部品だけを動かす。expect は ASCII。

#include <JuceHeader.h>
#include "../Source/Edit/MusicEditor.h"
#include "../Source/UI/TimelineLayout.h"

class EditUnitTests : public juce::UnitTest
{
public:
    EditUnitTests() : juce::UnitTest("EditUnits", "Edit") {}

    void runTest() override
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const juce::File wav = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("no_such_file.wav");

        beginTest("layout: time and x go back and forth");
        {
            TrackManager   tracks(formats);
            TimelineLayout layout(tracks);
            layout.bpm = 90.0; layout.pixelsPerBeat = 64.0; layout.scrollX = 321.0;
            for (const double t : { 0.0, 0.5, 12.345, 600.0 }) expectWithinAbsoluteError(layout.timeAt(layout.xOf(t)), t, 1e-9);
        }

        beginTest("layout: rows, take lanes and closed folders");
        {
            TrackManager   tracks(formats);
            TimelineLayout layout(tracks);
            layout.area = [] { return juce::Rectangle<int>(0, 40, 800, 600); };
            expect(! layout.rowAt(100) && ! layout.nearestRow(100), "no track");

            auto* folder = tracks.addFolderTrack();
            auto* inside = tracks.addTrack("inside");
            auto* last   = tracks.addTrack("last");
            inside->setFolderParent(folder);
            last->ensureLane(2);
            last->setLanesCollapsed(false);

            // 上から順に隙間なく並び、どの行も自分の高さの中で見つかる
            int y = 40;
            for (int t = 0; t < tracks.getTrackCount(); ++t)
                for (int l = 0; l < tracks.getTrack(t)->getVisibleLaneCount(); ++l)
                {
                    const auto span = layout.laneSpan(t, l);
                    expectEquals(span.top, y);
                    for (const int at : { span.top, span.bottom() - 1 })
                    {
                        const auto row = layout.rowAt(at);
                        expect(row.has_value() && row->track == t && row->lane == l, "row at " + juce::String(at));
                    }
                    y = span.bottom();
                }
            expectEquals(last->getVisibleLaneCount(), 3);
            expect(! layout.rowAt(39) && ! layout.rowAt(y), "outside");
            expect(layout.nearestRow(-500) == TimelineLayout::Row { 0, 0 });
            expect(layout.nearestRow(y + 500) == TimelineLayout::Row { 2, 2 });

            const int before = layout.trackSpan(2).top;
            layout.scrollY = 25;
            expectEquals(layout.trackSpan(2).top, before - 25);
            folder->setFolderOpen(false);
            expectEquals(layout.trackSpan(1).height, 0);
            expect(layout.trackSpan(2).top < before - 25, "closing the folder moves the next track up");
        }

        beginTest("layout: the clip in front is the one that is hit");
        {
            TrackManager   tracks(formats);
            TimelineLayout layout(tracks);
            layout.area = [] { return juce::Rectangle<int>(0, 0, 800, 600); };
            auto* track = tracks.addTrack("a");
            auto* back  = track->addClipToLane0(wav, 0.0, 3.0);
            auto* front = track->addClipToLane0(wav, 2.0, 2.0);
            const int y = 20;
            expect(layout.clipAt((int) layout.xOf(1.0), y).clip == back);
            expect(layout.clipAt((int) layout.xOf(2.5), y).clip == front, "overlap");
            expect(! layout.clipAt((int) layout.xOf(4.5), y).valid());

            ClipSelection selection(tracks);
            const auto a = ClipLookup::locate(tracks, back), b = ClipLookup::locate(tracks, front);
            selection.toggle(a);
            selection.toggle(b);
            expect(selection.contains(back) && selection.contains(front));
            selection.toggle(b);
            expect(! selection.contains(front));
            selection.toggle(b);
            auto& clips = track->getLane(0)->clips;
            clips.erase(clips.begin());                   // back が消えた
            selection.refresh();
            expectEquals((int) selection.clips().size(), 1);
            expect(selection.primary.clip == front, "the remaining clip becomes the primary one");
            expect(! ClipLookup::locate(tracks, back).valid());
        }

        beginTest("range: only the rows that can be seen");
        {
            TrackManager tracks(formats);
            tracks.addTrack("a")->ensureLane(2);
            auto* folder = tracks.addFolderTrack();
            auto* inside = tracks.addTrack("inside");
            auto* last   = tracks.addTrack("last");
            juce::ignoreUnused(last);
            inside->setFolderParent(folder);
            tracks.getTrack(0)->setLanesCollapsed(false);

            RangeSelection range(tracks);
            expectEquals((int) range.lanes().size(), 6, "no row: everything");
            range.setRow({ 0, 1 });
            range.extendTo({ 3, 0 });
            expectEquals((int) range.rows().size(), 5);   // テイク 1・2、フォルダ、中のトラック、最後
            folder->setFolderOpen(false);
            expectEquals((int) range.rows().size(), 4);
            tracks.getTrack(0)->setLanesCollapsed(true);
            expectEquals((int) range.rows().size(), 3);
            tracks.getTrack(0)->setLanesCollapsed(false);

            range.setRow({ 0, 1 });
            expect(range.moveRow(1) && range.row().lane == 2);
            expect(! range.moveRow(1), "bottom");
            expect(! range.coversTrack(0), "no time range yet");
            range.start = 1.0; range.end = 2.0;
            expect(range.coversTrack(0) && ! range.coversTrack(3));
        }

        beginTest("music: tempo, meter and markers are one undo each");
        {
            AppSettings         song;
            juce::UndoManager   undo;
            std::vector<Marker> markers { Marker { 1.0, "A" } };
            bool recording = false;
            int  refused   = 0;
            MusicEditor music(song, undo);
            music.getMarkers  = [&] { return markers; };
            music.onChanged   = [&](const MusicState& s) { markers = s.markers; };
            music.isRecording = [&] { return recording; };
            music.onRefused   = [&] { ++refused; };

            const auto original = music.now();
            music.setBpm(song.initialBpm);
            expect(! undo.canUndo(), "nothing changed");

            music.setBpm(150.0);
            expectEquals(music.getBpm(), 150.0);
            music.setBpmAt(8.0, 90.0);
            music.setBpmAt(4.0, 100.0);                   // 後から前の位置へ
            music.setBpmAt(8.0, 95.0);                    // 同じ位置は置き換え
            expectEquals((int) song.bpmChanges.size(), 2);
            expectEquals(song.bpmChanges[0].timeSec, 4.0);
            expectEquals(song.bpmChanges[1].bpm, 95.0);
            music.setMeterAt(1, 3, 4);
            music.setMeterAt(5, 6, 8);
            expectEquals(song.meterNumerator, 3);
            expectEquals(song.meterChanges[0].barIndex, 4);
            music.clearMarkers();
            expect(markers.empty());

            recording = true;
            const auto during = music.now();
            music.setBpm(200.0);
            music.setBpmAt(2.0, 80.0);
            music.setMeterAt(2, 5, 4);
            expect(music.now() == during, "nothing may change while recording");
            expectEquals(refused, 3);
            recording = false;

            int steps = 0;
            while (undo.undo()) ++steps;
            expectEquals(steps, 7);
            expect(music.now() == original, "back to the original song");
        }
    }
};

static EditUnitTests editUnitTests;

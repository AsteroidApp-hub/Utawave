// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形・MIDI の上のマウス操作を、でたらめな場所・修飾キー・動かし方でたくさん試すテスト。
//   ・1 回の操作 (押す → 動かす → 離す) は Undo 1 回で元に戻り、Redo で同じ結果になる
//   ・何も変わらなかった操作は Undo に積まれない
//   ・どの操作でも、クリップが壊れた値 (曲頭より前・長さ 0・長すぎるフェード等) にならない
// UTAWAVE_MOUSE_SEEDS="開始,個数" で試す組を変えられる。
// UTAWAVE_MOUSE_TRACE=ファイル で、押す/動かす/離すたびの全状態と画面の指紋を書き出す。マウス処理を
// 作り直す時に、前と後で書き出したものを比べれば、動作が 1 つも変わっていないことを確かめられる。

#include <JuceHeader.h>
#include "../Source/UI/TimelineView.h"
#include "../Source/Tracks/TrackManager.h"
#include "../Source/Tracks/MidiClip.h"

namespace
{
using Mods = juce::ModifierKeys;

struct MouseScene
{
    juce::AudioFormatManager fmt;
    TrackManager             tm { fmt };
    juce::UndoManager        undo;
    TimelineView             tv { tm };
    juce::Component&         comp { tv };
    std::vector<std::unique_ptr<AudioClip>> deferred;   // 破棄を遅らせるクリップ (アプリでは再生側が持つ)
    juce::Random             r;
    juce::String             calls;                      // 画面の外へ伝えられたこと

    double rnd(double a, double b) { return a + (b - a) * r.nextDouble(); }

    explicit MouseScene(int seed) : r(seed)
    {
        fmt.registerBasicFormats();
        for (int i = 0; i < 6; ++i) tm.addTrack("T" + juce::String(i + 1));
        tm.getTrack(2)->setMidiTrack(true);
        tm.getTrack(3)->setFolderTrack(true);
        tm.getTrack(4)->setFolderParent(tm.getTrack(3));
        tm.getTrack(3)->setFolderOpen(r.nextInt(3) != 0);
        for (auto [t, lanes] : { std::pair<int, int> { 0, 3 }, { 1, 1 }, { 4, 1 }, { 5, 2 } })
            for (int l = 0; l < lanes; ++l) fill(t, l);
        tm.getTrack(0)->setLanesCollapsed(r.nextInt(4) == 0);
        tm.getTrack(5)->setLanesCollapsed(r.nextBool());
        for (double at = rnd(0.0, 1.0); at < 6.5;)
        {
            const double len = 0.5 * (1 + r.nextInt(4));
            auto* c = tm.getTrack(2)->addMidiClip(at, len);
            for (double on = 0.0; on < len - 0.1; on += 0.25)
            {
                c->getSequence().addEvent(juce::MidiMessage::noteOn (1, 60 + r.nextInt(12), (juce::uint8) 90), on);
                c->getSequence().addEvent(juce::MidiMessage::noteOff(1, 60), on + 0.2);
            }
            c->getSequence().updateMatchedPairs();
            at += len + (r.nextBool() ? 0.0 : rnd(0.0, 1.0));
        }
        AppSettings s;
        const SnapMode snaps[] = { SnapMode::Off, SnapMode::Quarter, SnapMode::Bar, SnapMode::Sixteenth };
        const ToolMode tools[] = { ToolMode::Click, ToolMode::Selection, ToolMode::Both, ToolMode::Both };
        s.snapMode = snaps[r.nextInt(4)];
        s.toolMode = tools[r.nextInt(4)];
        s.showClipGain = r.nextInt(3) == 0;
        s.playheadFollowsSelection = r.nextBool();
        s.autoCrossfade = r.nextBool();
        tv.setAppSettings(s);
        tv.setSwipeCompEnabled(r.nextInt(3) == 0);
        tv.setBpm(120.0);
        tv.setSize(1500, 900);
        tv.setHorizontalZoom(100.0);   // 1 秒 = 200px
        tv.setUndoManager(&undo);
        tv.setEditChangeCallback([this] { calls << "e"; });
        tv.setEditBeforeChangeCallback([this](std::vector<std::unique_ptr<AudioClip>>&& gone)
                                       { for (auto& c : gone) deferred.push_back(std::move(c)); calls << "d"; });
        tv.onSetSelectionRange = [this](double a, double b)
        { calls << "r" << juce::String(a, 9) << "," << juce::String(b, 9); tv.setSelectionRange(a, b, b > a + 0.001); };
        tv.onSeek             = [this](double t) { calls << "s" << juce::String(t, 9); };
        tv.onSelectionChanged = [this] { calls << "c"; };
        tv.onMidiClipWillBeRemoved  = [this](MidiClip*) { calls << "m"; };
        tv.onMidiClipContentChanged = [this](MidiClip*) { calls << "n"; };
        tv.onMoveClipToNewTrack = [this](const EditActions::ClipParams& p, bool stereo, Lane*, AudioClip*)
        { calls << "t" << juce::String(p.startPos, 9) << "/" << juce::String(p.fadeIn, 9) << "/" << juce::String(p.fadeOut, 9) << (stereo ? "S" : "M"); };
        tv.refresh();
    }

    void fill(int track, int lane)
    {
        auto* t = tm.getTrack(track);
        const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
        for (double at = rnd(0.0, 1.0); at < 6.5;)
        {
            const double len = rnd(0.3, 2.2);
            auto* c = t->ensureLane(lane)->addClip(temp.getChildFile(r.nextBool() ? "utawave_mouse_a.wav" : "utawave_mouse_b.wav"),
                                                   at, len, t->getFormatManager(), t->getThumbnailCache());
            c->setFileOffset(rnd(0.0, 3.0));
            c->setGain((float) rnd(0.3, 1.3));
            c->setName("clip " + juce::String(r.nextInt(100)));
            if (r.nextInt(3) == 0) c->setColour(juce::Colour(0xff000000u | (juce::uint32) r.nextInt(0xffffff)));
            if (r.nextInt(3) == 0) c->getGainPointsRW() = { { rnd(0.0, len * 0.4), (float) rnd(-12.0, 3.0) }, { rnd(len * 0.5, len), (float) rnd(-12.0, 3.0) } };
            if (r.nextInt(3) == 0) c->setFadeInSecs(rnd(0.0, len * 0.5));
            double next = at + len;
            switch (r.nextInt(4))
            {
                case 0:  next += rnd(0.05, 0.8); break;                              // すき間
                case 1:  { const double x = rnd(0.03, len * 0.45); next -= x; c->setFadeOutSecs(x); pendingFade = x; break; }   // クロスフェード
                case 2:  next -= rnd(0.05, len * 0.5); break;                        // 重なり
                default: break;                                                       // 接する
            }
            if (auto x = std::exchange(lastFade, pendingFade); x > 0.0) c->setFadeInSecs(x);
            pendingFade = 0.0;
            at = next;
        }
        lastFade = pendingFade = 0.0;
    }
    double pendingFade {}, lastFade {};

    juce::String state()
    {
        juce::String s;
        auto n = [](double v) { return juce::String(v, 12) + " "; };
        for (int t = 0; t < tm.getTrackCount(); ++t)
        {
            auto* track = tm.getTrack(t);
            for (int l = 0; l < track->getLaneCount(); ++l)
            {
                s << "\nT" << t << "L" << l;
                for (auto& c : track->getLane(l)->clips)
                {
                    s << "\n  " << c->getFile().getFileNameWithoutExtension() << " " << c->getName() << " " << n(c->getStartPosition()) << n(c->getDuration())
                      << n(c->getFileOffset()) << n(c->getFadeInSecs()) << n(c->getFadeOutSecs()) << n(c->getGain())
                      << (int) c->getFadeInCurve() << (int) c->getFadeOutCurve() << " " << (c->hasCustomColour() ? c->getColour().toString() : juce::String("-"));
                    for (auto& p : c->getGainPoints()) s << " (" << n(p.time) << n(p.dB) << ")";
                }
            }
            for (int m = 0; m < track->getMidiClipCount(); ++m)
            {
                auto* c = track->getMidiClip(m);
                s << "\n  midi " << n(c->getStartPosition()) << n(c->getDuration());
                for (auto* e : c->getSequence()) s << (int) e->message.getNoteNumber() << (e->message.isNoteOn() ? "+" : "-") << juce::String(e->message.getTimeStamp(), 9) << " ";
            }
        }
        return s;
    }
    juce::String selection()
    {
        juce::String s;
        for (int i : tv.getInvolvedTrackIndices()) s << i << ",";
        s << " focus " << tv.getSelectionFocusTrack() << "/" << tv.getSelectionFocusLane();
        return s;
    }
    juce::uint64 picture()
    {
        const auto img = tv.createComponentSnapshot(tv.getLocalBounds(), false, 0.5f);
        const juce::Image::BitmapData d(img, juce::Image::BitmapData::readOnly);
        juce::uint64 h = 1469598103934665603ull;
        for (int y = 0; y < d.height; ++y)
            for (int x = 0; x < d.width * d.pixelStride; ++x) h = (h ^ d.getLinePointer(y)[x]) * 1099511628211ull;
        return h;
    }

    // 掴みどころ (端・重なり・フェード・音量の線) が多い場所を多めに選ぶ
    juce::Point<float> somewhere()
    {
        const auto area = tv.getContentAreaForTests();
        if (r.nextInt(6) == 0) return { (float) r.nextInt(1500), (float) (area.getY() + r.nextInt(area.getHeight())) };
        const int t = r.nextInt(tm.getTrackCount());
        auto* track = tm.getTrack(t);
        if (track->getVisibleLaneCount() <= 0) return { (float) r.nextInt(1500), (float) (area.getY() + tm.getTrackY(t) + 3) };
        const int l = r.nextInt(track->getVisibleLaneCount());
        const int top = area.getY() + tm.getTrackY(t) + track->getLaneTop(l), h = track->getLaneRowHeight(l);
        const int inRow[] = { 3, 7, h / 4, h / 2, h * 7 / 10, h - 6 };
        const float y = (float) (top + inRow[r.nextInt(6)]);
        double start = rnd(0.0, 7.0), end = start + 1.0;
        if (track->isMidiTrack() && track->getMidiClipCount() > 0)
        {
            auto* c = track->getMidiClip(r.nextInt(track->getMidiClipCount())); start = c->getStartPosition(); end = c->getEndPosition();
        }
        else if (auto& clips = track->getLane(l)->clips; ! clips.empty())
        {
            auto* c = clips[(size_t) r.nextInt((int) clips.size())].get(); start = c->getStartPosition(); end = c->getEndPosition();
            if (r.nextInt(4) == 0) end = start + c->getFadeInSecs();
            if (r.nextInt(5) == 0 && ! c->getGainPoints().empty()) start = end = start + c->getGainPoints().front().time;
        }
        const double at = r.nextInt(3) == 0 ? rnd(start, end) : r.nextBool() ? start : end;
        return { (float) (at * 200.0 + r.nextInt(15) - 7), y };
    }
    juce::MouseEvent event(juce::Point<float> p, int mods)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, Mods(Mods::leftButtonModifier | mods),
                                0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &tv, &tv, now, pressedAt, now, 1, false);
    }
    juce::Point<float> pressedAt;
};
}

class TimelineMouseTests : public juce::UnitTest
{
public:
    TimelineMouseTests() : juce::UnitTest("Timeline mouse") {}

    void runTest() override
    {
        beginTest("many random presses, drags and releases");
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_MOUSE_SEEDS", "1,60"), ",", "");
        std::unique_ptr<juce::FileOutputStream> trace;
        if (const auto f = juce::SystemStats::getEnvironmentVariable("UTAWAVE_MOUSE_TRACE", {}); f.isNotEmpty())
        {
            juce::File(f).deleteFile();
            trace = std::make_unique<juce::FileOutputStream>(juce::File(f));
        }
        for (int i = 0; i < seeds[1].getIntValue(); ++i) run(seeds[0].getIntValue() + i, trace.get());
    }

private:
    void run(int seed, juce::FileOutputStream* trace)
    {
        MouseScene s(seed);
        const int mods[] = { 0, 0, 0, 0, Mods::shiftModifier, Mods::altModifier, Mods::commandModifier, Mods::commandModifier | Mods::shiftModifier };
        auto log = [&](const juce::String& what)
        {
            if (trace == nullptr) return;
            // 通知は種類と順番だけを見る (同じ通知が続けて何回来るかは、処理の分け方で変わる)
            juce::String calls;
            for (auto c : std::exchange(s.calls, {})) if (! calls.endsWithChar(c)) calls << juce::String::charToString(c);
            const auto now = s.state();
            *trace << "seed " << seed << " " << what << " undo " << s.undo.getUndoDescriptions().size() << " " << s.selection() << " calls " << calls << " "
                   << juce::String::toHexString((juce::int64) now.hashCode64()) << " " << juce::String::toHexString((juce::int64) s.picture()) << "\n";
            if (what.startsWith("up") || what == "start") *trace << now << "\n";
        };
        log("start");
        for (int step = 0; step < 25; ++step)
        {
            const auto before = s.state();
            const int  undoBefore = s.undo.getUndoDescriptions().size();
            const int  mod = mods[s.r.nextInt(8)];
            const auto from = s.somewhere();
            const int  moves = s.r.nextInt(4);
            const juce::String what = "seed " + juce::String(seed) + " step " + juce::String(step) + " mod " + juce::String(mod) + " at " + from.toString();
            s.calls = {};
            s.pressedAt = from;
            s.comp.mouseMove(s.event(from, mod));
            s.comp.mouseDown(s.event(from, mod));
            log("down " + juce::String(step));
            auto to = from;
            for (int i = 0; i < moves; ++i)
            {
                if (s.r.nextInt(4) == 0) to = from + juce::Point<float>((float) (s.r.nextInt(5) - 2), (float) (s.r.nextInt(3) - 1));   // 手ぶれ
                else                     to = { from.x + (float) (s.r.nextInt(600) - 300), s.r.nextBool() ? from.y : s.somewhere().y };
                s.comp.mouseDrag(s.event(to, s.r.nextInt(5) == 0 ? mod | Mods::commandModifier : mod));
                log("drag " + juce::String(step));
            }
            s.comp.mouseUp(s.event(to, mod));
            log("up " + juce::String(step));

            const auto after = s.state();
            const int  added = s.undo.getUndoDescriptions().size() - undoBefore;
            checkClips(s, what);
            // MIDI を描く操作 (Option+ドラッグ) は、同じ場所の同じ空クリップを描き直すと見た目が同じになる
            const bool redrawn = (mod & Mods::altModifier) != 0 && added == 1;
            if (after == before) expect(added == 0 || redrawn, what + ": nothing changed, but an undo step was added");
            else
            {
                expect(added == 1, what + ": one gesture = one undo step, but got " + juce::String(added));
                s.undo.undo(); s.tv.clearSelectionsAfterExternalEdit();
                expect(s.state() == before, what + ": undo" + difference(before, s.state()));
                s.undo.redo(); s.tv.clearSelectionsAfterExternalEdit();
                expect(s.state() == after, what + ": redo" + difference(after, s.state()));
            }
            log("done " + juce::String(step));
            if (s.r.nextInt(3) == 0) s.tv.clearSelectionsAfterExternalEdit();
        }
    }
    void checkClips(MouseScene& s, const juce::String& what)
    {
        for (int t = 0; t < s.tm.getTrackCount(); ++t)
        {
            auto* track = s.tm.getTrack(t);
            for (int l = 0; l < track->getLaneCount(); ++l)
                for (auto& c : track->getLane(l)->clips)
                    expect(c->getStartPosition() >= 0.0 && c->getDuration() > 0.0 && c->getFileOffset() >= -1.0e-9
                           && c->getFadeInSecs() <= c->getDuration() * 0.5 + 1.0e-9 && c->getFadeOutSecs() <= c->getDuration() * 0.5 + 1.0e-9
                           && std::isfinite(c->getGain()), what + ": broken clip on track " + juce::String(t));
            for (int m = 0; m < track->getMidiClipCount(); ++m)
                expect(track->getMidiClip(m)->getStartPosition() >= 0.0 && track->getMidiClip(m)->getDuration() > 0.0, what + ": broken MIDI clip");
        }
    }
    static juce::String difference(const juce::String& a, const juce::String& b)
    {
        const auto x = juce::StringArray::fromLines(a), y = juce::StringArray::fromLines(b);
        for (int i = 0; i < juce::jmax(x.size(), y.size()); ++i)
            if (x[i] != y[i]) return "\n  want " + x[i] + "\n  got  " + y[i];
        return {};
    }
};
static TimelineMouseTests timelineMouseTests;

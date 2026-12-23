// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// でたらめな操作を続けるテスト。本物の画面に、トラック操作・波形と MIDI の編集・エフェクト・録音・再生・
// 元に戻す/やり直す・保存して開き直す を決まった乱数の順で続けて行い、1 操作ごとに次を確かめる:
//   ・曲の中身が変わったら、必ず元に戻せる。元に戻すと中身が前とまったく同じになり、やり直すと後と同じになる
//   ・保存して開き直しても、中身と書き出される音が変わらない
//   ・予定に無い案内が出ない・落ちない
// 種と長さ: UTAWAVE_SESSION_SEEDS=開始,個数  UTAWAVE_SESSION_STEPS=操作の回数

#include "FlowCommon.h"
#include "../../Source/Audio/builtin/BuiltInFactory.h"
#include "../../Source/Audio/builtin/BuiltInEffect.h"
#include "../../Source/Edit/PluginActions.h"
#include "../../Source/Edit/SilenceDetector.h"
#include "../../Source/UI/PianoRollEditor.h"

namespace peek
{
    FLOW_EXPOSE(importAudioFilesAtDrop, void (MainComponent::*)(const juce::Array<juce::File>&, double, int))
    FLOW_EXPOSE(moveTracksToFolder,     void (MainComponent::*)(std::vector<int>, int))
    FLOW_EXPOSE(makeChainResolver,      std::function<PluginChain*()> (MainComponent::*)(Track*))
    FLOW_EXPOSE(openPianoRollFor,       void (MainComponent::*)(MidiClip*, Track*))
    FLOW_EXPOSE(masterPanel,            MasterPanel MainComponent::*)

    template <typename Tag, typename Tag::type Member>
    struct ExposePanel { friend typename Tag::type access(Tag) { return Member; } };
    struct reorderTag { using type = void (TrackHeaderPanel::*)(int, Track*); friend type access(reorderTag); };
    template struct ExposePanel<reorderTag, &TrackHeaderPanel::performReorder>;
    struct quantizeTag { using type = void (TimelineView::*)(Track*, MidiClip*); friend type access(quantizeTag); };
    template struct ExposePanel<quantizeTag, &TimelineView::quantizeMidiClip>;
    struct joinMidiTag { using type = void (TimelineView::*)(Track*); friend type access(joinMidiTag); };
    template struct ExposePanel<joinMidiTag, &TimelineView::mergeSelectedMidiClips>;
}

namespace
{

// 曲の中身 = 保存されるファイルの内容。元に戻す対象にしていない項目 (画面の見え方・録音の準備・再生位置) は除く
juce::String songState(const juce::File& f)
{
    auto xml = juce::parseXML(f);
    if (xml == nullptr) return "unreadable";
    std::function<void(juce::XmlElement&)> clean = [&] (juce::XmlElement& e)
    {
        for (auto* a : { "recArmed", "inputMonitor", "inputChannel", "customHeight", "customLaneHeight", "lanesCollapsed",
                         "insertSlotsVisible", "folderOpen", "playheadSecs" })
            e.removeAttribute(a);
        for (int i = 0; i < e.getNumAttributes(); ++i)   // 保存した数字の最後の桁の丸めは違いとみなさない
            if (const auto v = e.getAttributeValue(i); v.containsChar('.') && v.containsOnly("-0123456789.e"))
                e.setAttribute(e.getAttributeName(i), juce::String(v.getDoubleValue(), 8));
        if (e.hasTagName("Track") || e.hasTagName("Lanes"))   // 使い終わった空のテイクレーンは残っていてよい
            for (int i = e.getNumChildElements(); --i >= 0;)
            {
                auto* c = e.getChildElement(i);
                if (! c->hasTagName("Lane")) break;
                if (c->getNumChildElements() > 0) break;
                e.removeChildElement(c, true);
            }
        for (auto* c : e.getChildIterator()) clean(*c);
    };
    for (auto* n : { "View", "Loop", "Settings" }) xml->deleteAllChildElementsWithTagName(n);
    clean(*xml);
    return xml->toString();
}

juce::String firstDifference(const juce::String& a, const juce::String& b)
{
    const auto x = juce::StringArray::fromLines(a), y = juce::StringArray::fromLines(b);
    for (int i = 0; i < juce::jmax(x.size(), y.size()); ++i)
        if (x[i] != y[i])
            return "line " + juce::String(i) + "\n    want " + x[i].trim().substring(0, 420) + "\n    got  " + y[i].trim().substring(0, 420);
    return {};
}

struct Session
{
    App&          app;
    juce::File    dir, file;
    juce::Random  r;
    juce::StringArray log;
    std::vector<juce::File> wavs;
    juce::String  lastState;

    double rnd(double a, double b) { return a + (b - a) * r.nextDouble(); }
    bool   chance(double p)        { return r.nextDouble() < p; }
    TimelineView& tv()             { return app.timeline(); }
    TrackManager& tm()             { return app.tracks(); }
    int  anyTrack()                { return tm().getTrackCount() > 0 ? r.nextInt(tm().getTrackCount()) : -1; }

    juce::String state()
    {
        FLOW_GET(app.mc, saveProjectTo)(file, false);
        return songState(file);
    }

    // ── 合成マウス ──
    juce::MouseEvent ev(juce::Component& c, juce::Point<int> at, juce::Point<int> down, juce::ModifierKeys mods, int clicks, bool dragged)
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), mods, juce::MouseInputSource::defaultPressure,
                 0, 0, 0, 0, &c, &c, now, down.toFloat(), now, clicks, dragged };
    }
    void drag(juce::Component& c, juce::Point<int> a, juce::Point<int> b, int extraMods = 0)
    {
        const juce::ModifierKeys mods(juce::ModifierKeys::leftButtonModifier | extraMods);
        c.mouseMove(ev(c, a, a, juce::ModifierKeys(extraMods), 0, false));
        c.mouseDown(ev(c, a, a, mods, 1, false));
        if (a != b)
            for (int i = 1; i <= 4; ++i)
            {
                const auto p = a + juce::Point<int>((b.x - a.x) * i / 4, (b.y - a.y) * i / 4);
                c.mouseDrag(ev(c, p, a, mods, 1, true));
            }
        c.mouseUp(ev(c, b, a, mods, 1, a != b));
    }
    juce::Point<int> pointInRows()
    {
        const int top = tv().getRuler().getDesiredHeight();
        const int bottom = juce::jmin(tv().getHeight() - 20, top + juce::jmax(30, tm().getTotalHeight() + 30 - tv().getScrollY()));
        return { r.nextInt(juce::jmax(1, tv().getWidth() - 20)), top + r.nextInt(juce::jmax(1, bottom - top)) };
    }
    // 見えているクリップのどこか (端・中央・上下) を狙う
    juce::Point<int> pointOnClip()
    {
        std::vector<juce::Rectangle<double>> boxes;
        const double pps = tv().getHorizontalZoom() * app.settings().initialBpm / 60.0;
        for (int ti = 0; ti < tm().getTrackCount(); ++ti)
        {
            auto* t = tm().getTrack(ti);
            const double y = tv().getRuler().getDesiredHeight() + tm().getTrackY(ti) - tv().getScrollY();
            for (int li = 0; li < t->getVisibleLaneCount() && li < t->getLaneCount(); ++li)
                for (auto& c : t->getLane(li)->clips)
                    boxes.push_back({ c->getStartPosition() * pps - tv().getScrollX(), y + t->getLaneTop(li), c->getDuration() * pps, (double) t->getLaneRowHeight(li) });
            if (t->getTotalHeight() > 0)
                for (int k = 0; k < t->getMidiClipCount(); ++k)
                    boxes.push_back({ t->getMidiClip(k)->getStartPosition() * pps - tv().getScrollX(), y, t->getMidiClip(k)->getDuration() * pps, (double) t->getMainHeight() });
        }
        if (boxes.empty()) return pointInRows();
        const auto b = boxes[(size_t) r.nextInt((int) boxes.size())];
        const double fx = chance(0.4) ? (chance(0.5) ? 2.0 / juce::jmax(4.0, b.getWidth()) : 1.0 - 2.0 / juce::jmax(4.0, b.getWidth())) : r.nextDouble();
        return { (int) (b.getX() + fx * b.getWidth()), (int) (b.getY() + rnd(0.02, 0.98) * b.getHeight()) };
    }

    static PianoRollEditor* editorIn(juce::Component& window)
    {
        for (auto* c : window.getChildren())
            if (auto* e = dynamic_cast<PianoRollEditor*>(c)) return e;
        return nullptr;
    }
    AudioClip* anyClip(Track*& track)
    {
        std::vector<std::pair<Track*, AudioClip*>> all;
        for (int ti = 0; ti < tm().getTrackCount(); ++ti)
            for (int li = 0; li < tm().getTrack(ti)->getLaneCount(); ++li)
                for (auto& c : tm().getTrack(ti)->getLane(li)->clips) all.push_back({ tm().getTrack(ti), c.get() });
        if (all.empty()) return nullptr;
        const auto& p = all[(size_t) r.nextInt((int) all.size())];
        track = p.first; return p.second;
    }

    EditActions::ChainResolver chainOf(Track* t) { return FLOW_GET(app.mc, makeChainResolver)(t); }

    // 1 つ操作する。返り値 = 行ったことの説明 (何もしなければ空)
    juce::String step()
    {
        using MK = juce::ModifierKeys;
        const int cmd = MK::commandModifier, shift = MK::shiftModifier, alt = MK::altModifier;
        auto& h = app.headers();
        const int n = tm().getTrackCount();
        const int kind = n == 0 ? r.nextInt(4) : r.nextInt(62);
        const auto num = [] (int v) { return juce::String(v); };
        switch (kind)
        {
            case 0: case 1:
            {
                const juce::Array<juce::File> f { wavs[(size_t) r.nextInt((int) wavs.size())] };
                const int ti = chance(0.5) ? anyTrack() : -1;
                const double at = rnd(0.0, 6.0);
                FLOW_GET(app.mc, importAudioFilesAtDrop)(f, at, ti < 0 ? n : ti);
                return "import at " + juce::String(at, 3) + " track " + num(ti);
            }
            case 2: { if (n > 7) return {}; const bool st = chance(0.5); app.addTrack(st); return "add track"; }
            case 3: if (n > 7) return {}; h.onAddMidiTrack(); return "add MIDI track";
            case 4: if (n > 7) return {}; h.onAddFolderTrack(); return "add folder";
            case 5: if (tm().getClickTrack() != nullptr) return {}; h.onAddClickTrack(); return "add click";
            case 6: { if (n > 7) return {}; const int t = anyTrack(); const bool takes = chance(0.5); h.onTrackDuplicateRequest(t, takes); return "duplicate " + num(t); }
            case 7: { std::vector<int> v { anyTrack() }; if (chance(0.4)) v.push_back(anyTrack()); h.onTracksDeleteRequest(v); return "delete tracks " + num(v[0]) + " " + num(v.back()); }
            case 8: { std::vector<int> v { anyTrack(), anyTrack() }; const int to = chance(0.3) ? -1 : anyTrack(); FLOW_GET(app.mc, moveTracksToFolder)(v, to); return "to folder " + num(v[0]) + " " + num(v[1]) + " -> " + num(to); }
            case 9: case 10:
            {
                std::vector<int> v { anyTrack() }; if (chance(0.4)) v.push_back(anyTrack());
                h.setSelectedTracks(v);
                const int to = r.nextInt(n + 1), on = chance(0.3) ? anyTrack() : -1;
                auto* f = on >= 0 && tm().getTrack(on)->isFolderTrack() ? tm().getTrack(on) : nullptr;
                (h.*access(peek::reorderTag{}))(to, f);
                return "reorder " + num(v[0]) + " " + num(v.back()) + " -> " + num(to) + (f != nullptr ? " on folder" : "");
            }
            case 11: case 12:
            {
                auto* t = tm().getTrack(anyTrack());
                const int what = r.nextInt(t->isMidiTrack() ? 7 : 6); const float v = (float) rnd(0.0, 1.0);
                h.onTrackEditUndoable(t, [t, what, v]
                {
                    switch (what)
                    {
                        case 0: t->setVolume(v * 30.0f - 24.0f); break;
                        case 1: t->setPan(v * 2.0f - 1.0f); break;
                        case 2: t->setReverbSend(v); break;
                        case 3: t->setMuted(! t->isMuted()); break;
                        case 4: t->setSoloed(! t->isSoloed()); break;
                        case 5: t->setName("Name " + juce::String(v)); break;
                        default: t->setSemitoneTranspose((int) (v * 12)); t->setOctaveShift((int) (v * 3)); break;
                    }
                });
                h.onTrackChanged();
                return "track property " + num(what);
            }
            case 13: case 14:
            {
                const juce::StringArray ids { "utawave.eq", "utawave.comp", "utawave.deesser", "utawave.gate", "utawave.maximizer", "utawave.delay", "utawave.reverb" };
                auto* t = chance(0.2) ? nullptr : tm().getTrack(anyTrack());
                const int slot = r.nextInt(8);
                auto fx = BuiltInFactory::create(ids[r.nextInt(ids.size())]);
                app.undo().beginNewTransaction();
                app.undo().perform(new EditActions::PluginSlotAction(chainOf(t), slot, std::move(fx), [] {}, [] (juce::AudioPluginInstance*) {}));
                return "effect into " + num(tm().indexOf(t)) + " slot " + num(slot);
            }
            case 15:
            {
                const int t = chance(0.2) ? -1 : anyTrack(), a = r.nextInt(8), b = r.nextInt(8), what = r.nextInt(3);
                auto& m = FLOW_GET(app.mc, masterPanel);
                auto& ch = t < 0 ? app.engine().getMasterChain() : tm().getTrack(t)->getPluginChain();
                if (ch.getPlugin(a) == nullptr || a == b) return {};   // 画面では、入っている枠しかつかめない
                if (what == 0) { if (t < 0) m.onPluginRemoveRequest(a); else h.onPluginRemoveRequest(t, a); return "effect remove"; }
                if (what == 1) { if (t < 0) m.onPluginSwapRequest(a, b); else h.onPluginSwapRequest(t, a, b); return "effect swap"; }
                if (t < 0) m.onPluginBypassRequest(a); else h.onPluginBypassRequest(t, a);
                return "effect bypass";
            }
            case 16: { const int a = anyTrack(), b = chance(0.2) ? -1 : anyTrack(), s = r.nextInt(8), d = r.nextInt(8); const bool copy = chance(0.5); if (a == b) return {}; h.onPluginDropAcrossTracks(a, s, b, d, copy); return "effect drop " + num(a) + "/" + num(s) + " -> " + num(b) + "/" + num(d) + (copy ? " copy" : ""); }
            case 17: { const double t = rnd(0.0, 9.0); tv().getRuler().onAddMarker(t); tv().commitMarkerNameEdit(); return "marker"; }
            case 18:
            {
                auto& ru = tv().getRuler();
                ru.beginMusicEdit();
                if (chance(0.5))
                {
                    std::vector<BpmChange> l;
                    for (int k = r.nextInt(3); --k >= 0;) l.push_back({ rnd(1.0, 12.0), rnd(70.0, 180.0) });
                    std::sort(l.begin(), l.end(), [] (auto& a, auto& b) { return a.timeSec < b.timeSec; });
                    ru.setBpmChanges(l); ru.onBpmChangesUpdated(l);
                }
                else
                {
                    std::vector<MeterChange> l;
                    for (int k = r.nextInt(3), b = 0; --k >= 0;) l.push_back({ b += 1 + r.nextInt(4), 3 + r.nextInt(4), 4 });
                    ru.setMeterChanges(l); ru.onMeterChangesUpdated(l);
                }
                ru.commitMusicEdit();
                return "tempo / meter list";
            }
            case 19: { const double b = std::round(rnd(80.0, 160.0)); app.toolbar().onBpmChanged(b); return "tempo " + juce::String(b); }
            case 20: { const auto a = pointOnClip(); drag(tv(), a, a, alt); return "alt+click"; }
            case 21: case 22: case 23: case 24: case 25:
            {
                const auto a = pointOnClip();
                const auto b = a + juce::Point<int>(r.nextInt(301) - 150, chance(0.4) ? r.nextInt(301) - 150 : 0);
                const int m = chance(0.75) ? 0 : (chance(0.5) ? cmd : alt);
                drag(tv(), a, b, m);
                return "drag " + a.toString() + " -> " + b.toString() + " mods " + num(m);
            }
            case 26: case 27: { const auto a = pointInRows(), b = pointInRows(); const int m = chance(0.7) ? 0 : (chance(0.5) ? shift : alt); drag(tv(), a, b, m); return "range " + a.toString() + " -> " + b.toString() + " mods " + num(m); }
            case 28: { const auto a = pointOnClip(); drag(tv(), a, a, chance(0.5) ? cmd : shift); return "add to selection"; }
            case 29: { const auto a = pointInRows(); drag(tv(), a, a); auto& c = (juce::Component&) tv(); c.mouseDoubleClick(ev(c, a, a, MK(MK::leftButtonModifier), 2, false)); return "double click " + a.toString(); }
            case 30: app.press(juce::KeyPress::deleteKey); return "delete";
            case 31: app.press('x', 0, 'x'); return "X";
            case 32: app.press('f', 0, 'f'); return "F";
            case 33: app.press('c', cmd); return "copy";
            case 34: app.press('x', cmd); return "cut";
            case 35: case 36: app.press('v', cmd); return "paste";
            case 37: app.press('d', cmd); return "repeat";
            case 38: app.press(chance(0.5) ? juce::KeyPress::leftKey : juce::KeyPress::rightKey); return "nudge";
            case 39: app.press(juce::KeyPress::upKey, shift); return "use take";
            case 40: app.press('a', cmd); return "select all";
            case 41: { const double t = rnd(0.0, 8.0); app.seek(t); return "seek"; }
            case 42: { auto* t = tm().getTrack(anyTrack()); if (t->isFolderTrack()) t->setFolderOpen(! t->isFolderOpen()); else t->setLanesCollapsed(! t->isLanesCollapsed()); h.onTrackChanged(); return "open / close"; }
            case 43: tv().consolidateSelectedClips(); return "join";
            case 44:
            {
                // 録音 (選んだトラックだけ)
                auto* t = tm().getTrack(anyTrack());
                if (t->isMidiTrack() || t->isFolderTrack() || t->isClickTrack() || app.playing()) return {};
                app.arm(t); app.record(rnd(0.1, 0.3)); app.arm(t, false);
                return "record on " + num(tm().indexOf(t));
            }
            case 45:
                if (app.playing()) app.pressStop(); else app.pressPlay();
                pump(20);
                return "play / stop";
            case 46: case 47:   // タイムストレッチ / キー変更
            {
                Track* t = nullptr; auto* c = anyClip(t);
                if (c == nullptr || app.playing()) return {};
                const double ratio = chance(0.3) ? 1.0 : rnd(0.5, 2.0); const bool end = chance(0.5);
                const double semis = chance(0.5) ? std::numeric_limits<double>::quiet_NaN() : (double) (r.nextInt(7) - 3);
                tv().applyClipStretch(t, c, ratio, end, semis);
                return "stretch x" + juce::String(ratio, 4) + " key " + juce::String(semis);
            }
            case 48: case 49:   // 無音カット (画面の「適用」と同じ手順)
            {
                Track* t = nullptr; auto* c = anyClip(t);
                if (c == nullptr) return {};
                const auto silence = SilenceDetector::detect(c->getFile(), c->getFileOffset(), c->getDuration(), 0.01f, 0.1, t->getFormatManager());
                const auto keep = SilenceDetector::regionsToKeep(silence, c->getDuration(), 0.02, 0.05);
                if (silence.empty() || keep.empty()) return {};
                std::vector<EditActions::StripSilenceAction::Segment> segs;
                for (auto& k : keep) segs.push_back({ k.start, k.end });
                Lane* lane = nullptr;
                for (int li = 0; li < t->getLaneCount(); ++li) for (auto& x : t->getLane(li)->clips) if (x.get() == c) lane = t->getLane(li);
                tv().clearSelectionsAfterExternalEdit();
                auto& en = app.engine();
                app.undo().beginNewTransaction();
                app.undo().perform(new EditActions::StripSilenceAction(lane, c, std::move(segs), 0.01, t->getFormatManager(), t->getThumbnailCache(),
                    [&en, this] { en.invalidatePlayback(); tv().refresh(); },
                    [&en] (std::vector<std::unique_ptr<AudioClip>>&& gone) { en.deferClipDestruction(std::move(gone)); }));
                return "strip silence";
            }
            case 50: case 51:   // ルーラー (範囲・マーカーやテンポの旗・ズーム)
            {
                auto& ru = tv().getRuler();
                const juce::Point<int> a { r.nextInt(ru.getWidth()), r.nextInt(ru.getHeight()) };
                const auto b = a + juce::Point<int>(r.nextInt(401) - 200, chance(0.3) ? r.nextInt(61) - 30 : 0);
                drag(ru, a, chance(0.2) ? a : b);
                return "ruler " + a.toString() + " -> " + b.toString();
            }
            case 52:   // スクロールとズーム
            {
                const auto at = pointInRows();
                juce::MouseWheelDetails w; w.deltaX = 0.0f; w.deltaY = (float) rnd(-0.4, 0.4); w.isReversed = w.isSmooth = w.isInertial = false;
                ((juce::Component&) tv()).mouseWheelMove(ev(tv(), at, at, MK(chance(0.5) ? cmd : (chance(0.5) ? shift : 0)), 0, false), w);
                return "wheel";
            }
            case 53: case 54: case 55: case 56:   // ピアノロール
            {
                std::vector<std::pair<Track*, MidiClip*>> all;
                for (int ti = 0; ti < n; ++ti) for (int k = 0; k < tm().getTrack(ti)->getMidiClipCount(); ++k) all.push_back({ tm().getTrack(ti), tm().getTrack(ti)->getMidiClip(k) });
                if (all.empty()) return {};
                const auto [t, c] = all[(size_t) r.nextInt((int) all.size())];
                std::vector<juce::Component::SafePointer<juce::DocumentWindow>> wins;
                for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
                    if (auto* w = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i)); w != nullptr && editorIn(*w) != nullptr) wins.push_back(w);
                if (wins.size() > 2) for (auto& w : wins) if (w != nullptr) w->closeButtonPressed();
                FLOW_GET(app.mc, openPianoRollFor)(c, t);
                PianoRollEditor* ed = nullptr;   // 開いた窓が一番手前
                for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows() && ed == nullptr; ++i)
                    ed = editorIn(*juce::TopLevelWindow::getTopLevelWindow(i));
                if (ed == nullptr) return {};
                const int what = r.nextInt(9);
                ed->setPenModeForTests(what < 4);
                const juce::Point<int> a { 60 + r.nextInt(juce::jmax(1, ed->getWidth() - 80)), 60 + r.nextInt(juce::jmax(1, ed->getHeight() - 160)) };
                const auto b = a + juce::Point<int>(r.nextInt(161) - 40, r.nextInt(41) - 20);
                auto key = [&] (int code, int mods = 0, juce::juce_wchar ch = 0) { ed->keyPressed(juce::KeyPress(code, mods, ch)); };
                if (what >= 6) key('a', cmd);
                if (what < 4 || what == 4) drag(*ed, a, b);
                else if (what == 5) drag(*ed, a, a, alt);
                else if (what == 6) { const int k = r.nextInt(4); key(k == 0 ? juce::KeyPress::upKey : k == 1 ? juce::KeyPress::downKey : k == 2 ? juce::KeyPress::leftKey : juce::KeyPress::rightKey, chance(0.3) ? shift : 0); }
                else if (what == 7) { const int k = r.nextInt(4); if (k == 0) key('d', cmd); else if (k == 1) key('q', 0, 'q'); else if (k == 2) key('l', 0, 'l'); else ed->resolveOverlaps(); }
                else { const int k = r.nextInt(4); if (k == 0) key(juce::KeyPress::deleteKey); else if (k == 1) { key('c', cmd); key('v', cmd); } else if (k == 2) ed->quantizeNoteEnds(); else ed->equalizeLengths(); }
                pump(5);
                return "piano roll " + num(what) + " " + a.toString() + " -> " + b.toString();
            }
            case 57:   // MIDI クリップのクォンタイズ / 結合
            {
                auto* t = tm().getTrack(anyTrack());
                if (t->getMidiClipCount() == 0) return {};
                if (chance(0.5)) { (tv().*access(peek::quantizeTag{}))(t, t->getMidiClip(0)); return "quantize"; }
                (tv().*access(peek::joinMidiTag{}))(t); return "join MIDI";
            }
            case 58: case 59:   // 再生しながら録音 (パンチイン)
            {
                auto* t = tm().getTrack(anyTrack());
                if (t->isMidiTrack() || t->isFolderTrack() || t->isClickTrack() || app.playing()) return {};
                app.arm(t);
                app.pressPlay(); pump(60 + r.nextInt(100));
                app.pressRecord(); pump(80 + r.nextInt(150));
                if (chance(0.3)) { app.press('q', 0, 'q'); pump(100); }
                app.pressStop(); app.arm(t, false);
                return "punch in on " + num(tm().indexOf(t));
            }
            case 60: { auto* t = tm().getTrack(anyTrack()); t->setCustomHeight(Track::minHeight + r.nextInt(Track::maxHeight - Track::minHeight)); h.onTrackChanged(); return "track height"; }
            case 61: { auto s2 = app.settings(); s2.snapMode = (SnapMode) r.nextInt(7); s2.showClipGain = chance(0.5); s2.autoCrossfade = chance(0.3); app.settings() = s2; tv().setAppSettings(s2); app.engine().setAppSettings(s2); return "settings"; }
        }
        return {};
    }
};

struct FlowSession : FlowTest
{
    FlowSession() : FlowTest("random session") {}

    void runTest() override
    {
        int first = 1, count = 4;
        const auto env = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_SESSION_SEEDS", {}), ",", "");
        if (env.size() == 2) { first = env[0].getIntValue(); count = env[1].getIntValue(); }
        const int steps = juce::SystemStats::getEnvironmentVariable("UTAWAVE_SESSION_STEPS", "60").getIntValue();
        for (int seed = first; seed < first + count; ++seed)
        {
            beginTest("seed " + juce::String(seed));
            runSeed(seed, steps);
        }
    }

    juce::StringArray unexpectedDialogs()   // 進み具合の窓 (タイムストレッチ中... / キーを変換中...) は出てよい
    {
        auto p = dialogs->takeProblems();
        for (int i = p.size(); --i >= 0;)
            if (p[i].contains("unexpected dialog") && p[i].trim().endsWith(juce::CharPointer_UTF8(u8"中..."))) p.remove(i);
        return p;
    }

    void writePhrases(const juce::File& f)
    {
        juce::AudioBuffer<float> b(1, (int) (kSr * 2.4));
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample(0, i, std::fmod(i / kSr, 0.8) < 0.4 ? 0.4f * (float) std::sin(i * 0.03) : 0.0f);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(f), kSr, 1, 24, {}, 0));
        expect(w != nullptr && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()), "setup: phrases");
    }

    void runSeed(int seed, int steps)
    {
        App app;
        app.mc.setSize(1400, 900);
        const auto f = projectPath("Session" + juce::String(seed));
        create(app, f);
        app.timeline().onMidiClipDoubleClicked = nullptr;   // ピアノロールの窓は出さない
        Session s { app, f.getParentDirectory(), f, juce::Random((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull)), {}, {} };
        for (int i = 0; i < 3; ++i)
        {
            s.wavs.push_back(root.getChildFile("src" + juce::String(i) + ".wav"));
            if (! s.wavs.back().existsAsFile()) writeTone(s.wavs.back(), 1.0 + i * 0.9, 220.0 * (i + 1));
        }

        s.wavs.push_back(root.getChildFile("phrases.wav"));   // 間に無音がある声
        if (! s.wavs.back().existsAsFile()) writePhrases(s.wavs.back());

        auto undoCount = [&] { return app.undo().getUndoDescriptions().size(); };
        auto fail = [&] (const juce::String& what, const juce::String& diff)
        {
            juce::String m = "seed " + juce::String(seed) + ": " + what + "\n    " + diff + "\n  steps so far:";
            for (int i = juce::jmax(0, s.log.size() - 14); i < s.log.size(); ++i) m << "\n    " << i << " " << s.log[i];
            if (juce::SystemStats::getEnvironmentVariable("UTAWAVE_SESSION_VERBOSE", {}).isNotEmpty())   // 調べる時用: 最後の中身
                m << "\n--- before\n" << s.lastState << "\n--- now\n" << s.state();
            expect(false, m);
        };

        std::vector<juce::String> history { s.state() };   // [元に戻せる回数] = その時の中身
        for (int i = 0; i < steps; ++i)
        {
            const int before = undoCount();
            const auto s0 = history[(size_t) before];

            // ときどき、まとめて戻してからやり直す / 保存して開き直す / 描く
            const int extra = s.r.nextInt(14);
            if (extra == 0 && before > 0)
            {
                const int k = 1 + s.r.nextInt(before), avail = (int) history.size() - 1;
                for (int j = 0; j < k; ++j) app.pressUndo();
                s.log.add("undo x" + juce::String(k));
                if (undoCount() != before - k) { fail("undo did nothing", {}); return; }
                if (const auto st = s.state(); st != history[(size_t) (before - k)]) { fail("undo x" + juce::String(k) + " is not the earlier song", firstDifference(history[(size_t) (before - k)], st)); return; }
                const int back = s.r.nextInt(avail - (before - k) + 1);
                for (int j = 0; j < back; ++j) app.pressRedo();
                s.log.add("redo x" + juce::String(back));
                if (undoCount() != before - k + back) { fail("redo did nothing", {}); return; }
                if (const auto st = s.state(); st != history[(size_t) (before - k + back)]) { fail("redo x" + juce::String(back) + " is not the later song", firstDifference(history[(size_t) (before - k + back)], st)); return; }
                continue;
            }
            if (extra == 1)
            {
                if (app.playing()) app.pressStop();
                if (! reopen(app, s, fail)) return;
                history = { s.state() };
                continue;
            }
            if (extra == 2) { draw(app); continue; }

            s.lastState = s0;
            const auto did = s.step();
            pump(4);
            if (did.isEmpty()) continue;
            s.log.add(did);
            const int after = undoCount();
            const auto s1 = s.state();
            if (after < before) { fail("the undo list got shorter", {}); return; }
            if (after == before)
            {
                if (s1 != s0) { fail("changed the song, but cannot be undone: " + did, firstDifference(s0, s1)); return; }
                continue;
            }
            // (同じ物を同じ場所へ貼り付けた時や、同じ設定のエフェクトへの差し替えは、中身が同じになる)
            if (s1 == s0 && ! did.startsWith("paste") && did != "repeat" && ! did.startsWith("effect")) { fail("nothing changed, but undo got an entry: " + did, {}); return; }

            for (int j = before; j < after; ++j) app.pressUndo();
            if (const auto st = s.state(); st != s0) { fail("undo does not bring the song back: " + did, firstDifference(s0, st)); return; }
            for (int j = before; j < after; ++j) app.pressRedo();
            if (const auto st = s.state(); st != s1) { fail("redo does not repeat it: " + did, firstDifference(s1, st)); return; }

            // 1 つの操作が 2 回以上に分かれた時は、途中の中身は分からないので調べ直す
            history.resize((size_t) before + 1);
            for (int j = before + 1; j < after; ++j)
            {
                for (int k = after; k > j; --k) app.pressUndo();
                history.push_back(s.state());
                for (int k = after; k > j; --k) app.pressRedo();
            }
            history.push_back(s1);
            if (const auto problems = unexpectedDialogs(); ! problems.isEmpty()) { fail("after " + did, problems.joinIntoString(" / ")); return; }
        }
        if (app.playing()) app.pressStop();
        reopen(app, s, fail);
    }

    template <typename Fail> bool reopen(App& app, Session& s, Fail& fail)
    {
        pump(30);
        const auto before = s.state();
        const double end = juce::jmin(20.0, app.tracks().getAudibleEndSeconds() + 0.5);
        auto render = [&]
        {
            juce::AudioBuffer<float> b;
            app.engine().preparePlayback(app.tracks());
            app.engine().renderOfflineRange(0.0, end, b, {}, {}, false, true);
            return b;
        };
        const auto a = render();
        s.log.add("save and reopen");
        if (! app.mc.openExistingProject(s.file)) { fail("cannot be opened again", {}); return false; }
        pump(30);
        if (const auto st = s.state(); st != before) { fail("different after opening again", firstDifference(before, st)); return false; }
        const auto b = render();
        if (a.getNumSamples() != b.getNumSamples()) { fail("a different length after opening again", {}); return false; }
        float worst = 0.0f; int at = 0;
        for (int ch = 0; ch < juce::jmin(a.getNumChannels(), b.getNumChannels()); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
                if (const float d = std::abs(a.getSample(ch, i) - b.getSample(ch, i)); d > worst) { worst = d; at = i; }
        if (worst > 1.0e-4f) { fail("sounds different after opening again", juce::String(worst, 6) + " at " + juce::String(at / kSr, 4)); return false; }
        if (const auto problems = unexpectedDialogs(); ! problems.isEmpty()) { fail("after opening again", problems.joinIntoString(" / ")); return false; }
        return true;
    }
};
static FlowSession flowSession;

} // namespace

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// MIDI キーボードの流れのテスト: つないで弾く / 録音する / ステップ入力。
// 弾いた時刻はテストの側で控えておき、できたクリップのノートと 1 つずつ比べる。
//   UTAWAVE_KEYBOARD_SEEDS=開始,個数   でたらめな演奏の種を変える

#ifdef __APPLE__
 #include <CoreMIDI/CoreMIDI.h>   // JUCE より先に読む (Point などの名前が重なるため)
#endif
#include "FlowCommon.h"
#include "../RandomSong.h"
#include "../../Source/Tracks/MidiClip.h"
#include "../../Source/UI/PianoRollEditor.h"

namespace peek
{
    FLOW_EXPOSE(midiKeyboardInput,    std::unique_ptr<juce::MidiInput> MainComponent::*)
    FLOW_EXPOSE(stepInputWanted,      std::atomic<bool> MainComponent::*)
    FLOW_EXPOSE(applyMidiInputFromPrefs, void (MainComponent::*)(bool))
    FLOW_EXPOSE(openPianoRollFor,     void (MainComponent::*)(MidiClip*, Track*))
    FLOW_EXPOSE(addMidiTrack,         void (MainComponent::*)())

    // キーボードから届いた MIDI を受ける所 (型の名前も非公開なので、型を書かずに取り出す)
    juce::MidiInputCallback* (*keyboardOf)(MainComponent&) = nullptr;
    template <auto Member> struct FindKeyboard
    {
        static inline const bool found = (keyboardOf = [](MainComponent& mc) -> juce::MidiInputCallback* { return &(mc.*Member); }, true);
    };
    template struct FindKeyboard<&MainComponent::midiKeyboardCallback>;
}

namespace
{
struct Note { int pitch; double on, off; };

std::vector<Note> notesOf(MidiClip& c)   // 時刻は曲の頭から
{
    std::vector<Note> v;
    auto& s = c.getSequence();
    for (int i = 0; i < s.getNumEvents(); ++i)
        if (const auto& m = s.getEventPointer(i)->message; m.isNoteOn())
        {
            const int off = s.getIndexOfMatchingKeyUp(i);
            v.push_back({ m.getNoteNumber(), c.getStartPosition() + m.getTimeStamp(),
                          c.getStartPosition() + (off >= 0 ? s.getEventPointer(off)->message.getTimeStamp() : 1.0e9) });
        }
    return v;
}
juce::String pitchesOf(MidiClip& c)
{
    juce::StringArray s;
    for (auto& n : notesOf(c)) s.add(juce::String(n.pitch) + "@" + juce::String(n.on, 3) + "-" + juce::String(n.off, 3));
    return s.joinIntoString(" ");
}

#if JUCE_MAC
// OS につながった仮のキーボード。同時に動く別のテストと混ざらないように、名前に自分の番号を付ける
struct VirtualKeyboard
{
    const juce::String name { "Flow Keys " + juce::String((int) getpid()) };
    VirtualKeyboard()  { MIDIClientCreate(CFSTR("FlowKeys"), nullptr, nullptr, &client); plug(); }
    ~VirtualKeyboard() { if (client != 0) MIDIClientDispose(client); }
    bool plugged() const { return port != 0; }
    void plug()   { if (client != 0 && port == 0) { auto* s = name.toCFString(); MIDISourceCreate(client, s, &port); CFRelease(s); } }
    void unplug() { if (port != 0) { MIDIEndpointDispose(port); port = 0; } }
    void send(const juce::MidiMessage& m)
    {
        MIDIPacketList list;
        auto* p = MIDIPacketListInit(&list);
        MIDIPacketListAdd(&list, sizeof(list), p, 0, (ByteCount) m.getRawDataSize(), m.getRawData());
        MIDIReceived(port, &list);
    }
    bool listed() const { for (auto& d : juce::MidiInput::getAvailableDevices()) if (d.name == name) return true; return false; }
    MIDIClientRef client { 0 };
    MIDIEndpointRef port { 0 };
};
#else
struct VirtualKeyboard   // 作れない環境 (Windows)。つながっている時だけ動く所は飛ばす
{
    const juce::String name;
    bool plugged() const { return false; }
    bool listed() const  { return false; }
};
#endif
} // namespace

struct KeyboardFlow : FlowTest
{
    KeyboardFlow(const char* name, void (KeyboardFlow::*what)()) : FlowTest(name), run(what) {}
    void runTest() override { (this->*run)(); }
    void (KeyboardFlow::*run)();

    // キーボードから届いたのと同じ所へ、MIDI のスレッドと同じく別のスレッドから渡す
    static void play(App& a, const juce::MidiMessage& m)
    {
        std::thread([&] { peek::keyboardOf(a.mc)->handleIncomingMidiMessage(nullptr, m); }).join();
    }
    static juce::MidiMessage on(int note, float vel = 0.8f)  { return juce::MidiMessage::noteOn(1, note, vel); }
    static juce::MidiMessage off(int note)                   { return juce::MidiMessage::noteOff(1, note); }
    static Track* addMidi(App& a)
    {
        FLOW_GET(a.mc, addMidiTrack)(); pump(20);
        return a.tracks().getTrack(a.tracks().getTrackCount() - 1);
    }

    // キーボードをつないで、アプリの設定で選ぶ
    bool connect(App& a, VirtualKeyboard& keys)
    {
        if (! keys.plugged() || ! waitFor([&] { return keys.listed(); }, 4000)) { logMessage("no virtual MIDI keyboard on this machine"); return false; }
        a.prefs().midiInputEnabled = true; a.prefs().midiInputDevice = keys.name;
        FLOW_GET(a.mc, applyMidiInputFromPrefs)(true);
        expect(FLOW_GET(a.mc, midiKeyboardInput) != nullptr, "the chosen keyboard is opened");
        return FLOW_GET(a.mc, midiKeyboardInput) != nullptr;
    }

    // ── つないで弾く ──
    void testPlaying()
    {
       #if JUCE_MAC
        beginTest("keyboard: heard at once, silent when released, unplugged or moved to another track");
        VirtualKeyboard keys;
        App a; create(a, projectPath("Play"));
        if (! connect(a, keys)) return;
        auto connected = [&] { return FLOW_GET(a.mc, midiKeyboardInput) != nullptr; };
        auto& dev = FlowDevice::get();
        auto sounds = [&] { dev.takeOutputPeak(); return waitFor([&] { return dev.takeOutputPeak() > 0.005f; }, 2000); };
        auto quiet  = [&] { return waitFor([&] { dev.takeOutputPeak(); pump(60); return dev.takeOutputPeak() < 1.0e-5f; }, 4000); };
        auto* first = addMidi(a); auto* second = addMidi(a);
        const auto choose = [&](Track* t) { a.headers().onTrackSelected(a.tracks().indexOf(t)); pump(80); };

        for (bool playing : { false, true })
        {
            const juce::String when = playing ? " (playing)" : " (stopped)";
            if (playing) { a.pressPlay(); a.waitForPosition(0.1); }
            choose(first);
            expect(quiet(), "nothing sounds yet" + when);
            keys.send(on(60)); expect(sounds(), "a key sounds" + when);
            keys.send(off(60)); expect(quiet(), "released" + when);
            keys.send(on(64)); expect(sounds());
            choose(second); expect(quiet(), "choosing another track stops the held key" + when);
            keys.send(off(64)); keys.send(on(67)); expect(sounds(), "the new track plays" + when);
            choose(first); keys.send(off(67)); choose(second); expect(quiet(), "a key released on the other track does not come back" + when);
        }
        a.pressStop();

        keys.send(on(60)); expect(sounds());
        keys.unplug();
        expect(waitFor([&] { return ! connected(); }, 5000), "closed when unplugged");
        expect(quiet(), "the held key stops");
        keys.plug();
        expect(waitFor(connected, 5000), "opened again by itself");
        keys.send(on(62)); expect(sounds(), "and plays"); keys.send(off(62)); expect(quiet());

        beginTest("keyboard: turning it off while a key is held stops the sound");
        keys.send(on(60)); expect(sounds());
        a.prefs().midiInputEnabled = false; FLOW_GET(a.mc, applyMidiInputFromPrefs)(true);
        expect(! connected() && quiet());
       #endif
    }

    // ── 録音 ──
    struct Played { int pitch; double onFrom, onTo, offFrom, offTo; };

    // でたらめに弾いて、弾いた時刻の範囲を控える。押したままの音は offFrom < 0
    std::vector<Played> perform(App& a, juce::Random& r, double secs)
    {
        std::vector<Played> v;
        std::map<int, int> held;
        const double end = a.pos() + secs;
        while (a.pos() < end)
        {
            const int pitch = 48 + r.nextInt(12);
            const double t0 = a.pos();
            if (const auto h = held.find(pitch); h != held.end())
            {
                play(a, off(pitch));
                v[(size_t) h->second].offFrom = t0; v[(size_t) h->second].offTo = a.pos();
                held.erase(h);
            }
            else
            {
                play(a, on(pitch));
                held[pitch] = (int) v.size();
                v.push_back({ pitch, t0, a.pos(), -1.0, -1.0 });
            }
            pump(15 + r.nextInt(90));
        }
        return v;
    }

    void compare(MidiClip& c, std::vector<Played> want, double late, double stopFrom, double stopTo, const juce::String& about)
    {
        auto got = notesOf(c);
        expectEquals((int) got.size(), (int) want.size(), about + "number of notes: " + pitchesOf(c));
        for (auto& w : want)
        {
            if (w.offFrom < 0.0) { w.offFrom = stopFrom + late; w.offTo = stopTo + late; }   // 押したまま → 止めた所まで
            const auto near = [](double x, double from, double to) { return x > from - 0.002 && x < to + 0.013; };   // 1 ブロック (約 11ms) ずれうる
            const auto hit = std::find_if(got.begin(), got.end(), [&](auto& n)
            { return n.pitch == w.pitch && near(n.on, juce::jmax(0.0, w.onFrom - late), juce::jmax(0.0, w.onTo - late)); });
            if (hit == got.end())
            { expect(false, about + "missing " + juce::String(w.pitch) + " at " + juce::String(w.onFrom - late, 3) + " in " + pitchesOf(c)); continue; }
            expect(near(hit->off, w.offFrom - late, w.offTo - late) || hit->off - hit->on <= 0.0101,
                   about + "released at " + juce::String(hit->off, 3) + ", played " + juce::String(w.offFrom - late, 3));
            got.erase(hit);
        }
    }

    void testRecording()
    {
        const auto file = projectPath("Record");
        VirtualKeyboard keys;
        App a; create(a, file);
        if (! connect(a, keys)) return;
        auto* one = addMidi(a); auto* two = addMidi(a); auto* idle = addMidi(a);
        auto* voice = a.addTrack();
        a.seek(2.0);

        beginTest("keyboard recording: every armed track gets the performance, one Undo removes it");
        a.arm(one); a.arm(two); a.arm(voice);
        FlowDevice::get().takeOutputPeak();
        a.pressRecord(); a.waitForPosition(2.2);
        auto r = RandomSong::mixed(1);
        const auto first = perform(a, r, 0.8);
        double from = a.pos(); a.pressStop(); double to = from + 0.05;
        pump(60);
        for (auto* t : { one, two })
        {
            expectEquals(t->getMidiClipCount(), 1); if (t->getMidiClipCount() != 1) return;
            auto& c = *t->getMidiClip(0);
            expectEquals(c.getStartPosition(), 2.0, "from the bar line"); expect(std::abs(std::remainder(c.getEndPosition(), 2.0)) < 1.0e-6, "to a bar line");
            compare(c, first, 0.0, from, to, "track: ");
        }
        expectEquals(idle->getMidiClipCount(), 0, "not armed");
        expectEquals(clipCount(voice, 0), 1, "the voice is recorded at the same time");
        a.pressUndo();
        expect(one->getMidiClipCount() == 0 && two->getMidiClipCount() == 0 && clipCount(voice, 0) == 0, "one Undo takes back both MIDI tracks and the voice");
        a.pressRedo();
        expect(one->getMidiClipCount() == 1 && two->getMidiClipCount() == 1 && clipCount(voice, 0) == 1, "redone");
        a.arm(two, false); a.arm(voice, false); pump(20);

        beginTest("keyboard recording: recording over a clip replaces that part only");
        const auto outside = [&] { juce::String s; for (int i = 0; i < one->getMidiClipCount(); ++i) for (auto& n : notesOf(*one->getMidiClip(i))) if (n.on < 4.0) s << n.pitch << " "; return s; };
        a.arm(one); a.seek(12.0); a.pressRecord(); a.waitForPosition(12.1); play(a, on(70)); a.waitForPosition(14.1); play(a, off(70)); a.pressStop(); pump(40);
        const auto before = outside();
        a.seek(12.0); a.pressRecord(); a.waitForPosition(12.2); play(a, on(50)); pump(50); play(a, off(50)); a.pressStop(); pump(40);
        juce::StringArray clips; for (int i = 0; i < one->getMidiClipCount(); ++i) clips.add(juce::String(one->getMidiClip(i)->getStartPosition()) + "-" + juce::String(one->getMidiClip(i)->getEndPosition()));
        clips.sortNatural();
        expectEquals(clips.joinIntoString(" "), juce::String("2-4 12-14 14-16"));
        expectEquals(outside(), before, "other bars untouched");
        if (auto* c = clipFrom(*one, 12.0)) expect(notesOf(*c).size() == 1 && notesOf(*c)[0].pitch == 50, pitchesOf(*c));
        a.pressUndo();
        if (auto* c = clipFrom(*one, 12.0)) expect(notesOf(*c).size() == 1 && notesOf(*c)[0].pitch == 70, "undo brings the old one back: " + pitchesOf(*c));

        beginTest("keyboard recording: retake throws the notes away and starts over");
        const int count = one->getMidiClipCount();
        a.seek(20.0); a.pressRecord(); a.waitForPosition(20.1); play(a, on(40)); pump(40); play(a, off(40));
        a.press('q', 0, 'q'); pump(40);
        expect(a.recording() && a.pos() < 20.12, "recording again from the start");
        a.waitForPosition(20.1); play(a, on(41)); pump(40); play(a, off(41)); a.pressStop(); pump(40);
        expectEquals(one->getMidiClipCount(), count + 1);
        if (auto* c = clipFrom(*one, 20.0)) expect(notesOf(*c).size() == 1 && notesOf(*c)[0].pitch == 41, pitchesOf(*c)); else expect(false, "recorded");

        beginTest("keyboard recording: nothing played leaves nothing behind");
        a.saveTo(file); const auto was = songState(file);
        a.seek(30.0); a.pressRecord(); a.waitForPosition(30.1); play(a, juce::MidiMessage::controllerEvent(1, 64, 127)); a.pressStop(); pump(40);
        a.saveTo(file); expect(songState(file) == was, firstDifference(was, songState(file)));

        beginTest("keyboard recording: a key held over the loop end does not hang");
        a.arm(two, false); a.seek(40.0);
        FLOW_GET(a.mc, loopStartSecs) = 40.0; FLOW_GET(a.mc, loopEndSecs) = 40.6; FLOW_GET(a.mc, loopActive) = true;
        a.engine().setLoopRange(40.0, 40.6, true);
        a.pressRecord(); a.waitForPosition(40.45); play(a, on(45));
        waitFor([&] { return a.pos() < 40.3; }); play(a, off(45)); a.waitForPosition(40.35); play(a, on(47)); pump(50); play(a, off(47));
        a.pressStop(); pump(60);
        if (auto* c = clipFrom(*one, 40.0))
        {
            const auto n = notesOf(*c);
            expectEquals((int) n.size(), 2, pitchesOf(*c));
            for (auto& x : n) expect(x.on >= 40.0 && x.off <= 40.601 && x.off - x.on < 0.2, "inside the loop: " + pitchesOf(*c));
        }
        else expect(false, "recorded");
        a.saveTo(file); const auto end = songState(file);
        App b; b.mc.openExistingProject(file); b.saveTo(file);
        expect(songState(file) == end, "same after reopening: " + firstDifference(end, songState(file)));
    }
    static MidiClip* clipFrom(Track& t, double start)
    {
        for (int i = 0; i < t.getMidiClipCount(); ++i) if (std::abs(t.getMidiClip(i)->getStartPosition() - start) < 1.0e-6) return t.getMidiClip(i);
        return nullptr;
    }

    void testRandomRecording()
    {
        const auto seeds = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_KEYBOARD_SEEDS", "1,6"), ",", {});
        const int first = seeds[0].getIntValue(), n = juce::jmax(1, seeds[1].getIntValue());
        beginTest("keyboard recording: random performances land where they were played");
        VirtualKeyboard keys;
        for (int seed = first; seed < first + n; ++seed)
        {
            auto r = RandomSong::mixed(seed);
            const juce::String about = "seed " + juce::String(seed) + ": ";
            const bool delayed = r.nextBool();
            FlowDevice::get().latencyOut = delayed ? 2400 : 0;   // 次に開く機器から効く (0.05 秒)
            App a; create(a, projectPath("Rnd" + juce::String(seed)));
            if (! connect(a, keys)) break;
            auto* t = addMidi(a); a.arm(t);
            a.seek(r.nextInt(12) * 0.37); a.pressRecord();
            waitFor([&] { return a.playing(); }); pump(r.nextInt(150));
            const auto want = perform(a, r, 0.6 + r.nextDouble());
            const double from = a.pos(); a.pressStop(); pump(50);
            expectEquals(t->getMidiClipCount(), 1, about);
            if (t->getMidiClipCount() == 1) compare(*t->getMidiClip(0), want, delayed ? 0.05 : 0.0, from, from + 0.05, about);
        }
        FlowDevice::get().latencyOut = 0;
    }

    // ── ステップ入力 ──
    void testStepInput()
    {
        const auto file = projectPath("Step");
        App a; create(a, file);
        auto* t = addMidi(a);
        auto* c = t->addMidiClip(2.0, 2.0);
        FLOW_GET(a.mc, openPianoRollFor)(c, t); pump(60);
        auto* ed = findInWindows<PianoRollEditor>();
        expect(ed != nullptr, "opened"); if (ed == nullptr) return;
        const auto strike = [&](std::vector<int> notes)
        {
            for (int n : notes) play(a, on(n));
            settle(1);
            for (int n : notes) play(a, off(n));
            settle(1);
        };

        beginTest("step input: off = nothing is written");
        strike({ 60 }); expectEquals((int) notesOf(*c).size(), 0);

        beginTest("step input: each key goes one step further, keys together make a chord");
        ed->getToolbar().step.setToggleState(true, juce::sendNotificationSync);
        waitFor([&] { return FLOW_GET(a.mc, stepInputWanted).load(); });   // 1 秒に 20 回の処理が「渡してよい」に切り替える
        const double step = 0.5;                    // 1/4 音符・120 BPM
        ed->setTiming(a.settings());
        const double startStep = ed->getScene().step.position();
        strike({ 60 }); strike({ 62, 65, 69 }); strike({ 64 });
        auto n = notesOf(*c);
        std::sort(n.begin(), n.end(), [](auto& x, auto& y) { return x.on != y.on ? x.on < y.on : x.pitch < y.pitch; });
        juce::StringArray got; for (auto& x : n) got.add(juce::String(x.pitch));
        expectEquals(got.joinIntoString(" "), juce::String("60 62 65 69 64"));
        if (n.size() == 5)
        {
            const double len = n[0].off - n[0].on;
            expect(len > 0.05 && len <= step + 1.0e-6, "one step long: " + juce::String(len, 3));
            expectWithinAbsoluteError(n[1].on - n[0].on, len, 0.001); expectEquals(n[1].on, n[3].on, "the chord starts together");
            expectWithinAbsoluteError(n[4].on - n[1].on, len, 0.001);
            expectWithinAbsoluteError(ed->getScene().step.position() - startStep, 3.0 * len, 0.001);
        }

        beginTest("step input: the clip grows by whole bars when it is full");
        for (int i = 0; i < 60 && c->getDuration() < 2.1; ++i) strike({ 72 });
        expectWithinAbsoluteError(c->getDuration(), 4.0, 1.0e-6);
        expect(notesOf(*c).back().off <= c->getEndPosition() + 1.0e-6);

        beginTest("step input: Undo takes the notes back one at a time, down to an empty clip");
        const int full = (int) notesOf(*c).size();
        a.pressUndo(); settle(1);
        expectEquals((int) notesOf(*c).size(), full - 1);
        for (int i = 0; i < full && ! notesOf(*c).empty(); ++i) { a.pressUndo(); settle(1); }
        expectEquals((int) notesOf(*c).size(), 0); expectWithinAbsoluteError(c->getDuration(), 2.0, 1.0e-6);
        for (int i = 0; i < full; ++i) { a.pressRedo(); settle(1); }
        expectEquals((int) notesOf(*c).size(), full, "and Redo brings them back");

        beginTest("step input: closing the window or removing the track while a key is down");
        play(a, on(50)); settle(1);
        a.headers().onTracksDeleteRequest({ a.tracks().indexOf(t) }); settle();
        expect(findInWindows<PianoRollEditor>() == nullptr, "the window closes with its track");
        play(a, off(50)); strike({ 51 });
        a.pressUndo(); settle(1);
        expectEquals(a.tracks().getTrackCount(), 1); expectEquals(t->getMidiClipCount(), 1);
    }
};
static KeyboardFlow keyboardPlaying ("playing a MIDI keyboard",   &KeyboardFlow::testPlaying);
static KeyboardFlow keyboardRecord  ("recording a MIDI keyboard", &KeyboardFlow::testRecording);
static KeyboardFlow keyboardRandom  ("random MIDI recordings",    &KeyboardFlow::testRandomRecording);
static KeyboardFlow keyboardStep    ("step input",                &KeyboardFlow::testStepInput);

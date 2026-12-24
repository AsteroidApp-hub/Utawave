// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "NoteEditor.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>

NoteEditor::NoteEditor(MidiClip& c, double bpm) : clip(c), grid(c, bpm) { load(); }

double NoteEditor::endSecs() const { return clip.getDuration() > 0.0 ? clip.getDuration() : 1.0e9; }

//==============================================================================
// 強さは 7 ビットに丸められて元の値と変わるので、選択を付け直す時には比べない
void NoteEditor::load()
{
    std::vector<MidiNote> wasSelected;
    for (const int i : selected)
        if (i < (int) notes.size()) wasSelected.push_back(notes[(size_t) i]);
    selected.clear();
    notes.clear();
    controls.list.clear();
    hidden.clear();
    ++generation;

    const auto& events = clip.getSequence();
    for (int i = 0; i < events.getNumEvents(); ++i)
    {
        const auto& m = events.getEventPointer(i)->message;
        if (m.isNoteOff()) continue;
        if (! m.isNoteOn()) { controls.list.push_back(m); continue; }
        const auto*  off   = events.getEventPointer(events.getIndexOfMatchingKeyUp(i));   // 無ければ nullptr
        const double start = m.getTimeStamp();
        if (start < 0.0 || start >= clip.getDuration())
        {
            hidden.push_back(m);
            if (off != nullptr) hidden.push_back(off->message);
            continue;
        }
        MidiNote n;
        n.pitch    = m.getNoteNumber();
        n.velocity = m.getFloatVelocity();
        n.start    = start;
        if (off != nullptr) n.length = juce::jmax(kShortestSecs, off->message.getTimeStamp() - start);
        notes.push_back(n);

        const auto same = std::find_if(wasSelected.begin(), wasSelected.end(), [&n](const MidiNote& s)
        { return s.pitch == n.pitch && std::abs(s.start - n.start) < 1.0e-6 && std::abs(s.length - n.length) < 1.0e-6; });
        if (same == wasSelected.end()) continue;
        selected.insert((int) notes.size() - 1);
        wasSelected.erase(same);
    }
    if (onLoaded) onLoaded();
}

// 並べ替えと、続いた同じ高さの音の終わりの調整は MidiNotes::writeTo が行う (しないと、後ろの音が長さ 0 になって消える)
void NoteEditor::store()
{
    std::vector<juce::MidiMessage> events;
    events.reserve(notes.size() * 2 + controls.list.size() + hidden.size());
    for (const auto& n : notes)
    {
        events.push_back(juce::MidiMessage::noteOn (channel1(), n.pitch, n.velocity).withTimeStamp(n.start));
        events.push_back(juce::MidiMessage::noteOff(channel1(), n.pitch).withTimeStamp(n.end()));
    }
    events.insert(events.end(), controls.list.begin(), controls.list.end());
    events.insert(events.end(), hidden.begin(), hidden.end());
    MidiNotes::writeTo(clip.getSequence(), std::move(events));
    if (onStored) onStored();
}

//==============================================================================
// 1 回の編集 = クリップの中身を丸ごと差し替える。窓を閉じて開き直した後でも戻せるように、編集画面は覚えず、
// onReload がその時に開いている画面を探して読み直させる
namespace
{
class MidiContentAction : public juce::UndoableAction
{
public:
    struct State { juce::MidiMessageSequence events; double length { 0.0 }; };
    MidiContentAction(MidiClip& c, std::function<void(MidiClip*)> reload, State b, State a)
        : clip(c), onReload(std::move(reload)), before(std::move(b)), after(std::move(a)) {}

    bool perform() override { return apply(after); }
    bool undo()    override { return apply(before); }

private:
    bool apply(const State& s)
    {
        if (s.length > 0.0) clip.setDuration(s.length);   // 複製などで自動で延ばした長さも戻す
        auto& events = clip.getSequence();
        events.clear();
        events.addSequence(s.events, 0.0);
        events.updateMatchedPairs();
        if (onReload) onReload(&clip);
        return true;
    }

    MidiClip& clip;
    std::function<void(MidiClip*)> onReload;
    State before, after;
};

bool sameEvents(const juce::MidiMessageSequence& a, const juce::MidiMessageSequence& b)
{
    if (a.getNumEvents() != b.getNumEvents()) return false;
    for (int i = 0; i < a.getNumEvents(); ++i)
    {
        const auto& x = a.getEventPointer(i)->message;
        const auto& y = b.getEventPointer(i)->message;
        if (std::abs(x.getTimeStamp() - y.getTimeStamp()) > 1.0e-9 || x.getRawDataSize() != y.getRawDataSize()
            || std::memcmp(x.getRawData(), y.getRawData(), (size_t) x.getRawDataSize()) != 0) return false;
    }
    return true;
}
}

void NoteEditor::begin()
{
    if (undo == nullptr || pending) return;
    pending      = true;
    beforeEvents = clip.getSequence();
    beforeLength = clip.getDuration();
    juce::MessageManager::callAsync([weak = juce::WeakReference<NoteEditor>(this)] { if (weak != nullptr) weak->commit(); });
}

void NoteEditor::setHolding(bool on)
{
    holding = on;
    if (! on) commit();
}

void NoteEditor::commit()
{
    if (! pending || undo == nullptr || holding) return;
    pending = false;
    const auto before = std::exchange(beforeEvents, {});
    // 選んだだけで何も変わっていなければ積まない (何も起きない「元に戻す」が挟まる)
    if (sameEvents(before, clip.getSequence()) && std::abs(beforeLength - clip.getDuration()) < 1.0e-9) return;
    undo->beginNewTransaction("Edit MIDI notes");
    undo->perform(new MidiContentAction(clip, onReload, { before, beforeLength }, { clip.getSequence(), clip.getDuration() }));
}

//==============================================================================
std::vector<int> NoteEditor::targets() const
{
    if (! selected.empty()) return { selected.begin(), selected.end() };
    std::vector<int> all(notes.size());
    std::iota(all.begin(), all.end(), 0);
    return all;
}

void NoteEditor::change(const std::function<void()>& edit)
{
    begin();
    const auto before = notes;
    edit();
    if (notes == before) { notes = before; return; }   // 計算の端数も残さない
    store();
    redraw();
}

void NoteEditor::eraseAll(const std::set<int>& indices)
{
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) notes.erase(notes.begin() + *it);
    selected.clear();   // 番号が振り直される
}

int NoteEditor::add(const MidiNote& n)
{
    notes.push_back(n);
    selected.insert((int) notes.size() - 1);
    return (int) notes.size() - 1;
}

int NoteEditor::create(double at, int pitch)
{
    const double start = grid.snap(juce::jmax(0.0, at));
    if (start >= endSecs()) return -1;
    begin();
    MidiNote n;   // グリッドが Off の時の長さは MidiNote の初めの値
    n.pitch = pitch;
    n.start = juce::jmin(start, endSecs() - kShortestSecs);
    setLength(n, grid.on() ? juce::jmax(0.05, grid.cellEnd(start) - start) : n.length);
    selected.clear();
    return add(n);
}

void NoteEditor::setLength(MidiNote& n, double secs) const
{
    secs = juce::jmax(kShortestSecs, juce::jmin(secs, endSecs() - n.start));
    if (std::abs(secs - n.length) >= 1e-9) n.length = secs;   // 端数だけの違いなら触らない
}

void NoteEditor::selectAll()
{
    selected.clear();
    for (int i = 0; i < (int) notes.size(); ++i) selected.insert(i);
    redraw();
}

void NoteEditor::remove(int index)
{
    begin();
    eraseAll({ index });
    store();
    redraw();
}

void NoteEditor::deleteSelected()
{
    if (! selected.empty()) change([this] { eraseAll(std::set<int>(selected)); });
}

// グリッドには合わせない (線へずれると、続けて切った時に片方が縮んで見える)
void NoteEditor::split(int index, double at)
{
    const MidiNote whole = notes[(size_t) index];
    if (at <= whole.start + kShortestSecs || at >= whole.end() - kShortestSecs) return;   // 端に近すぎる
    change([&]
    {
        notes[(size_t) index].length = at - whole.start;
        MidiNote right = whole;
        right.start  = at;
        right.length = whole.end() - at;
        selected = { index };
        add(right);
    });
}

void NoteEditor::nudge(double secs, int semitones)
{
    if (selected.empty()) return;
    std::vector<MidiNote> group;
    for (const int i : selected) group.push_back(notes[(size_t) i]);
    int pitch = semitones;
    clampMove(group, secs, pitch);
    if (pitch != semitones) pitch = 0;   // 音域の端では動かさない (オクターブの移動が半端な高さにならない)
    change([&]
    {
        for (const int i : selected)
        {
            notes[(size_t) i].start += secs;
            notes[(size_t) i].pitch += pitch;
        }
    });
}

void NoteEditor::legato()   // もう届いているものは縮めない
{
    if (selected.empty()) return;
    change([this]
    {
        for (const int i : selected)
        {
            auto&  n    = notes[(size_t) i];
            double next = std::numeric_limits<double>::max();
            for (const auto& other : notes)
                if (other.start > n.start + 1.0e-6) next = juce::jmin(next, other.start);
            if (next < std::numeric_limits<double>::max()) n.length = juce::jmax(n.length, next - n.start);
        }
    });
}

void NoteEditor::quantizeStarts()   // 長さは変えない (クリップの終わりからはみ出す分だけ短くする)
{
    if (! grid.on() || notes.empty()) return;
    change([this]
    {
        for (const int i : targets())
        {
            auto& n = notes[(size_t) i];
            const double start = juce::jlimit(0.0, juce::jmax(0.0, endSecs() - kShortestSecs), grid.snap(n.start));
            if (std::abs(start - n.start) < 1.0e-9) continue;
            n.start = start;
            setLength(n, n.length);
        }
    });
}

void NoteEditor::quantizeEnds()   // 長さが 0 になる時は、始まりの次の線まで伸ばす
{
    if (! grid.on() || notes.empty()) return;
    change([this]
    {
        for (const int i : targets())
        {
            auto& n = notes[(size_t) i];
            double end = grid.snap(n.end());
            if (end <= n.start + 1e-9) end = grid.nextLine(n.start);
            setLength(n, end - n.start);
        }
    });
}

void NoteEditor::equalizeLengths()
{
    if (selected.size() < 2) return;
    const int first = *std::min_element(selected.begin(), selected.end(),
                                        [this](int a, int b) { return notes[(size_t) a].start < notes[(size_t) b].start; });
    change([&]
    {
        for (const int i : selected)
            if (i != first) setLength(notes[(size_t) i], notes[(size_t) first].length);
    });
}

// 前のノートは次の頭で切り、丸ごと隠れている (か同じ所で始まる) ものは後ろを消す
void NoteEditor::resolveOverlaps()
{
    change([this]
    {
        std::map<int, std::vector<int>> byPitch;
        for (const int i : targets()) byPitch[notes[(size_t) i].pitch].push_back(i);
        std::set<int> covered;
        for (auto& [pitch, line] : byPitch)
        {
            std::sort(line.begin(), line.end(), [this](int a, int b) { return notes[(size_t) a].start < notes[(size_t) b].start; });
            MidiNote* front = nullptr;   // 直前に残したノート
            for (const int i : line)
            {
                auto& n = notes[(size_t) i];
                if (front != nullptr && n.start < front->end() - 1e-9)
                {
                    if (n.end() <= front->end() + 1e-9 || n.start <= front->start + kShortestSecs) { covered.insert(i); continue; }
                    front->length = juce::jmax(kShortestSecs, n.start - front->start);
                }
                front = &n;
            }
        }
        if (! covered.empty()) eraseAll(covered);
    });
}

//==============================================================================
void NoteEditor::copy()
{
    if (selected.empty()) return;   // 何も選んでいなければ、前にコピーしたものを残す
    clipboard.clear();
    for (const int i : selected) clipboard.push_back(notes[(size_t) i]);
}

void NoteEditor::paste(double at)
{
    if (clipboard.empty()) return;
    if (at < 0.0 || at >= clip.getDuration())
    {
        at = 0.0;
        for (const auto& n : notes) at = juce::jmax(at, n.end());
    }
    auto copies = clipboard;
    const double first = std::min_element(copies.begin(), copies.end(), [](auto& a, auto& b) { return a.start < b.start; })->start;
    for (auto& n : copies) n.start += at - first;
    addCopies(copies);
}

// グリッドが ON なら、ずらす長さをグリッドの倍数へ切り上げて、複製が拍に乗るようにする。複製した方を選ぶので、
// 続けて押すと並べていける
void NoteEditor::duplicate()
{
    if (selected.empty()) return;
    std::vector<MidiNote> copies;
    double from = std::numeric_limits<double>::max(), to = 0.0;
    for (const int i : selected)
    {
        const auto& n = copies.emplace_back(notes[(size_t) i]);
        from = juce::jmin(from, n.start);
        to   = juce::jmax(to, n.end());
    }
    double span = grid.beatsBetween(from, to);   // 拍で数える (途中でテンポが変わる曲でも、複製が拍に乗る)
    if (span <= 0.0) return;
    if (grid.on())
    {
        const double unit = grid.beatsOf(grid.mode, from);
        span = std::ceil(span / unit - 1e-6) * unit;
    }
    for (auto& n : copies)
    {
        const double end = grid.advance(n.end(), span);
        n.start  = grid.advance(n.start, span);
        n.length = juce::jmax(kShortestSecs, end - n.start);
    }
    addCopies(copies);
}

// 足して選ぶ。クリップの終わりを越えたらクリップを延ばし、延ばせない所 (次のクリップ) からはみ出す分は短くするか捨てる
void NoteEditor::addCopies(const std::vector<MidiNote>& copies)
{
    begin();
    double end = 0.0;
    for (const auto& n : copies) end = juce::jmax(end, n.end());
    extendClipTo(end);
    selected.clear();
    for (auto n : copies)
    {
        if (n.start >= clip.getDuration() - kShortestSecs) continue;
        n.length = juce::jmin(n.length, clip.getDuration() - n.start);
        add(n);
    }
    store();
    redraw();
}

//==============================================================================
void NoteEditor::clampMove(const std::vector<MidiNote>& group, double& secs, int& semitones) const
{
    if (group.empty()) return;
    double first = group.front().start, last = 0.0;
    int lowest = group.front().pitch, highest = lowest;
    for (const auto& n : group)
    {
        first   = juce::jmin(first, n.start);
        last    = juce::jmax(last, n.end());
        lowest  = juce::jmin(lowest, n.pitch);
        highest = juce::jmax(highest, n.pitch);
    }
    if (clip.getDuration() > 0.0) secs = juce::jmin(secs, juce::jmax(0.0, clip.getDuration() - last));
    secs      = juce::jmax(secs, juce::jmin(0.0, -first));
    semitones = juce::jlimit(juce::jmin(0, -lowest), juce::jmax(0, kHighestPitch - highest), semitones);
}

void NoteEditor::extendClipTo(double noteEnd)
{
    const double was = clip.getDuration();
    if (was <= 0.0 || noteEnd <= was + 1e-9) return;
    double length = grid.nextBarLine(noteEnd);
    if (nextClipStart) length = juce::jmin(length, nextClipStart() - clip.getStartPosition());
    length = juce::jmax(length, was);

    // 右端を縮めて隠してあったノートと値は、延ばした分に入るなら捨てる (残すと、消したつもりの音が
    // 複製や貼り付けのはずみで鳴り出す。元に戻すと、これも戻る)
    const auto revealed = [was, length](const juce::MidiMessage& m) { return m.getTimeStamp() >= was && m.getTimeStamp() < length; };
    controls.list.erase(std::remove_if(controls.list.begin(), controls.list.end(), revealed), controls.list.end());
    for (size_t i = 0; i < hidden.size();)
    {
        if (! hidden[i].isNoteOn() || ! revealed(hidden[i])) { ++i; continue; }
        const bool hasOff = i + 1 < hidden.size() && hidden[i + 1].isNoteOff();   // on のすぐ後が、対の off
        hidden.erase(hidden.begin() + (std::ptrdiff_t) i, hidden.begin() + (std::ptrdiff_t) (i + (hasOff ? 2 : 1)));
    }
    clip.setDuration(length);
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 波形クリップを掴んで動かす操作。動かしている間は掴んだクリップだけを直接変え、離した時に、隣とのフェードを
// そろえ、下になったクリップを切って、変わった全部を 1 回の Undo に積む

#include "TimelineGesture.h"
#include "../AppColours.h"
#include "../Edit/ClipStretchMath.h"
#include "ClipStretchTools.h"
#include "ClipWave.h"
#include "TextImageCache.h"
#include "TimelineDrawParts.h"
#include <algorithm>

namespace
{
constexpr double kShortestClipSecs = 0.05;

double fileLengthOf(AudioClip& c) { return c.getThumbnail().getTotalLength(); }   // まだ読めていなければ 0

// 重なりの長さに合わせて、両側に同じ長さのフェードを入れる。両クリップの半分までに抑えてから入れないと、片方だけ
// 縮められて左右非対称になり、描画 (対称な X) と実音 (レベルの落ち込み) がずれる。重なりが無くなったら解除する
void setCrossfade(AudioClip& left, AudioClip& right, double overlap)
{
    const double xf = overlap > 0.001 ? juce::jmin(overlap, left.getDuration() * 0.5, right.getDuration() * 0.5) : 0.0;
    left.setFadeOutSecs(xf);
    right.setFadeInSecs(xf);
}

void bringToFront(Lane& lane, const AudioClip* clip)   // 並びの最後 = いちばん手前
{
    auto& clips = lane.clips;
    const auto it = std::find_if(clips.begin(), clips.end(), [clip](auto& c) { return c.get() == clip; });
    if (it != clips.end()) std::rotate(it, it + 1, clips.end());
}

//==============================================================================
// 掴んだ波形を変えて、離した時にまとめて積む操作の共通部分
class WaveGesture : public TimelineGesture
{
public:
    WaveGesture(TimelineScene& s, const juce::MouseEvent& e, ClipGrip g) : TimelineGesture(s, e), mode(g) {}
    ClipGrip grip() const override { return mode; }

protected:
    void remember(AudioClip* c) { before.push_back(ClipState::of(c)); }   // 動かす前に、変えるクリップを全部
    bool isAlive() const
    {
        return std::all_of(before.begin(), before.end(),
                           [this](const ClipState& s) { return ClipLookup::locate(scene.tracks, s.clip).valid(); });
    }
    bool isDragged(const AudioClip* c) const
    { return std::any_of(before.begin(), before.end(), [c](const ClipState& s) { return s.clip == c; }); }

    // 左端を by だけ動かしたクリップの音量の線を、音に対して動かさない (掴んだ時の形から毎回作る)
    static void keepEnvelope(const ClipState& old, double by)
    {
        if (! old.gainPoints.empty()) old.clip->getGainPointsRW() = AudioClip::trimmedEnvelope(old.gainPoints, by);
    }

    // ── 前後 ──
    // 並びは重なった部分でどちらの音が聞こえるかを決めるので、掴んでいる間だけ手前に出し、離したら戻す
    // (動かした時に手前へ移すのは、finish が Undo に積む編集として行う)
    void raise(const std::vector<ClipRef>& clips)
    {
        for (auto& r : clips)
            if (std::none_of(orders.begin(), orders.end(), [&r](auto& o) { return o.first == r.lane; }))
            {
                orders.push_back({ r.lane, {} });
                for (auto& c : r.lane->clips) orders.back().second.push_back(c.get());
            }
        for (auto& r : clips) bringToFront(*r.lane, r.clip);
    }
    void restoreOrder()
    {
        for (auto& [lane, order] : orders)
        {
            const auto was = [&order = order](const auto& c) { return std::find(order.begin(), order.end(), c.get()) - order.begin(); };
            std::stable_sort(lane->clips.begin(), lane->clips.end(), [&was](const auto& a, const auto& b) { return was(a) < was(b); });
        }
        orders.clear();
    }

    // ── 離した時 ──
    void finish()
    {
        const bool changed = std::any_of(before.begin(), before.end(),
                                         [](const ClipState& s) { return ClipState::of(s.clip).differsFrom(s, ClipState::kRounding); });
        if (! changed)
        {
            for (auto& s : before)
                if (ClipState::of(s.clip).differsFrom(s)) s.restore();   // 計算の端数だけの差は残さない
            return;
        }

        std::vector<ClipRef> dragged;
        std::vector<Lane*>   lanes;
        for (auto& s : before)
        {
            old[s.clip] = s;
            dragged.push_back(ClipLookup::locate(scene.tracks, s.clip));
            if (std::find(lanes.begin(), lanes.end(), dragged.back().lane) == lanes.end()) lanes.push_back(dragged.back().lane);
        }
        std::vector<ClipState> touched;                      // 影響する行の全クリップの、動かす前の状態
        std::vector<CrossfadeKeeper::Snapshot> crossfades;   // lanes と同じ並び
        for (auto* lane : lanes)
        {
            crossfades.push_back(CrossfadeKeeper::find(*lane));
            for (auto& c : lane->clips) touched.push_back(old.try_emplace(c.get(), ClipState::of(c.get())).first->second);
        }

        const bool resized = mode == ClipGrip::ResizeLeft || mode == ClipGrip::ResizeRight;
        if (mode == ClipGrip::Move || mode == ClipGrip::CrossfadeCentre) for (auto* lane : lanes) followOverlaps(*lane);
        if (resized) for (auto& ref : dragged) releaseCrossfade(ref);

        session.edit.begin();
        session.edit.record(touched, {}, ClipEditor::Step::Same);
        if (mode == ClipGrip::Move || resized)
        {
            for (auto& ref : dragged) cutClipsUnder(ref);
            std::vector<AudioClip*> clips;
            for (auto& ref : dragged) clips.push_back(ref.clip);
            for (size_t n = 0; n < lanes.size(); ++n) session.edit.keepCrossfades(*lanes[n], crossfades[n], clips);
            for (auto* lane : lanes)
            {
                const auto order = EditActions::LaneOrderAction::orderOf(*lane);
                for (auto& ref : dragged) if (ref.lane == lane) bringToFront(*lane, ref.clip);
                session.edit.recordOrder(*lane, order);
            }
        }

        // 下になって消えたクリップを選んでいたら外す
        const auto selected = session.selection.clips().size();
        session.selection.refresh();
        if (session.selection.clips().size() != selected) session.selection.notify();
    }

    ClipGrip mode;
    std::vector<ClipState> before;

private:
    std::vector<std::pair<Lane*, std::vector<const AudioClip*>>> orders;   // 掴む前の並び

    // クロスフェードを、動かした後の重なりに合わせる。動かしたクリップが関わる重なりだけを見る。
    // 前から重なっていたものは重なり全体、新しくできた重なりは短いクロスフェードにする
    void followOverlaps(Lane& lane)
    {
        for (size_t i = 0; i < lane.clips.size(); ++i)
            for (size_t j = i + 1; j < lane.clips.size(); ++j)
            {
                auto *left = lane.clips[i].get(), *right = lane.clips[j].get();
                if (! isDragged(left) && ! isDragged(right)) continue;
                if (left->getStartPosition() > right->getStartPosition()) std::swap(left, right);
                if (right->getEndPosition() <= left->getEndPosition() + 0.001) continue;   // 片方の中に収まる重なりはクロスフェードではない
                const double overlap = left->getEndPosition() - right->getStartPosition();
                if (overlap <= 0.001 || (left->getFadeOutSecs() <= 0.0 && right->getFadeInSecs() <= 0.0)) continue;

                // 重なりの両端とも動いていない、または 2 つ一緒に動いた = 重なりは前のまま。
                // 前からクロスフェードでなかったのなら、そのままにする
                const auto &oldLeft = old.at(left), &oldRight = old.at(right);
                const auto same = [](double a, double b) { return std::abs(a - b) < 1.0e-9; };
                const bool stayed   = same(left->getEndPosition(), oldLeft.end()) && same(right->getStartPosition(), oldRight.startPos);
                const bool together = same(overlap, oldLeft.end() - oldRight.startPos)
                                   && oldLeft.duration == left->getDuration() && oldRight.duration == right->getDuration();
                if ((stayed || together) && (oldLeft.fadeOut < overlap - 0.005 || oldRight.fadeIn < overlap - 0.005)) continue;

                const bool existed = juce::jmin(oldLeft.end(), oldRight.end()) - juce::jmax(oldLeft.startPos, oldRight.startPos) > 0.001;
                // 両方に同じ長さを入れる (別々に抑えられると左右の長さが違い、つなぎ目で音量が下がる)
                setCrossfade(*left, *right, existed ? overlap : juce::jmin(overlap, (double) ClipEditor::kMinCrossfadeSecs));
            }
    }

    // 端を動かした側のクロスフェードを解く
    void releaseCrossfade(const ClipRef& ref) const
    {
        const double start = ref.clip->getStartPosition(), end = ref.clip->getEndPosition();
        for (auto& c : ref.lane->clips)
        {
            if (c.get() == ref.clip || juce::jmin(end, c->getEndPosition()) - juce::jmax(start, c->getStartPosition()) <= -0.001) continue;
            const bool onLeft = c->getStartPosition() < start;
            if (onLeft && mode == ClipGrip::ResizeLeft)         { c->setFadeOutSecs(0.0); ref.clip->setFadeInSecs(0.0); }
            else if (! onLeft && mode == ClipGrip::ResizeRight) { c->setFadeInSecs(0.0);  ref.clip->setFadeOutSecs(0.0); }
        }
    }

    // 下になったクリップを切る。一緒に動かしたものと、前から重なっていたもの (クロスフェード) は切らない
    void cutClipsUnder(const ClipRef& ref)
    {
        const auto& was = old.at(ref.clip);
        std::vector<AudioClip*> keep;
        for (auto& s : before) keep.push_back(s.clip);
        for (auto& c : ref.lane->clips)
            if (juce::jmin(was.end(), c->getEndPosition()) - juce::jmax(was.startPos, c->getStartPosition()) > 0.001) keep.push_back(c.get());
        session.edit.clearSpace(*ref.track, *ref.lane, ref.clip->getStartPosition(), ref.clip->getEndPosition(), 0.0, keep);
    }

    std::map<AudioClip*, ClipState> old;   // 影響する行の全クリップの、動かす前の状態
};

//==============================================================================
// 端・フェード・音量・音量の点
class ShapeClip : public WaveGesture
{
public:
    ShapeClip(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& r, ClipGrip g, int gainPoint)
        : WaveGesture(s, e, g), ref(r), was(ClipState::of(r.clip)), point(gainPoint)
    {
        remember(r.clip);
        if (g == ClipGrip::ResizeLeft || g == ClipGrip::ResizeRight) raise(session.selection.clips());
    }

    void drag(const juce::MouseEvent& e) override
    {
        if (! isAlive()) return;
        auto& clip = *ref.clip;
        const double by = isJitter(e) ? 0.0 : moved(e);
        switch (mode)
        {
            case ClipGrip::FadeIn:      clip.setFadeInSecs (juce::jmax(0.0, was.fadeIn  + by)); break;
            case ClipGrip::FadeOut:     clip.setFadeOutSecs(juce::jmax(0.0, was.fadeOut - by)); break;
            case ClipGrip::ResizeLeft:  resizeLeft(e);  break;
            case ClipGrip::ResizeRight: resizeRight(e); break;
            case ClipGrip::Gain:        // 縦 4px = 1dB、上 = 大きく
                clip.setGain(juce::Decibels::decibelsToGain(
                    juce::jlimit(-60.0f, 12.0f, juce::Decibels::gainToDecibels(was.gain, -60.0f) - (float) (e.getDistanceFromDragStartY() * 0.25)), -60.0f));
                break;
            case ClipGrip::GainPoint:   movePoint(e);   break;
            default: break;
        }
        scene.repaint();
    }
    void release(const juce::MouseEvent&) override
    {
        if (! isAlive()) return;
        restoreOrder();
        finish();
    }

private:
    // 右端は動かさない。ファイルの頭より前へは伸ばさず、曲の頭より前にも出さない
    void resizeLeft(const juce::MouseEvent& e)
    {
        const double latest   = was.end() - kShortestClipSecs;
        const double earliest = juce::jmin(juce::jmax(0.0, was.startPos - was.fileOffset), latest);
        const double start    = isJitter(e) ? was.startPos : juce::jlimit(earliest, latest, scene.snapUnlessFree(was.startPos + moved(e), e));
        ref.clip->setStartPosition(start);
        ref.clip->setFileOffset(juce::jmax(0.0, was.fileOffset + (start - was.startPos)));
        ref.clip->setDuration(was.end() - start);
        keepEnvelope(was, start - was.startPos);
    }
    void resizeRight(const juce::MouseEvent& e)
    {
        const double file    = fileLengthOf(*ref.clip);
        const double longest = juce::jmax(kShortestClipSecs, file > 0.0 ? file - was.fileOffset : was.end() - was.startPos);
        ref.clip->setDuration(isJitter(e) ? was.end() - was.startPos
                                          : juce::jlimit(kShortestClipSecs, longest, scene.snapUnlessFree(was.end() + moved(e), e) - was.startPos));
    }

    void movePoint(const juce::MouseEvent& e)
    {
        auto& points = ref.clip->getGainPointsRW();
        if (point < 0 || point >= (int) points.size()) return;
        const auto  row  = scene.layout.laneSpan(ref.trackIdx, ref.laneIdx);
        const int   half = (row.height - 4) / 2;
        const float norm = juce::jlimit(-1.0f, 1.0f, -(float) (e.y - (row.top + row.height / 2)) / juce::jmax(1, half));
        const float dB   = norm >= 0.0f ? norm * 12.0f : norm * 60.0f;   // 上 = +12dB、中央 = 0dB、下 = -60dB
        auto& p = points[(size_t) point];
        p.time = juce::jlimit(0.0, ref.clip->getDuration(), timeAt(e) - ref.clip->getStartPosition());
        // 線は「クリップゲイン + ポイント」の高さで描いているので、ポイントにはその差を入れる
        p.dB   = juce::jlimit(-60.0f, 60.0f, dB - juce::Decibels::gainToDecibels(ref.clip->getGain(), -60.0f));

        // 隣の点を追い越したら入れ替えて、時間の順を保つ
        const auto time = [&](int i) { return points[(size_t) i].time; };
        for (; point > 0 && time(point) < time(point - 1); --point)                        std::swap(points[(size_t) point], points[(size_t) point - 1]);
        for (; point < (int) points.size() - 1 && time(point) > time(point + 1); ++point)  std::swap(points[(size_t) point], points[(size_t) point + 1]);
    }

    ClipRef         ref;
    const ClipState was;
    int             point;   // 掴んでいる音量の点
};

//==============================================================================
// クリップの移動。選んでいる他のクリップも一緒に動く。別の行 / トラックの無い所へも移せる
class MoveClips : public WaveGesture
{
public:
    MoveClips(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& r) : WaveGesture(s, e, ClipGrip::Move), clips { r }
    {
        for (auto& o : s.session.selection.others) clips.push_back(o);
        for (auto& c : clips) remember(c.clip);
        for (auto& o : before) earliest = juce::jmin(earliest, o.startPos);
        raise(clips);
    }

    void drag(const juce::MouseEvent& e) override
    {
        if (! isAlive()) return;
        // Cmd / Ctrl を押している間は時間を固定する (別のトラックへ「同じ位置のまま」移したい時のため)
        const double start = before.front().startPos;
        double to = e.mods.isCommandDown() || isJitter(e) ? start : scene.snap(juce::jmax(0.0, start + moved(e)));
        double by = to - start;
        if (by < -earliest) to = start + (by = -earliest);   // そろって動かす: 左へは、いちばん左のクリップが曲頭に着くまで
        for (auto& o : before) o.clip->setStartPosition(juce::jmax(0.0, o.startPos + by));
        before.front().clip->setStartPosition(to);   // 掴んだものは、計算の端数を足さずグリッドちょうどに置く
        over = scene.layout.rowAt(e.y);
        scene.repaint();
    }

    void release(const juce::MouseEvent& e) override
    {
        if (! isAlive()) return;
        restoreOrder();
        if (! dropOnOtherRow(e.y)) finish();
    }

    // 別の行の上にいる時は、そこに置いた時の姿を出す
    void paintOnTop(juce::Graphics& g) const override
    {
        const auto& r = clips.front();
        if (! over || (over->track == r.trackIdx && over->lane == r.laneIdx) || ! isAlive()) return;
        const auto row = scene.layout.laneSpan(over->track, over->lane);
        const juce::Rectangle<int> box { scene.layout.left(*r.clip), row.top + 1, scene.layout.width(*r.clip), row.height - 2 };
        const auto colour = r.track->getColour();

        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(scene.layout.area());
        g.setColour(colour.withAlpha(0.4f));
        g.fillRoundedRectangle(box.toFloat(), 2.0f);
        ClipWave::draw(g, *r.clip, box.reduced(0, 4), r.clip->getFileOffset(), r.clip->getDuration(),
                       ClipWave::heightOf(scene, *r.clip), colour.brighter(0.9f).withAlpha(0.5f));
        g.setColour(juce::Colour(0xffff8800).withAlpha(0.85f));
        g.drawRoundedRectangle(box.toFloat(), 2.0f, 2.0f);
    }

private:
    struct Destination { ClipRef from; Track* track { nullptr }; Lane* lane { nullptr }; };

    void restoreAll() { for (auto& s : before) s.restore(); }

    // 離した所が元と別の行なら、そこへ移す。同じ行の中なら false (finish が受け持つ)
    bool dropOnOtherRow(int y)
    {
        const auto row   = scene.layout.rowAt(y);
        auto*      track = row ? scene.tracks.getTrack(row->track) : nullptr;
        if (track == nullptr || ! track->isAudioTrack()) return dropBelowAllTracks(y);   // フォルダや MIDI の行には置けない (音が鳴らない)
        auto moves = planMove(row->track, row->lane);
        if (moves.empty()) return false;
        moveToRows(moves);
        return true;
    }

    // 全トラックより下の空いている所 = 新しいトラックを作って移す (1 つだけ動かしている時)
    bool dropBelowAllTracks(int y)
    {
        if (clips.size() > 1 || ! scene.moveToNewTrack) return false;
        if (y < scene.layout.area().getY() + scene.tracks.getTotalHeight() - scene.layout.scrollY) return false;

        // 元のクリップは動かす前の位置へ戻してから渡す。これで
        //  (1) 端のフェードを既定へ戻すかを、通りすがりの重なりでなく元の隣接関係で決められる
        //  (2) 元に戻した時に、元のクリップが元の位置へ戻る
        const auto   r       = clips.front();
        const double dropped = r.clip->getStartPosition();
        restoreAll();
        auto made = ClipEditor::withoutCrossfades(*r.clip, *r.lane);
        made.startPos = dropped;
        scene.moveToNewTrack(made, r.track->isStereo(), r.lane, r.clip);
        return true;
    }

    // 掴んだクリップと同じだけ上下へずらした行へ全員を移す。移せない行 (MIDI やフォルダ、範囲外) に当たる
    // クリップが 1 つでもあれば、上下には動かさない
    std::vector<Destination> planMove(int toTrack, int toLane) const
    {
        const auto& main  = clips.front();
        auto*       track = scene.tracks.getTrack(toTrack);
        auto*       lane  = track->getLane(toLane);
        if (lane == nullptr || lane == main.lane) return {};

        const int fromTrack = scene.tracks.indexOf(main.track);
        std::vector<Destination> moves;
        for (auto& r : clips)
        {
            Destination to { r, track, lane };
            if (r.lane != main.lane)
            {
                const int own = scene.tracks.indexOf(r.track);
                to.track = own >= 0 ? scene.tracks.getTrack(own + toTrack - fromTrack) : nullptr;
                to.lane  = to.track != nullptr && to.track->isAudioTrack()
                         ? to.track->getLane(toTrack == fromTrack ? r.laneIdx + (toLane - main.laneIdx) : r.laneIdx) : nullptr;
            }
            if (to.lane == nullptr) return {};
            moves.push_back(to);
        }
        return moves;
    }

    // 元の行から消して、移動先に置く
    void moveToRows(std::vector<Destination>& moves)
    {
        // 元の行での前後 (重なりでどちらが聞こえるか) を保つため、行の並び順で置く
        const auto order = [](const Destination& m)
        {
            auto& list = m.from.lane->clips;
            return std::find_if(list.begin(), list.end(), [&m](auto& c) { return c.get() == m.from.clip; }) - list.begin();
        };
        std::stable_sort(moves.begin(), moves.end(), [&](auto& a, auto& b) { return order(a) < order(b); });

        // 全員を動かす前の位置へ戻してから内容を控える (クロスフェードの端かどうかは元の並びで決まり、
        // 元に戻した時も元の位置へ戻る)
        std::vector<double> dropped;
        for (auto& m : moves) dropped.push_back(m.from.clip->getStartPosition());
        restoreAll();

        std::vector<ClipEditor::Placement> list;
        for (size_t n = 0; n < moves.size(); ++n)
        {
            const auto& from = moves[n].from;
            auto clip = ClipEditor::withoutCrossfades(*from.clip, *from.lane);
            for (auto& o : moves)   // 重なっている相手も一緒に動くなら、クロスフェードはそのまま持っていく
            {
                if (o.from.clip == from.clip || o.from.lane != from.lane) continue;
                const double a = o.from.clip->getStartPosition(), b = o.from.clip->getEndPosition();
                if (a < clip.startPos - 0.001 && b > clip.startPos + 0.001) clip.fadeIn  = from.clip->getFadeInSecs();
                if (a < clip.end() - 0.001    && b > clip.end() + 0.001)    clip.fadeOut = from.clip->getFadeOutSecs();
            }
            clip.startPos = dropped[n];
            list.push_back({ moves[n].track, moves[n].lane, clip });
        }

        session.edit.begin("Move to Track");
        for (auto& m : moves) session.edit.remove(*m.from.lane, m.from.clip);
        session.edit.place(list);
        session.selection.set({});
    }

    std::vector<ClipRef> clips;      // 先頭が掴んだもの
    double earliest { std::numeric_limits<double>::max() };
    std::optional<TimelineLayout::Row> over;
};

//==============================================================================
// 重なりの X。右端 = 左のクリップの終わり、左端 = 右のクリップの始まり、中央 = 重なりごと動かす
class DragCrossfade : public WaveGesture
{
public:
    DragCrossfade(TimelineScene& s, const juce::MouseEvent& e, const ClipGrips::CrossfadeHit& hit)
        : WaveGesture(s, e, hit.grip), left(*hit.left), right(*hit.right), wasLeft(ClipState::of(hit.left)), wasRight(ClipState::of(hit.right))
    {
        // どの掴み方でも両方のフェードが変わるので、両方を控える (片方だけだと、元に戻した時に左右非対称になる)
        remember(hit.left);
        remember(hit.right);
    }

    void drag(const juce::MouseEvent& e) override
    {
        if (! isAlive() || (! dragging && isJitter(e))) return;
        dragging = true;
        const double by = isJitter(e) ? 0.0 : moved(e);   // 押した所へ戻したら、元の位置
        if      (mode == ClipGrip::CrossfadeRight) moveRight(by);
        else if (mode == ClipGrip::CrossfadeLeft)  moveLeft(by);
        else                                       moveBoth(by);
        scene.repaint();
    }
    void release(const juce::MouseEvent&) override { if (isAlive()) finish(); }

private:
    // 左のクリップは、音声ファイルの終わりより先へは伸ばさない (超えると、音の無い区間がフェードアウトの対象になる)
    double fileEndOfLeft(double unknown) const
    {
        const double length = fileLengthOf(left);
        return length > 0.0 ? wasLeft.startPos + length - wasLeft.fileOffset : unknown;
    }
    void setRightStart(double start, double by)   // 右のクリップの終わりは動かさない
    {
        right.setStartPosition(start);
        right.setFileOffset(wasRight.fileOffset + by);
        right.setDuration(wasRight.end() - start);
        keepEnvelope(wasRight, by);
    }

    void moveRight(double by)
    {
        const double lo  = wasLeft.startPos + kShortestClipSecs;
        const double hi  = juce::jmax(lo, juce::jmin(right.getEndPosition() - 0.01, fileEndOfLeft(juce::jmax(wasLeft.end(), left.getEndPosition()))));
        const double end = juce::jlimit(lo, hi, wasLeft.end() + by);
        left.setDuration(end - wasLeft.startPos);
        setCrossfade(left, right, end - wasRight.startPos);
    }
    void moveLeft(double by)
    {
        const double start = juce::jlimit(juce::jmax(0.0, wasRight.startPos - wasRight.fileOffset), wasRight.end() - kShortestClipSecs,
                                          wasRight.startPos + by);
        setRightStart(start, start - wasRight.startPos);
        setCrossfade(left, right, wasLeft.end() - start);
    }
    void moveBoth(double by)   // 重なりの長さは変えない
    {
        const double overlap = wasLeft.end() - wasRight.startPos;
        // 右のクリップの頭 / 曲の頭まで、左は最低の長さを残す
        double lo = juce::jmax(juce::jmax(-wasRight.fileOffset, -wasRight.startPos), wasLeft.startPos + kShortestClipSecs - wasLeft.end());
        double hi = juce::jmin(fileEndOfLeft(1e9) - wasLeft.end(), wasRight.end() - kShortestClipSecs - wasRight.startPos);
        // どちらのクリップもクロスフェードの 2 倍より短くしない (短いとフェードが重なりより短くなって音が
        // 急に変わり、さらに動かすと相手のクリップを飲み込んでしまう)
        lo = juce::jmax(lo, juce::jmin(0.0, wasLeft.startPos + 2.0 * overlap - wasLeft.end()));
        hi = juce::jmax(lo, juce::jmin(hi, juce::jmax(0.0, wasRight.end() - 2.0 * overlap - wasRight.startPos)));
        by = juce::jlimit(lo, hi, by);

        left.setDuration(wasLeft.end() + by - wasLeft.startPos);
        if (const double start = wasRight.startPos + by;
            start >= 0.0 && wasRight.fileOffset + by >= 0.0 && wasRight.end() - start > kShortestClipSecs)
            setRightStart(start, by);
    }

    AudioClip &left, &right;
    const ClipState wasLeft, wasRight;
    bool dragging { false };
};

//==============================================================================
// 下側の角 = 伸縮。動かしている間は見た目だけを変え、離した時に元のファイルから 1 回だけ作る
class StretchClip : public TimelineGesture
{
public:
    StretchClip(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& r, bool fromLeft)
        : TimelineGesture(s, e), ref(r), anchorEnd(fromLeft), start(r.clip->getStartPosition()), end(r.clip->getEndPosition()),
          startRatio(r.clip->getStretch().isActive() ? r.clip->getStretch().ratio : 1.0), ratio(startRatio)
    {
        const auto& stretch = r.clip->getStretch();
        length = ClipStretchMath::spanOf(r.clip->getFileOffset(), r.clip->getDuration(), stretch.isActive(), stretch.ratio, stretch.srcStart).duration;
    }
    ClipGrip grip() const override { return anchorEnd ? ClipGrip::StretchLeft : ClipGrip::StretchRight; }

    void drag(const juce::MouseEvent& e) override
    {
        if (length <= 0.0) return;
        const double at = scene.snapUnlessFree(juce::jmax(0.0, timeAt(e)), e);
        ratio = isJitter(e) ? startRatio : ClipStretchMath::ratioForDuration({ 0.0, length }, anchorEnd ? end - at : at - start);
        scene.repaint();
    }

    void release(const juce::MouseEvent&) override
    {
        if (std::abs(ratio - startRatio) < 1.0e-4) return;   // 倍率が変わっていない = クリック
        // 作っている間は進み具合の窓が出るので、マウスの処理が終わってから始める
        juce::MessageManager::callAsync([session = juce::WeakReference<EditSession>(&session), clip = ref.clip, ratio = ratio, anchorEnd = anchorEnd]
        {
            if (session == nullptr) return;
            if (const auto now = ClipLookup::locate(session->tracks, clip); now.valid())
                ClipStretchTools::apply(*session, now.track, now.clip, ratio, anchorEnd);
        });
    }

    // 元の位置を暗く覆い、新しい長さの四角へ今の波形をそのまま引き伸ばして描く
    void paintUnderPlayhead(juce::Graphics& g) const override
    {
        const auto now = ClipLookup::locate(scene.tracks, ref.clip);
        if (! now.valid()) return;
        const auto   row      = scene.layout.laneSpan(now.trackIdx, now.laneIdx);
        const double newStart = anchorEnd ? juce::jmax(0.0, end - length * ratio) : start;
        const auto   boxAt    = [&](double from, double to)
        {
            const int x1 = (int) scene.layout.xOf(from), x2 = (int) scene.layout.xOf(to);
            return juce::Rectangle<int>(x1, row.top + 1, juce::jmax(1, x2 - x1), row.height - 2);
        };
        const auto box    = boxAt(newStart, newStart + length * ratio);
        const auto colour = now.track->getColour(), orange = juce::Colour(0xffffa040);

        g.setColour(AppColours::trackBg.withAlpha(0.85f));
        g.fillRect(boxAt(start, end));
        g.setColour(colour.withAlpha(0.35f));
        g.fillRoundedRectangle(box.toFloat(), 2.0f);
        ClipWave::draw(g, *now.clip, box.reduced(0, 3), now.clip->getFileOffset(), now.clip->getDuration(),
                       ClipWave::heightOf(scene, *now.clip), colour.brighter(0.9f).withAlpha(0.7f));
        g.setColour(orange.withAlpha(0.9f));
        g.drawRoundedRectangle(box.toFloat(), 2.0f, 1.5f);

        const auto badge = juce::Rectangle<int>(0, 0, 46, 16).withCentre({ box.getCentreX(), box.getY() + 12 });
        g.setColour(juce::Colours::black.withAlpha(0.7f));
        g.fillRoundedRectangle(badge.toFloat(), 3.0f);
        TextImageCache::getInstance().drawText(g, juce::String(juce::roundToInt(ratio * 100.0)) + "%", badge,
                                               TimelineDraw::nameFont(), orange, juce::Justification::centred);
    }

private:
    ClipRef      ref;
    bool         anchorEnd;            // 右端を固定 (左下の角)
    const double start, end;           // 掴んだ時
    double       length { 0.0 };       // 元の音での長さ (倍率の基準)
    const double startRatio;
    double       ratio;
};
}

TimelineGestures::Ptr TimelineGestures::dragClip(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& ref, ClipGrip grip)
{
    if (grip == ClipGrip::Move)  return std::make_shared<MoveClips>(s, e, ref);
    if (grip == ClipGrip::Range) return selectRange(s, e);
    return std::make_shared<ShapeClip>(s, e, ref, grip, grip == ClipGrip::GainPoint ? ClipGrips::gainPointAt(s, ref, e.x, e.y) : -1);
}

TimelineGestures::Ptr TimelineGestures::dragCrossfade(TimelineScene& s, const juce::MouseEvent& e, const ClipGrips::CrossfadeHit& hit)
{
    return std::make_shared<DragCrossfade>(s, e, hit);
}

TimelineGestures::Ptr TimelineGestures::stretchClip(TimelineScene& s, const juce::MouseEvent& e, const ClipRef& ref, bool fromLeft)
{
    return std::make_shared<StretchClip>(s, e, ref, fromLeft);
}

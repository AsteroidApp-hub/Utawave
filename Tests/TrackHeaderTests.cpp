// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// Utawave — 左のトラック欄 (TrackHeaderPanel / TrackHeaderView) のユニットテスト
//
// 本物の部品を画面に載せずに作り、合成 MouseEvent で動かす。
//   ・行の位置がトラックの並び (タイムラインと同じ計算) と一致する。スクロール・テイク表示・閉じたフォルダでも
//   ・テイク行の S / ↑ は「描かれている場所」を押すと、その行だけに効く (高さを変えても)
//   ・INS スロットは見えている枠に落とすとその番号へ入り、隠れた枠やテイク行には入らない
//   ・高さのドラッグ、並べ替え、フォルダへの出し入れ、複数選択、開閉ボタン
// S / ↑ の場所は計算式を写さず、実際に描いた画像の色から探す (描画と当たり判定のずれを見つけるため)。
// expect は ASCII。

#include <JuceHeader.h>
#include "../Source/AppColours.h"
#include "../Source/UI/TrackHeaderPanel.h"
#include "../Source/Tracks/TrackManager.h"

namespace
{

class TrackHeaderTests : public juce::UnitTest
{
public:
    TrackHeaderTests() : juce::UnitTest("Track headers") {}

    static constexpr int kCtl  = 240;   // INS を出していない時の幅
    static constexpr int kWide = 410;   // INS を出している時の幅
    static constexpr int kRuler = 80;

    static juce::MouseEvent ev(juce::Component& c, juce::Point<int> p, juce::Point<int> down, int extraMods = 0)
    {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(),
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | extraMods),
                                0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, juce::Time::getCurrentTime(), down.toFloat(),
                                juce::Time::getCurrentTime(), 1, p != down);
    }

    // ヘッダー 1 本だけの場面
    struct One
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        Track&                   track;
        TrackHeaderView          view;
        int                      promoted { 0 }, promotedLane { -1 }, changed { 0 };
        bool                     canPromote { true };

        explicit One(int takes, int width = kCtl)
            : track(*tm.addTrack("T")), view(track)
        {
            for (int i = 1; i <= takes; ++i) track.ensureLane(i);
            track.setLanesCollapsed(false);
            view.setTrackIndex(0);
            view.onChanged             = [this] { ++changed; };
            view.onLanePromoteRequest  = [this](int li) { ++promoted; promotedLane = li; };
            view.getLanePromoteEnabled = [this](int) { return canPromote; };
            layout(width);
        }
        void layout(int width) { view.setSize(width, track.getTotalHeight()); view.resized(); }
        void click(juce::Point<int> p)
        {
            juce::Component& c = view;
            c.mouseDown(ev(view, p, p));
            c.mouseUp(ev(view, p, p));
        }
        int soloMask() const
        {
            int m = 0;
            for (int li = 1; li < track.getLaneCount(); ++li) if (track.getLane(li)->soloed) m |= 1 << li;
            return m;
        }
        // テイク行 li に、色 c で塗られた 20x16 前後の四角が描かれている場所 (無ければ空)
        juce::Rectangle<int> drawnBox(int li, juce::Colour c)
        {
            juce::Image img(juce::Image::ARGB, view.getWidth(), view.getHeight(), true, juce::SoftwareImageType());
            { juce::Graphics g(img); view.paintEntireComponent(g, true); }
            const int top = track.getMainHeight() + (li - 1) * track.getLaneHeight();   // 仕様を直に書く
            juce::Rectangle<int> box;
            // 右端 60px だけを見る (左のトラック色の帯などを拾わない)
            for (int y = top; y < top + track.getLaneHeight(); ++y)
                for (int x = view.getWidth() - 60; x < view.getWidth(); ++x)
                {
                    const auto p = img.getPixelAt(x, y);
                    if (std::abs(p.getRed() - c.getRed()) + std::abs(p.getGreen() - c.getGreen())
                        + std::abs(p.getBlue() - c.getBlue()) > 12) continue;
                    const juce::Rectangle<int> px(x, y, 1, 1);
                    box = box.isEmpty() ? px : box.getUnion(px);
                }
            return box;
        }
    };

    // 複数トラックのパネル
    struct Many
    {
        juce::AudioFormatManager fmt;
        TrackManager             tm { fmt };
        TrackHeaderPanel         panel { tm };

        explicit Many(int n, int width = kCtl + 1, int height = 900)
        {
            panel.setRulerHeight(kRuler);
            panel.setSize(width, height);
            tm.onChanged         = [this] { panel.refresh(); };
            panel.onTrackChanged = [this] { panel.resized(); };
            for (int i = 0; i < n; ++i) tm.addTrack(juce::String::charToString((juce::juce_wchar) ('A' + i)));
            panel.refresh();
        }
        ~Many() { tm.onChanged = nullptr; }

        TrackHeaderView* view(int i)
        {
            for (auto* c : panel.getChildren())
                if (auto* v = dynamic_cast<TrackHeaderView*>(c); v != nullptr && v->getTrackIndex() == i) return v;
            return nullptr;
        }
        // パネル座標のドラッグ。実際と同じく、ヘッダー → パネルの順に届く
        void drag(juce::Point<int> from, juce::Point<int> to, int mods = 0)
        {
            juce::Component::SafePointer<juce::Component> hit;
            for (auto* c : panel.getChildren())
                if (dynamic_cast<TrackHeaderView*>(c) != nullptr && c->isVisible() && c->getBounds().contains(from)) hit = c;
            if (hit == nullptr) return;
            juce::Component& p = panel;
            auto at = [&](juce::Point<int> q) { return ev(*hit, q - hit->getPosition(), from - hit->getPosition(), mods); };
            hit->mouseDown(at(from));
            p.mouseDown(at(from));
            if (to != from) { const auto e = at(to); hit->mouseDrag(e); p.mouseDrag(e); }
            const auto e = at(to);
            hit->mouseUp(e);
            p.mouseUp(e);   // ここで並べ替わるとヘッダーは作り直される
        }
        void click(int i, int mods = 0) { const auto p = body(i); drag(p, p, mods); }
        juce::Point<int> body(int i) { return view(i)->getPosition().translated(15, 25); }   // 部品の無い所
        juce::String order() const
        {
            juce::String s;
            for (int i = 0; i < tm.getTrackCount(); ++i) s += tm.getTrack(i)->getName();
            return s;
        }
        int index(const juce::String& name) const
        {
            for (int i = 0; i < tm.getTrackCount(); ++i) if (tm.getTrack(i)->getName() == name) return i;
            return -1;
        }
        juce::String selection() const
        {
            juce::String s;
            for (int i : panel.getSelectedTrackIndices()) s += tm.getTrack(i)->getName();
            return s;
        }
    };

    static juce::Button* button(juce::Component& c, const juce::String& text)
    {
        for (auto* k : c.getChildren())
            if (auto* b = dynamic_cast<juce::Button*>(k); b != nullptr && b->getButtonText() == text) return b;
        return nullptr;
    }
    static juce::Array<juce::Button*> slotButtons(juce::Component& c)   // 空き INS スロットの "+" (上から)
    {
        juce::Array<juce::Button*> out;
        for (auto* k : c.getChildren())
            if (auto* b = dynamic_cast<juce::Button*>(k); b != nullptr && b->getButtonText() == "+") out.add(b);
        return out;
    }

    void runTest() override
    {
        testRowPositions();
        testTakeButtons();
        testTakeButtonsHiddenOrDisabled();
        testInsertSlots();
        testHeightDrag();
        testReorderAndFolders();
        testSelection();
        testToggleButtons();
    }

    void expectRows(Many& s, int scroll, const juce::String& what)
    {
        int y = kRuler - scroll;
        for (int i = 0; i < s.tm.getTrackCount(); ++i)
        {
            auto* t = s.tm.getTrack(i);
            auto* v = s.view(i);
            expect(v != nullptr, what + ": a header exists for every track");
            if (v == nullptr) return;
            const auto label = what + " track " + juce::String(i);
            expectEquals(v->getY(), y, label + ": top follows the rows above");
            expectEquals(v->getY(), kRuler - scroll + s.tm.getTrackY(i), label + ": top equals the timeline row");
            expectEquals(v->getHeight(), t->getTotalHeight(), label + ": height");
            expect(v->isVisible() == (t->getTotalHeight() > 0), label + ": only non-empty rows are shown");
            y += t->getTotalHeight();
        }
    }

    void testRowPositions()
    {
        beginTest("Header rows sit on the same positions as the track rows");
        Many s(5);
        expectRows(s, 0, "plain");

        s.tm.getTrack(1)->setCustomHeight(170);
        for (int li = 1; li <= 3; ++li) s.tm.getTrack(2)->ensureLane(li);
        s.tm.getTrack(2)->setLanesCollapsed(false);
        s.tm.getTrack(2)->setCustomLaneHeight(60);
        s.panel.refresh();
        expectEquals(s.view(2)->getHeight(), s.tm.getTrack(2)->getMainHeight() + 3 * 60, "three takes of 60 px");
        expectRows(s, 0, "takes open");
        s.panel.setScrollY(133);
        expectRows(s, 133, "scrolled");
        s.panel.setScrollY(0);

        auto* add = button(s.panel, "+ Add Track");
        expect(add != nullptr && add->isVisible(), "the add button is shown below the rows");
        s.panel.setSize(kCtl + 1, 700);
        expect(add != nullptr && ! add->isVisible(), "the add button hides when the rows reach it");
        s.panel.setSize(kCtl + 1, 1400);
        expect(add != nullptr && add->isVisible(), "the add button comes back when there is room");

        auto* folder = s.tm.addFolderTrack();
        const int f = s.tm.indexOf(folder);
        auto* child = s.tm.getTrack(f == 0 ? 1 : 0);
        child->setFolderParent(folder);
        s.tm.normalizeFolderContiguity();
        s.panel.refresh();
        expectRows(s, 0, "open folder");
        const int c = s.tm.indexOf(child);
        expectEquals(s.view(c)->getX(), 14, "a child is indented");
        expectEquals(s.view(s.tm.indexOf(folder))->getX(), 0, "a folder is not");
        folder->setFolderOpen(false);
        s.panel.refresh();
        expectRows(s, 0, "closed folder");
        expect(! s.view(c)->isVisible(), "a child of a closed folder is hidden");
    }

    void testTakeButtons()
    {
        beginTest("Take S and up buttons act on the row where they are drawn");
        const auto soloOn = juce::Colour(0xff44aaff);
        for (int width : { kCtl, kWide })
            for (int mainH : { 60, 100, 190 })
                for (int laneH : { 36, 48, 90 })
                {
                    One s(4, width);
                    s.track.setInsertSlotsVisible(width == kWide);
                    s.track.setCustomHeight(mainH);
                    s.track.setCustomLaneHeight(laneH);
                    s.layout(width);
                    const auto at = "w" + juce::String(width) + " main" + juce::String(mainH) + " lane" + juce::String(laneH) + " take";
                    for (int li = 1; li <= 4; ++li)
                    {
                        const auto label = at + juce::String(li);
                        const auto up = s.drawnBox(li, AppColours::accent);
                        expect(up.getWidth() >= 14 && up.getWidth() <= 20 && up.getHeight() >= 10, label + ": up button is drawn");
                        s.track.getLane(li)->soloed = true;
                        const auto solo = s.drawnBox(li, soloOn);
                        s.track.getLane(li)->soloed = false;
                        expect(solo.getWidth() >= 14 && solo.getWidth() <= 20 && solo.getHeight() >= 10, label + ": S button is drawn");
                        const int middle = mainH + (li - 1) * laneH + laneH / 2;
                        expect(std::abs(solo.getCentreY() - middle) <= 1 && std::abs(up.getCentreY() - middle) <= 1,
                               label + ": both buttons sit in the middle of the row");
                        expect(up.getRight() <= solo.getX(), label + ": the two buttons do not overlap");

                        s.click(solo.getCentre());
                        expectEquals(s.soloMask(), 1 << li, label + ": S solos that take only");
                        s.click(solo.getCentre());
                        expectEquals(s.soloMask(), 0, label + ": S again turns it off");
                        expectEquals(s.promoted, 0, label + ": S never adopts a take");

                        s.click(up.getCentre());
                        expectEquals(s.promoted, 1, label + ": up adopts once");
                        expectEquals(s.promotedLane, li, label + ": up adopts that take");
                        expectEquals(s.soloMask(), 0, label + ": up does not solo");
                        s.promoted = 0;

                        s.click({ 60, solo.getCentreY() });
                        expect(s.soloMask() == 0 && s.promoted == 0, label + ": the row itself has no button");
                    }
                    // 別のテイクの S を押すと、前のソロは外れる
                    s.track.getLane(1)->soloed = true;
                    const auto s1 = s.drawnBox(1, soloOn).getCentre();
                    s.click(s1.translated(0, 2 * laneH));
                    expectEquals(s.soloMask(), 1 << 3, at + ": only one take is soloed");
                    expectEquals(s.track.getMainHeight(), mainH, at + ": clicks do not resize");
                    expectEquals(s.track.getLaneHeight(), laneH, at + ": clicks do not resize takes");
                }
    }

    void testTakeButtonsHiddenOrDisabled()
    {
        beginTest("Hidden or disabled take buttons do nothing");
        One s(3);
        const auto up = s.drawnBox(2, AppColours::accent).getCentre();
        s.track.getLane(2)->soloed = true;
        const auto solo = s.drawnBox(2, juce::Colour(0xff44aaff)).getCentre();
        s.track.getLane(2)->soloed = false;

        s.canPromote = false;
        expect(s.drawnBox(2, AppColours::accent).isEmpty(), "a disabled up button is not drawn in the accent colour");
        s.click(up);
        expect(s.promoted == 0 && s.soloMask() == 0, "a disabled up button does nothing");

        s.canPromote = true;
        s.track.setLanesCollapsed(true);   // 大きさを変えないまま (次の配置の前) でも効かないこと
        s.click(up);
        s.click(solo);
        expect(s.promoted == 0 && s.soloMask() == 0, "takes that are not shown cannot be clicked");
    }

    void testInsertSlots()
    {
        beginTest("Insert slots: dropping on a visible slot uses that slot");
        One s(2, kWide);
        s.track.setInsertSlotsVisible(true);
        int added = -1, dropSlot = -1, swapA = -1, swapB = -1;
        bool accepted = true;
        s.view.onPluginAddRequest = [&](int slot) { added = slot; };
        s.view.onPluginDropFromOtherTrack = [&](int, int, int slot, bool) { dropSlot = slot; };
        s.view.onPluginSwapRequest = [&](int a, int b) { swapA = a; swapB = b; };
        auto drop = [&](juce::Point<int> p, int srcTrack, int srcSlot)
        {
            dropSlot = swapA = swapB = -1;
            auto* o = new juce::DynamicObject();
            o->setProperty("kind", "plugin");
            o->setProperty("trackIdx", srcTrack);
            o->setProperty("slotIdx", srcSlot);
            const juce::DragAndDropTarget::SourceDetails d(juce::var(o), &s.view, p);
            accepted = accepted && s.view.isInterestedInDragSource(d);
            s.view.itemDropped(d);
        };

        const auto slots = slotButtons(s.view);
        expectEquals(slots.size(), Track::insertSlotCount, "one button per slot");
        int most = 0;
        for (int h = Track::minHeight; h <= Track::maxHeight; h += 8)
            for (bool takes : { false, true })
            {
                s.track.setLanesCollapsed(! takes);
                s.track.setCustomHeight(h);
                s.layout(kWide);
                const auto label = "height " + juce::String(h) + (takes ? " takes" : "") + " slot ";
                int visible = 0;
                for (int i = 0; i < slots.size(); ++i)
                {
                    if (! slots[i]->isVisible()) continue;
                    ++visible;
                    const auto b = slots[i]->getBounds();
                    expect(b.getBottom() <= s.track.getMainHeight(), label + juce::String(i) + ": inside the track row");
                    drop(b.getCentre(), 5, 0);
                    expectEquals(dropSlot, i, label + juce::String(i) + ": drop from another track");
                    drop(b.getCentre(), 0, i);
                    expect(swapA < 0 && dropSlot < 0, label + juce::String(i) + ": dropping on itself does nothing");
                    const int other = i == 0 ? 7 : 0;
                    drop(b.getCentre(), 0, other);
                    expect(swapA == other && swapB == i, label + juce::String(i) + ": same track swaps");
                    slots[i]->onClick();
                    expectEquals(added, i, label + juce::String(i) + ": click adds there");
                }
                most = juce::jmax(most, visible);
                // 枠の下端に残る帯: 見えていないスロットへは入らない
                for (int y = 0; y < s.view.getHeight(); ++y)
                {
                    drop({ kCtl + 40, y }, 5, 0);
                    if (dropSlot >= visible) { expect(false, label + "hidden slot accepted a drop at y=" + juce::String(y)); break; }
                    if (y >= s.track.getMainHeight() && dropSlot >= 0) { expect(false, label + "a take row accepted a drop"); break; }
                }
                drop({ 100, 20 }, 5, 0);
                expectEquals(dropSlot, -1, label + "the control area does not accept plugins");
            }
        expect(accepted, "plugin chips are accepted as a drag source");
        expectEquals(most, Track::insertSlotCount, "all slots are visible at the largest height");

        s.track.setInsertSlotsVisible(false);
        s.layout(kCtl);
        drop({ kCtl - 5, 20 }, 5, 0);
        expectEquals(dropSlot, -1, "no slot is accepted while the slots are hidden");
        for (auto* b : slots) expect(! b->isVisible(), "slot buttons are hidden");
    }

    void testHeightDrag()
    {
        beginTest("Dragging the edges changes heights, never the order");
        {
            One s(3);
            juce::Component& c = s.view;
            const int mainH = s.track.getMainHeight(), laneH = s.track.getLaneHeight();
            auto drag = [&](int y, int dy)
            {
                c.mouseDown(ev(s.view, { 100, y }, { 100, y }));
                expect(s.view.isResizing(), "the edge is grabbed");
                c.mouseDrag(ev(s.view, { 100, y + dy }, { 100, y }));
                c.mouseUp(ev(s.view, { 100, y + dy }, { 100, y }));
                expect(! s.view.isResizing(), "released");
            };
            drag(mainH, 30);
            expectEquals(s.track.getMainHeight(), mainH + 30, "track height");
            expectEquals(s.track.getLaneHeight(), laneH, "take height is unchanged");
            s.layout(kCtl);
            drag(s.view.getHeight() - 2, 12);
            expectEquals(s.track.getLaneHeight(), laneH + 12, "take height");
            expectEquals(s.track.getMainHeight(), mainH + 30, "track height is unchanged");
            s.layout(kCtl);
            drag(s.track.getMainHeight(), 2000);
            expectEquals(s.track.getMainHeight(), Track::maxHeight, "stops at the largest height");
            s.layout(kCtl);
            drag(s.track.getMainHeight(), -2000);
            expectEquals(s.track.getMainHeight(), Track::minHeight, "stops at the smallest height");
        }
        Many s(4);
        s.click(0);
        s.click(2, juce::ModifierKeys::commandModifier);
        expectEquals(s.selection(), juce::String("AC"), "two tracks are selected");
        const auto edge = juce::Point<int>(100, s.view(2)->getBottom() - 1);
        s.drag(edge, edge.translated(0, 40));
        expectEquals(s.tm.getTrack(2)->getMainHeight(), Track::defaultHeight + 40, "dragged track");
        expectEquals(s.tm.getTrack(0)->getMainHeight(), Track::defaultHeight + 40, "the other selected track follows");
        expectEquals(s.tm.getTrack(1)->getMainHeight(), (int) Track::defaultHeight, "an unselected track does not");
        expectEquals(s.order(), juce::String("ABCD"), "the order is unchanged");
        expectRows(s, 0, "after resizing");
    }

    void testReorderAndFolders()
    {
        beginTest("Dragging headers reorders tracks and moves them in and out of folders");
        Many s(4);
        int undoReorder = 0, undoFolder = 0;
        s.panel.onTracksReordered = [&](auto, auto, auto) { ++undoReorder; };
        s.panel.onTracksReorderedToFolder = [&](auto, auto, auto, auto, auto) { ++undoFolder; };

        s.drag(s.body(3), s.view(1)->getPosition().translated(15, 5));
        expectEquals(s.order(), juce::String("ADBC"), "D goes above B");
        expectEquals(s.selection(), juce::String("D"), "the moved track stays selected");
        expectEquals(undoReorder, 1, "one undo step");
        expectRows(s, 0, "after reorder");

        const auto p = s.body(2);
        s.drag(p, p.translated(3, 2));
        expect(s.order() == "ADBC" && undoReorder == 1, "a shaky click does not reorder");

        s.click(0);
        s.click(2, juce::ModifierKeys::commandModifier);
        s.drag(s.body(0), s.view(3)->getPosition().translated(15, 80));
        expectEquals(s.order(), juce::String("DCAB"), "two selected tracks move together");

        auto* folder = s.tm.addFolderTrack(s.tm.getTrackCount() - 1);
        folder->setName("F");
        s.panel.refresh();
        const auto mid = [&] { return s.view(s.index("F"))->getBounds().getCentre().withX(15); };
        s.click(s.index("C"));
        s.drag(s.body(s.index("C")), mid());
        auto* c = s.tm.getTrack(s.index("C"));
        expect(c->getFolderParent() == folder, "dropped on the middle of the folder row: it goes inside");
        expectEquals(s.order(), juce::String("DABFC"), "and sits right below the folder");
        expectEquals(undoFolder, 1, "one undo step for the folder move");
        expectRows(s, 0, "in folder");

        folder->setFolderOpen(false);
        s.panel.refresh();
        s.click(s.index("A"));
        s.drag(s.body(s.index("A")), mid());
        auto* a = s.tm.getTrack(s.index("A"));
        expect(a->getFolderParent() == folder && a->getTotalHeight() == 0, "a closed folder accepts tracks too");
        expectRows(s, 0, "in closed folder");

        folder->setFolderOpen(true);
        s.panel.refresh();
        s.click(s.index("C"));
        s.drag(s.body(s.index("C")), { 15, s.view(0)->getY() + 5 });
        expect(c->getFolderParent() == nullptr, "dragged out of the folder");
        expectEquals(s.order(), juce::String("CDBFA"), "and placed at the top");
        expectRows(s, 0, "out of folder");
    }

    void testSelection()
    {
        beginTest("Clicking headers selects tracks");
        Many s(5);
        int primary = -1;
        s.panel.onTrackSelected = [&](int i) { primary = i; };
        s.click(1);
        expect(s.selection() == "B" && primary == 1, "plain click selects one");
        s.click(3, juce::ModifierKeys::shiftModifier);
        expectEquals(s.selection(), juce::String("BCD"), "shift selects a range");
        s.click(2, juce::ModifierKeys::commandModifier);
        expectEquals(s.selection(), juce::String("BD"), "cmd removes one");
        s.click(0, juce::ModifierKeys::commandModifier);
        expectEquals(s.selection(), juce::String("ABD"), "cmd adds one");
        s.click(1);
        expect(s.selection() == "B" && primary == 1, "a plain click on a selected track keeps only that one");
        for (int i = 0; i < 5; ++i) expect(s.view(i)->isSelected() == (i == 1), "the highlight matches");

        s.tm.addTrack("X", false);
        s.tm.moveTrack(5, 0);
        expectEquals(s.selection(), juce::String("B"), "the selection stays on the same track after an insert above");
    }

    void testToggleButtons()
    {
        beginTest("Header buttons change the track, and the list opens and closes");
        Many s(2);
        auto* t = s.tm.getTrack(0);
        t->ensureLane(1);
        t->ensureLane(2);
        t->setLanesCollapsed(true);
        s.panel.refresh();
        auto press = [this](TrackHeaderView* v, const char* text)
        {
            auto* b = v != nullptr ? button(*v, text) : nullptr;
            expect(b != nullptr && b->isVisible(), juce::String("button is shown: ") + text);
            if (b != nullptr) b->setToggleState(! b->getToggleState(), juce::sendNotificationSync);
        };
        press(s.view(0), "M");  expect(t->isMuted(), "M");
        press(s.view(0), "S");  expect(t->isSoloed(), "S");
        press(s.view(0), "R");  expect(t->isRecArmed(), "R");
        press(s.view(0), "I");  expect(t->isInputMonitor(), "I");
        expect(! s.tm.getTrack(1)->isMuted() && ! s.tm.getTrack(1)->isSoloed(), "the other track is untouched");

        press(s.view(0), "TList");
        expectEquals(t->getTotalHeight(), t->getMainHeight() + 2 * t->getLaneHeight(), "takes open");
        expectRows(s, 0, "after opening takes");
        press(s.view(0), "TList");
        expectEquals(t->getTotalHeight(), t->getMainHeight(), "takes closed");
        expectRows(s, 0, "after closing takes");

        t->setMuted(false);   // Undo などモデル側の変更にボタンが追従する
        s.panel.refresh();
        expect(! button(*s.view(0), "M")->getToggleState(), "M follows the track");

        auto* folder = s.tm.addFolderTrack(-1);
        s.tm.getTrack(s.index("A"))->setFolderParent(folder);
        s.tm.normalizeFolderContiguity();
        s.panel.forceRebuild();
        const int f = s.tm.indexOf(folder), a = s.index("A");
        for (const char* text : { "R", "I" })
            expect(button(*s.view(f), text) == nullptr || ! button(*s.view(f), text)->isVisible(),
                   juce::String("a folder has no ") + text);
        press(s.view(f), "Close");
        s.panel.refresh();
        expect(! folder->isFolderOpen() && ! s.view(a)->isVisible(), "the folder closes and hides its track");
        expectRows(s, 0, "after closing the folder");
        press(s.view(f), "Open");
        s.panel.refresh();
        expect(folder->isFolderOpen() && s.view(a)->isVisible(), "the folder opens again");
        expectRows(s, 0, "after opening the folder");
    }
};

static TrackHeaderTests trackHeaderTests;

} // namespace

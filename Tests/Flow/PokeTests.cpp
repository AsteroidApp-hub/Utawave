// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面をでたらめに触り続けるテスト。ボタン・つまみ・一覧・右クリックのメニュー・マウス・キーを、再生や
// 録音の最中も含めて何でも触る。1 操作ごとの正しさは SessionTests が見るので、ここで見るのは次だけ:
//   ・落ちない / 固まらない (メモリ検査版 -DUTAWAVE_SANITIZE=address で動かすと、消した物を触る誤りも見つかる)
//   ・出力に壊れた値 (NaN) が出ない
//   ・最後に全部元に戻して全部やり直すと、触り終わった時と同じ中身になる。開き直しても同じ
// ファイル選択・外部のアプリやブラウザ・本物の音声機器/MIDI 機器につながるものは触らない。
// 種と長さ: UTAWAVE_POKE_SEEDS=開始,個数  UTAWAVE_POKE_STEPS=操作の回数  UTAWAVE_POKE_VERBOSE=1 (操作を表示)

#include "FlowCommon.h"
#include "../../Source/UI/PianoRollEditor.h"
#include <iostream>
#include <typeinfo>

namespace peek
{
    FLOW_EXPOSE(importAudioFilesAtDrop, void (MainComponent::*)(const juce::Array<juce::File>&, double, int))
}

namespace
{

struct Poker
{
    App&         app;
    juce::File   file;
    juce::Random r;
    std::vector<juce::File> wavs;
    juce::StringArray log;
    bool         verbose { false };

    using MK = juce::ModifierKeys;
    bool chance(double p)          { return r.nextDouble() < p; }
    double rnd(double a, double b) { return a + (b - a) * r.nextDouble(); }
    void note(const juce::String& s) { log.add(s); if (verbose) std::cout << log.size() << " " << s << std::endl; }

    // 触ってはいけない物 (ファイル選択・外部のアプリ・本物の機器・書き出し後にフォルダを開く)
    static bool offLimits(const juce::String& text)
    {
        for (auto* w : { u8"配信", u8"キーボード", u8"アプリケーション", u8"読み込", u8"参照", u8"検索パス", u8"開く", u8"書き出し", u8"スキャン", u8"手順", u8"フォルダを追加", u8"寄付", "IMPORT", "EXPORT" })
            if (text.contains(juce::CharPointer_UTF8((const char*) w))) return true;
        return false;
    }

    juce::MouseEvent ev(juce::Component& c, juce::Point<int> at, juce::Point<int> down, int mods, int clicks, bool dragged)
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), MK(mods), juce::MouseInputSource::defaultPressure,
                 0, 0, 0, 0, &c, &c, now, down.toFloat(), now, clicks, dragged };
    }

    // 部品 1 つを、種類に合った方法で触る
    void touch(juce::Component* target)
    {
        juce::Component::SafePointer<juce::Component> c(target);
        const auto where = juce::String(typeid(*target).name()).retainCharacters("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") + " \"" + target->getName() + "\"";
        for (auto* p = target; p != nullptr; p = p->getParentComponent())
            if (auto* b = dynamic_cast<juce::Button*>(p))
            {
                if (offLimits(b->getButtonText()) || ! b->isEnabled() || dynamic_cast<juce::HyperlinkButton*>(b) != nullptr) return;
                if (chance(0.8)) { note("button " + b->getButtonText() + " / " + where); b->triggerClick(); return; }
                break;   // たまに、ボタンの上で右クリックやドラッグをする
            }
            else if (auto* box = dynamic_cast<juce::ComboBox*>(p))
            {
                if (! box->isEnabled() || box->getNumItems() == 0) return;
                const int i = r.nextInt(box->getNumItems());
                note("list " + where + " -> " + box->getItemText(i));
                if (box->isItemEnabled(box->getItemId(i))) box->setSelectedItemIndex(i, juce::sendNotificationSync);
                return;
            }
        if (auto* l = dynamic_cast<juce::Label*>(target); l != nullptr && l->isEditable())
        {
            note("text " + where);
            l->showEditor();
            if (c != nullptr) if (auto* e = l->getCurrentTextEditor())
            {
                const char* texts[] = { "", "120", "0", "-5.5", "99999999", "abc", "  ", "1e9", "nan", "Vocal <&>\"" };
                e->setText(juce::CharPointer_UTF8(texts[r.nextInt(10)]), true);
            }
            if (c != nullptr) l->hideEditor(chance(0.2));
            return;
        }
        if (auto* t = dynamic_cast<juce::TextEditor*>(target)) { note("type " + where); t->insertTextAtCaret("la 9 "); return; }

        // マウス (押す・動かす・離す / ダブルクリック / 右クリック / ホイール)
        const auto at = [&] { return juce::Point<int>(r.nextInt(juce::jmax(1, target->getWidth())), r.nextInt(juce::jmax(1, target->getHeight()))); };
        const auto a = at(), b = chance(0.4) ? a : at();
        const int keys[] = { 0, 0, 0, MK::shiftModifier, MK::commandModifier, MK::altModifier, MK::shiftModifier | MK::altModifier, MK::commandModifier | MK::shiftModifier };
        const int extra = keys[r.nextInt(8)], kind = r.nextInt(10);
        note((kind == 0 ? "wheel " : kind < 3 ? "right-click " : kind == 3 ? "double-click " : a == b ? "click " : "drag ") + where + " " + a.toString() + " > " + b.toString() + " keys " + juce::String(extra));
        c->mouseEnter(ev(*c, a, a, extra, 0, false));
        if (c != nullptr) c->mouseMove(ev(*c, a, a, extra, 0, false));
        if (c == nullptr) return;
        if (kind == 0)
        {
            juce::MouseWheelDetails w; w.deltaX = 0.0f; w.deltaY = (float) rnd(-0.6, 0.6); w.isReversed = w.isSmooth = w.isInertial = false;
            c->mouseWheelMove(ev(*c, a, a, extra, 0, false), w);
            return;
        }
        const int mods = extra | (kind < 3 ? MK::rightButtonModifier : MK::leftButtonModifier);
        c->mouseDown(ev(*c, a, a, mods, 1, false));
        if (a != b && kind >= 3)
            for (int i = 1; i <= 3 && c != nullptr; ++i)
            {
                c->mouseDrag(ev(*c, a + (b - a) * i / 3, a, mods, 1, true));
                if (i == 2 && chance(0.3)) pump(15);   // つかんでいる間もタイマーや再生は進む
            }
        if (c != nullptr) c->mouseUp(ev(*c, kind < 3 ? a : b, a, mods, 1, a != b && kind >= 3));
        if (kind == 3 && c != nullptr) c->mouseDoubleClick(ev(*c, a, a, mods, 2, false));
        if (c != nullptr) c->mouseExit(ev(*c, a, a, extra, 0, false));
    }

    static void collect(juce::Component& c, std::vector<juce::Component*>& out)
    {
        for (auto* k : c.getChildren())
            if (k->isVisible() && k->getWidth() > 0 && k->getHeight() > 0) { out.push_back(k); collect(*k, out); }
    }
    // 中のどこか: 半分は「見えている部品のどれか」、半分は「場所」で選ぶ
    void touchInside(juce::Component& root)
    {
        if (chance(0.5))
        {
            std::vector<juce::Component*> all;
            collect(root, all);
            if (! all.empty()) { touch(all[(size_t) r.nextInt((int) all.size())]); return; }
        }
        const juce::Point<int> p(r.nextInt(juce::jmax(1, root.getWidth())), r.nextInt(juce::jmax(1, root.getHeight())));
        if (auto* c = root.getComponentAt(p)) touch(c);
    }

    // 開いたメニューや設定画面に答える。残さず閉じる
    void closeModals()
    {
        for (int guard = 0; guard < 60; ++guard)
        {
            auto* m = juce::ModalComponentManager::getInstance()->getModalComponent(0);
            if (m == nullptr) return;
            juce::Component::SafePointer<juce::Component> alive(m);
            if (juce::String(typeid(*m).name()).contains("MenuWindow"))
            {
                const int downs = r.nextInt(14);
                note("menu item " + juce::String(downs));
                for (int i = 0; i < downs && alive != nullptr; ++i) m->keyPressed(juce::KeyPress(juce::KeyPress::downKey));
                if (alive != nullptr && chance(0.3)) m->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
                if (alive != nullptr && guard < 6 && chance(0.8)) m->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
                else juce::PopupMenu::dismissAllActiveMenus();
                pump(10);
            }
            else if (dynamic_cast<juce::AlertWindow*>(m) != nullptr || dynamic_cast<juce::DialogWindow*>(m) == nullptr)
                pump(25);   // 案内は DialogResponder が閉じる。進捗の窓は終わるのを待つ
            else
            {
                note("in window " + m->getName());
                if (guard < 8) touchInside(*m);
                pump(10);
                if (alive != nullptr && (guard >= 8 || chance(0.25))) { m->exitModalState(0); pump(10); }
            }
        }
        if (auto* m = juce::ModalComponentManager::getInstance()->getModalComponent(0))
            stuck = juce::String(typeid(*m).name()) + " \"" + m->getName() + "\" visible " + juce::String((int) m->isVisible()) + " at " + m->getScreenBounds().toString();
    }
    juce::String stuck;   // 閉じられずに残った画面

    void pressKey(juce::Component& to)
    {
        struct K { int code; int mods; };
        const int cmd = MK::commandModifier, shift = MK::shiftModifier, alt = MK::altModifier;
        static const K keys[] = {
            { juce::KeyPress::spaceKey, 0 }, { 'r', 0 }, { 's', 0 }, { 'q', 0 }, { 'r', shift }, { 's', shift }, { 'm', shift }, { 'i', shift }, { 't', shift },
            { 'z', cmd }, { 'z', cmd | shift }, { 's', cmd }, { 'a', cmd }, { 'c', cmd }, { 'v', cmd }, { 'x', cmd }, { 'd', cmd }, { 'e', cmd }, { 'r', cmd | shift }, { ',', cmd }, { '/', cmd },
            { 'f', 0 }, { 'x', 0 }, { 'p', 0 }, { 'l', 0 }, { 'n', 0 }, { 'b', 0 }, { 'n', shift }, { 'b', shift }, { '[', 0 }, { ']', 0 }, { 'f', shift }, { 'c', alt },
            { juce::KeyPress::deleteKey, 0 }, { juce::KeyPress::backspaceKey, 0 }, { juce::KeyPress::leftKey, 0 }, { juce::KeyPress::rightKey, shift },
            { juce::KeyPress::upKey, 0 }, { juce::KeyPress::downKey, 0 }, { juce::KeyPress::upKey, shift }, { juce::KeyPress::upKey, alt }, { juce::KeyPress::downKey, alt }, { juce::KeyPress::returnKey, shift },
            { '0', shift }, { '3', shift }, { '7', shift }, { juce::KeyPress::escapeKey, 0 }, { 'l', 0 }, { 'q', 0 }, { 'd', 0 }, { 'i', 0 } };
        const auto k = keys[r.nextInt((int) std::size(keys))];
        const juce::KeyPress p(k.code, MK(k.mods), k.mods == 0 && k.code < 128 ? (juce::juce_wchar) k.code : 0);
        note("key " + p.getTextDescription() + " in " + to.getName());
        to.keyPressed(p);
    }

    void step()
    {
        const double pick = r.nextDouble();
        if (pick < 0.50)
        {
            std::vector<juce::Component*> areas { &app.headers(), &app.headers(), &app.timeline(), &app.timeline(), &app.toolbar() };
            for (auto* c : app.mc.getChildren())
                if (c->isVisible()) areas.push_back(c);
            touchInside(*areas[(size_t) r.nextInt((int) areas.size())]);
        }
        else if (pick < 0.62)
        {
            std::vector<juce::TopLevelWindow*> w;
            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i) w.push_back(juce::TopLevelWindow::getTopLevelWindow(i));
            if (w.empty()) return;
            auto* one = w[(size_t) r.nextInt((int) w.size())];
            if (auto* d = dynamic_cast<juce::DocumentWindow*>(one); d != nullptr && chance(0.12)) { note("close " + one->getName()); d->closeButtonPressed(); return; }
            PianoRollEditor* roll = nullptr;
            for (auto* c : one->getChildren()) if (roll == nullptr) roll = dynamic_cast<PianoRollEditor*>(c);
            if (roll != nullptr && chance(0.4)) pressKey(*roll);
            else                                touchInside(*one);
        }
        else if (pick < 0.86) pressKey(app.mc);
        else if (pick < 0.90)
        {
            if (app.tracks().getTrackCount() > 9) return;
            const int kind = r.nextInt(5);
            note("add " + juce::String(kind));
            if (kind == 0)      app.headers().onAddMidiTrack();
            else if (kind == 1) app.headers().onAddFolderTrack();
            else if (kind == 2) app.arm(app.addTrack(chance(0.5)));
            else FLOW_GET(app.mc, importAudioFilesAtDrop)({ wavs[(size_t) r.nextInt((int) wavs.size())] }, rnd(0.0, 5.0), r.nextInt(8));
        }
        else if (pick < 0.94)
        {
            const int ids[] = { 3, 7, 12, 100, 101, 200 };
            const int id = ids[r.nextInt(6)];
            note("menu bar " + juce::String(id));
            app.mc.menuItemSelected(id, 0);
        }
        else if (pick < 0.96) { note("auto save"); app.autoSave(); }
        else if (pick < 0.98) { note("draw"); app.mc.createComponentSnapshot(app.mc.getLocalBounds()); }
        else
        {
            note("open again");
            if (app.recording()) app.pressStop();
            FLOW_GET(app.mc, saveProjectTo)(file, false);
            app.mc.openExistingProject(file);
        }
    }
};

struct FlowPoke : FlowTest
{
    FlowPoke() : FlowTest("poke everything") {}

    void runTest() override
    {
        int first = 1, count = 3;
        const auto env = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_SEEDS", {}), ",", "");
        if (env.size() == 2) { first = env[0].getIntValue(); count = env[1].getIntValue(); }
        const int steps = juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_STEPS", "150").getIntValue();
        for (int seed = first; seed < first + count; ++seed) { beginTest("seed " + juce::String(seed)); runSeed(seed, steps); }
    }

    void runSeed(int seed, int steps)
    {
        App app;
        app.mc.setSize(1400, 900);
        const auto f = projectPath("Poke" + juce::String(seed));
        create(app, f);
        app.toolbar().onImport = nullptr;
        Poker p { app, f, juce::Random((juce::int64) ((juce::uint64) seed * 0x9E3779B97F4A7C15ull)), {}, {},
                  juce::SystemStats::getEnvironmentVariable("UTAWAVE_POKE_VERBOSE", {}).isNotEmpty() };
        for (int i = 0; i < 3; ++i)
        {
            p.wavs.push_back(root.getChildFile("src" + juce::String(i) + ".wav"));
            if (! p.wavs.back().existsAsFile()) writeTone(p.wavs.back(), 1.0 + i * 0.9, 220.0 * (i + 1));
        }
        for (int i = 0; i < 2; ++i) FLOW_GET(app.mc, importAudioFilesAtDrop)({ p.wavs[(size_t) i] }, 0.5 * i, -1);
        app.headers().onAddMidiTrack();
        app.arm(app.addTrack());

        FlowDevice::get().brokenOutput = 0;
        for (int i = 0; i < steps; ++i)
        {
            p.step();
            pump(p.chance(0.1) ? 120 : 6);
            p.closeModals();
            if (p.stuck.isNotEmpty()) { report(p, seed, "a window that cannot be closed: " + p.stuck); return; }
            if (const int bad = FlowDevice::get().brokenOutput.exchange(0); bad > 0) { report(p, seed, "broken values in the output"); return; }
        }

        // 片付け
        if (app.playing() || app.recording()) app.pressStop();
        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* d = dynamic_cast<juce::DocumentWindow*>(juce::TopLevelWindow::getTopLevelWindow(i))) d->closeButtonPressed();
        pump(150);
        p.closeModals();
        dialogs->takeProblems();   // 触った結果の案内 (書き出す物が無い等) は出てよい

        auto state = [&] { FLOW_GET(app.mc, saveProjectTo)(f, false); return songState(f); };
        const auto end = state();
        int n = 0;
        while (app.undo().canUndo() && n < 2000) { app.pressUndo(); ++n; }
        for (int i = 0; i < n; ++i) app.pressRedo();
        if (const auto s = state(); s != end) report(p, seed, "undo everything, redo everything: " + firstDifference(end, s));
        expect(app.mc.openExistingProject(f), "opens again");
        pump(50);
        if (const auto s = state(); s != end) report(p, seed, "open again: " + firstDifference(end, s));
        dialogs->takeProblems();
    }

    void report(const Poker& p, int seed, const juce::String& what)
    {
        juce::String m = "seed " + juce::String(seed) + ": " + what + "\n  last steps:";
        for (int i = juce::jmax(0, p.log.size() - 20); i < p.log.size(); ++i) m << "\n    " << i << " " << p.log[i];
        expect(false, m);
    }
};
static FlowPoke flowPoke;

} // namespace

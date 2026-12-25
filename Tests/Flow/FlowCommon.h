// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面を通したテストの共通部分 (アプリ 1 つを動かす App・確認画面に答える係・テストの土台)

#pragma once
#include "FlowDevice.h"
#include <set>
#include <thread>
#include <typeinfo>
#include <juce_gui_basics/detail/juce_PointerState.h>   // 本物のクリックと同じ道すじで部品を押す
#include "../../Source/MainComponent.h"
#include "../../Source/Audio/KeyChange.h"
#include "../../Source/Localisation.h"
#include "../../Source/Project/BackupManager.h"
#include "../../Source/Project/RecentProjects.h"
#if JUCE_MAC
 #include <sys/resource.h>   // setrlimit (ディスクに書けない状態を作る)
 #include <sys/stat.h>       // chmod (保存に失敗する状態を作る)
 #include <csignal>
#endif

// ── MainComponent の非公開メンバーを読むための窓口 ──
// 明示的インスタンス化ではアクセス指定が検査されないことを使う (本体側にテスト用の口を足さないため)
namespace peek
{
    template <typename Tag, typename Tag::type Member>
    struct Expose { friend typename Tag::type access(Tag) { return Member; } };

   #define FLOW_EXPOSE(name, ...) \
    struct name##Tag { using type = __VA_ARGS__; friend type access(name##Tag); }; \
    template struct Expose<name##Tag, &MainComponent::name>;

    FLOW_EXPOSE(trackManager,       TrackManager MainComponent::*)
    FLOW_EXPOSE(audioEngine,        AudioEngine MainComponent::*)
    FLOW_EXPOSE(recordingMgr,       RecordingManager MainComponent::*)
    FLOW_EXPOSE(appSettings,        AppSettings MainComponent::*)
    FLOW_EXPOSE(appPrefs,           AppPreferences MainComponent::*)
    FLOW_EXPOSE(undoManager,        juce::UndoManager MainComponent::*)
    FLOW_EXPOSE(toolbar,            TransportBar MainComponent::*)
    FLOW_EXPOSE(trackHeaderPanel,   TrackHeaderPanel MainComponent::*)
    FLOW_EXPOSE(timelineView,       TimelineView MainComponent::*)
    FLOW_EXPOSE(folders,            ProjectFolders MainComponent::*)
    FLOW_EXPOSE(transport,          Transport MainComponent::*)
    FLOW_EXPOSE(session,            ProjectSession MainComponent::*)
    FLOW_EXPOSE(inserts,            InsertEditor MainComponent::*)
    FLOW_EXPOSE(trackEditor,        TrackEditor MainComponent::*)
    FLOW_EXPOSE(importer,           SongImporter MainComponent::*)
    FLOW_EXPOSE(exporter,           SongExporter MainComponent::*)
    FLOW_EXPOSE(restorer,           PluginRestorer MainComponent::*)
    FLOW_EXPOSE(midiKeyboard,       MidiKeyboard MainComponent::*)
    FLOW_EXPOSE(filePicker,         FilePicker MainComponent::*)
    struct loopTag  { using type = Transport::Loop Transport::*; friend type access(loopTag); };
    struct dirtyTag { using type = bool ProjectSession::*;       friend type access(dirtyTag); };
    template struct Expose<loopTag,  &Transport::loop>;
    template struct Expose<dirtyTag, &ProjectSession::dirty>;

    using Target = juce::Component::SafePointer<juce::Component>;
    struct mouseDownTag { using type = void (*)(Target, juce::MouseInputSource, const juce::detail::PointerState&, juce::Time); friend type access(mouseDownTag); };
    struct mouseUpTag   { using type = void (*)(Target, juce::MouseInputSource, const juce::detail::PointerState&, juce::Time, juce::ModifierKeys); friend type access(mouseUpTag); };
    template struct Expose<mouseDownTag, &juce::Component::internalMouseDown>;
    template struct Expose<mouseUpTag,   &juce::Component::internalMouseUp>;
}
#define FLOW_GET(mc, name) ((mc).*access(peek::name##Tag{}))

namespace
{

constexpr double kSr = 48000.0;

// 案内を待つ上限。スレッド検査版 (TSan) では日本語の案内 1 枚の文字配置に数秒かかる
#if defined(__has_feature)
 #if __has_feature(thread_sanitizer)
  #define FLOW_SLOW_BUILD 1
 #endif
#endif
#ifdef FLOW_SLOW_BUILD
constexpr int kDialogTimeoutMs = 60000;
#else
constexpr int kDialogTimeoutMs = 40000;
#endif

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

// パソコンが混んで長く止まっていた時に、確かめる前に時間切れにしないよう、時間が過ぎた後も何回かは見る
template <typename Fn> bool waitFor(Fn fn, int ms = 8000)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    for (int looksLeft = 25; ! fn(); pump(10))
        if (juce::Time::getMillisecondCounter() > end && --looksLeft < 0) return false;
    return true;
}

// 頼まれている処理が順番に片付くまで待つ (描画が重くて時間がかかっても、時間切れにならない)
void settle(int rounds = 4)
{
    for (int i = 0; i < rounds; ++i)
    {
        auto done = std::make_shared<bool>(false);
        juce::MessageManager::callAsync([done] { *done = true; });
        waitFor([&] { return *done; });
        pump(10);
    }
}

// 起動しているアプリの画面 1 つ
struct App
{
    std::unique_ptr<MainComponent> owner { std::make_unique<MainComponent>() };
    MainComponent& mc { *owner };

    App()  { FlowDevice::get().engine = &engine(); pump(30); }
    ~App()
    {
        owner.reset();   // 機器のスレッドもここで止まる
        FlowDevice::get().engine = nullptr;
        pump(30);
    }

    TrackManager&      tracks()   { return FLOW_GET(mc, trackManager); }
    AudioEngine&       engine()   { return FLOW_GET(mc, audioEngine); }
    AppSettings&       settings() { return FLOW_GET(mc, appSettings); }
    AppPreferences&    prefs()    { return FLOW_GET(mc, appPrefs); }
    juce::UndoManager& undo()     { return FLOW_GET(mc, undoManager); }
    TransportBar&      toolbar()  { return FLOW_GET(mc, toolbar); }
    TrackHeaderPanel&  headers()  { return FLOW_GET(mc, trackHeaderPanel); }
    TimelineView&      timeline() { return FLOW_GET(mc, timelineView); }
    ProjectFolders&    folders()  { return FLOW_GET(mc, folders); }
    Transport&         transport() { return FLOW_GET(mc, transport); }
    Transport::Loop&   loop()     { return transport().*access(peek::loopTag{}); }   // 画面や再生へ知らせずに、値だけを変えられる
    ProjectSession&    session()  { return FLOW_GET(mc, session); }
    InsertEditor&      inserts()  { return FLOW_GET(mc, inserts); }
    TrackEditor&       trackEditor() { return FLOW_GET(mc, trackEditor); }
    SongImporter&      importer() { return FLOW_GET(mc, importer); }
    SongExporter&      exporter() { return FLOW_GET(mc, exporter); }
    PluginRestorer&    restorer() { return FLOW_GET(mc, restorer); }
    MidiKeyboard&      keyboard() { return FLOW_GET(mc, midiKeyboard); }
    std::unique_ptr<juce::FileChooser>& fileChooser() { return FLOW_GET(mc, filePicker).chooser; }   // ファイルを選ぶ画面
    bool dirty()     { return session().isDirty(); }
    bool recording() { return transport().isRecording(); }
    bool playing()   { return transport().isPlaying(); }
    juce::File projectFile() { return folders().file(); }
    juce::File untitledDir() { return folders().untitledFolder(); }
    double pos()     { return engine().getCurrentPositionSeconds(); }

    void autoSave()                    { session().autoSave(); }
    void seek(double sec)              { transport().seek(sec); }
    bool saveTo(const juce::File& f)   { return session().saveTo(f); }

    // ── 利用者の操作 ──
    void press(int key, int mods = 0, juce::juce_wchar text = 0) { mc.keyPressed(juce::KeyPress(key, mods, text)); }
    void pressRecord()  { toolbar().onRecord(); }
    void pressPlay()    { toolbar().onPlay(); }
    void pressStop()    { toolbar().onStop(); }
    void pressSave()    { press('s', juce::ModifierKeys::commandModifier); }
    void pressUndo()    { press('z', juce::ModifierKeys::commandModifier); }
    void pressRedo()    { press('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier); }
    Track* addTrack(bool stereo = false)
    {
        headers().onAddTrackWithMode(stereo, true);
        return tracks().getTrack(tracks().getTrackCount() - 1);
    }
    void arm(Track* t, bool on = true) { if (t != nullptr) t->setRecArmed(on); headers().onTrackChanged(); }

    // 再生位置が sec を過ぎるまで待つ
    bool waitForPosition(double sec) { return waitFor([&] { return pos() >= sec; }); }
    // 今の位置から secs 秒録音して止める
    void record(double secs)
    {
        pressRecord();
        waitForPosition(pos() + secs);
        pressStop();
        pump(60);
    }
};

// ── 画面の部品を探して触る ──
juce::String jp(const char* utf8) { return juce::String::fromUTF8(utf8); }

template <typename T, typename Fn> void eachPart(juce::Component& root, Fn fn)
{
    for (auto* c : root.getChildren())
    {
        if (auto* t = dynamic_cast<T*>(c)) fn(*t);
        eachPart<T>(*c, fn);
    }
}
template <typename T> std::vector<T*> allParts(juce::Component& root)
{
    std::vector<T*> v;
    eachPart<T>(root, [&](T& t) { v.push_back(&t); });
    return v;
}
template <typename T> T* findPart(juce::Component& root, int nth = 0)
{
    const auto v = allParts<T>(root);
    return nth < (int) v.size() ? v[(size_t) nth] : nullptr;
}
juce::Button* findButton(juce::Component& root, const char* text)
{
    for (auto* b : allParts<juce::Button>(root)) if (b->getButtonText() == jp(text)) return b;
    return nullptr;
}
// 開いている窓のうち、中身に T を持つもの (環境設定・ピアノロール・エフェクトの画面など)
template <typename T> T* findInWindows()
{
    for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* w = juce::TopLevelWindow::getTopLevelWindow(i); w->isVisible())
            if (auto* t = findPart<T>(*w)) return t;
    return nullptr;
}
juce::TopLevelWindow* findWindow(const juce::String& title)
{
    for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
        if (auto* w = juce::TopLevelWindow::getTopLevelWindow(i); w->isVisible() && w->getName() == title) return w;
    return nullptr;
}

juce::MouseEvent mouseAt(juce::Component& c, juce::Point<int> at, int mods, juce::Point<int> down, int clicks = 1, bool dragged = false)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), juce::ModifierKeys(mods), juce::MouseInputSource::defaultPressure,
             0, 0, 0, 0, &c, &c, now, down.toFloat(), now, clicks, dragged };
}
void clickAt(juce::Component& c, juce::Point<int> at, int mods = 0)
{
    const juce::Component::SafePointer<juce::Component> alive(&c);
    c.mouseMove(mouseAt(c, at, mods, at));
    c.mouseDown(mouseAt(c, at, mods | juce::ModifierKeys::leftButtonModifier, at));
    if (alive != nullptr) c.mouseUp(mouseAt(c, at, mods | juce::ModifierKeys::leftButtonModifier, at));
}
void dragFromTo(juce::Component& c, juce::Point<int> a, juce::Point<int> b, int mods = 0)
{
    const int m = mods | juce::ModifierKeys::leftButtonModifier;
    c.mouseMove(mouseAt(c, a, mods, a));
    c.mouseDown(mouseAt(c, a, m, a));
    for (int i = 1; i <= 4; ++i) c.mouseDrag(mouseAt(c, a + (b - a) * i / 4, m, a, 1, true));
    c.mouseUp(mouseAt(c, b, m, a, 1, true));
}
void rightClickAt(juce::Component& c, juce::Point<int> at)
{
    const juce::Component::SafePointer<juce::Component> alive(&c);
    c.mouseDown(mouseAt(c, at, juce::ModifierKeys::rightButtonModifier, at));
    if (alive != nullptr) c.mouseUp(mouseAt(c, at, juce::ModifierKeys::rightButtonModifier, at));
}

// ── メニュー: 開いているものを、項目の文字で読んで選ぶ ──
struct Menu
{
    struct Item { juce::String text; bool enabled, ticked, submenu; juce::AccessibilityHandler* handler; };

    // いちばん手前に開いているメニュー (無ければ nullptr)
    static juce::Component* window()
    {
        auto* m = juce::ModalComponentManager::getInstance()->getModalComponent(0);
        return m != nullptr && juce::String(typeid(*m).name()).contains("MenuWindow") ? m : nullptr;
    }
    // メニューが開いたら、その場で fn を行う。テストは裏で動くため、JUCE は開いてすぐ (次のタイマーで) メニューを
    // 閉じてしまう。開く処理のすぐ後ろに並ぶようにメッセージで頼むので、間に何も挟まらない
    // after を渡すと、そのメニューの次に開くものを待つ
    static bool whenOpen(std::function<void()> fn, juce::Component* after = nullptr)
    {
        struct Job { std::function<void()> fn; juce::Component::SafePointer<juce::Component> after; bool done { false }, given_up { false }; };
        auto job = std::make_shared<Job>(); job->fn = std::move(fn); job->after = after;
        struct Look
        {
            static void post(std::shared_ptr<Job> j)
            {
                juce::MessageManager::callAsync([j]
                {
                    if (j->given_up) return;
                    if (window() == nullptr || window() == j->after.getComponent()) { post(j); return; }
                    j->fn(); j->done = true;
                });
            }
        };
        if (window() != nullptr && window() != after) { job->fn(); return true; }
        Look::post(job);
        waitFor([&] { return job->done; }, 3000);
        job->given_up = true;
        return job->done;
    }
    static std::vector<Item> items()
    {
        std::vector<Item> v;
        if (auto* m = window())
            for (auto* c : m->getChildren())
                if (auto* h = c->getAccessibilityHandler(); h != nullptr && h->getTitle().isNotEmpty())
                    v.push_back({ h->getTitle(), h->getActions().contains(juce::AccessibilityActionType::press),
                                  h->getCurrentState().isChecked(), h->getActions().contains(juce::AccessibilityActionType::showMenu), h });
        return v;
    }
    // 開くまで待って一覧にする。書式: "文字" / 選べないものは "(文字)" / 印付きは "*文字" / 下の階層があるものは "文字 >"
    static juce::String textNow()
    {
        juce::StringArray lines;
        for (auto& i : items())
        {
            auto t = (i.ticked ? "*" : "") + i.text + (i.submenu ? " >" : "");
            lines.add(i.enabled ? t : "(" + t + ")");
        }
        return lines.joinIntoString("\n");
    }
    // path の階層まで開いて一覧を読み、閉じる
    static juce::String text(std::vector<juce::String> path = {})
    {
        juce::String t;
        if (! whenOpen([&] { bool ok = true; for (auto& step : path) ok = ok && press(step); t = ok ? textNow() : "cannot open"; })) t = "no menu";
        close();
        return t;
    }
    // 開いているメニューの項目を 1 つ選ぶ (下の階層があるものは開く)
    static bool press(const juce::String& name)
    {
        const auto all = items();
        const Item* hit = nullptr;
        for (auto& i : all) if (hit == nullptr && i.text == name) hit = &i;
        for (auto& i : all) if (hit == nullptr && i.text.startsWith(name)) hit = &i;
        if (hit == nullptr || ! hit->enabled) return false;
        auto* before = window();
        const bool deeper = hit->submenu;
        hit->handler->getActions().invoke(juce::AccessibilityActionType::press);
        return ! deeper || window() != before;
    }
    // 上の階層から順に選ぶ。見つからない / 選べない時は閉じて false
    static bool choose(std::vector<juce::String> path, std::function<void()> whileOpen = {})
    {
        bool ok = false;
        whenOpen([&] { if (whileOpen) whileOpen(); ok = true; for (auto& step : path) ok = ok && press(step); });
        if (! ok) { close(); return false; }
        waitFor([] { return window() == nullptr; }, 3000);
        settle();
        return true;
    }
    // 1 つ選ぶと次のメニューが開くもの。続けて選ぶ
    static bool chooseThen(const juce::String& first, std::vector<juce::String> next)
    {
        juce::Component::SafePointer<juce::Component> before;   // 閉じた後に同じ番地へ次のメニューが作られることがある
        bool ok = false;
        whenOpen([&] { before = window(); ok = press(first); });
        if (ok) { ok = false; whenOpen([&] { ok = true; for (auto& step : next) ok = ok && press(step); }, before.getComponent()); }
        if (! ok) { close(); return false; }
        waitFor([] { return window() == nullptr; }, 3000);
        settle();
        return true;
    }
    static void close()
    {
        juce::PopupMenu::dismissAllActiveMenus();
        waitFor([] { return window() == nullptr; }, 3000);
        pump(20);
    }
};

// 本物のクリックと同じ道すじで右クリックし、押した時に開いたメニューの中身を返す (部品に付けた「見張り役」にも届く。
// 上の rightClickAt は部品へ直接渡すだけ)。テストのアプリは窓に載っていないので、ボタンの状態だけ別の小さな窓から伝え、
// 押す部品はこちらで選ぶ
juce::String realRightClick(juce::Component& c)
{
    juce::Component window;
    window.setSize(10, 10);
    window.addToDesktop(0);
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto at     = juce::detail::PointerState().withPosition(c.getLocalBounds().getCentre().toFloat());
    const juce::ModifierKeys right(juce::ModifierKeys::rightButtonModifier);
    const auto buttons = [&](juce::ModifierKeys m) { window.getPeer()->handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse, { -1.0f, -1.0f }, m, 0.0f, 0.0f, juce::Time::currentTimeMillis()); };
    const juce::Component::SafePointer<juce::Component> target(&c);
    buttons(right);
    access(peek::mouseDownTag{})(target, source, at, juce::Time::getCurrentTime());
    const auto text = Menu::window() != nullptr ? Menu::textNow() : juce::String("no menu");
    // メニューが開くと、JUCE はマウスの下の部品に「マウスが外れた」と伝える (ボタンは離しても押したことにならない)
    if (target != nullptr && target->isCurrentlyBlockedByAnotherModalComponent()) target->mouseExit(mouseAt(c, {}, 0, {}));
    buttons({});
    if (target != nullptr) access(peek::mouseUpTag{})(target, source, at, juce::Time::getCurrentTime(), right);
    Menu::close();
    return text;
}

juce::AlertWindow* currentDialog()
{
    return dynamic_cast<juce::AlertWindow*>(juce::ModalComponentManager::getInstance()->getModalComponent(0));
}

// 確認画面に答える係。アプリには、閉じられるまで呼び出し元が戻らない案内 (OK だけのもの) と、
// すぐ戻って後から応答が届くものの両方があるため、別スレッドから 20ms ごとに様子を見て答える。
// 予定に無い画面は記録して閉じる (テストが止まったままにならないように)
class DialogResponder
{
public:
    struct Answer { juce::String title, button; std::function<void()> beforePressing; };

    DialogResponder() : poster([this]
    {
        while (! quit)
        {
            // 前に頼んだ分が済むまで次を頼まない (パソコンが混んでいる時に溜まり続けると、アプリの処理の順番が回ってこなくなる)
            if (! asked.exchange(true))
                juce::MessageManager::callAsync([alive = std::weak_ptr<int>(token), this] { if (! alive.expired()) { asked = false; look(); } });
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }) {}
    ~DialogResponder() { quit = true; poster.join(); }

    void expect(Answer a) { planned.push_back(std::move(a)); }
    bool finished() const { return planned.empty() && depth == 0 && currentDialog() == nullptr; }
    juce::StringArray takeProblems() { return std::exchange(problems, {}); }
    void forgetPlanned() { planned.clear(); }
    // 待っても終わらなかった時に、何が起きていたか
    juce::String describe() const
    {
        juce::String s(" (left " + juce::String(planned.size()) + ", looked " + juce::String(looked) + ", depth " + juce::String(depth)
                       + ", notice open " + juce::String((int) Notice::detail::open()) + " waiting " + juce::String(Notice::detail::waiting().size()) + "; modal:");
        auto& modals = *juce::ModalComponentManager::getInstance();
        for (int i = 0; i < modals.getNumModalComponents(); ++i)
            if (auto* c = modals.getModalComponent(i))
                s << " [" << typeid(*c).name() << " \"" << c->getName() << "\"" << (c == handled.getComponent() ? " answered" : "")
                  << (c->isShowing() ? "" : " hidden") << "]";
        return s + ")";
    }

private:
    void look()
    {
        ++looked;
        auto* d = currentDialog();
        if (d == nullptr || d == handled.getComponent()) return;
        // 進み具合の窓は処理が終わると自分で閉じる。答えの予定がある時 (途中でキャンセルする) だけ触る
        const bool isPlanned = ! planned.empty() && planned.front().title == d->getName() && d->getButton(planned.front().button) != nullptr;
        if (! isPlanned && findPart<juce::ProgressBar>(*d) != nullptr) return;
        handled = d;
        const juce::ScopedValueSetter<int> guard(depth, depth + 1);
        const juce::Component::SafePointer<juce::AlertWindow> alive(d);
        juce::Button* b = nullptr;
        if (planned.empty() || planned.front().title != d->getName())
            problems.add("unexpected dialog: " + d->getName());
        else
        {
            const auto a = planned.front();
            planned.erase(planned.begin());
            if (a.beforePressing) a.beforePressing();
            if (alive == nullptr) { problems.add("the dialog vanished by itself"); return; }
            b = d->getButton(a.button);
            if (b == nullptr) problems.add("no such button: " + a.button);
        }
        if (alive == nullptr) return;
        if (b != nullptr) b->triggerClick();
        else              d->exitModalState(0);
    }

    std::shared_ptr<int> token { std::make_shared<int>(0) };
    std::vector<Answer>  planned;
    juce::StringArray    problems;
    juce::Component::SafePointer<juce::AlertWindow> handled;
    int                  looked { 0 };
    int                  depth { 0 };   // beforePressing の最中に重なって出た画面も見る
    std::atomic<bool>    quit { false }, asked { false };
    std::thread          poster;
};

int clipCount(Track* t, int lane)
{
    return t != nullptr && lane < t->getLaneCount() ? (int) t->getLane(lane)->clips.size() : 0;
}
int takeCount(Track* t)
{
    int n = 0;
    for (int li = 1; t != nullptr && li < t->getLaneCount(); ++li) n += clipCount(t, li);
    return n;
}
// 開始位置の順に並べた Lane のクリップ
std::vector<AudioClip*> sortedClips(Track* t, int lane)
{
    std::vector<AudioClip*> v;
    if (t != nullptr && lane < t->getLaneCount())
        for (auto& c : t->getLane(lane)->clips) v.push_back(c.get());
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->getStartPosition() < b->getStartPosition(); });
    return v;
}

// Lane 0 の最初のクリップ (無ければ nullptr。下の確認は nullptr を失敗として扱い、テストは続く)
AudioClip* mainClip(Track* t) { return clipCount(t, 0) > 0 ? t->getLane(0)->clips[0].get() : nullptr; }
juce::File fileOf(AudioClip* c) { return c != nullptr ? c->getFile() : juce::File(); }
double durationOf(AudioClip* c) { return c != nullptr ? c->getDuration() : 0.0; }

juce::AudioBuffer<float> readWav(const juce::File& f)
{
    juce::AudioFormatManager fmt;
    fmt.registerBasicFormats();
    juce::AudioBuffer<float> b;
    if (std::unique_ptr<juce::AudioFormatReader> r(fmt.createReaderFor(f)); r != nullptr)
    {
        b.setSize((int) r->numChannels, (int) r->lengthInSamples);
        r->read(&b, 0, (int) r->lengthInSamples, 0, true, true);
    }
    return b;
}

void writeTone(const juce::File& f, double secs, double freq = 440.0, double sr = kSr)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();   // 残っていると後ろに書き足される
    juce::AudioBuffer<float> b(1, (int) (secs * sr));
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample(0, i, 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * freq * i / sr));
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(1).withBitsPerSample(24));
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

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

} // namespace

// ─────────────────────────────────────────────────────────────────────────
class FlowTest : public juce::UnitTest
{
public:
    explicit FlowTest(const juce::String& name) : juce::UnitTest("Flow: " + name) {}

    void initialise() override
    {
        beginTest("setup");   // expect() は beginTest の後でないと使えない (create() が使う)
        FlowDevice::get().resetSettings();
        forgetSettings();
        dialogs = std::make_unique<DialogResponder>();
        // Mac は差し替えたホームの中 (同時に複数起動しても混ざらない)
       #if JUCE_MAC
        const auto base = juce::File::userHomeDirectory;
       #else
        const auto base = juce::File::tempDirectory;
       #endif
        root = juce::File::getSpecialLocation(base).getChildFile("UtawaveFlowWork");
        root.deleteRecursively();
        root.createDirectory();
    }
    void shutdown() override
    {
        if (dialogs != nullptr) expectNoDialog("at the end");
        dialogs.reset();
        root.deleteRecursively();
    }

protected:
    std::unique_ptr<DialogResponder> dialogs;
    juce::File root;   // この中にだけプロジェクトを作る

    // アプリの設定・言語・表示の倍率を、初めて起動した時に戻す (でたらめな操作で変えたものを、次に引き継がない)
    static void forgetSettings()
    {
       #if JUCE_MAC   // 差し替えていないホームの設定 (利用者のもの) には触らない
        if (! juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFileName().startsWith("UtawaveTestHome-")) return;
       #endif
        const auto settings = AppPreferences::getStoreFile();
        settings.deleteFile();
        settings.getSiblingFile("language.txt").deleteFile();
        juce::Desktop::getInstance().setGlobalScaleFactor(1.0f);
    }

    juce::File projectPath(const juce::String& name) const { return root.getChildFile(name).getChildFile(name + ".uta"); }

    void create(App& app, const juce::File& f)
    {
        expect(app.mc.createNewProject(f, kSr, 32), "create project");
        expect(f.existsAsFile(), "project file written");
        expect(! app.dirty(), "new project is clean");
    }

    // action の間 (または直後) に出る画面へ順に答え、全部閉じるまで見届ける。
    // beforePressing は画面が出ている間に行うこと
    struct Reply { const char* title; const char* button; std::function<void()> beforePressing {}; };
    void answering(std::vector<Reply> replies, std::function<void()> action)
    {
        for (auto& r : replies)
            dialogs->expect({ juce::String::fromUTF8(r.title), juce::String::fromUTF8(r.button), r.beforePressing });
        action();
        const bool done = waitFor([this] { return dialogs->finished(); }, kDialogTimeoutMs);
        const auto stuck = done ? juce::String() : dialogs->describe();
        if (! done) dialogs->forgetPlanned();
        expect(done, "the expected dialog did not appear" + stuck);
        expectNoDialog("after answering");
    }
    void expectNoDialog(const juce::String& when)
    {
        pump(80);
        const auto problems = dialogs->takeProblems();
        expect(problems.isEmpty(), when + ": " + problems.joinIntoString(" / "));
    }

    // 録音したファイルが、流した入力と 1 サンプルも違わず続いているか
    void expectGapless(const juce::File& f, int numChannels = 1, int inputChannel = 0)
    {
        const auto b = readWav(f);
        expectEquals(b.getNumChannels(), numChannels, "channels in the recorded file");
        if (b.getNumSamples() == 0) { expect(false, "recorded file is empty"); return; }
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            const bool positive = inputChannel + ch == 0;
            int prev = FlowDevice::indexOf(b.getSample(ch, 0)), broken = prev < 0 ? 1 : 0;
            for (int i = 1; i < b.getNumSamples(); ++i)
            {
                const float v = b.getSample(ch, i);
                const int k = FlowDevice::indexOf(v);
                if (k < 0 || k != (prev + 1) % FlowDevice::kPeriod || (v > 0.0f) != positive) ++broken;
                prev = k;
            }
            expectEquals(broken, 0, "gaps, repeats or a wrong input in the recording");
        }
    }

    // クリップの中身が、その位置を再生していた時に入力へ流れていた音か (comp = 補正ぶん遅れて届いた秒数)
    void expectInPlace(AudioClip* c, double comp = 0.0)
    {
        if (c == nullptr) { expect(false, "no clip"); return; }
        const auto b = readWav(c->getFile());
        for (const double at : { 0.05, c->getDuration() * 0.5, c->getDuration() - 0.05 })
        {
            const int i = (int) std::llround((c->getFileOffset() + at) * kSr);
            if (i < 0 || i >= b.getNumSamples()) { expect(false, "clip points outside its file"); continue; }
            const int got = FlowDevice::indexOf(b.getSample(0, i));
            bool match = false;
            juce::String seen;
            for (auto idx : FlowDevice::get().inputIndicesAt(c->getStartPosition() + at + comp))
            {
                const int want = (int) (idx % FlowDevice::kPeriod);
                seen << want << " ";
                const int d = std::abs(want - got);
                match = match || juce::jmin(d, FlowDevice::kPeriod - d) <= 1;
            }
            expect(match, "sound is not where it was sung: got " + juce::String(got) + " expected " + seen);
        }
    }

    // 止めた状態から録音したクリップが、ちょうど sec から始まり、最初の音から入っているか
    void expectStartsAt(AudioClip* c, double sec)
    {
        if (c == nullptr) { expect(false, "no clip"); return; }
        expectWithinAbsoluteError(c->getStartPosition(), sec, 1.0e-6, "clip start");
        const auto b = readWav(c->getFile());
        const int first = (int) std::llround(c->getFileOffset() * kSr);
        if (first < 0 || first >= b.getNumSamples()) { expect(false, "clip points outside its file"); return; }
        const int got = FlowDevice::indexOf(b.getSample(0, first));
        bool match = false;
        for (auto idx : FlowDevice::get().inputIndicesAt(sec))
            match = match || (int) (idx % FlowDevice::kPeriod) == got;
        expect(match, "the very first sound is missing or misplaced");
    }

    // 再生して音が出るか
    void expectAudible(App& app, double from)
    {
        app.seek(from);
        FlowDevice::get().takeOutputPeak();
        app.pressPlay();
        app.waitForPosition(from + 0.15);
        app.pressStop();
        expectGreaterThan(FlowDevice::get().takeOutputPeak(), 0.01f, "nothing was heard");
    }

    // 画面を実際に描く (描画中に落ちないこと・何か描かれること)
    void draw(App& app)
    {
        const auto img = app.mc.createComponentSnapshot(app.mc.getLocalBounds());
        expect(img.isValid() && img.getWidth() > 1000, "screen drawn");
    }

    // 録音済みの 1 本を持つプロジェクト
    Track* recordedTrack(App& app, double secs)
    {
        auto* t = app.addTrack();
        app.arm(t);
        app.record(secs);
        app.arm(t, false);
        app.seek(0.0);
        return t;
    }
};

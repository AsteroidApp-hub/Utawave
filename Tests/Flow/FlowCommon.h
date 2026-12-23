// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 画面を通したテストの共通部分 (アプリ 1 つを動かす App・確認画面に答える係・テストの土台)

#pragma once
#include "FlowDevice.h"
#include <thread>
#include "../../Source/MainComponent.h"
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
    FLOW_EXPOSE(projectDirty,       bool MainComponent::*)
    FLOW_EXPOSE(isRecording,        bool MainComponent::*)
    FLOW_EXPOSE(isPlaying,          bool MainComponent::*)
    FLOW_EXPOSE(loopStartSecs,      double MainComponent::*)
    FLOW_EXPOSE(loopEndSecs,        double MainComponent::*)
    FLOW_EXPOSE(loopActive,         bool MainComponent::*)
    FLOW_EXPOSE(currentProjectFile, juce::File MainComponent::*)
    FLOW_EXPOSE(untitledProjectDir, juce::File MainComponent::*)
    FLOW_EXPOSE(performAutoSave,    void (MainComponent::*)())
    FLOW_EXPOSE(seekTo,             void (MainComponent::*)(double))
    FLOW_EXPOSE(saveProjectTo,      bool (MainComponent::*)(const juce::File&, bool))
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
constexpr int kDialogTimeoutMs = 12000;
#endif

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

template <typename Fn> bool waitFor(Fn fn, int ms = 8000)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (! fn())
    {
        if (juce::Time::getMillisecondCounter() > end) return false;
        pump(10);
    }
    return true;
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
    bool dirty()     { return FLOW_GET(mc, projectDirty); }
    bool recording() { return FLOW_GET(mc, isRecording); }
    bool playing()   { return FLOW_GET(mc, isPlaying); }
    juce::File projectFile() { return FLOW_GET(mc, currentProjectFile); }
    juce::File untitledDir() { return FLOW_GET(mc, untitledProjectDir); }
    double pos()     { return engine().getCurrentPositionSeconds(); }

    void autoSave()                    { FLOW_GET(mc, performAutoSave)(); }
    void seek(double sec)              { FLOW_GET(mc, seekTo)(sec); }
    bool saveTo(const juce::File& f)   { return FLOW_GET(mc, saveProjectTo)(f, true); }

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
            juce::MessageManager::callAsync([alive = std::weak_ptr<int>(token), this] { if (! alive.expired()) look(); });
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }) {}
    ~DialogResponder() { quit = true; poster.join(); }

    void expect(Answer a) { planned.push_back(std::move(a)); }
    bool finished() const { return planned.empty() && depth == 0 && currentDialog() == nullptr; }
    juce::StringArray takeProblems() { return std::exchange(problems, {}); }
    void forgetPlanned() { planned.clear(); }

private:
    void look()
    {
        auto* d = currentDialog();
        if (d == nullptr || d == handled.getComponent()) return;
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
    int                  depth { 0 };   // beforePressing の最中に重なって出た画面も見る
    std::atomic<bool>    quit { false };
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

void writeTone(const juce::File& f, double secs, double freq = 440.0)
{
    f.getParentDirectory().createDirectory();
    juce::AudioBuffer<float> b(1, (int) (secs * kSr));
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample(0, i, 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * freq * i / kSr));
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream>(f);
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(kSr).withNumChannels(1).withBitsPerSample(24));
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
        expectNoDialog("at the end");
        dialogs.reset();
        root.deleteRecursively();
    }

protected:
    std::unique_ptr<DialogResponder> dialogs;
    juce::File root;   // この中にだけプロジェクトを作る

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
        if (! done) dialogs->forgetPlanned();
        expect(done, "the expected dialog did not appear");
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

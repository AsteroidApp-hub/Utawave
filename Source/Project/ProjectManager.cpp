// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ProjectManager.h"
#include "ProjectPlugins.h"
#include "ProjectXml.h"
#include "../Tracks/MidiClip.h"

using juce::XmlElement;
using ProjectXml::Fields;

// ── 項目の一覧 ──────────────────────────────────────────────
// 1 行 = 曲のファイルの 1 項目。保存と読み込みの両方がこの一覧を使うので、項目を足す時は 1 行足すだけでよい。
// 名前と順番は公開済みの曲のファイルと同じにしておく。
namespace {

void listItems(Fields<BpmChange>& f)
{
    f.seconds("timeSec", &BpmChange::timeSec);
    f.tempo  ("bpm",     &BpmChange::bpm);
}

void listItems(Fields<MeterChange>& f)
{
    f.whole("barIndex",    &MeterChange::barIndex, 0, 100000);   // 小節の計算は 10 万小節で打ち切る
    f.whole("numerator",   &MeterChange::numerator, 1, 64);
    f.whole("denominator", &MeterChange::denominator, 1, 64);
}

void listItems(Fields<Marker>& f)
{
    f.seconds("time",   &Marker::time);
    f.text   ("name",   &Marker::name);
    f.colour ("colour", &Marker::colour);
}

void listItems(Fields<GainPoint>& f)
{
    f.seconds("time", &GainPoint::time);
    f.number ("dB",   &GainPoint::dB, -144.0, 60.0);
}

// 曲ごとの設定。書かれていない項目 (古い曲) は AppSettings の初期値になる
void listItems(Fields<AppSettings>& f)
{
    using S = AppSettings;
    f.whole ("countInBars",              &S::countInBars);
    f.number("preRollSecs",              &S::preRollSecs, 0.0, 60.0);
    f.flag  ("retrospectiveEnabled",     &S::retrospectiveEnabled);
    f.flag  ("playheadFollowsSelection", &S::playheadFollowsSelection);
    f.flag  ("autoCrossfade",            &S::autoCrossfade);
    f.flag  ("zeroCrossingFade",         &S::zeroCrossingFade);
    f.number("crossfadeDuration",        &S::crossfadeDuration, 0.0, 10.0);
    f.flag  ("showClipGain",             &S::showClipGain);
    f.choice("snapMode",                 &S::snapMode, (int) SnapMode::SixteenthT + 1);
    f.flag  ("useMarkerColors",          &S::useMarkerColors);
    f.choice("toolMode",                 &S::toolMode, (int) ToolMode::Both + 1);
    f.whole ("resampleOutputBits",       &S::resampleOutputBits);
    f.number("projectSampleRate",        &S::projectSampleRate, 8000.0, 768000.0);
    f.whole ("projectBitDepth",          &S::projectBitDepth);
    f.flag  ("masterInsertSlotsVisible", &S::masterInsertSlotsVisible);
    f.flag  ("masterPanelCollapsed",     &S::masterPanelCollapsed);
    f.number("masterGainDb",             &S::masterGainDb, -60.0, 6.0);
    f.flag  ("rulerTimeRowVisible",      &S::rulerTimeRowVisible);
    f.flag  ("rulerBarsRowVisible",      &S::rulerBarsRowVisible);
    f.whole ("autoSaveIntervalMinutes",  &S::autoSaveIntervalMinutes);
    f.whole ("maxBackups",               &S::maxBackups);
    f.number("vuReferenceLevel",         &S::vuReferenceLevel, -60.0, 20.0);
    f.number("loudnessTargetLufs",       &S::loudnessTargetLufs, -70.0, 0.0);
    f.flag  ("returnToStartOnStop",      &S::returnToStartOnStop);
    f.flag  ("autoNormalizeOnImport",    &S::autoNormalizeOnImport);
    f.flag  ("stripImportedMetadata",    &S::stripImportedMetadata);
    f.flag  ("zoomToMousePosition",      &S::zoomToMousePosition);
    f.flag  ("exportPeakGuard",          &S::exportPeakGuard);

    // 16 / 24 / 32 以外 (壊れた/手で書き換えた .uta) だと録音ファイルを作れず、書き出しの
    // ビット深度の選択も空になるため既定へ戻す
    if (auto& bits = f.object.projectBitDepth; ! f.isSaving() && bits != 16 && bits != 24 && bits != 32)
        bits = S{}.projectBitDepth;
}

void listItems(Fields<Track>& f)
{
    using T = Track;
    auto& t = f.object;
    f.text  ("name",         &T::getName,         &T::setName, "Track");
    f.colour("colour",       &T::getColour,       &T::setColour);
    f.number("volume",       &T::getVolume,       &T::setVolume,     0.0, -144.0, 24.0);
    f.number("pan",          &T::getPan,          &T::setPan,        0.0, -1.0, 1.0);
    f.number("reverbSend",   &T::getReverbSend,   &T::setReverbSend, 0.0, 0.0, 1.0);
    f.flag  ("muted",        &T::isMuted,         &T::setMuted,        false);
    f.flag  ("soloed",       &T::isSoloed,        &T::setSoloed,       false);
    f.flag  ("recArmed",     &T::isRecArmed,      &T::setRecArmed,     false);
    f.flag  ("inputMonitor", &T::isInputMonitor,  &T::setInputMonitor, false);
    f.whole ("inputChannel", &T::getInputChannel, &T::setInputChannel, 0);
    f.flag  ("isStereo",     &T::isStereo,        &T::setStereo,       false);
    f.flag  ("isClickTrack", &T::isClickTrack,    &T::setClickTrack,   false);
    if (f.isSaving() || t.isClickTrack())
    {
        f.whole("clickSound",  &T::getClickSound, &T::setClickSound,  0);
        f.flag ("clickAccent", &T::isClickAccent, &T::setClickAccent, true);
        f.whole("clickRate",   &T::getClickRate,  &T::setClickRate,   0);
    }
    f.whole("customHeight",       &T::getCustomHeight,      &T::setCustomHeight,       T::defaultHeight);
    f.whole("customLaneHeight",   &T::getLaneHeight,        &T::setCustomLaneHeight,   T::laneHeight);
    f.flag ("lanesCollapsed",     &T::isLanesCollapsed,     &T::setLanesCollapsed,     true);
    f.flag ("insertSlotsVisible", &T::isInsertSlotsVisible, &T::setInsertSlotsVisible, false);
    f.flag ("isMidiTrack",        &T::isMidiTrack,          &T::setMidiTrack,          false);
    f.flag ("isFolderTrack",      &T::isFolderTrack,        &T::setFolderTrack,        false);
    if (! f.isSaving() || t.getAraUid().isNotEmpty())
        f.text("araUid", &T::getAraUid, &T::setAraUid);
    if (t.isFolderTrack())
        f.flag("folderOpen", &T::isFolderOpen, &T::setFolderOpen, true);
    f.flag("isAppTrack", &T::isAppCaptureTrack, &T::setAppCaptureTrack, false);
    if (t.isAppCaptureTrack())
        f.text("appCaptureExe", &T::getAppCaptureExe, &T::setAppCaptureExe);
}

// MIDI トラックだけの項目
void listSynthItems(Fields<Track>& f)
{
    f.whole("synthWaveform",     &Track::getSynthWaveform,     &Track::setSynthWaveform,     1);   // 既定: Saw
    f.flag ("synthEnabled",      &Track::isSynthEnabled,       &Track::setSynthEnabled,      true);
    f.whole("octaveShift",       &Track::getOctaveShift,       &Track::setOctaveShift,       0);
    f.whole("semitoneTranspose", &Track::getSemitoneTranspose, &Track::setSemitoneTranspose, 0);
}

void listItems(Fields<MidiClip>& f)
{
    using C = MidiClip;
    f.seconds("startPosition", &C::getStartPosition, &C::setStartPosition);
    f.seconds("duration",      &C::getDuration,      &C::setDuration);
    f.text   ("name",          &C::getName,          &C::setName);
    f.colour ("colour",        &C::getColour,        &C::setColour);
    f.whole  ("channel",       &C::getChannel,       &C::setChannel, 0);
}

void listItems(Fields<AudioClip>& f)
{
    using C = AudioClip;
    constexpr int curves = (int) FadeCurve::SCurve + 1;
    f.seconds("startPosition", &C::getStartPosition, &C::setStartPosition);
    f.seconds("duration",      &C::getDuration,      &C::setDuration);     // フェードは長さの半分までなので、長さが先
    f.seconds("fileOffset",    &C::getFileOffset,    &C::setFileOffset);
    f.number ("gain",          &C::getGain,          &C::setGain, 1.0, 0.0, 64.0);
    f.text   ("name",          &C::getName,          &C::setName, f.object.getFile().getFileNameWithoutExtension());
    // 色は、付けた時だけ戻す (付けていないクリップはトラックの色に従う)
    if (f.isSaving() || ProjectXml::flag(f.source(), "customColour"))
        f.colour("colour", &C::getColour, &C::setColour);
    if (f.isSaving())
        f.flag("customColour", &C::hasCustomColour, [] (C&, bool) {}, false);
    f.seconds("fadeIn",       &C::getFadeInSecs,   &C::setFadeInSecs,   0.010);
    f.seconds("fadeOut",      &C::getFadeOutSecs,  &C::setFadeOutSecs,  0.010);
    f.choice ("fadeInCurve",  &C::getFadeInCurve,  &C::setFadeInCurve,  FadeCurve::Linear, curves);
    f.choice ("fadeOutCurve", &C::getFadeOutCurve, &C::setFadeOutCurve, FadeCurve::Linear, curves);
}

void listItems(Fields<ClipStretch>& f, const juce::File& projectDir)
{
    f.number ("ratio",     &ClipStretch::ratio, 0.25, 4.0);
    f.file   ("source",    &ClipStretch::source, projectDir);
    f.seconds("srcStart",  &ClipStretch::srcStart);
    f.number ("semitones", &ClipStretch::semitones, -48.0, 48.0);
}

// ── 一覧を使った読み書き ─────────────────────────────────────
template <typename T, typename... Extra>
void saveItems(T& object, XmlElement& e, const Extra&... extra)        { auto f = Fields<T>::toSave(object, e); listItems(f, extra...); }
template <typename T, typename... Extra>
void loadItems(T& object, const XmlElement& e, const Extra&... extra)  { auto f = Fields<T>::toLoad(object, e); listItems(f, extra...); }

template <typename T>
void saveList(XmlElement& parent, const char* listTag, const char* itemTag, const std::vector<T>& items)
{
    auto* list = parent.createNewChildElement(listTag);
    for (T item : items) saveItems(item, *list->createNewChildElement(itemTag));
}

template <typename T>
std::vector<T> loadList(const XmlElement& parent, const char* listTag)
{
    std::vector<T> items;
    for (auto* e : ProjectXml::child(parent, listTag).getChildIterator()) loadItems(items.emplace_back(), *e);
    return items;
}

template <typename T, typename Key>
void sortBy(std::vector<T>& items, Key key)   // 小節/拍の計算は時刻順が前提 (手で書き換えたファイルでも崩さない)
{
    std::stable_sort(items.begin(), items.end(), [key] (const T& a, const T& b) { return a.*key < b.*key; });
}

// ── テンポ / 表示 / 拍子 / ループ / マーカー / 設定 / 歌詞 ─────────────
void saveSong(XmlElement& root, const ProjectManager::State& s)
{
    auto& set = *s.appSettings;
    auto* transport = root.createNewChildElement("Transport");
    transport->setAttribute("bpm",          s.bpm != nullptr ? *s.bpm : 120.0);
    transport->setAttribute("initialBpm",   set.initialBpm);
    transport->setAttribute("playheadSecs", s.playheadSecs != nullptr ? *s.playheadSecs : 0.0);
    saveList(*transport, "BpmChanges", "BpmChange", set.bpmChanges);

    if (s.pixelsPerBeat != nullptr)
        root.createNewChildElement("View")->setAttribute("pixelsPerBeat", *s.pixelsPerBeat);

    auto* meter = root.createNewChildElement("Meter");
    meter->setAttribute("numerator",   set.meterNumerator);
    meter->setAttribute("denominator", set.meterDenominator);
    saveList(*meter, "MeterChanges", "MeterChange", set.meterChanges);

    if (s.loopActive != nullptr && s.loopStartSecs != nullptr && s.loopEndSecs != nullptr)
    {
        auto* loop = root.createNewChildElement("Loop");
        loop->setAttribute("active",    *s.loopActive ? 1 : 0);
        loop->setAttribute("startSecs", *s.loopStartSecs);
        loop->setAttribute("endSecs",   *s.loopEndSecs);
    }
    if (s.markers != nullptr) saveList(root, "Markers", "Marker", *s.markers);
    saveItems(set, *root.createNewChildElement("Settings"));

    // 歌詞は複数行になるため、属性ではなく要素の中身として保存する。空なら書かない
    if (! set.lyrics.empty())
        root.createNewChildElement("Lyrics")->addTextElement(juce::String::fromUTF8(set.lyrics.c_str()));
}

void loadSong(const XmlElement& root, ProjectManager::State& s)
{
    using ProjectXml::child;
    auto& set = *s.appSettings;
    const auto& transport = child(root, "Transport");
    if (s.bpm != nullptr)          *s.bpm = ProjectXml::tempo(transport, "bpm");
    if (s.playheadSecs != nullptr) *s.playheadSecs = ProjectXml::seconds(transport, "playheadSecs");
    set.initialBpm = ProjectXml::tempo(transport, "initialBpm");
    set.bpmChanges = loadList<BpmChange>(transport, "BpmChanges");
    sortBy(set.bpmChanges, &BpmChange::timeSec);

    if (s.pixelsPerBeat != nullptr)
        *s.pixelsPerBeat = ProjectXml::num(child(root, "View"), "pixelsPerBeat", 80.0, 0.5, 1.0e6);

    const auto& meter = child(root, "Meter");
    set.meterNumerator   = juce::jlimit(1, 64, meter.getIntAttribute("numerator",   4));
    set.meterDenominator = juce::jlimit(1, 64, meter.getIntAttribute("denominator", 4));
    set.meterChanges     = loadList<MeterChange>(meter, "MeterChanges");
    sortBy(set.meterChanges, &MeterChange::barIndex);

    const auto& loop = child(root, "Loop");
    if (s.loopStartSecs != nullptr) *s.loopStartSecs = ProjectXml::seconds(loop, "startSecs");
    if (s.loopEndSecs != nullptr)   *s.loopEndSecs   = ProjectXml::seconds(loop, "endSecs");
    if (s.loopActive != nullptr)    *s.loopActive    = ProjectXml::flag(loop, "active");

    if (s.markers != nullptr) *s.markers = loadList<Marker>(root, "Markers");
    loadItems(set, child(root, "Settings"));
    set.lyrics = child(root, "Lyrics").getAllSubText().toStdString();
}

// ── クリップ ────────────────────────────────────────────────
void saveMidiClip(XmlElement& e, MidiClip& clip)
{
    saveItems(clip, e);
    for (auto* ev : clip.getSequence())   // 時刻 (秒) + MIDI のバイト列 (Base64)
    {
        const auto& m = ev->message;
        auto* x = e.createNewChildElement("Ev");
        x->setAttribute("t", m.getTimeStamp());
        x->setAttribute("d", juce::MemoryBlock(m.getRawData(), (size_t) m.getRawDataSize()).toBase64Encoding());
    }
}

void loadMidiClip(const XmlElement& e, MidiClip& clip)
{
    using ProjectXml::kMaxTimeSecs;
    loadItems(clip, e);
    auto& seq = clip.getSequence();
    for (auto* x : e.getChildWithTagNameIterator("Ev"))
    {
        // 左端を縮めて隠した音符はクリップの先頭より前 (負の時刻) に残っている
        const double t = ProjectXml::num(*x, "t", 0.0, -kMaxTimeSecs, kMaxTimeSecs);
        juce::MemoryBlock data;
        if (data.fromBase64Encoding(x->getStringAttribute("d")) && data.getSize() > 0)
            seq.addEvent(juce::MidiMessage(data.getData(), (int) data.getSize(), t));
        else
            DBG("ProjectManager::load: corrupt MIDI event data skipped (t=" << t << ")");
    }
    seq.updateMatchedPairs();
}

void saveAudioClip(XmlElement& e, AudioClip& clip, const juce::File& projectDir)
{
    e.setAttribute("file", ProjectXml::pathText(projectDir, clip.getFile()));
    saveItems(clip, e);
    if (const auto& ara = clip.getAra(); ara.isActive())
    {
        e.setAttribute("araPlugin", ara.pluginId);
        if (ara.bypass) e.setAttribute("araBypass", 1);
    }
    if (auto stretch = clip.getStretch(); stretch.isActive())
        saveItems(stretch, *e.createNewChildElement("Stretch"), projectDir);
    if (! clip.getGainPoints().empty())
        saveList(e, "GainPoints", "Point", clip.getGainPoints());
}

void loadAudioClip(const XmlElement& e, Lane& lane, Track& track, const juce::File& projectDir, const ProjectManager::State& s)
{
    const auto path = e.getStringAttribute("file");
    if (path.trim().isEmpty()) return;   // 指す音声が無い (壊れたファイル) クリップは作らない
    const auto file = ProjectXml::fileFrom(projectDir, path);
    // 見つからない音声でもクリップは作り、案内のために控える
    // (相対パスは保ったままなので、後でファイルが戻れば自動的に再生される)
    if (! file.existsAsFile() && s.missingFiles != nullptr) s.missingFiles->push_back(path);

    auto* clip = lane.addClip(file, 0.0, 0.0, track.getFormatManager(), track.getThumbnailCache());
    if (clip == nullptr) return;
    loadItems(*clip, e);
    if (e.hasAttribute("araPlugin"))
    {
        ClipAra ara;
        ara.pluginId = e.getStringAttribute("araPlugin");
        ara.bypass   = e.getBoolAttribute("araBypass", false);
        clip->setAra(ara);
    }
    if (auto* x = e.getChildByName("Stretch"))
    {
        ClipStretch stretch;
        loadItems(stretch, *x, projectDir);
        clip->setStretch(stretch);
    }
    clip->getGainPointsRW() = loadList<GainPoint>(e, "GainPoints");
}

// ── トラック ────────────────────────────────────────────────
void saveTrack(XmlElement& e, Track& track, const TrackManager& tracks, const juce::File& projectDir)
{
    saveItems(track, e);
    // 所属フォルダは保存順 (= 読み込み後の番号) で指す
    if (const int parent = track.getFolderParent() != nullptr ? tracks.indexOf(track.getFolderParent()) : -1; parent >= 0)
        e.setAttribute("folderParent", parent);

    if (track.isMidiTrack())
    {
        auto f = Fields<Track>::toSave(track, e);
        listSynthItems(f);
        auto* clips = e.createNewChildElement("MidiClips");
        for (int i = 0; i < track.getMidiClipCount(); ++i)
            if (auto* clip = track.getMidiClip(i)) saveMidiClip(*clips->createNewChildElement("MidiClip"), *clip);
    }

    ProjectPlugins::save(e, track.getPluginChain());

    auto* lanes = e.createNewChildElement("Lanes");
    for (int i = 0; i < track.getLaneCount(); ++i)
    {
        auto* lane = track.getLane(i);
        auto* x = lanes->createNewChildElement("Lane");
        x->setAttribute("muted",  lane->muted  ? 1 : 0);
        x->setAttribute("soloed", lane->soloed ? 1 : 0);
        for (auto& clip : lane->clips) saveAudioClip(*x->createNewChildElement("Clip"), *clip, projectDir);
    }
}

// 作れない時 (2 本目の CLICK) は nullptr
Track* loadTrack(const XmlElement& e, const juce::File& projectDir, const ProjectManager::State& s)
{
    auto* track = ProjectXml::flag(e, "isClickTrack") ? s.trackManager->addClickTrack()
                                                      : s.trackManager->addTrack(e.getStringAttribute("name"), ProjectXml::flag(e, "isStereo"));
    if (track == nullptr) return nullptr;
    loadItems(*track, e);

    if (track->isMidiTrack())
    {
        auto f = Fields<Track>::toLoad(*track, e);
        listSynthItems(f);
        for (auto* x : ProjectXml::child(e, "MidiClips").getChildWithTagNameIterator("MidiClip"))
            if (auto* clip = track->addMidiClip(0.0, 0.0)) loadMidiClip(*x, *clip);
    }

    ProjectPlugins::load(e, track->getPluginChain(), track, s);

    int index = 0;
    for (auto* x : ProjectXml::child(e, "Lanes").getChildIterator())
    {
        auto* lane = track->ensureLane(index++);
        lane->muted  = ProjectXml::flag(*x, "muted");
        lane->soloed = ProjectXml::flag(*x, "soloed");
        for (auto* c : x->getChildWithTagNameIterator("Clip")) loadAudioClip(*c, *lane, *track, projectDir, s);
    }
    return track;
}

void loadTracks(const XmlElement& tracks, const juce::File& projectDir, const ProjectManager::State& s)
{
    auto& tm = *s.trackManager;
    std::vector<std::pair<Track*, int>> parents;   // 所属は全トラックを作った後に決める (親が後ろにある場合も安全)
    for (auto* e : tracks.getChildIterator())
        if (auto* track = loadTrack(*e, projectDir, s))
            parents.emplace_back(track, e->getIntAttribute("folderParent", -1));

    for (auto& [track, index] : parents)
        if (auto* parent = (index >= 0 && index < tm.getTrackCount()) ? tm.getTrack(index) : nullptr;
            parent != nullptr && parent->isFolderTrack() && parent != track)
            track->setFolderParent(parent);
    tm.normalizeFolderContiguity();
}

// 一時ファイルに書き出してから差し替える
// (書き込み中にクラッシュ/電源断/ディスクフルが起きても、元のファイルは壊れない)
bool writeSafely(const XmlElement& root, const juce::File& file)
{
    const auto tmp = file.getSiblingFile(file.getFileName() + ".tmp");
    tmp.deleteFile();
    if (root.writeTo(tmp) && (file.existsAsFile() ? tmp.replaceFileIn(file) : tmp.moveFileTo(file)))
        return true;
    DBG("ProjectManager::save: could not write (disk full / permission?): " << file.getFullPathName());
    tmp.deleteFile();
    return false;
}

// 曲のファイルとして読めれば中身を返す。
// 旧名 (Trakova) 時代に保存されたもの (TrakovaProject) も受理する。保存は常に UtawaveProject
std::unique_ptr<XmlElement> parseProject(const juce::File& file)
{
    if (! file.existsAsFile()) return nullptr;
    auto xml = juce::XmlDocument::parse(file);
    if (xml != nullptr && ! xml->hasTagName("UtawaveProject") && ! xml->hasTagName("TrakovaProject")) xml.reset();
    return xml;
}
} // namespace

bool ProjectManager::save(const juce::File& projectFile, const State& s)
{
    if (s.trackManager == nullptr || s.appSettings == nullptr) return false;
    const auto projectDir = projectFile.getParentDirectory();

    XmlElement root("UtawaveProject");
    root.setAttribute("version", "1.0");
    saveSong(root, s);

    auto* tracks = root.createNewChildElement("Tracks");
    for (int i = 0; i < s.trackManager->getTrackCount(); ++i)
        saveTrack(*tracks->createNewChildElement("Track"), *s.trackManager->getTrack(i), *s.trackManager, projectDir);

    if (s.masterChain != nullptr && ProjectPlugins::hasAny(*s.masterChain))
        ProjectPlugins::save(*root.createNewChildElement("Master"), *s.masterChain);

    return writeSafely(root, projectFile);
}

bool ProjectManager::load(const juce::File& projectFile, State& s)
{
    if (s.trackManager == nullptr || s.appSettings == nullptr) return false;
    const auto root = parseProject(projectFile);
    if (root == nullptr) return false;

    while (s.trackManager->getTrackCount() > 0)
        s.trackManager->removeTrack(0);

    loadSong(*root, s);
    if (auto* tracks = root->getChildByName("Tracks"))
        loadTracks(*tracks, projectFile.getParentDirectory(), s);
    if (s.masterChain != nullptr)
        ProjectPlugins::load(ProjectXml::child(*root, "Master"), *s.masterChain, nullptr, s);
    return true;
}

bool ProjectManager::isReadable(const juce::File& projectFile)
{
    return parseProject(projectFile) != nullptr;
}

juce::Array<juce::File> ProjectManager::referencedAudioFiles(const juce::File& projectFile)
{
    juce::Array<juce::File> out;
    const auto root = parseProject(projectFile);
    if (root == nullptr) return out;
    const auto projectDir = projectFile.getParentDirectory();
    std::function<void(const XmlElement&)> walk = [&] (const XmlElement& e)
    {
        if (e.hasTagName("Clip") && e.hasAttribute("file"))
            out.addIfNotAlreadyThere(ProjectXml::fileFrom(projectDir, e.getStringAttribute("file")));
        if (e.hasTagName("Stretch") && e.hasAttribute("source"))
            out.addIfNotAlreadyThere(ProjectXml::fileFrom(projectDir, e.getStringAttribute("source")));
        for (auto* c : e.getChildIterator()) walk(*c);
    };
    walk(*root);
    return out;
}

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

#include "ProjectManager.h"
#include "../VST/PluginChain.h"
#include "../VST/PluginManager.h"
#include "../VST/PluginChain.h"
#include "../Audio/builtin/BuiltInFactory.h"  // 内蔵エフェクトの復元 (format="Utawave")
#include "../Tracks/MidiClip.h"
#include <cmath>

namespace {
juce::String relPath(const juce::File& projectDir, const juce::File& f)
{
    // 見つからない音声でもプロジェクトのフォルダ内 (バックアップは 1 つ上) なら相対のまま保存する。
    // 絶対パスにすると、フォルダを移した後で Audio/ にファイルを戻しても見つからなくなる
    if (!f.exists() && ! f.isAChildOf(projectDir) && ! f.isAChildOf(projectDir.getParentDirectory()))
        return f.getFullPathName();
    auto rel = f.getRelativePathFrom(projectDir);
    // Windows では区切りがバックスラッシュになり、Mac で開くとファイル名の一部とみなされ見つからないため '/' で保存する
    return rel.isEmpty() ? f.getFullPathName() : rel.replaceCharacter('\\', '/');
}

juce::File resolveFile(const juce::File& projectDir, const juce::String& path)
{
    if (juce::File::isAbsolutePath(path))
    {
        // 存在しない絶対パスを getChildFile に渡すと不正なパスに化けるため、
        // 絶対パスはそのまま返す (欠損していれば missingFiles 警告に元のパスが出る)
        return juce::File(path);
    }
    // Windows で保存した旧プロジェクトは区切りがバックスラッシュ。Mac ではファイル名の一部に
    // なってしまうので '/' に直す (Windows は '/' も区切りとして受け付ける)
    return projectDir.getChildFile(path.replaceCharacter('\\', '/'));
}

// 破損/手編集されたプロジェクトの不正値でテンポ計算 (60/bpm 等) が壊れないよう
// ロード時に音楽的に意味のある範囲へクランプする
double sanitiseBpm(double bpm)   { return (bpm > 0.0 && bpm < 1000.0) ? bpm : 120.0; }
int    sanitiseMeter(int v)      { return juce::jlimit(1, 64, v); }

// 読み込む数値はすべてここを通す: 非有限 (nan / inf) は既定値、範囲外はクランプ。
// 壊れた .uta の duration="nan" 等がそのまま再生経路の整数変換 (サンプル位置) に届くと
// 未定義動作になる (ファジングで検出)。位置/尺は約 11 日 (kMaxTimeSecs) を上限にする。
constexpr double kMaxTimeSecs = 1.0e6;

double num(const juce::XmlElement* e, const char* name, double def, double lo, double hi)
{
    const double v = e->getDoubleAttribute(name, def);
    return juce::jlimit(lo, hi, std::isfinite(v) ? v : def);
}

double timeAttr(const juce::XmlElement* e, const char* name, double def)
{
    return num(e, name, def, 0.0, kMaxTimeSecs);
}

// プラグインのスロット位置。範囲外 (負・巨大値) は欠落と同じく fallback (= 末尾) に回す
int slotAttr(const juce::XmlElement* e, int fallback)
{
    const int v = e->getIntAttribute("slotIndex", fallback);
    return (v >= 0 && v < PluginChain::kMaxSlots) ? v : fallback;
}

// enum へ int をそのまま cast すると範囲外で未定義動作になるため、件数で検証する
template <typename E>
E enumAttr(const juce::XmlElement* e, const char* name, E def, int count)
{
    const int v = e->getIntAttribute(name, (int) def);
    return (v >= 0 && v < count) ? (E) v : def;
}

juce::String colorToHex(juce::Colour c)
{
    return juce::String::formatted("#%02x%02x%02x%02x",
        c.getAlpha(), c.getRed(), c.getGreen(), c.getBlue());
}
juce::Colour hexToColor(const juce::String& s)
{
    auto t = s.startsWithChar('#') ? s.substring(1) : s;
    juce::uint32 v = (juce::uint32)t.getHexValue64();
    if (t.length() == 6) v |= 0xff000000;
    return juce::Colour(v);
}

// slotIndex の無い旧ファイル用の位置: 読み込めなかったプラグインの位置も埋まっているとみなす
// (後続のプラグインが同じ位置へ入って、預かったプラグインを消さないように)
int fallbackSlot(const PluginChain& chain)
{
    int n = chain.getNumPlugins();
    for (int slot : chain.getMissingPluginSlots()) n = juce::jmax(n, slot + 1);
    return n;
}

// 読み込めなかったプラグインの保存データを chain に預ける (保存時にそのまま書き戻す)。
// names があれば「持ち主: プラグイン名」を積む (読み込み後の案内用)
void keepMissingPlugin(PluginChain& chain, const juce::XmlElement& pEl, int slot,
                       std::vector<std::pair<juce::String, juce::String>>* names, const juce::String& owner)
{
    juce::XmlElement copy(pEl);
    copy.setAttribute("slotIndex", slot);
    chain.setMissingPlugin(slot, copy);
    if (names != nullptr)
        names->push_back({ owner, pEl.getStringAttribute("name", pEl.getStringAttribute("id")) });
}

// 預かっている読み込めなかったプラグインを <Plugins> へ書き戻す
void appendMissingPlugins(const PluginChain& chain, juce::XmlElement& pluginsEl)
{
    for (int slot : chain.getMissingPluginSlots())
        if (auto* x = chain.getMissingPlugin(slot))
        {
            auto* copy = new juce::XmlElement(*x);
            copy->setAttribute("slotIndex", slot);
            pluginsEl.addChildElement(copy);
        }
}

// 内蔵エフェクト (format="Utawave") を 1 件 chain へ復元する。knownList/formatManager に
// 依存しない (自己完結) ので PluginManager が無いヘッドレス/テスト経路でも復元できる。
// 戻り値 true = 内蔵として処理済み (呼び出し側は VST 経路に流さない) / false = 内蔵でない。
bool restoreBuiltInPlugin(const juce::XmlElement* pEl, PluginChain& chain,
                          std::vector<std::pair<juce::String, juce::String>>* missingNames, const juce::String& owner)
{
    if (! BuiltInFactory::isBuiltInFormat(pEl->getStringAttribute("format")))
        return false;

    auto inst = BuiltInFactory::createFromIdentifierString(pEl->getStringAttribute("id"));
    if (inst == nullptr)
    {
        // 内蔵だが未知 (新しい版で作ったプロジェクト等) → 保存データを預かる (VST 経路に誤って流さない)
        DBG("Built-in effect not found: " << pEl->getStringAttribute("id"));
        keepMissingPlugin(chain, *pEl, slotAttr(pEl, fallbackSlot(chain)), missingNames, owner);
        return true;
    }
    const auto b64 = pEl->getStringAttribute("state");
    if (b64.isNotEmpty())
    {
        juce::MemoryBlock mb;
        if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
            inst->setStateInformation(mb.getData(), (int) mb.getSize());
    }
    const int slotIdx = slotAttr(pEl, fallbackSlot(chain));
    chain.insertPluginAt(slotIdx, std::move(inst));
    if (pEl->getIntAttribute("bypassed", 0) != 0)
        chain.setBypassed(slotIdx, true);
    return true;
}
} // namespace

bool ProjectManager::save(const juce::File& projectFile, const State& s)
{
    if (!s.trackManager || !s.appSettings) return false;
    auto projectDir = projectFile.getParentDirectory();

    auto root = std::make_unique<juce::XmlElement>("UtawaveProject");
    root->setAttribute("version", "1.0");

    // Transport
    auto* transport = root->createNewChildElement("Transport");
    transport->setAttribute("bpm", s.bpm ? *s.bpm : 120.0);
    transport->setAttribute("initialBpm", s.appSettings->initialBpm);
    transport->setAttribute("playheadSecs", s.playheadSecs ? *s.playheadSecs : 0.0);

    // View (タイムライン横ズーム等の表示状態)
    if (s.pixelsPerBeat)
    {
        auto* view = root->createNewChildElement("View");
        view->setAttribute("pixelsPerBeat", *s.pixelsPerBeat);
    }
    auto* bpmChanges = transport->createNewChildElement("BpmChanges");
    for (auto& bc : s.appSettings->bpmChanges)
    {
        auto* e = bpmChanges->createNewChildElement("BpmChange");
        e->setAttribute("timeSec", bc.timeSec);
        e->setAttribute("bpm",     bc.bpm);
    }

    // Meter
    auto* meter = root->createNewChildElement("Meter");
    meter->setAttribute("numerator",   s.appSettings->meterNumerator);
    meter->setAttribute("denominator", s.appSettings->meterDenominator);
    auto* meterChanges = meter->createNewChildElement("MeterChanges");
    for (auto& mc : s.appSettings->meterChanges)
    {
        auto* e = meterChanges->createNewChildElement("MeterChange");
        e->setAttribute("barIndex",    mc.barIndex);
        e->setAttribute("numerator",   mc.numerator);
        e->setAttribute("denominator", mc.denominator);
    }

    // Loop
    if (s.loopActive && s.loopStartSecs && s.loopEndSecs)
    {
        auto* loop = root->createNewChildElement("Loop");
        loop->setAttribute("active",    *s.loopActive ? 1 : 0);
        loop->setAttribute("startSecs", *s.loopStartSecs);
        loop->setAttribute("endSecs",   *s.loopEndSecs);
    }

    // Markers
    if (s.markers)
    {
        auto* markersEl = root->createNewChildElement("Markers");
        for (auto& m : *s.markers)
        {
            auto* e = markersEl->createNewChildElement("Marker");
            e->setAttribute("time",   m.time);
            e->setAttribute("name",   m.name);
            e->setAttribute("colour", colorToHex(m.colour));
        }
    }

    // App Settings
    auto* settings = root->createNewChildElement("Settings");
    settings->setAttribute("countInBars",       s.appSettings->countInBars);
    settings->setAttribute("preRollSecs",       s.appSettings->preRollSecs);
    settings->setAttribute("retrospectiveEnabled", s.appSettings->retrospectiveEnabled ? 1 : 0);
    settings->setAttribute("playheadFollowsSelection", s.appSettings->playheadFollowsSelection ? 1 : 0);
    settings->setAttribute("autoCrossfade",     s.appSettings->autoCrossfade ? 1 : 0);
    settings->setAttribute("zeroCrossingFade",  s.appSettings->zeroCrossingFade ? 1 : 0);
    settings->setAttribute("crossfadeDuration", s.appSettings->crossfadeDuration);
    settings->setAttribute("showClipGain",      s.appSettings->showClipGain ? 1 : 0);
    settings->setAttribute("snapMode",          (int)s.appSettings->snapMode);
    settings->setAttribute("useMarkerColors",   s.appSettings->useMarkerColors ? 1 : 0);
    settings->setAttribute("toolMode",          (int)s.appSettings->toolMode);
    settings->setAttribute("resampleOutputBits", s.appSettings->resampleOutputBits);
    settings->setAttribute("projectSampleRate", s.appSettings->projectSampleRate);
    settings->setAttribute("projectBitDepth",   s.appSettings->projectBitDepth);
    settings->setAttribute("masterInsertSlotsVisible", s.appSettings->masterInsertSlotsVisible ? 1 : 0);
    settings->setAttribute("masterPanelCollapsed",     s.appSettings->masterPanelCollapsed ? 1 : 0);
    settings->setAttribute("masterGainDb",             s.appSettings->masterGainDb);
    settings->setAttribute("rulerTimeRowVisible",      s.appSettings->rulerTimeRowVisible ? 1 : 0);
    settings->setAttribute("rulerBarsRowVisible",      s.appSettings->rulerBarsRowVisible ? 1 : 0);
    settings->setAttribute("autoSaveIntervalMinutes",  s.appSettings->autoSaveIntervalMinutes);
    settings->setAttribute("maxBackups",               s.appSettings->maxBackups);
    settings->setAttribute("vuReferenceLevel",         (double) s.appSettings->vuReferenceLevel);
    settings->setAttribute("loudnessTargetLufs",       (double) s.appSettings->loudnessTargetLufs);
    settings->setAttribute("returnToStartOnStop",      s.appSettings->returnToStartOnStop ? 1 : 0);
    settings->setAttribute("autoNormalizeOnImport",    s.appSettings->autoNormalizeOnImport ? 1 : 0);
    settings->setAttribute("stripImportedMetadata",    s.appSettings->stripImportedMetadata ? 1 : 0);
    settings->setAttribute("zoomToMousePosition",      s.appSettings->zoomToMousePosition ? 1 : 0);
    settings->setAttribute("exportPeakGuard",          s.appSettings->exportPeakGuard ? 1 : 0);

    // 歌詞 (複数行になるため属性ではなく子要素のテキストとして保存)。空なら書き出さない。
    if (! s.appSettings->lyrics.empty())
        root->createNewChildElement("Lyrics")
            ->addTextElement(juce::String::fromUTF8(s.appSettings->lyrics.c_str()));

    // Tracks
    auto* tracks = root->createNewChildElement("Tracks");
    for (int ti = 0; ti < s.trackManager->getTrackCount(); ++ti)
    {
        auto* tr = s.trackManager->getTrack(ti);
        auto* trackEl = tracks->createNewChildElement("Track");
        trackEl->setAttribute("name",            tr->getName());
        trackEl->setAttribute("colour",          colorToHex(tr->getColour()));
        trackEl->setAttribute("volume",          tr->getVolume());
        trackEl->setAttribute("pan",             tr->getPan());
        trackEl->setAttribute("reverbSend",      tr->getReverbSend());
        trackEl->setAttribute("muted",           tr->isMuted() ? 1 : 0);
        trackEl->setAttribute("soloed",          tr->isSoloed() ? 1 : 0);
        trackEl->setAttribute("recArmed",        tr->isRecArmed() ? 1 : 0);
        trackEl->setAttribute("inputMonitor",    tr->isInputMonitor() ? 1 : 0);
        trackEl->setAttribute("inputChannel",    tr->getInputChannel());
        trackEl->setAttribute("isStereo",        tr->isStereo() ? 1 : 0);
        trackEl->setAttribute("isClickTrack",    tr->isClickTrack() ? 1 : 0);
        trackEl->setAttribute("clickSound",      tr->getClickSound());
        trackEl->setAttribute("clickAccent",     tr->isClickAccent() ? 1 : 0);
        trackEl->setAttribute("clickRate",       tr->getClickRate());
        trackEl->setAttribute("customHeight",    tr->getCustomHeight());
        trackEl->setAttribute("customLaneHeight",tr->getLaneHeight());
        trackEl->setAttribute("lanesCollapsed",  tr->isLanesCollapsed() ? 1 : 0);
        trackEl->setAttribute("insertSlotsVisible", tr->isInsertSlotsVisible() ? 1 : 0);
        trackEl->setAttribute("isMidiTrack",     tr->isMidiTrack() ? 1 : 0);
        trackEl->setAttribute("isFolderTrack",   tr->isFolderTrack() ? 1 : 0);
        if (tr->getAraUid().isNotEmpty())
            trackEl->setAttribute("araUid", tr->getAraUid());
        if (tr->isFolderTrack())
            trackEl->setAttribute("folderOpen",  tr->isFolderOpen() ? 1 : 0);
        trackEl->setAttribute("isAppTrack",      tr->isAppCaptureTrack() ? 1 : 0);
        if (tr->isAppCaptureTrack())
            trackEl->setAttribute("appCaptureExe", tr->getAppCaptureExe());
        // 所属フォルダは保存順 (= 読み込み後の index) で参照する (-1 = トップレベル)
        {
            const int parentIdx = (tr->getFolderParent() != nullptr)
                                      ? s.trackManager->indexOf(tr->getFolderParent()) : -1;
            if (parentIdx >= 0)
                trackEl->setAttribute("folderParent", parentIdx);
        }
        if (tr->isMidiTrack())
        {
            trackEl->setAttribute("synthWaveform", tr->getSynthWaveform());
            trackEl->setAttribute("synthEnabled",  tr->isSynthEnabled() ? 1 : 0);
            trackEl->setAttribute("octaveShift",       tr->getOctaveShift());
            trackEl->setAttribute("semitoneTranspose", tr->getSemitoneTranspose());

            auto* midiEl = trackEl->createNewChildElement("MidiClips");
            for (int ci = 0; ci < tr->getMidiClipCount(); ++ci)
            {
                auto* clip = tr->getMidiClip(ci);
                if (!clip) continue;
                auto* mEl = midiEl->createNewChildElement("MidiClip");
                mEl->setAttribute("startPosition", clip->getStartPosition());
                mEl->setAttribute("duration",      clip->getDuration());
                mEl->setAttribute("name",          clip->getName());
                mEl->setAttribute("colour",        colorToHex(clip->getColour()));
                mEl->setAttribute("channel",       clip->getChannel());
                // シーケンスは MIDI 1.0 のバイト列を Base64 で保存
                juce::MidiFile mf;
                mf.setTicksPerQuarterNote(960);
                juce::MidiMessageSequence copy = clip->getSequence();
                // タイムスタンプ（秒）→ ticks に変換: 120BPM 固定相当（保存内では秒→tick 変換も可だが
                // ここでは秒のままを「擬似的に 1秒=480tick として保存」のシンプル化を行わず、
                // データ可搬性のため独自 XML として時刻+ノート情報を保存）
                for (int i = 0; i < copy.getNumEvents(); ++i)
                {
                    const auto& m = copy.getEventPointer(i)->message;
                    auto* eEl = mEl->createNewChildElement("Ev");
                    eEl->setAttribute("t", m.getTimeStamp());
                    auto data = m.getRawData();
                    juce::MemoryBlock mb(data, (size_t)m.getRawDataSize());
                    eEl->setAttribute("d", mb.toBase64Encoding());
                }
            }
        }

        // プラグインチェーン
        {
            auto& chain = tr->getPluginChain();
            const int nfx = chain.getNumPlugins();
            if (nfx > 0 || ! chain.getMissingPluginSlots().empty())
            {
                auto* pluginsEl = trackEl->createNewChildElement("Plugins");
                appendMissingPlugins(chain, *pluginsEl);
                for (int pi = 0; pi < nfx; ++pi)
                {
                    auto* plugin = chain.getPlugin(pi);
                    if (!plugin) continue;
                    auto desc = plugin->getPluginDescription();
                    auto* pEl = pluginsEl->createNewChildElement("Plugin");
                    pEl->setAttribute("slotIndex", pi);
                    pEl->setAttribute("id",        desc.createIdentifierString());
                    pEl->setAttribute("name",      desc.name);
                    pEl->setAttribute("manufacturer", desc.manufacturerName);
                    pEl->setAttribute("format",    desc.pluginFormatName);
                    pEl->setAttribute("bypassed",  chain.isBypassed(pi) ? 1 : 0);

                    juce::MemoryBlock mb;
                    plugin->getStateInformation(mb);
                    if (mb.getSize() > 0)
                        pEl->setAttribute("state", mb.toBase64Encoding());
                }
            }
        }

        auto* lanesEl = trackEl->createNewChildElement("Lanes");
        for (int li = 0; li < tr->getLaneCount(); ++li)
        {
            auto* lane = tr->getLane(li);
            auto* laneEl = lanesEl->createNewChildElement("Lane");
            laneEl->setAttribute("muted",  lane->muted  ? 1 : 0);
            laneEl->setAttribute("soloed", lane->soloed ? 1 : 0);
            for (auto& clipPtr : lane->clips)
            {
                auto* c = clipPtr.get();
                auto* clipEl = laneEl->createNewChildElement("Clip");
                clipEl->setAttribute("file",          relPath(projectDir, c->getFile()));
                clipEl->setAttribute("startPosition", c->getStartPosition());
                clipEl->setAttribute("duration",      c->getDuration());
                clipEl->setAttribute("fileOffset",    c->getFileOffset());
                clipEl->setAttribute("gain",          c->getGain());
                clipEl->setAttribute("name",          c->getName());
                clipEl->setAttribute("colour",        colorToHex(c->getColour()));
                clipEl->setAttribute("customColour",  c->hasCustomColour() ? 1 : 0);
                clipEl->setAttribute("fadeIn",        c->getFadeInSecs());
                clipEl->setAttribute("fadeOut",       c->getFadeOutSecs());
                clipEl->setAttribute("fadeInCurve",   (int)c->getFadeInCurve());
                clipEl->setAttribute("fadeOutCurve",  (int)c->getFadeOutCurve());
                if (const auto& ar = c->getAra(); ar.isActive())
                {
                    clipEl->setAttribute("araPlugin", ar.pluginId);
                    if (ar.bypass) clipEl->setAttribute("araBypass", 1);
                }
                if (const auto& st = c->getStretch(); st.isActive())
                {
                    auto* stEl = clipEl->createNewChildElement("Stretch");
                    stEl->setAttribute("ratio",     st.ratio);
                    stEl->setAttribute("source",    relPath(projectDir, st.source));
                    stEl->setAttribute("srcStart",  st.srcStart);
                    stEl->setAttribute("semitones", st.semitones);
                }

                if (!c->getGainPoints().empty())
                {
                    auto* gp = clipEl->createNewChildElement("GainPoints");
                    for (auto& p : c->getGainPoints())
                    {
                        auto* pe = gp->createNewChildElement("Point");
                        pe->setAttribute("time", p.time);
                        pe->setAttribute("dB",   p.dB);
                    }
                }
            }
        }
    }

    // ── マスターインサートチェーン ──
    if (s.masterChain != nullptr)
    {
        auto& chain = *s.masterChain;
        const int nfx = chain.getNumPlugins();
        if (nfx > 0 || ! chain.getMissingPluginSlots().empty())
        {
            auto* masterEl = root->createNewChildElement("Master");
            auto* pluginsEl = masterEl->createNewChildElement("Plugins");
            appendMissingPlugins(chain, *pluginsEl);
            for (int pi = 0; pi < nfx; ++pi)
            {
                auto* plugin = chain.getPlugin(pi);
                if (!plugin) continue;
                auto desc = plugin->getPluginDescription();
                auto* pEl = pluginsEl->createNewChildElement("Plugin");
                pEl->setAttribute("slotIndex",    pi);
                pEl->setAttribute("id",           desc.createIdentifierString());
                pEl->setAttribute("name",         desc.name);
                pEl->setAttribute("manufacturer", desc.manufacturerName);
                pEl->setAttribute("format",       desc.pluginFormatName);
                pEl->setAttribute("bypassed",     chain.isBypassed(pi) ? 1 : 0);
                juce::MemoryBlock mb;
                plugin->getStateInformation(mb);
                if (mb.getSize() > 0)
                    pEl->setAttribute("state", mb.toBase64Encoding());
            }
        }
    }

    // アトミック保存: 一時ファイルに書き出してから差し替える。
    // 書き込み中にクラッシュ/電源断/ディスクフルが起きても本体ファイルは破壊されない。
    auto tmpFile = projectFile.getSiblingFile(projectFile.getFileName() + ".tmp");
    tmpFile.deleteFile();
    if (!root->writeTo(tmpFile))
    {
        DBG("ProjectManager::save: writeTo failed (disk full / permission?): "
            << tmpFile.getFullPathName());
        tmpFile.deleteFile();
        return false;
    }

    // 既存プロジェクトファイルがあれば replaceFileIn でアトミック上書き、
    // 初回保存 (まだファイルが無い) なら単純に moveFileTo で配置する。
    if (projectFile.existsAsFile())
    {
        if (!tmpFile.replaceFileIn(projectFile))
        {
            tmpFile.deleteFile();
            return false;
        }
    }
    else
    {
        if (!tmpFile.moveFileTo(projectFile))
        {
            tmpFile.deleteFile();
            return false;
        }
    }
    return true;
}

// 旧名 (Trakova) 時代に保存されたプロジェクト (TrakovaProject ルート) も受理する。保存は常に UtawaveProject
static bool isProjectXml(const juce::XmlElement* xml)
{
    return xml != nullptr && (xml->hasTagName("UtawaveProject") || xml->hasTagName("TrakovaProject"));
}

bool ProjectManager::isReadable(const juce::File& projectFile)
{
    return projectFile.existsAsFile() && isProjectXml(juce::XmlDocument::parse(projectFile).get());
}

juce::Array<juce::File> ProjectManager::referencedAudioFiles(const juce::File& projectFile)
{
    juce::Array<juce::File> out;
    auto xml = juce::XmlDocument::parse(projectFile);
    if (! isProjectXml(xml.get())) return out;
    const auto projectDir = projectFile.getParentDirectory();
    std::function<void(const juce::XmlElement&)> walk = [&](const juce::XmlElement& e)
    {
        if (e.hasTagName("Clip") && e.hasAttribute("file"))
            out.addIfNotAlreadyThere(resolveFile(projectDir, e.getStringAttribute("file")));
        if (e.hasTagName("Stretch") && e.hasAttribute("source"))
            out.addIfNotAlreadyThere(resolveFile(projectDir, e.getStringAttribute("source")));
        for (auto* c : e.getChildIterator()) walk(*c);
    };
    walk(*xml);
    return out;
}

bool ProjectManager::load(const juce::File& projectFile, State& s)
{
    if (!s.trackManager || !s.appSettings) return false;
    if (!projectFile.existsAsFile()) return false;

    auto xml = juce::XmlDocument::parse(projectFile);
    if (! isProjectXml(xml.get())) return false;
    auto projectDir = projectFile.getParentDirectory();

    // 既存トラックを全削除
    while (s.trackManager->getTrackCount() > 0)
        s.trackManager->removeTrack(0);

    // Transport
    if (auto* transport = xml->getChildByName("Transport"))
    {
        if (s.bpm) *s.bpm = sanitiseBpm(transport->getDoubleAttribute("bpm", 120.0));
        s.appSettings->initialBpm = sanitiseBpm(transport->getDoubleAttribute("initialBpm", 120.0));
        if (s.playheadSecs) *s.playheadSecs = timeAttr(transport, "playheadSecs", 0.0);
        s.appSettings->bpmChanges.clear();
        if (auto* bpmCh = transport->getChildByName("BpmChanges"))
        {
            for (auto* e : bpmCh->getChildIterator())
            {
                BpmChange bc;
                bc.timeSec = timeAttr(e, "timeSec", 0.0);
                bc.bpm     = sanitiseBpm(e->getDoubleAttribute("bpm", 120.0));
                s.appSettings->bpmChanges.push_back(bc);
            }
            // 小節/拍の計算は時刻順が前提 (手で書き換えたファイルでも崩さない)
            std::stable_sort(s.appSettings->bpmChanges.begin(), s.appSettings->bpmChanges.end(),
                             [](const BpmChange& a, const BpmChange& b) { return a.timeSec < b.timeSec; });
        }
    }

    // View (タイムライン横ズーム)
    if (s.pixelsPerBeat)
    {
        if (auto* view = xml->getChildByName("View"))
            *s.pixelsPerBeat = num(view, "pixelsPerBeat", 80.0, 0.5, 1.0e6);
        else
            *s.pixelsPerBeat = 80.0;  // 古いプロジェクトは既定値で開く
    }

    // Meter
    if (auto* meter = xml->getChildByName("Meter"))
    {
        s.appSettings->meterNumerator   = sanitiseMeter(meter->getIntAttribute("numerator",   4));
        s.appSettings->meterDenominator = sanitiseMeter(meter->getIntAttribute("denominator", 4));
        s.appSettings->meterChanges.clear();
        if (auto* mch = meter->getChildByName("MeterChanges"))
        {
            for (auto* e : mch->getChildIterator())
            {
                MeterChange mc;
                mc.barIndex    = juce::jlimit(0, 100000, e->getIntAttribute("barIndex", 0));   // 小節の計算は 10 万小節で打ち切る
                mc.numerator   = sanitiseMeter(e->getIntAttribute("numerator",   4));
                mc.denominator = sanitiseMeter(e->getIntAttribute("denominator", 4));
                s.appSettings->meterChanges.push_back(mc);
            }
            std::stable_sort(s.appSettings->meterChanges.begin(), s.appSettings->meterChanges.end(),
                             [](const MeterChange& a, const MeterChange& b) { return a.barIndex < b.barIndex; });
        }
    }

    // Loop
    if (auto* loop = xml->getChildByName("Loop"))
    {
        if (s.loopStartSecs) *s.loopStartSecs = timeAttr(loop, "startSecs", 0.0);
        if (s.loopEndSecs)   *s.loopEndSecs   = timeAttr(loop, "endSecs",   0.0);
        if (s.loopActive)    *s.loopActive    = loop->getIntAttribute("active", 0) != 0;
    }
    else   // 記録が無ければ範囲なし (前に開いていたプロジェクトの範囲を残さない)
    {
        if (s.loopStartSecs) *s.loopStartSecs = 0.0;
        if (s.loopEndSecs)   *s.loopEndSecs   = 0.0;
        if (s.loopActive)    *s.loopActive    = false;
    }

    // Markers
    if (s.markers)
    {
        s.markers->clear();
        if (auto* markersEl = xml->getChildByName("Markers"))
        {
            for (auto* e : markersEl->getChildIterator())
            {
                Marker m;
                m.time   = timeAttr(e, "time", 0.0);
                m.name   = e->getStringAttribute("name");
                m.colour = hexToColor(e->getStringAttribute("colour"));
                s.markers->push_back(m);
            }
        }
    }

    // Settings
    if (auto* settings = xml->getChildByName("Settings"))
    {
        // フォールバック値は AppSettings 構造体の初期値と一致させる。
        // (XML に属性が無い古い/未保存プロジェクトを開いた時に
        //  「新規作成 → 設定変更 → 保存 → 開き直し」で挙動が変わるのを防ぐ)
        const AppSettings def {};
        s.appSettings->countInBars              = settings->getIntAttribute("countInBars",       def.countInBars);
        s.appSettings->preRollSecs              = num(settings, "preRollSecs", def.preRollSecs, 0.0, 60.0);
        s.appSettings->retrospectiveEnabled     = settings->getIntAttribute("retrospectiveEnabled", def.retrospectiveEnabled ? 1 : 0) != 0;
        s.appSettings->playheadFollowsSelection = settings->getIntAttribute("playheadFollowsSelection", def.playheadFollowsSelection ? 1 : 0) != 0;
        s.appSettings->autoCrossfade            = settings->getIntAttribute("autoCrossfade",     def.autoCrossfade ? 1 : 0) != 0;
        s.appSettings->zeroCrossingFade         = settings->getIntAttribute("zeroCrossingFade",  def.zeroCrossingFade ? 1 : 0) != 0;
        s.appSettings->crossfadeDuration        = num(settings, "crossfadeDuration", def.crossfadeDuration, 0.0, 10.0);
        s.appSettings->showClipGain             = settings->getIntAttribute("showClipGain",      def.showClipGain ? 1 : 0) != 0;
        s.appSettings->snapMode                 = enumAttr(settings, "snapMode", def.snapMode, (int) SnapMode::SixteenthT + 1);
        s.appSettings->useMarkerColors          = settings->getIntAttribute("useMarkerColors",   def.useMarkerColors ? 1 : 0) != 0;
        s.appSettings->toolMode                 = enumAttr(settings, "toolMode", def.toolMode, (int) ToolMode::Both + 1);
        s.appSettings->resampleOutputBits       = settings->getIntAttribute("resampleOutputBits", def.resampleOutputBits);
        s.appSettings->projectSampleRate        = num(settings, "projectSampleRate", def.projectSampleRate, 8000.0, 768000.0);
        {
            // 16 / 24 / 32 以外 (壊れた/手で書き換えた .uta) だと録音ファイルを作れず、書き出しの
            // ビット深度の選択も空になるため既定へ戻す
            const int bd = settings->getIntAttribute("projectBitDepth", def.projectBitDepth);
            s.appSettings->projectBitDepth = (bd == 16 || bd == 24 || bd == 32) ? bd : def.projectBitDepth;
        }
        s.appSettings->masterInsertSlotsVisible = settings->getIntAttribute("masterInsertSlotsVisible", def.masterInsertSlotsVisible ? 1 : 0) != 0;
        s.appSettings->masterPanelCollapsed     = settings->getIntAttribute("masterPanelCollapsed", def.masterPanelCollapsed ? 1 : 0) != 0;
        s.appSettings->masterGainDb             = (float) num(settings, "masterGainDb", def.masterGainDb, -60.0, 6.0);
        s.appSettings->rulerTimeRowVisible      = settings->getIntAttribute("rulerTimeRowVisible", def.rulerTimeRowVisible ? 1 : 0) != 0;
        s.appSettings->rulerBarsRowVisible      = settings->getIntAttribute("rulerBarsRowVisible", def.rulerBarsRowVisible ? 1 : 0) != 0;
        s.appSettings->autoSaveIntervalMinutes  = settings->getIntAttribute("autoSaveIntervalMinutes", def.autoSaveIntervalMinutes);
        s.appSettings->maxBackups               = settings->getIntAttribute("maxBackups", def.maxBackups);
        s.appSettings->vuReferenceLevel         = (float) num(settings, "vuReferenceLevel", def.vuReferenceLevel, -60.0, 20.0);
        s.appSettings->loudnessTargetLufs       = (float) num(settings, "loudnessTargetLufs", def.loudnessTargetLufs, -70.0, 0.0);
        s.appSettings->returnToStartOnStop      = settings->getIntAttribute("returnToStartOnStop", def.returnToStartOnStop ? 1 : 0) != 0;
        s.appSettings->autoNormalizeOnImport    = settings->getIntAttribute("autoNormalizeOnImport", def.autoNormalizeOnImport ? 1 : 0) != 0;
        s.appSettings->stripImportedMetadata    = settings->getIntAttribute("stripImportedMetadata", def.stripImportedMetadata ? 1 : 0) != 0;
        s.appSettings->zoomToMousePosition      = settings->getIntAttribute("zoomToMousePosition", def.zoomToMousePosition ? 1 : 0) != 0;
        s.appSettings->exportPeakGuard          = settings->getIntAttribute("exportPeakGuard", def.exportPeakGuard ? 1 : 0) != 0;
    }

    // 歌詞 (子要素のテキスト)。要素が無ければ空にリセットする (前のプロジェクトの持ち越し防止)。
    if (auto* lyricsEl = xml->getChildByName("Lyrics"))
        s.appSettings->lyrics = lyricsEl->getAllSubText().toStdString();
    else
        s.appSettings->lyrics.clear();

    // Tracks
    if (auto* tracks = xml->getChildByName("Tracks"))
    {
        // フォルダ所属は全トラック生成後に index で解決する (親が後方にある場合も安全)
        std::vector<std::pair<Track*, int>> pendingFolderParents;
        for (auto* trackEl : tracks->getChildIterator())
        {
            const bool isClick = trackEl->getIntAttribute("isClickTrack", 0) != 0;
            const bool isStereo = trackEl->getIntAttribute("isStereo", 0) != 0;

            Track* tr = nullptr;
            if (isClick) tr = s.trackManager->addClickTrack();
            else         tr = s.trackManager->addTrack(trackEl->getStringAttribute("name"), isStereo);
            if (!tr) continue;

            tr->setName(trackEl->getStringAttribute("name", "Track"));
            tr->setColour(hexToColor(trackEl->getStringAttribute("colour")));
            tr->setVolume((float) num(trackEl, "volume", 0.0, -144.0, 24.0));
            tr->setPan   ((float) num(trackEl, "pan", 0.0, -1.0, 1.0));
            tr->setReverbSend((float) num(trackEl, "reverbSend", 0.0, 0.0, 1.0));
            tr->setMuted   (trackEl->getIntAttribute("muted",        0) != 0);
            tr->setSoloed  (trackEl->getIntAttribute("soloed",       0) != 0);
            tr->setRecArmed(trackEl->getIntAttribute("recArmed",     0) != 0);
            tr->setInputMonitor(trackEl->getIntAttribute("inputMonitor", 0) != 0);
            tr->setInputChannel(trackEl->getIntAttribute("inputChannel", 0));
            tr->setStereo  (isStereo);
            if (isClick)
            {
                tr->setClickSound(trackEl->getIntAttribute("clickSound", 0));
                tr->setClickAccent(trackEl->getIntAttribute("clickAccent", 1) != 0);
                tr->setClickRate(trackEl->getIntAttribute("clickRate", 0));
            }
            tr->setCustomHeight(trackEl->getIntAttribute("customHeight",     Track::defaultHeight));
            tr->setCustomLaneHeight(trackEl->getIntAttribute("customLaneHeight", Track::laneHeight));
            tr->setLanesCollapsed(trackEl->getIntAttribute("lanesCollapsed", 1) != 0);
            tr->setInsertSlotsVisible(trackEl->getIntAttribute("insertSlotsVisible", 0) != 0);
            tr->setMidiTrack(trackEl->getIntAttribute("isMidiTrack", 0) != 0);
            tr->setFolderTrack(trackEl->getIntAttribute("isFolderTrack", 0) != 0);
            tr->setAraUid(trackEl->getStringAttribute("araUid"));
            if (tr->isFolderTrack())
                tr->setFolderOpen(trackEl->getIntAttribute("folderOpen", 1) != 0);
            tr->setAppCaptureTrack(trackEl->getIntAttribute("isAppTrack", 0) != 0);
            if (tr->isAppCaptureTrack())
                tr->setAppCaptureExe(trackEl->getStringAttribute("appCaptureExe"));
            {
                const int parentIdx = trackEl->getIntAttribute("folderParent", -1);
                if (parentIdx >= 0)
                    pendingFolderParents.emplace_back(tr, parentIdx);
            }
            if (tr->isMidiTrack())
            {
                tr->setSynthWaveform(trackEl->getIntAttribute("synthWaveform", 1));   // 既定: Saw
                tr->setSynthEnabled (trackEl->getIntAttribute("synthEnabled", 1) != 0);
                tr->setOctaveShift       (trackEl->getIntAttribute("octaveShift", 0));
                tr->setSemitoneTranspose (trackEl->getIntAttribute("semitoneTranspose", 0));

                if (auto* midiEl = trackEl->getChildByName("MidiClips"))
                {
                    for (auto* mEl : midiEl->getChildIterator())
                    {
                        if (!mEl->hasTagName("MidiClip")) continue;
                        const double startP = timeAttr(mEl, "startPosition", 0.0);
                        const double dur    = timeAttr(mEl, "duration", 0.0);
                        auto* clip = tr->addMidiClip(startP, dur);
                        if (!clip) continue;
                        clip->setName(mEl->getStringAttribute("name"));
                        clip->setColour(hexToColor(mEl->getStringAttribute("colour")));
                        clip->setChannel(mEl->getIntAttribute("channel", 0));

                        auto& seq = clip->getSequence();
                        for (auto* eEl : mEl->getChildIterator())
                        {
                            if (!eEl->hasTagName("Ev")) continue;
                            // 左端を縮めて隠した音符はクリップの先頭より前 (負の時刻) に残っている
                            const double t = num(eEl, "t", 0.0, -kMaxTimeSecs, kMaxTimeSecs);
                            const auto b64 = eEl->getStringAttribute("d");
                            juce::MemoryBlock mb;
                            if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
                            {
                                juce::MidiMessage msg((const juce::uint8*)mb.getData(),
                                                       (int)mb.getSize(), t);
                                seq.addEvent(msg);
                            }
                            else if (b64.isNotEmpty())
                            {
                                // 破損データの黙殺はデバッグ困難なので痕跡を残す
                                DBG("ProjectManager::load: corrupt MIDI event data skipped (t="
                                    << t << ")");
                            }
                        }
                        seq.updateMatchedPairs();
                    }
                }
            }

            // プラグインチェーンの復元。内蔵エフェクトは自己完結なので PluginManager 不要、
            // VST3 のみ PluginManager (knownList/formatManager) を要する。
            if (auto* pluginsEl = trackEl->getChildByName("Plugins"))
            {
                const bool havePM = (s.pluginManager != nullptr);
                const bool defer  = (s.deferredPlugins != nullptr);
                // KnownPluginList::getTypes() は値で返るため、一度ローカルにコピーしてから検索する。
                // 以前は一時 Array の要素アドレスを保持 → ループ終了で dangling pointer になり VST3 ロード時にクラッシュしていた。
                const juce::Array<juce::PluginDescription> types =
                    (havePM && !defer) ? s.pluginManager->getKnownPluginListRW().getTypes()
                                       : juce::Array<juce::PluginDescription>();
                // slotIndex 属性が無い旧ファイル用フォールバック: 同期経路の「その時点の
                // getNumPlugins()」(= 最大使用スロット+1) を遅延分も含めて追跡・再現する
                // (insertPluginAt はスロット位置指定 = 空スロット埋めなので、遅延で挿入順が
                // 入れ替わっても最終配置は保存時と一致する)
                int simulatedSlots = tr->getPluginChain().getNumPlugins();

                for (auto* pEl : pluginsEl->getChildIterator())
                {
                    if (!pEl->hasTagName("Plugin")) continue;

                    // 内蔵エフェクトは PluginManager に依らず復元する
                    if (restoreBuiltInPlugin(pEl, tr->getPluginChain(), s.missingPlugins, tr->getName()))
                    {
                        simulatedSlots = juce::jmax(simulatedSlots,
                                                    tr->getPluginChain().getNumPlugins());
                        continue;
                    }

                    if (defer)
                    {
                        DeferredPlugin d;
                        d.track     = tr;
                        d.id        = pEl->getStringAttribute("id");
                        d.name      = pEl->getStringAttribute("name");
                        d.stateB64  = pEl->getStringAttribute("state");
                        d.slotIndex = slotAttr(pEl, simulatedSlots);
                        d.bypassed  = pEl->getIntAttribute("bypassed", 0) != 0;
                        d.xml       = std::make_shared<const juce::XmlElement>(*pEl);
                        simulatedSlots = juce::jmax(simulatedSlots, d.slotIndex + 1);
                        s.deferredPlugins->push_back(std::move(d));
                        continue;
                    }

                    auto& trChain = tr->getPluginChain();
                    auto keepTrackMissing = [&]
                    {
                        keepMissingPlugin(trChain, *pEl, slotAttr(pEl, fallbackSlot(trChain)),
                                          s.missingPlugins, tr->getName());
                    };
                    if (!havePM) { keepTrackMissing(); continue; }   // VST3 は PluginManager 必須

                    auto& fmgr      = s.pluginManager->getFormatManager();
                    const auto idStr = pEl->getStringAttribute("id");

                    {
                        juce::PluginDescription matchDesc;
                        bool found = false;
                        for (const auto& d : types)
                            if (d.createIdentifierString() == idStr) { matchDesc = d; found = true; break; }
                        // ID 完全一致が無ければ名前で再検索
                        if (!found)
                        {
                            const auto wantedName = pEl->getStringAttribute("name");
                            for (const auto& d : types)
                                if (d.name == wantedName) { matchDesc = d; found = true; break; }
                        }
                        if (!found)
                        {
                            DBG("Plugin not found: " << idStr);
                            keepTrackMissing();
                            continue;
                        }

                        juce::String err;
                        std::unique_ptr<juce::AudioPluginInstance> instance(
                            fmgr.createPluginInstance(matchDesc,
                                                       s.pluginSampleRate,
                                                       s.pluginBlockSize,
                                                       err));
                        if (!instance) { DBG("Failed to load plugin: " << err); keepTrackMissing(); continue; }

                        // 状態の復元
                        const auto b64 = pEl->getStringAttribute("state");
                        if (b64.isNotEmpty())
                        {
                            juce::MemoryBlock mb;
                            if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
                                instance->setStateInformation(mb.getData(), (int)mb.getSize());
                        }

                        // 保存時のスロット位置に復元（古いファイルで未保存なら末尾）
                        const int slotIdx = slotAttr(pEl, fallbackSlot(trChain));
                        tr->getPluginChain().insertPluginAt(slotIdx, std::move(instance));
                        if (pEl->getIntAttribute("bypassed", 0) != 0)
                            tr->getPluginChain().setBypassed(slotIdx, true);
                    }
                }
            }

            // Lanes / Clips
            int laneIdx = 0;
            if (auto* lanesEl = trackEl->getChildByName("Lanes"))
            {
                for (auto* laneEl : lanesEl->getChildIterator())
                {
                    auto* lane = tr->ensureLane(laneIdx);
                    lane->muted  = laneEl->getIntAttribute("muted",  0) != 0;
                    lane->soloed = laneEl->getIntAttribute("soloed", 0) != 0;
                    for (auto* clipEl : laneEl->getChildIterator())
                    {
                        if (!clipEl->hasTagName("Clip")) continue;
                        const auto relPath = clipEl->getStringAttribute("file");
                        if (relPath.trim().isEmpty()) continue;   // 指す音声が無い (壊れたファイル) クリップは作らない
                        auto file = resolveFile(projectDir, relPath);
                        // 欠損ファイル: クリップは UI 表示用に作成するが、警告対象として記録する
                        // (相対パスは保ったままなので、後でファイルが復活すれば自動的に再生される)
                        if (!file.existsAsFile() && s.missingFiles != nullptr)
                            s.missingFiles->push_back(relPath);
                        double startPos = timeAttr(clipEl, "startPosition", 0.0);
                        double dur      = timeAttr(clipEl, "duration",      0.0);
                        auto* clip = lane->addClip(file, startPos, dur,
                                                    tr->getFormatManager(),
                                                    tr->getThumbnailCache());
                        if (!clip) continue;
                        clip->setFileOffset(timeAttr(clipEl, "fileOffset", 0.0));
                        clip->setGain((float) num(clipEl, "gain", 1.0, 0.0, 64.0));
                        clip->setName(clipEl->getStringAttribute("name", file.getFileNameWithoutExtension()));
                        if (clipEl->getIntAttribute("customColour", 0) != 0)
                            clip->setColour(hexToColor(clipEl->getStringAttribute("colour")));
                        clip->setFadeInSecs (timeAttr(clipEl, "fadeIn",  0.010));
                        clip->setFadeOutSecs(timeAttr(clipEl, "fadeOut", 0.010));
                        clip->setFadeInCurve (enumAttr(clipEl, "fadeInCurve",  FadeCurve::Linear, (int) FadeCurve::SCurve + 1));
                        clip->setFadeOutCurve(enumAttr(clipEl, "fadeOutCurve", FadeCurve::Linear, (int) FadeCurve::SCurve + 1));
                        if (clipEl->hasAttribute("araPlugin"))
                        {
                            ClipAra ar;
                            ar.pluginId = clipEl->getStringAttribute("araPlugin");
                            ar.bypass   = clipEl->getBoolAttribute("araBypass", false);
                            clip->setAra(ar);
                        }
                        if (auto* stEl = clipEl->getChildByName("Stretch"))
                        {
                            ClipStretch st;
                            st.ratio     = num(stEl, "ratio", 1.0, 0.25, 4.0);
                            st.source    = resolveFile(projectDir, stEl->getStringAttribute("source"));
                            st.srcStart  = timeAttr(stEl, "srcStart", 0.0);
                            st.semitones = num(stEl, "semitones", 0.0, -48.0, 48.0);
                            clip->setStretch(st);
                        }
                        if (auto* gp = clipEl->getChildByName("GainPoints"))
                        {
                            auto& pts = clip->getGainPointsRW();
                            pts.clear();
                            for (auto* pe : gp->getChildIterator())
                            {
                                GainPoint p;
                                p.time = timeAttr(pe, "time", 0.0);
                                p.dB   = (float) num(pe, "dB", 0.0, -144.0, 60.0);
                                pts.push_back(p);
                            }
                        }
                    }
                    ++laneIdx;
                }
            }
        }

        // フォルダ所属の解決 (保存時 index → 生成後の Track*)。フォルダでない親や範囲外は無視
        for (auto& [child, parentIdx] : pendingFolderParents)
        {
            if (parentIdx < 0 || parentIdx >= s.trackManager->getTrackCount()) continue;
            auto* parent = s.trackManager->getTrack(parentIdx);
            if (parent != nullptr && parent->isFolderTrack() && parent != child)
                child->setFolderParent(parent);
        }
        s.trackManager->normalizeFolderContiguity();
    }

    // ── マスターインサートチェーンの復元 ──
    // 内蔵エフェクトは自己完結なので PluginManager 不要、VST3 のみ PluginManager を要する。
    if (s.masterChain != nullptr)
    {
        if (auto* masterEl = xml->getChildByName("Master"))
        {
            if (auto* pluginsEl = masterEl->getChildByName("Plugins"))
            {
                const bool havePM = (s.pluginManager != nullptr);
                const bool defer  = (s.deferredPlugins != nullptr);
                const juce::Array<juce::PluginDescription> types =
                    (havePM && !defer) ? s.pluginManager->getKnownPluginListRW().getTypes()
                                       : juce::Array<juce::PluginDescription>();
                // slotIndex 欠落フォールバック (トラック側と同じ作法)
                int simulatedSlots = s.masterChain->getNumPlugins();

                for (auto* pEl : pluginsEl->getChildIterator())
                {
                    if (!pEl->hasTagName("Plugin")) continue;

                    // 内蔵エフェクトは PluginManager に依らず復元する
                    if (restoreBuiltInPlugin(pEl, *s.masterChain, s.missingPlugins, juce::String()))
                    {
                        simulatedSlots = juce::jmax(simulatedSlots,
                                                    s.masterChain->getNumPlugins());
                        continue;
                    }

                    if (defer)
                    {
                        DeferredPlugin d;
                        d.track     = nullptr;   // マスターチェーン
                        d.id        = pEl->getStringAttribute("id");
                        d.name      = pEl->getStringAttribute("name");
                        d.stateB64  = pEl->getStringAttribute("state");
                        d.slotIndex = slotAttr(pEl, simulatedSlots);
                        d.bypassed  = pEl->getIntAttribute("bypassed", 0) != 0;
                        d.xml       = std::make_shared<const juce::XmlElement>(*pEl);
                        simulatedSlots = juce::jmax(simulatedSlots, d.slotIndex + 1);
                        s.deferredPlugins->push_back(std::move(d));
                        continue;
                    }

                    auto keepMasterMissing = [&]
                    {
                        keepMissingPlugin(*s.masterChain, *pEl, slotAttr(pEl, fallbackSlot(*s.masterChain)),
                                          s.missingPlugins, juce::String());
                    };
                    if (!havePM) { keepMasterMissing(); continue; }   // VST3 は PluginManager 必須

                    auto& fmgr      = s.pluginManager->getFormatManager();
                    const auto idStr = pEl->getStringAttribute("id");

                    juce::PluginDescription matchDesc;
                    bool found = false;
                    for (const auto& d : types)
                        if (d.createIdentifierString() == idStr) { matchDesc = d; found = true; break; }
                    if (!found)
                    {
                        const auto wantedName = pEl->getStringAttribute("name");
                        for (const auto& d : types)
                            if (d.name == wantedName) { matchDesc = d; found = true; break; }
                    }
                    if (!found)
                    {
                        DBG("Master plugin not found: " << idStr);
                        keepMasterMissing();
                        continue;
                    }

                    juce::String err;
                    std::unique_ptr<juce::AudioPluginInstance> instance(
                        fmgr.createPluginInstance(matchDesc, s.pluginSampleRate,
                                                   s.pluginBlockSize, err));
                    if (!instance) { DBG("Failed to load master plugin: " << err); keepMasterMissing(); continue; }

                    const auto b64 = pEl->getStringAttribute("state");
                    if (b64.isNotEmpty())
                    {
                        juce::MemoryBlock mb;
                        if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
                            instance->setStateInformation(mb.getData(), (int)mb.getSize());
                    }

                    const int slotIdx = slotAttr(pEl, fallbackSlot(*s.masterChain));
                    s.masterChain->insertPluginAt(slotIdx, std::move(instance));
                    if (pEl->getIntAttribute("bypassed", 0) != 0)
                        s.masterChain->setBypassed(slotIdx, true);
                }
            }
        }
    }

    return true;
}

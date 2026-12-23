// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2025-2026 Utawave

// 左のトラック欄: 組み立て・選択・配置・メーター

#include "TrackHeaderPanel.h"
#include "ActionMenu.h"
#include "TrackSelection.h"
#include "../Localisation.h"
#include "../AppColours.h"

TrackHeaderPanel::TrackHeaderPanel(TrackManager& tm) : trackManager(tm)
{
    setOpaque(true);   // 全面を塗るので、下を合成しなくてよい

    const auto style = [this](juce::TextButton& b, const juce::String& text)
    {
        b.setButtonText(text);
        b.setColour(juce::TextButton::buttonColourId,  AppColours::buttonBg);
        b.setColour(juce::TextButton::textColourOffId, AppColours::accent);
        b.setWantsKeyboardFocus(false);
        b.onClick = [this] { showAddTrackMenu(); };
        b.addMouseListener(this, false);   // 右クリックでも同じメニュー
    };
    style(addTrackBtn,  "+ Add Track");
    style(addTrackPlus, "+");
    insToggleBtn.onClick = [this] { setAllInsertSlots(trackManager.getTrackCount() > 0 ? countOpenInserts() == 0 : !insertsOpen); };

    addAndMakeVisible(addTrackBtn);
    rulerHeader.addAndMakeVisible(addTrackPlus);
    rulerHeader.addAndMakeVisible(insToggleBtn);
    rulerHeader.addMouseListener(this, false);
    addAndMakeVisible(rulerHeader);
}

TrackHeaderPanel::~TrackHeaderPanel() = default;

// ── トラックの画面を作る / 反映する ─────────────────────────────────

std::vector<Track*> TrackHeaderPanel::currentTracks() const
{
    std::vector<Track*> tracks;
    for (int i = 0; i < trackManager.getTrackCount(); ++i) tracks.push_back(trackManager.getTrack(i));
    return tracks;
}

void TrackHeaderPanel::refresh()
{
    const auto tracks = currentTracks();
    if (tracks == shownTracks && headerViews.size() == tracks.size())
    {
        for (auto& v : headerViews) v->refresh();
        resized();
        return;
    }

    keepSelection(tracks);
    shownTracks = tracks;
    headerViews.clear();
    for (int i = 0; i < (int) tracks.size(); ++i)
    {
        headerViews.push_back(makeView(*tracks[(size_t) i], i));
        addAndMakeVisible(*headerViews.back());
    }
    showSelection();

    if (openInsertsNext && !tracks.empty())
        setAllInsertSlots(insertsOpen);
    resized();
}

void TrackHeaderPanel::keepSelection(const std::vector<Track*>& tracks)
{
    const auto newIndex = [&](int old)
    {
        if (old < 0 || old >= (int) shownTracks.size()) return -1;
        const auto it = std::find(tracks.begin(), tracks.end(), shownTracks[(size_t) old]);
        return it == tracks.end() ? -1 : (int) (it - tracks.begin());
    };
    std::set<int> kept;
    for (int i : selectedIndices)
        if (const int now = newIndex(i); now >= 0) kept.insert(now);
    selectedIndices = std::move(kept);
    selectionAnchor = newIndex(selectionAnchor);
}

std::unique_ptr<TrackHeaderView> TrackHeaderPanel::makeView(Track& track, int index)
{
    auto view = std::make_unique<TrackHeaderView>(track);
    auto& v = *view;
    auto* t = &track;
    v.setTrackIndex(index);
    v.onChanged             = [this] { if (onTrackChanged) onTrackChanged(); };
    v.onInputMonitorChanged = [this](bool) { if (onTrackChanged) onTrackChanged(); };
    v.onEditUndoable        = [this, t](std::function<void()> change)
    {
        if (onTrackEditUndoable) onTrackEditUndoable(t, std::move(change));
        else                     change();
    };
    v.onResizeTo = [this, index](int height)
    {
        for (int i : scopeOf(index))
            if (auto* one = trackManager.getTrack(i)) one->setCustomHeight(height);
    };
    v.onSoloBatch = [this, index](bool on) { if (onTrackSoloBatch) onTrackSoloBatch(index, on); };
    v.onMuteBatch = [this, index](bool on) { if (onTrackMuteBatch) onTrackMuteBatch(index, on); };

    v.getDeleteCount     = [this, index] { return (int) scopeOf(index).size(); };
    v.onDeleteRequest    = [this, index] { if (onTracksDeleteRequest) onTracksDeleteRequest(scopeOf(index)); };
    v.onMoveToFolder     = [this, index](int folder) { if (onTracksMoveToFolder) onTracksMoveToFolder(scopeOf(index), folder); };
    v.onDuplicateRequest = [this, index](bool withTakes)
    {
        auto changed = onTrackChanged;   // 複製するとこの画面は作り直されるので、先に写しておく
        if (onTrackDuplicateRequest) onTrackDuplicateRequest(index, withTakes);
        if (changed) changed();
    };
    v.getFolderParentIdx = [this, t] { return trackManager.indexOf(t->getFolderParent()); };
    v.getFolderTargets   = [this]
    {
        std::vector<std::pair<juce::String, int>> folders;
        for (int i = 0; i < trackManager.getTrackCount(); ++i)
            if (auto* f = trackManager.getTrack(i); f->isFolderTrack()) folders.emplace_back(f->getName(), i);
        return folders;
    };
    v.getFolderExtrasVisible = [this] { return !folderExtrasEnabled || folderExtrasEnabled(); };

    v.onLanePromoteRequest  = [this, index](int lane) { if (onLanePromoteRequest) onLanePromoteRequest(index, lane); };
    v.getLanePromoteEnabled = [this, index](int lane) { return onCanPromoteLane && onCanPromoteLane(index, lane); };

    v.onPluginAddRequest    = [this, index](int slot) { if (onPluginAddRequest)    onPluginAddRequest(index, slot); };
    v.onPluginEditRequest   = [this, index](int slot) { if (onPluginEditRequest)   onPluginEditRequest(index, slot); };
    v.onPluginRemoveRequest = [this, index](int slot) { if (onPluginRemoveRequest) onPluginRemoveRequest(index, slot); };
    v.onPluginBypassRequest = [this, index](int slot) { if (onPluginBypassRequest) onPluginBypassRequest(index, slot); };
    v.onPluginSwapRequest   = [this, index](int a, int b) { if (onPluginSwapRequest) onPluginSwapRequest(index, a, b); };
    v.onPluginDropFromOtherTrack = [this, index](int fromTrack, int from, int to, bool copy)
    {
        if (onPluginDropAcrossTracks) onPluginDropAcrossTracks(fromTrack, from, index, to, copy);
    };

    v.getNumInputChannels = onGetNumInputChannels;
    v.setVuReferenceLevel(vuReferenceLevel);
    v.setLoudnessTargetLufs(loudnessTargetLufs);
    v.setMidiRecAvailable(midiInputAvailable);
    v.refresh();
    v.addMouseListener(this, true);   // 選択と並べ替えは、中のボタンの上でも受け取る
    return view;
}

void TrackHeaderPanel::refreshRecArmedTracks()
{
    if (currentTracks() != shownTracks) { refresh(); return; }
    for (size_t i = 0; i < shownTracks.size(); ++i)
        if (shownTracks[i]->isRecArmed()) headerViews[i]->refresh();
    resized();   // テイクが増えて高さが変わる
}

void TrackHeaderPanel::repaintHeaders()
{
    for (auto& v : headerViews) v->repaint();
}

void TrackHeaderPanel::setVuReferenceLevel(float dB)
{
    vuReferenceLevel = dB;
    for (auto& v : headerViews) v->setVuReferenceLevel(dB);
}

void TrackHeaderPanel::setLoudnessTargetLufs(float lufs)
{
    loudnessTargetLufs = lufs;
    for (auto& v : headerViews) v->setLoudnessTargetLufs(lufs);
}

void TrackHeaderPanel::setMidiInputAvailable(bool available)
{
    midiInputAvailable = available;
    for (auto& v : headerViews) v->setMidiRecAvailable(available);
}

// ── メーター ────────────────────────────────────────────────────────

void TrackHeaderPanel::updateInputLevels(std::function<float(int)> peakOf, std::function<float(int)> vuOf)
{
    for (int i = 0; i < (int) headerViews.size(); ++i)
        sendLevels(*headerViews[(size_t) i], i, peakOf, vuOf);
}

// R か I が点いているトラックは入力を、それ以外は再生している音を出す
void TrackHeaderPanel::sendLevels(TrackHeaderView& view, int index, const std::function<float(int)>& peakOf, const std::function<float(int)>& vuOf)
{
    const auto* t = trackManager.getTrack(index);
    if (t == nullptr || t->isClickTrack()) return;
    const auto silent = [&view] { view.updateInputLevels(-96.0f, -96.0f, -96.0f, -96.0f); };

    const bool showsInput = !t->isMidiTrack() && (t->isRecArmed() || t->isInputMonitor());
    if (!showsInput)
    {
        if (t->isMuted()) return silent();
        const auto level = [index](const std::function<float(int)>& f) { return f ? f(index) : -96.0f; };
        view.updateInputLevels(level(onGetTrackOutPeakL), level(onGetTrackOutPeakR), level(onGetTrackOutVUL), level(onGetTrackOutVUR));
        return;
    }
    const int left = t->getInputChannel(), right = left + (t->isStereo() ? 1 : 0);
    if (left < 0 || right >= (onGetNumInputChannels ? onGetNumInputChannels() : 0)) return silent();
    view.updateInputLevels(peakOf(left), peakOf(right), vuOf(left), vuOf(right));
}

// ── トラックの追加と INS の表示 ─────────────────────────────────────

void TrackHeaderPanel::showAddTrackMenu()
{
    ActionMenu m;
    m.add(tr(u8"モノラルトラックを追加"),   [this] { callCopied(onAddTrackWithMode, false, false); });
    m.add(tr(u8"ステレオトラックを追加"),   [this] { callCopied(onAddTrackWithMode, true, false); });
    m.add(tr(u8"MIDI トラックを追加"),      [this] { callCopied(onAddMidiTrack); });
    if (folderTracksEnabled && folderTracksEnabled())
        m.add(tr(u8"フォルダトラックを追加"), [this] { callCopied(onAddFolderTrack); });
    if (appTracksEnabled && appTracksEnabled())
        m.add(tr(u8"アプリケーショントラックを追加"), [this] { callCopied(onAddAppTrack); });
    m.separator();
    m.add(tr(u8"クリックトラックを追加"),   [this] { callCopied(onAddClickTrack); }, !trackManager.hasClickTrack());
    m.show(*this, {});
}

void TrackHeaderPanel::showInsertMenu(juce::Point<int> screen)
{
    const int tracks = trackManager.getTrackCount(), open = countOpenInserts();
    ActionMenu m;
    m.add(tr(u8"INS スロットを表示"),   [this] { setAllInsertSlots(true); },  tracks > 0, tracks > 0 && open == tracks);
    m.add(tr(u8"INS スロットを非表示"), [this] { setAllInsertSlots(false); }, tracks > 0, open == 0);
    m.showAt(*this, screen);
}

int TrackHeaderPanel::countOpenInserts() const
{
    const auto tracks = currentTracks();
    return (int) std::count_if(tracks.begin(), tracks.end(), [](auto* t) { return t->isInsertSlotsVisible(); });
}

void TrackHeaderPanel::setAllInsertSlots(bool show)
{
    insertsOpen     = show;
    openInsertsNext = trackManager.getTrackCount() == 0;
    for (auto* t : currentTracks()) t->setInsertSlotsVisible(show);
    if (!openInsertsNext && onTrackChanged) onTrackChanged();   // 欄の幅が変わる
    resized();
    repaint();
}

void TrackHeaderPanel::updateInsToggleState()
{
    if (trackManager.getTrackCount() > 0) insertsOpen = countOpenInserts() > 0;
    insToggleBtn.setActive(insertsOpen);
    insToggleBtn.setTooltip(insertsOpen ? tr(u8"INS スロットを非表示") : tr(u8"INS スロットを表示"));
}

// ── マウス ──────────────────────────────────────────────────────────

int TrackHeaderPanel::trackUnder(const juce::MouseEvent& e) const
{
    for (int i = 0; i < (int) headerViews.size(); ++i)
        if (auto* v = headerViews[(size_t) i].get(); e.eventComponent == v || v->isParentOf(e.eventComponent)) return i;
    return -1;
}

void TrackHeaderPanel::mouseDown(const juce::MouseEvent& e)
{
    pressedTrack = collapseTo = dropGap = dropFolder = -1;
    reordering = false;
    if (e.mods.isRightButtonDown())
    {
        const bool onRuler = e.eventComponent == &rulerHeader || (e.eventComponent == this && e.y < rulerH);
        if (e.eventComponent == &addTrackBtn || e.eventComponent == &addTrackPlus) showAddTrackMenu();
        else if (onRuler)                                                          showInsertMenu(e.getScreenPosition());
        return;
    }

    const int index = trackUnder(e);
    if (index < 0 || !e.mods.isLeftButtonDown()) return;
    const auto& view = *headerViews[(size_t) index];
    // Shift+Option で S / M を押した時は、選択中のトラックをまとめて切り替えるので、選択を変えない
    if (e.mods.isShiftDown() && e.mods.isAltDown() && view.isSoloOrMuteButton(e.eventComponent)) return;
    clickTrack(index, e.mods);

    const bool onControl = dynamic_cast<juce::Button*>  (e.eventComponent) != nullptr
                        || dynamic_cast<juce::Slider*>  (e.eventComponent) != nullptr
                        || dynamic_cast<juce::ComboBox*>(e.eventComponent) != nullptr;
    if (onControl || view.isResizing() || e.mods.isCommandDown() || e.mods.isShiftDown()) return;
    pressedTrack = index;
    pressedAt    = e.getEventRelativeTo(this).getPosition();
    if (selectedIndices.size() > 1) collapseTo = index;
}

// トラックの下の空いた所のダブルクリック: 一番下にモノラルのトラックを足す
void TrackHeaderPanel::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (e.eventComponent != this || e.y < rulerH || e.y >= addTrackBtn.getY()) return;
    if (e.y > rulerH - scrollY + trackManager.getTotalHeight() && onAddTrackWithMode)
        onAddTrackWithMode(false, true);
}

// ── 選択 ────────────────────────────────────────────────────────────

void TrackHeaderPanel::clickTrack(int index, juce::ModifierKeys mods)
{
    if (mods.isShiftDown() && selectionAnchor >= 0)   // 起点からここまで
    {
        selectedIndices.clear();
        for (int i = juce::jmin(selectionAnchor, index); i <= juce::jmax(selectionAnchor, index); ++i) selectedIndices.insert(i);
    }
    else if (mods.isCommandDown() && !mods.isShiftDown())   // 足す / 外す
    {
        const bool removed = selectedIndices.erase(index) > 0;
        if (!removed) selectedIndices.insert(index);
        if (!removed)                      selectionAnchor = index;
        else if (selectionAnchor == index) selectionAnchor = -1;
    }
    else
    {
        // 選択中のトラックを押した時は、まとめて動かせるように選択を残す (離した時に 1 つに絞る)
        if (selectedIndices.count(index) == 0 || mods.isShiftDown()) selectedIndices = { index };
        selectionAnchor = index;
    }
    showSelection();
    if (onTrackSelected) onTrackSelected(TrackSelection::primaryAfterClick(selectedIndices, index));
}

void TrackHeaderPanel::setSelectedTrack(int index)
{
    setSelectedTracks({ index });
    selectionAnchor = index;
}

void TrackHeaderPanel::setSelectedTracks(const std::vector<int>& indices)
{
    selectedIndices.clear();
    for (int i : indices)
        if (i >= 0 && i < (int) headerViews.size()) selectedIndices.insert(i);
    selectionAnchor = selectedIndices.empty() ? -1 : *selectedIndices.begin();
    showSelection();
}

void TrackHeaderPanel::showSelection()
{
    for (int i = 0; i < (int) headerViews.size(); ++i)
        headerViews[(size_t) i]->setSelected(selectedIndices.count(i) > 0);
}

std::vector<int> TrackHeaderPanel::scopeOf(int index) const
{
    if (selectedIndices.count(index) == 0) return { index };
    return { selectedIndices.begin(), selectedIndices.end() };
}

// ── 配置と描画 ──────────────────────────────────────────────────────

void TrackHeaderPanel::resized()
{
    rulerHeader.setBounds(0, 0, getWidth(), rulerH);
    rulerHeader.toFront(false);
    // 左にそろえる (INS の枠を開いて幅が広がっても動かないように)
    addTrackPlus.setBounds(10, rulerH - 24, 24, 20);
    insToggleBtn.setBounds(38, rulerH - 24, 32, 20);
    addTrackBtn .setBounds(8, getHeight() - 34, getWidth() - 16, 26);
    updateInsToggleState();

    // 曲を切り替えている間は、画面が古い (もう無い) トラックを指していることがある。直後の refresh() で並べ直す
    if (currentTracks() != shownTracks || headerViews.size() != shownTracks.size()) return;
    int y = rulerH - scrollY;
    for (size_t i = 0; i < headerViews.size(); ++i)
    {
        const int h      = shownTracks[i]->getTotalHeight();   // 閉じたフォルダの中は 0
        const int indent = shownTracks[i]->getFolderParent() != nullptr ? kChildIndent : 0;
        headerViews[i]->setVisible(h > 0);
        headerViews[i]->setBounds(indent, y, getWidth() - 1 - indent, h);
        y += h;
    }
    addTrackBtn.setVisible(y <= addTrackBtn.getY());   // トラックに重なる時は出さない (字下げの隙間から見えるため)
}

void TrackHeaderPanel::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::headerBg);
    g.setColour(AppColours::separator);
    g.drawLine((float) getWidth() - 1.0f, 0.0f, (float) getWidth() - 1.0f, (float) getHeight(), 1.0f);
    if (trackManager.getTrackCount() > 0) return;

    g.setColour(AppColours::textDim);
    g.setFont(juce::FontOptions(12.0f));
    g.drawText("No tracks yet.", 0, rulerH + 28, getWidth(), 20, juce::Justification::centred);
}

void TrackHeaderPanel::RulerHeader::paint(juce::Graphics& g)
{
    g.fillAll(AppColours::panelBg);
    g.setColour(AppColours::separator);
    g.drawLine(0.0f, (float) getHeight() - 1.0f, (float) getWidth(), (float) getHeight() - 1.0f, 1.0f);
    g.setColour(AppColours::textDim);
    g.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
    g.drawText("TRACKS", 10, 0, getWidth() - 44, getHeight(), juce::Justification::centredLeft);
}

void TrackHeaderPanel::InsToggleButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced(1.0f);
    const auto back = active ? AppColours::accent.withAlpha(0.22f) : AppColours::buttonBg;
    g.setColour(down ? back.brighter(0.12f) : highlighted ? back.brighter(0.06f) : back);
    g.fillRoundedRectangle(area, 3.0f);
    g.setColour(active ? AppColours::accent.withAlpha(0.85f) : AppColours::separator);
    g.drawRoundedRectangle(area.reduced(0.5f), 3.0f, 1.0f);
    g.setColour(active ? AppColours::accent : AppColours::textDim);
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    g.drawText("FX", getLocalBounds(), juce::Justification::centred);
}

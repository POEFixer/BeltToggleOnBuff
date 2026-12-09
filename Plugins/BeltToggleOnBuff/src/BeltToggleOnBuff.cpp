// Belt Toggle On Buff — lifecycle, detection and the belt sequence.
// Originally created by 1k4ru5g3 (github.com/1k4ru5g3/BeltToggleOnBuff);
// maintained by POEFixer.
#include "BeltTogglePlugin.h"   // PluginSDK.h
// Texts follow the program language (PluginI18n.h): lang/<code>.json next to the DLL, English
// compiled in through lang_en.generated.h (python tools/plugin_i18n/gen.py Plugins/BeltToggleOnBuff).
#include "lang_en.generated.h"   // once per DLL, after PluginSDK.h

#include "../../../POEFixer/imgui/IconsFontAwesome6.h"
#include "../../../POEFixer/imgui/imgui_internal.h"
#include "../../../POEFixer/plugin_sdk/PluginUi.h"

#include <cmath>
#include <cstdio>
#include <cstring>

// Plugin info: the host checks it before CreatePlugin; the publish tool reads it.
POEFIXER_PLUGIN_INFO(
    "BeltToggleOnBuff",
    "Belt Toggle On Buff",
    "1.0.6",
    "1k4ru5g3, POEFixer",
    "Re-equips your belt automatically (open inventory, two clicks, close) when a Walker monster dies near you or a new stolen-modifier buff appears.")

namespace BeltToggle {
namespace {

using namespace std::chrono_literals;

constexpr auto kSaveDelay = 1000ms;
// A settings file that was locked at load is read again this often, this many times.
constexpr auto kLoadRetryEvery = 2s;
constexpr int kLoadRetries = 15;
constexpr int kHoldMs = 35;                // key / button held between down and up
constexpr int kCheckOpenTimeoutMs = 300;   // waiting for the first belt scan
constexpr int kScanTimeoutMs = 600;        // waiting for a scan after a step
constexpr auto kPendingExpiry = 10s;       // a trigger that cannot run in time is dropped
constexpr auto kMessageTime = 2500ms;      // how long a result stays on screen
constexpr float kVanishSeconds = 0.6f;
constexpr float kForgetSeconds = 8.0f;
constexpr size_t kMaxMarkerMemo = 4096;
constexpr int kCursorInventoryId = 13;

bool ContainsNoCase(const std::string& hay, const char* needle) {
    return ToLowerAscii(hay).find(ToLowerAscii(needle)) != std::string::npos;
}

int Elapsed(std::chrono::steady_clock::time_point since, std::chrono::steady_clock::time_point now) {
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count());
}

// The English text of a key: the log stays English whatever the program language.
const char* English(const char* key) {
    for (const PluginSDK::I18n::Entry& e : kPluginLangEn)
        if (std::strcmp(e.key, key) == 0) return e.text;
    return key;
}

// A Walker's marker as WalkerMarker() writes it for the tracker and the log ("modifier <name>",
// "buff <name>"), shown in the program language.
constexpr const char* kMarkerModifier = "modifier ";
constexpr const char* kMarkerBuff = "buff ";

LocText MarkerText(const std::string& marker) {
    const size_t mod = std::strlen(kMarkerModifier), buff = std::strlen(kMarkerBuff);
    if (marker.compare(0, mod, kMarkerModifier) == 0)
        return LocText{ I18n::Key("walker_marker_modifier"), { { "name", marker.substr(mod) } } };
    if (marker.compare(0, buff, kMarkerBuff) == 0)
        return LocText{ I18n::Key("walker_marker_buff"), { { "name", marker.substr(buff) } } };
    return LocText{ I18n::Key("walker_marker_other"), { { "name", marker } } };
}

// "A Walker died (...)." with the marker in the program language.
LocText WalkerDiedText(const std::string& marker) {
    const size_t mod = std::strlen(kMarkerModifier), buff = std::strlen(kMarkerBuff);
    if (marker.compare(0, mod, kMarkerModifier) == 0)
        return LocText{ I18n::Key("status_walker_died_modifier"), { { "name", marker.substr(mod) } } };
    if (marker.compare(0, buff, kMarkerBuff) == 0)
        return LocText{ I18n::Key("status_walker_died_buff"), { { "name", marker.substr(buff) } } };
    return LocText{ I18n::Key("status_walker_died") };
}

} // namespace

BeltTogglePlugin::~BeltTogglePlugin() {
    m_blocker.Uninstall();
}

void BeltTogglePlugin::SetImGuiContext() const {
    if (ctx()->ImGuiContext) ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
}

float BeltTogglePlugin::Now() const {
    return std::chrono::duration<float>(Clock::now() - m_enabledAt).count();
}

void BeltTogglePlugin::ApplyKeywords() {
    m_keywords.Set(m_settings.keywordA, m_settings.keywordB);
    m_markerMemo.clear();
}

void BeltTogglePlugin::OnEnable(bool /*isGameAttached*/) {
    SetImGuiContext();
    // Word wrapping reads character classes that this DLL's own ImGui copy
    // fills only when it builds a font atlas, which only the host does: without
    // this call every wrapped text breaks inside words.
    ImTextInitClassifiers();
    LoadOrigin origin = LoadOrigin::Defaults;
    Settings loaded = LoadSettingsFrom(DirectoryPath(), origin);
    m_enabledAt = Clock::now();
    m_walkers.Clear();
    m_stolenBuff.Reset();
    m_pending = false;
    m_step = Step::Idle;
    m_lastTrigger = Clock::now() - std::chrono::milliseconds(kMaxCooldownMs);
    m_lastScan = {};
    m_capturing = m_testPending = false;
    m_beltInventoryId = 0;
    m_beltLookupAt = {};
    m_status = LocText{ I18n::Key("status_enabled") };
    m_statusWarning = false;
    m_dirty = false;
    m_loadRetriesLeft = kLoadRetries;
    m_loadRetryAt = Clock::now() + kLoadRetryEvery;
    AdoptLoaded(origin, std::move(loaded));
}

void BeltTogglePlugin::AdoptLoaded(LoadOrigin origin, Settings&& loaded) {
    m_settings = std::move(loaded);
    m_loadOrigin = origin;
    ApplyKeywords();
    m_saveError = nullptr;
    if (origin == LoadOrigin::Unreadable) {
        m_loadBlocked = true;
        m_saveError = I18n::Key("notice_settings_unreadable");
        ctx()->Log.Warn("[BeltToggle] config/settings.json exists but could not be read; it is not overwritten "
                        "and is read again shortly");
        return;
    }
    m_loadBlocked = false;
    if (origin != LoadOrigin::Json) {
        m_dirty = true;
        FlushSettingsIfDue(true);
    }
    if (origin == LoadOrigin::Legacy)
        ctx()->Log.Info("[BeltToggle] Imported settings from config/settings.txt into config/settings.json");
}

void BeltTogglePlugin::RetryBlockedLoad() {
    // An edit in progress decides instead: it replaces the file when saved.
    // Never swap settings under a running sequence.
    if (!m_loadBlocked || m_loadRetriesLeft <= 0 || m_dirty || m_step != Step::Idle) return;
    const Clock::time_point now = Clock::now();
    if (now < m_loadRetryAt) return;
    m_loadRetryAt = now + kLoadRetryEvery;
    --m_loadRetriesLeft;
    LoadOrigin origin = LoadOrigin::Defaults;
    Settings loaded = LoadSettingsFrom(DirectoryPath(), origin);
    if (origin == LoadOrigin::Unreadable) {
        if (m_loadRetriesLeft == 0)
            ctx()->Log.Warn("[BeltToggle] config/settings.json is still unreadable; it is replaced only if a setting "
                            "is changed");
        return;
    }
    AdoptLoaded(origin, std::move(loaded));
    if (origin == LoadOrigin::Json) ctx()->Log.Info("[BeltToggle] config/settings.json read on a later attempt");
}

void BeltTogglePlugin::OnDisable() {
    if (m_step != Step::Idle) Stop(LocText{ I18n::Key("status_plugin_disabled") }, false);
    m_blocker.Uninstall();
    FlushSettingsIfDue(true);
    m_walkers.Clear();
    m_markerMemo.clear();
    m_pending = false;
    m_capturing = m_testPending = false;
}

void BeltTogglePlugin::SaveSettings() {
    // The host's periodic and exit saves never write the in-memory defaults
    // over a settings file that could not be read; a pending edit still flushes.
    if (!m_loadBlocked) m_dirty = true;
    FlushSettingsIfDue(true);
}

void BeltTogglePlugin::MarkDirty() {
    if (!m_dirty) m_dirtySince = Clock::now();
    m_dirty = true;
    if (m_loadBlocked) m_loadRetriesLeft = 0;   // the player's edit wins over a later read
}

void BeltTogglePlugin::FlushSettingsIfDue(bool force) {
    if (!m_dirty) return;
    if (!force && Clock::now() - m_dirtySince < kSaveDelay) return;
    // Only an edit reaches here while blocked: keep the unreadable file aside first.
    if (m_loadBlocked) KeepUnreadableCopy(DirectoryPath());
    if (SaveSettingsTo(DirectoryPath(), m_settings)) {
        m_dirty = false;
        m_saveError = nullptr;
        if (m_loadBlocked) {
            m_loadBlocked = false;
            ctx()->Log.Warn("[BeltToggle] Replaced the unreadable config/settings.json after a settings change");
        }
    } else {
        m_dirtySince = Clock::now();
        m_saveError = I18n::Key("notice_settings_not_written");
    }
}

// ---- gates -----------------------------------------------------------------

bool BeltTogglePlugin::GatesOpen(const char** whyKey) const {
    const char* reason = nullptr;
    if (!ctx()->Game.IsInGame()) reason = I18n::Key("reason_not_in_area");
    else if (!ctx()->Game.IsForeground()) reason = I18n::Key("reason_not_in_front");
    else if (ctx()->Game.IsMenuVisible()) reason = I18n::Key("reason_menu_open");
    if (reason && whyKey) *whyKey = reason;
    return reason == nullptr;
}

// ---- detection -------------------------------------------------------------

void BeltTogglePlugin::ResetArea() {
    // Entity ids are reused by the next area: forget every tracked monster.
    m_walkers.Clear();
    m_markerMemo.clear();
    m_pending = false;
}

std::string BeltTogglePlugin::WalkerMarker(const PluginSDK::Entity& e) {
    auto it = m_markerMemo.find(e.Id);
    if (it != m_markerMemo.end() && it->second.address != e.Address) {
        m_markerMemo.erase(it);
        it = m_markerMemo.end();
    }
    if (it == m_markerMemo.end()) {
        if (m_markerMemo.size() >= kMaxMarkerMemo) m_markerMemo.clear();
        MarkerMemo memo;
        memo.address = e.Address;
        if (m_settings.checkMonsterMods && e.Components.HasOMP()) {
            for (const PluginSDK::MonsterMod& mod : ctx()->Components.EnumerateMonsterMods(e.Components.OMP)) {
                if (m_keywords.Matches(mod.Id) || m_keywords.Matches(mod.Name) || m_keywords.Matches(mod.Metadata)) {
                    memo.walker = true;
                    memo.marker = kMarkerModifier + (mod.Name.empty() ? mod.Id : mod.Name + " (" + mod.Id + ")");
                    break;
                }
            }
        }
        it = m_markerMemo.emplace(e.Id, std::move(memo)).first;
    }
    if (it->second.walker) return it->second.marker;
    // Buffs come and go, so they are read again on each scan (off by default).
    if (m_settings.checkMonsterBuffs && e.Components.HasBuffs()) {
        for (const PluginSDK::Buff& b : ctx()->Components.EnumerateBuffs(e.Components.Buffs))
            if (m_keywords.Matches(b.Name)) return kMarkerBuff + b.Name;
    }
    return {};
}

void BeltTogglePlugin::ScanWalkers(Clock::time_point now) {
    // Monsters only: the other entity types are skipped before their strings are copied.
    const PluginSDK::Snapshot snap = ctx()->Game.GetSnapshot(PluginSDK::EntityType::Monster);
    if (!snap.IsAttached || snap.State != PluginSDK::GameState::InGame) return;
    if (snap.AreaChangeCounter != m_areaCounter) {
        m_areaCounter = snap.AreaChangeCounter;
        ResetArea();
    }
    if (m_settings.blockTownHideout && (snap.IsTown || snap.IsHideout)) {
        m_walkers.Clear();
        return;
    }

    const float t = Now();
    const float maxD2 = m_settings.maxScanDistance * m_settings.maxScanDistance;
    m_walkers.BeginScan();
    for (const PluginSDK::Entity& e : snap.Entities) {
        if (!e.IsValid || e.EntityType != PluginSDK::EntityType::Monster) continue;
        if (e.EntityState == PluginSDK::EntityState::MonsterFriendly) continue;
        const bool alive = !(e.MaxHP > 0 && e.CurrentHP <= 0);
        std::string marker;
        // A tracked Walker is followed wherever it goes; new ones must be close.
        if (!m_walkers.IsTracked(e.Id)) {
            if (!alive) continue;
            if (m_settings.onlyRareOrUnique && e.Rarity < 2) continue;
            if (!e.Components.HasOMP() && !e.Components.HasBuffs()) continue;
            const float dx = e.WorldX - snap.Player.WorldX, dy = e.WorldY - snap.Player.WorldY;
            if (dx * dx + dy * dy > maxD2) continue;
            marker = WalkerMarker(e);
            if (marker.empty()) continue;
            m_lastWalker = MarkerText(marker);
        }
        if (m_walkers.Observe(e.Id, !marker.empty(), marker, alive, t)) {
            const WalkerTracker::Track* tr = m_walkers.Find(e.Id);
            m_pending = true;
            m_pendingSince = now;
            m_status = WalkerDiedText(tr ? tr->marker : std::string());
            m_statusWarning = false;
            ctx()->Log.Info(("[BeltToggle] " + Render(m_status, &English)).c_str());
        }
    }
    uint32_t vanished = 0;
    if (m_walkers.EndScan(t, m_settings.vanishCountsAsKill, kVanishSeconds, kForgetSeconds, vanished)) {
        m_pending = true;
        m_pendingSince = now;
        m_status = LocText{ I18n::Key("status_walker_vanished") };
        m_statusWarning = false;
        ctx()->Log.Info("[BeltToggle] A tracked Walker vanished; counted as killed");
    }
}

void BeltTogglePlugin::ScanStolenBuff(Clock::time_point now) {
    const PluginSDK::Entity player = ctx()->Entities.GetPlayer();
    if (!player.IsValid || !player.Components.HasBuffs()) return;
    std::vector<std::string> names;
    for (const PluginSDK::Buff& b : ctx()->Components.EnumerateBuffs(player.Components.Buffs))
        if (IsNumberedBuffName(b.Name, m_settings.stolenBuffBase)) names.push_back(b.Name);
    std::string fresh;
    // The baseline is updated in town too, so leaving town does not fire.
    const bool appeared = m_stolenBuff.Update(names, &fresh);
    if (appeared && !(m_settings.blockTownHideout && ctx()->Game.IsTownOrHideout())) {
        m_pending = true;
        m_pendingSince = now;
        m_status = LocText{ I18n::Key("status_new_stolen_modifier"), { { "name", fresh } } };
        m_statusWarning = false;
        ctx()->Log.Info(("[BeltToggle] " + Render(m_status, &English)).c_str());
    }
}

void BeltTogglePlugin::RunTriggers(Clock::time_point now) {
    if (!m_settings.autoTrigger) {
        m_pending = false;
        return;
    }
    const bool inGame = ctx()->Game.IsInGame();
    if (!inGame) {
        if (m_wasInGame) ResetArea();
        m_wasInGame = false;
        return;
    }
    m_wasInGame = true;
    if (now - m_lastScan >= std::chrono::milliseconds(m_settings.scanIntervalMs)) {
        m_lastScan = now;
        if (static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::WalkerDeath) ScanWalkers(now);
        else ScanStolenBuff(now);
    }
    if (!m_pending) return;
    if (now - m_pendingSince > kPendingExpiry) {
        m_pending = false;
        m_status = LocText{ I18n::Key("status_trigger_dropped") };
        m_statusWarning = true;
        return;
    }
    if (now - m_lastTrigger < std::chrono::milliseconds(m_settings.cooldownMs)) return;
    if (!GatesOpen(nullptr)) return;  // wait (up to the expiry) for the game to be usable
    m_pending = false;
    TryStart(static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::WalkerDeath
                 ? I18n::Key("start_reason_walker") : I18n::Key("start_reason_stolen"));
}

// ---- belt location ---------------------------------------------------------

int BeltTogglePlugin::BeltInventoryId() {
    if (m_beltInventoryId > 0) return m_beltInventoryId;
    // The equipped belt is inventory 11 ("Belt1"); confirm by name, else search.
    const char* n = ctx()->Inventory.GetName(11);
    if (n && _stricmp(n, "Belt1") == 0) return m_beltInventoryId = 11;
    // The full search copies every inventory: at most once every few seconds.
    const Clock::time_point now = Clock::now();
    if (m_beltLookupAt != Clock::time_point{} && now - m_beltLookupAt < 5s) return 0;
    m_beltLookupAt = now;
    int contains = 0;
    for (const PluginSDK::Inventory& inv : ctx()->Inventory.GetAll()) {
        const char* name = ctx()->Inventory.GetName(inv.InventoryId);
        if (!name) continue;
        if (_stricmp(name, "Belt1") == 0) return m_beltInventoryId = inv.InventoryId;
        if (!contains && ContainsNoCase(name, "belt")) contains = inv.InventoryId;
    }
    return m_beltInventoryId = contains;
}

BeltTogglePlugin::BeltView BeltTogglePlugin::ReadBelt(bool requestScan) {
    BeltView v;
    const int id = BeltInventoryId();
    if (id <= 0) return v;
    if (requestScan) ctx()->Inventory.Scan(id);
    PluginSDK::Inventory inv;
    const PluginSDK::InventorySnapshot snap = ctx()->Inventory.ReadSnapshot(id);
    if (snap.Supported) {
        if (!snap.Ready) return v;
        inv = snap.Value;
        v.stamp = snap.ScanStamp;
    } else {
        inv = ctx()->Inventory.Get(id);
    }
    v.known = true;
    v.equipped = !inv.Items.empty();
    for (const PluginSDK::InventoryItem& item : inv.Items) {
        v.item = item.BaseTypeName;
        if (item.ScreenValid && item.ScreenW > 0.0f && item.ScreenH > 0.0f) {
            v.x = item.ScreenX + item.ScreenW * 0.5f;
            v.y = item.ScreenY + item.ScreenH * 0.5f;
            v.visible = true;
            break;
        }
    }
    // The grid is reported valid only while its panel is visible on screen.
    if (!v.visible && inv.Grid.Valid && inv.Grid.CellSize > 0.0f && inv.TotalBoxesX > 0 && inv.TotalBoxesY > 0) {
        v.x = inv.Grid.GridScreenX + static_cast<float>(inv.TotalBoxesX) * inv.Grid.CellSize * 0.5f;
        v.y = inv.Grid.GridScreenY + static_cast<float>(inv.TotalBoxesY) * inv.Grid.CellSize * 0.5f;
        v.visible = true;
    }
    return v;
}

bool BeltTogglePlugin::ToScreen(float cx, float cy, POINT& out) const {
    POINT p{ static_cast<LONG>(std::lround(cx)), static_cast<LONG>(std::lround(cy)) };
    // Inventory positions are game-window client pixels; input needs screen pixels.
    if (HWND w = ctx()->Game.GetGameWindow()) {
        if (!ClientToScreen(w, &p)) return false;
    }
    out = p;
    return true;
}

std::optional<POINT> BeltTogglePlugin::ManualPointScreen() const {
    if (!m_settings.haveManualPoint) return std::nullopt;
    if (m_settings.manualIsScreen) return POINT{ m_settings.manualX, m_settings.manualY };
    POINT p{};
    if (!ToScreen(static_cast<float>(m_settings.manualX), static_cast<float>(m_settings.manualY), p)) return std::nullopt;
    return p;
}

// ---- the sequence ----------------------------------------------------------

void BeltTogglePlugin::GoTo(Step next, int waitMs) {
    m_step = next;
    m_verifyScanRequested = false;
    m_stepStarted = Clock::now();
    m_stepAt = m_stepStarted + std::chrono::milliseconds(waitMs);
}

bool BeltTogglePlugin::TryStart(const char* reasonKey) {
    if (m_step != Step::Idle) {
        m_status = LocText{ I18n::Key("status_already_running") };
        return false;
    }
    m_statusAt = Clock::now();
    const char* why = nullptr;
    if (!GatesOpen(&why)) {
        m_status = LocText{ I18n::Key("status_not_started"), { { "reason", why, true } } };
        m_statusWarning = true;
        return false;
    }
    // A small snapshot (players only) for the pause and town flags.
    const PluginSDK::Snapshot s = ctx()->Game.GetSnapshot(PluginSDK::EntityType::Player);
    if (s.IsPaused || s.Vitals.IsPaused) {
        m_status = LocText{ I18n::Key("status_not_started_paused") };
        m_statusWarning = true;
        return false;
    }
    if (m_settings.blockTownHideout && (s.IsTown || s.IsHideout)) {
        m_status = LocText{ I18n::Key("status_not_started_town") };
        m_statusWarning = true;
        return false;
    }
    if (!GetCursorPos(&m_originalCursor)) {
        m_status = LocText{ I18n::Key("status_not_started_cursor") };
        m_statusWarning = true;
        return false;
    }
    if (!m_settings.autoBeltDetection) {
        const std::optional<POINT> p = ManualPointScreen();
        if (!p) {
            m_status = LocText{ I18n::Key("status_not_started_no_position") };
            m_statusWarning = true;
            return false;
        }
        m_target = *p;
    }

    m_openedInventory = false;
    m_tookOff = false;
    m_putOnRetries = 0;
    m_lastTrigger = m_sequenceStarted = Clock::now();
    if (m_settings.blockHumanInput) m_blocker.Install();
    Input::ReleaseHeldModifiersAndButtons();
    if (m_settings.autoBeltDetection) {
        const BeltView v = ReadBelt(true);
        m_scanStampBefore = v.stamp;
        GoTo(Step::CheckOpen, 0);
    } else {
        GoTo(Step::OpenDown, 30);
    }
    m_status = LocText{ I18n::Key("status_swapping"), { { "reason", reasonKey, true } } };
    m_statusWarning = false;
    ctx()->Log.Info(("[BeltToggle] Sequence started: " + std::string(English(reasonKey))).c_str());
    return true;
}

void BeltTogglePlugin::Stop(LocText message, bool warning) {
    if (m_step != Step::Idle) {
        // Never leave an injected key or button pressed.
        if (m_step == Step::OpenUp || m_step == Step::CloseUp) Input::KeyUp(m_settings.inventoryKey);
        if (m_step == Step::TakeOffUp || m_step == Step::PutOnUp) Input::LeftUp(m_target.x, m_target.y);
        SetCursorPos(m_originalCursor.x, m_originalCursor.y);
    }
    m_step = Step::Idle;
    m_blocker.Uninstall();
    m_status = std::move(message);
    m_statusWarning = warning;
    m_statusAt = Clock::now();
    m_tookOff = false;
    if (warning) ctx()->Log.Warn(("[BeltToggle] " + Render(m_status, &English)).c_str());
}

void BeltTogglePlugin::Tick(Clock::time_point now) {
    if (m_step == Step::Idle) return;
    const char* beltNote = m_tookOff ? I18n::Key("status_belt_note") : nullptr;
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        Stop(LocText{ I18n::Key("status_cancelled_esc"), {}, beltNote }, m_tookOff);
        return;
    }
    const char* why = nullptr;
    if (!GatesOpen(&why)) {
        Stop(LocText{ I18n::Key("status_stopped"), { { "reason", why, true } }, beltNote }, true);
        return;
    }
    // Generous upper bound for every step, scan wait and retry at the chosen delay.
    const int limitMs = m_settings.delayMs * 10 + kScanTimeoutMs * 8 + 1000;
    if (Elapsed(m_sequenceStarted, now) > limitMs) {
        Stop(LocText{ I18n::Key("status_stopped"), { { "reason", I18n::Key("reason_too_long"), true } }, beltNote },
             true);
        return;
    }
    if (now < m_stepAt) return;

    const int delay = m_settings.delayMs;
    switch (m_step) {
        case Step::CheckOpen: {
            // Is the inventory already open? Then it must not be toggled shut.
            const BeltView v = ReadBelt(false);
            const bool fresh = v.stamp == 0 || v.stamp != m_scanStampBefore;
            if (!fresh && Elapsed(m_stepStarted, now) < kCheckOpenTimeoutMs) return;
            switch (ChooseOpenAction(v.known, v.visible, m_settings.haveManualPoint)) {
                case OpenAction::AlreadyOpen:
                    m_scanStampBefore = 0;  // the view is current: Locate can use it directly
                    GoTo(Step::Locate, 0);
                    break;
                case OpenAction::PressKey:
                    GoTo(Step::OpenDown, 0);
                    break;
                case OpenAction::StopNoAnswer:
                    Stop(LocText{ I18n::Key("status_no_belt_information") }, true);
                    break;
            }
            break;
        }
        case Step::OpenDown:
            Input::KeyDown(m_settings.inventoryKey);
            m_openedInventory = true;
            GoTo(Step::OpenUp, kHoldMs);
            break;
        case Step::OpenUp:
            Input::KeyUp(m_settings.inventoryKey);
            GoTo(Step::WaitOpen, delay);
            break;
        case Step::WaitOpen:
            if (m_settings.autoBeltDetection) {
                const BeltView v = ReadBelt(true);
                m_scanStampBefore = v.stamp;
                GoTo(Step::Locate, 0);
            } else {
                GoTo(Step::Move, 0);
            }
            break;
        case Step::Locate: {
            const BeltView v = ReadBelt(false);
            const bool fresh = m_scanStampBefore == 0 || v.stamp == 0 || v.stamp != m_scanStampBefore;
            if (!fresh && Elapsed(m_stepStarted, now) < kScanTimeoutMs) return;
            const BeltTarget target = ChooseBeltTarget(v.known, v.visible, m_settings.haveManualPoint);
            if (target == BeltTarget::Detected) {
                if (!v.equipped) {
                    Stop(LocText{ I18n::Key("status_no_belt_equipped") }, true);
                    return;
                }
                if (!ToScreen(v.x, v.y, m_target)) {
                    Stop(LocText{ I18n::Key("status_belt_not_converted") }, true);
                    return;
                }
                if (v.item.empty())
                    m_lastBelt = LocText{ I18n::Key("diag_belt_found_at"),
                                          { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) } } };
                else
                    m_lastBelt = LocText{ I18n::Key("diag_belt_found_at_item"),
                                          { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) },
                                            { "item", v.item } } };
            } else if (target == BeltTarget::StopInventoryClosed) {
                // The game answered and shows no belt slot: the inventory is not
                // open. A manual position here would click into the game world.
                Stop(LocText{ m_settings.haveManualPoint ? I18n::Key("status_inventory_not_open_picked")
                                                         : I18n::Key("status_inventory_not_open") },
                     true);
                return;
            } else if (const std::optional<POINT> p = target == BeltTarget::ManualPoint ? ManualPointScreen()
                                                                                         : std::nullopt) {
                // No answer from the game at all: the picked position is the only guide.
                m_target = *p;
                m_lastBelt = LocText{ I18n::Key("diag_belt_manual_at"),
                                      { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) } } };
            } else {
                Stop(LocText{ I18n::Key("status_inventory_not_open") }, true);
                return;
            }
            GoTo(Step::Move, 0);
            break;
        }
        case Step::Move:
            Input::MoveMouse(m_target.x, m_target.y);
            GoTo(Step::TakeOffDown, delay);  // hover first, then click
            break;
        case Step::TakeOffDown:
            Input::LeftDown(m_target.x, m_target.y);
            m_tookOff = true;
            GoTo(Step::TakeOffUp, kHoldMs);
            break;
        case Step::TakeOffUp:
            Input::LeftUp(m_target.x, m_target.y);
            GoTo(Step::WaitBetween, delay);
            break;
        case Step::WaitBetween:
        case Step::PutOnDown:
            Input::LeftDown(m_target.x, m_target.y);
            GoTo(Step::PutOnUp, kHoldMs);
            break;
        case Step::PutOnUp:
            Input::LeftUp(m_target.x, m_target.y);
            if (m_settings.autoBeltDetection) {
                GoTo(Step::Verify, delay);
            } else {
                m_tookOff = false;
                GoTo(m_openedInventory ? Step::CloseDown : Step::WaitClose, m_openedInventory ? delay : 0);
            }
            break;
        case Step::Verify: {
            // Ask for a scan only now, after the delay, so it shows the slot as
            // the game has it after the click (not the moment of the click).
            if (!m_verifyScanRequested) {
                ctx()->Inventory.Scan(kCursorInventoryId);
                m_scanStampBefore = ReadBelt(true).stamp;
                m_verifyScanRequested = true;
                m_stepStarted = now;
                return;
            }
            const BeltView v = ReadBelt(false);
            const bool fresh = v.stamp == 0 || v.stamp != m_scanStampBefore;
            if (!fresh && Elapsed(m_stepStarted, now) < kScanTimeoutMs) return;
            if (v.known && v.visible && !v.equipped) {
                // The belt is not back in its slot. Click again only while it is
                // on the cursor; otherwise wait for one more scan (server lag).
                const PluginSDK::InventorySnapshot cur = ctx()->Inventory.ReadSnapshot(kCursorInventoryId);
                const bool onCursor = cur.Supported && cur.Ready && !cur.Value.Items.empty();
                if (onCursor && m_putOnRetries < 2) {
                    ++m_putOnRetries;
                    GoTo(Step::PutOnDown, 0);
                    return;
                }
                if (m_putOnRetries < 3) {
                    ++m_putOnRetries;
                    GoTo(Step::Verify, std::max(delay, 200));  // look once more after a pause
                    return;
                }
                // Leave the inventory open so the player sees where the belt is.
                m_step = Step::WaitClose;  // so Stop() does not press anything
                Stop(LocText{ I18n::Key("status_belt_not_back") }, true);
                return;
            }
            m_tookOff = false;
            // Close only what this sequence opened, and only if it is still open
            // (pressing the key on a closed inventory would open it again).
            GoTo((m_openedInventory && (!v.known || v.visible)) ? Step::CloseDown : Step::WaitClose, 0);
            break;
        }
        case Step::CloseDown:
            Input::KeyDown(m_settings.inventoryKey);
            GoTo(Step::CloseUp, kHoldMs);
            break;
        case Step::CloseUp:
            Input::KeyUp(m_settings.inventoryKey);
            GoTo(Step::WaitClose, delay);
            break;
        case Step::WaitClose:
            Stop(LocText{ I18n::Key("status_belt_toggled") }, false);  // also puts the cursor back
            ctx()->Log.Info("[BeltToggle] Belt toggled");
            break;
        case Step::Idle:
            break;
    }
}

// ---- manual test, countdowns ----------------------------------------------

void BeltTogglePlugin::HandleTestHotkey(Clock::time_point /*now*/) {
    if (!m_settings.testHotkeyEnabled) {
        m_testKeyWasDown = false;
        return;
    }
    const bool down = (GetAsyncKeyState(m_settings.testHotkey) & 0x8000) != 0;
    if (down && !m_testKeyWasDown && m_step == Step::Idle && ctx()->Game.IsInGame() &&
        ctx()->Game.IsForeground() && !ctx()->Game.IsMenuVisible())
        TryStart(I18n::Key("start_reason_test_key"));
    m_testKeyWasDown = down;
}

void BeltTogglePlugin::HandleCountdowns(Clock::time_point now) {
    if (m_capturing && now >= m_captureAt) {
        m_capturing = false;
        POINT p{};
        if (GetCursorPos(&p)) {
            POINT c = p;
            HWND w = ctx()->Game.GetGameWindow();
            if (w && ScreenToClient(w, &c)) {
                m_settings.manualX = c.x;
                m_settings.manualY = c.y;
                m_settings.manualIsScreen = false;
            } else {
                m_settings.manualX = p.x;
                m_settings.manualY = p.y;
                m_settings.manualIsScreen = true;
            }
            m_settings.haveManualPoint = true;
            MarkDirty();
            m_status = LocText{ I18n::Key("status_position_saved"),
                                { { "x", Num("%d", m_settings.manualX) }, { "y", Num("%d", m_settings.manualY) } } };
            m_statusWarning = false;
            m_statusAt = now;
        }
    }
    if (m_testPending && now >= m_testAt) {
        m_testPending = false;
        TryStart(I18n::Key("start_reason_test"));
    }
}

void BeltTogglePlugin::DumpPlayerBuffs() {
    const PluginSDK::Entity player = ctx()->Entities.GetPlayer();
    if (!ctx()->Game.IsInGame() || !player.Components.HasBuffs()) {
        m_status = LocText{ I18n::Key("status_buffs_not_written") };
        m_statusWarning = true;
        return;
    }
    const std::vector<PluginSDK::Buff> buffs = ctx()->Components.EnumerateBuffs(player.Components.Buffs);
    char line[512];
    std::snprintf(line, sizeof(line), "[BeltToggle] Player buffs (%zu):", buffs.size());
    ctx()->Log.Info(line);
    for (const PluginSDK::Buff& b : buffs) {
        std::snprintf(line, sizeof(line), "[BeltToggle]   %s  charges=%d  left=%.1f/%.1f  source=%u%s", b.Name.c_str(),
                      static_cast<int>(b.Charges), b.TimeLeft, b.TotalTime, b.SourceEntityId,
                      IsNumberedBuffName(b.Name, m_settings.stolenBuffBase) ? "  <- stolen modifier" : "");
        ctx()->Log.Info(line);
    }
    m_status = LocText{ I18n::Key("status_buffs_written") };
    m_statusWarning = false;
}

// ---- overlay -----------------------------------------------------------------

void BeltTogglePlugin::DrawOnScreenMessage(Clock::time_point now) {
    if (!m_settings.showOnScreen) return;
    std::string text;
    bool warning = false;
    if (m_capturing) {
        const int left = std::max(1, static_cast<int>(std::ceil(std::chrono::duration<float>(m_captureAt - now).count())));
        text = I18n::TrF("overlay_pick_countdown", { { "seconds", Num("%d", left) } });
    } else if (m_testPending) {
        const int left = std::max(1, static_cast<int>(std::ceil(std::chrono::duration<float>(m_testAt - now).count())));
        text = I18n::TrF("overlay_test_countdown", { { "seconds", Num("%d", left) } });
    } else if (m_step != Step::Idle) {
        text = I18n::Tr("overlay_swapping");
    } else if (now - m_statusAt < kMessageTime && m_statusAt.time_since_epoch().count() != 0) {
        text = Render(m_status);
        warning = m_statusWarning;
    } else {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(std::floor(io.DisplaySize.x * 0.5f), std::floor(ImGui::GetFontSize() * 6.0f)),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.88f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, std::max(ImGui::GetStyle().WindowRounding, 6.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##BeltToggleMessage", nullptr, flags)) {
        const PluginUi::Palette pal = PluginUi::Colors();
        ImGui::PushStyleColor(ImGuiCol_Text, warning ? pal.Warning : pal.Accent);
        ImGui::TextUnformatted(warning ? ICON_FA_TRIANGLE_EXCLAMATION "  Belt Toggle" : ICON_FA_BOLT "  Belt Toggle");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void BeltTogglePlugin::DrawUI() {
    if (!ctx()->ImGuiContext) return;
    SetImGuiContext();
    FlushSettingsIfDue(false);
    RetryBlockedLoad();
    const Clock::time_point now = Clock::now();
    HandleCountdowns(now);
    Tick(now);
    if (m_step == Step::Idle) {
        HandleTestHotkey(now);
        if (m_step == Step::Idle) RunTriggers(now);
    }
    DrawOnScreenMessage(now);
}

} // namespace BeltToggle

extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() {
    return new BeltToggle::BeltTogglePlugin();
}

extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* plugin) {
    delete plugin;
}

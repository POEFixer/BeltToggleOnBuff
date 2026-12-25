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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// Plugin info: the host checks it before CreatePlugin; the publish tool reads it.
POEFIXER_PLUGIN_INFO(
    "BeltToggleOnBuff",
    "Belt Toggle On Buff",
    "1.0.8",
    "1k4ru5g3, POEFixer",
    "Re-equips your belt automatically (open inventory, two clicks, close) when a Walker monster dies near you or a new stolen-modifier buff appears.")

namespace BeltToggle {
namespace {

using namespace std::chrono_literals;

constexpr auto kSaveDelay = 1000ms;
constexpr auto kSaveRetry = 10s;   // after a write that failed
// A settings file that was locked at load is read again this often, this many times.
constexpr auto kLoadRetryEvery = 2s;
constexpr int kLoadRetries = 15;
constexpr int kHoldMs = 35;                // key / button held between down and up
constexpr int kCheckOpenTimeoutMs = 300;   // waiting for the first belt scan
constexpr int kScanTimeoutMs = 600;        // waiting for a scan after a step, or for the panel to open
constexpr int kLookAgainMs = 200;          // between two looks at the slot (more with a longer step delay)
constexpr auto kPendingExpiry = 10s;       // a trigger that cannot run in time is dropped
constexpr auto kMessageTime = 2500ms;      // how long a result stays on screen
constexpr float kVanishSeconds = 0.6f;
constexpr float kForgetSeconds = 8.0f;
constexpr size_t kMaxMarkerMemo = 4096;
constexpr int kCursorInventoryId = 13;

bool ContainsNoCase(const std::string& hay, const char* needle) {
    return ToLowerAscii(hay).find(ToLowerAscii(needle)) != std::string::npos;
}

int64_t Elapsed(std::chrono::steady_clock::time_point since, std::chrono::steady_clock::time_point now) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
}

// The rules of SequenceRules.h take plain milliseconds.
int64_t ToMs(std::chrono::steady_clock::time_point t) { return Elapsed({}, t); }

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
    m_guard.Shutdown();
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

// A running sequence is driven by the host's frame event, not by DrawUI: the host pauses
// DrawUI of a plugin whose drawing is slow, and a swap must not stop half way. Subscribed
// only from a sequence's start to the first idle DrawUI after it, so it costs nothing in
// between (never dropped from inside the callback itself).
void BeltTogglePlugin::SubscribeFrames() {
    if (m_frameToken.Valid()) return;
    auto& events = const_cast<PluginSDK::EventsService&>(ctx()->Events);
    m_frameToken = events.OnFrame([this] {
        try {
            Tick(Clock::now());
        } catch (...) {   // out of memory: end the sequence with nothing held or blocked
            m_guard.ReleaseHeld();
            m_guard.Finish();
            m_step = Step::Idle;
        }
    });
}

void BeltTogglePlugin::UnsubscribeFrames() {
    if (!m_frameToken.Valid()) return;
    const_cast<PluginSDK::EventsService&>(ctx()->Events).Unsubscribe(m_frameToken);
    m_frameToken = {};
}

void BeltTogglePlugin::AdoptLoaded(LoadOrigin origin, Settings&& loaded) {
    m_settings = std::move(loaded);
    m_loadOrigin = origin;
    ApplyKeywords();
    m_saveError = nullptr;
    m_saveFailureLogged = false;
    m_onDisk = origin == LoadOrigin::Json ? SerializeJsonSettings(m_settings) : std::string();
    if (origin == LoadOrigin::Corrupt) {
        m_loadBlocked = true;
        m_loadRetriesLeft = 0;
        m_saveError = I18n::Key("notice_settings_damaged");
        ctx()->Log.Warn("[BeltToggle] config/settings.json is damaged; the defaults are in use and it is replaced only "
                        "if a setting is changed");
        return;
    }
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
    if (!m_dirty) RetireLegacyFile(DirectoryPath());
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
    UnsubscribeFrames();
    if (m_step != Step::Idle) Stop(LocText{ I18n::Key("status_plugin_disabled") }, false);
    m_guard.Shutdown();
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
    if (!m_dirty) m_saveDue = Clock::now() + kSaveDelay;
    m_dirty = true;
    if (m_loadBlocked) m_loadRetriesLeft = 0;   // the player's edit wins over a later read
}

void BeltTogglePlugin::FlushSettingsIfDue(bool force) {
    if (!m_dirty) return;
    if (!force && Clock::now() < m_saveDue) return;
    // Only an edit reaches here while blocked: keep the file it replaces aside first.
    if (m_loadBlocked) KeepReplacedCopy(DirectoryPath(), m_loadOrigin);
    if (SaveSettingsTo(DirectoryPath(), m_settings, m_onDisk)) {
        m_dirty = false;
        m_saveError = nullptr;
        m_saveFailureLogged = false;
        if (m_loadBlocked) {
            m_loadBlocked = false;
            ctx()->Log.Warn("[BeltToggle] Replaced config/settings.json, which could not be read, after a settings change");
        }
    } else {
        // The edit stays pending; the next try is not on the next frame.
        m_saveDue = Clock::now() + kSaveRetry;
        m_saveError = I18n::Key("notice_settings_not_written");
        if (!m_saveFailureLogged) ctx()->Log.Warn("[BeltToggle] config/settings.json could not be written; trying again");
        m_saveFailureLogged = true;
    }
}

bool BeltTogglePlugin::GatesOpen(const char** whyKey) const {
    const char* reason = nullptr;
    if (!ctx()->Game.IsInGame()) reason = I18n::Key("reason_not_in_area");
    else if (!ctx()->Game.IsForeground()) reason = I18n::Key("reason_not_in_front");
    else if (ctx()->Game.IsMenuVisible()) reason = I18n::Key("reason_menu_open");
    // The program's own clicks and keys: ours in between would break its trip or purchase.
    else if (ctx()->Game.IsHostAutomationActive()) reason = I18n::Key("reason_host_automation");
    if (reason && whyKey) *whyKey = reason;
    return reason == nullptr;
}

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
        m_statusAt = now;
        return;
    }
    if (now - m_lastTrigger < std::chrono::milliseconds(m_settings.cooldownMs)) return;
    if (!GatesOpen(nullptr)) return;  // wait (up to the expiry) for the game to be usable
    m_pending = false;
    TryStart(static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::WalkerDeath
                 ? I18n::Key("start_reason_walker") : I18n::Key("start_reason_stolen"));
}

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

BeltTogglePlugin::BeltView BeltTogglePlugin::ReadBelt() {
    BeltView v;
    const int id = BeltInventoryId();
    if (id <= 0) return v;
    PluginSDK::Inventory inv;
    const PluginSDK::InventorySnapshot snap = ctx()->Inventory.ReadSnapshot(id);
    v.supported = snap.Supported;
    if (snap.Supported) {
        if (!snap.Ready) return v;   // not read in this area yet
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

void BeltTogglePlugin::GoTo(Step next, int waitMs) {
    m_step = next;
    m_scan.Stop();
    m_stepAt = Clock::now() + std::chrono::milliseconds(waitMs);
}

// From here the mouse and keyboard are the sequence's: blocked for the player when he chose
// that, and nothing he holds stays pressed.
void BeltTogglePlugin::TakeInput() {
    m_guard.Start(m_settings.blockHumanInput);
    Input::ReleaseHeldModifiersAndButtons();
}

void BeltTogglePlugin::BeginScan(int inventoryId, uint64_t stampBefore, Clock::time_point now) {
    m_scan.Begin(stampBefore, ToMs(now));
    if (inventoryId > 0) ctx()->Inventory.Scan(inventoryId);
}

void BeltTogglePlugin::RepeatScan(int inventoryId, Clock::time_point now) {
    if (m_scan.AskAgain(ToMs(now)) && inventoryId > 0) ctx()->Inventory.Scan(inventoryId);
}

void BeltTogglePlugin::BeginCheckOpen(Clock::time_point now) {
    GoTo(Step::CheckOpen, 0);
    BeginScan(BeltInventoryId(), ReadBelt().stamp, now);
}

void BeltTogglePlugin::BeginLocate(Clock::time_point now) {
    GoTo(Step::Locate, 0);
    BeginScan(BeltInventoryId(), ReadBelt().stamp, now);
}

bool BeltTogglePlugin::AimAtBelt(const BeltView& v) {
    if (!v.equipped) {
        Stop(LocText{ I18n::Key("status_no_belt_equipped") }, true);
        return false;
    }
    if (!ToScreen(v.x, v.y, m_target)) {
        Stop(LocText{ I18n::Key("status_belt_not_converted") }, true);
        return false;
    }
    if (v.item.empty())
        m_lastBelt = LocText{ I18n::Key("diag_belt_found_at"),
                              { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) } } };
    else
        m_lastBelt = LocText{ I18n::Key("diag_belt_found_at_item"),
                              { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) }, { "item", v.item } } };
    return true;
}

bool BeltTogglePlugin::TryStart(const char* reasonKey) {
    if (m_step != Step::Idle) {
        m_status = LocText{ I18n::Key("status_already_running") };
        m_statusWarning = false;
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
    m_beltNotChecked = false;
    m_clicksAgain = 0;
    m_cursorLooks = 0;
    m_lastTrigger = m_sequenceStarted = Clock::now();
    SubscribeFrames();
    TakeInput();
    if (m_settings.autoBeltDetection) BeginCheckOpen(m_sequenceStarted);
    else GoTo(Step::OpenDown, 30);
    m_status = LocText{ I18n::Key("status_swapping"), { { "reason", reasonKey, true } } };
    m_statusWarning = false;
    ctx()->Log.Info(("[BeltToggle] Sequence started: " + std::string(English(reasonKey))).c_str());
    return true;
}

void BeltTogglePlugin::Stop(LocText message, bool warning) {
    if (m_step != Step::Idle) {
        m_guard.ReleaseHeld();   // never leave an injected key or button pressed
        // Once the guard gave the input back, the cursor is where the player moved it; while
        // the program's own automation runs, it is where that is about to click.
        if (!m_guard.Expired() && !ctx()->Game.IsHostAutomationActive())
            SetCursorPos(m_originalCursor.x, m_originalCursor.y);
        m_testKey.Hold(kKeyRepeatSettleMs);   // a test key still held down is not a new press
    }
    m_step = Step::Idle;
    m_scan.Stop();
    m_guard.Finish();
    m_status = std::move(message);
    m_statusWarning = warning;
    m_statusAt = Clock::now();
    m_tookOff = false;
    if (warning) ctx()->Log.Warn(("[BeltToggle] " + Render(m_status, &English)).c_str());
}

// The overlay's thread did not come here for longer than the guard allows, and since then the player
// has had the mouse and keyboard. Block him again, and look at the slot anew before the next click or
// key instead of trusting what was read before (StepAfterStall).
void BeltTogglePlugin::ResumeAfterStall(Clock::time_point now) {
    TakeInput();
    if (!m_settings.autoBeltDetection) return;   // nothing to look at: go on as before
    switch (StepAfterStall(m_step)) {
        case Step::CheckOpen: BeginCheckOpen(now); break;
        case Step::Locate: BeginLocate(now); break;
        case Step::Verify: GoTo(Step::Verify, 0); break;   // asks for its scan itself
        default: break;
    }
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
    if (m_guard.Expired()) ResumeAfterStall(now);
    else m_guard.Beat();
    if (now < m_stepAt) return;

    const int delay = m_settings.delayMs;
    const int64_t nowMs = ToMs(now);
    switch (m_step) {
        case Step::CheckOpen: {
            // Is the inventory already open? Then it must not be toggled shut.
            const BeltView v = ReadBelt();
            const ScanAnswer answer = m_scan.Observe(v.supported, v.known, v.stamp, nowMs, kCheckOpenTimeoutMs);
            switch (ChooseOpenAction(answer, v.known, v.visible, m_settings.haveManualPoint)) {
                case OpenAction::Wait:
                    RepeatScan(BeltInventoryId(), now);
                    break;
                case OpenAction::AlreadyOpen:
                    if (answer != ScanAnswer::Fresh) BeginLocate(now);   // an old view: look again first
                    else if (AimAtBelt(v)) GoTo(Step::Move, 0);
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
            m_guard.PressKey(m_settings.inventoryKey);
            m_openedInventory = true;
            GoTo(Step::OpenUp, kHoldMs);
            break;
        case Step::OpenUp:
            m_guard.ReleaseKey();
            GoTo(Step::WaitOpen, delay);
            break;
        case Step::WaitOpen:
            if (m_settings.autoBeltDetection) BeginLocate(now);
            else GoTo(Step::Move, 0);
            break;
        case Step::Locate: {
            const BeltView v = ReadBelt();
            const ScanAnswer answer = m_scan.Observe(v.supported, v.known, v.stamp, nowMs, kScanTimeoutMs);
            switch (ChooseBeltTarget(answer, v.known, v.visible, m_scan.Over(nowMs, kScanTimeoutMs),
                                     m_settings.haveManualPoint)) {
                case BeltTarget::Wait:
                    RepeatScan(BeltInventoryId(), now);
                    return;
                case BeltTarget::Detected:
                    if (!AimAtBelt(v)) return;
                    break;
                case BeltTarget::ManualPoint: {
                    // No answer from the game at all: the picked position is the only guide.
                    const std::optional<POINT> p = ManualPointScreen();
                    if (!p) {
                        Stop(LocText{ I18n::Key("status_belt_not_converted") }, true);
                        return;
                    }
                    m_target = *p;
                    m_lastBelt = LocText{ I18n::Key("diag_belt_manual_at"),
                                          { { "x", Num("%ld", m_target.x) }, { "y", Num("%ld", m_target.y) } } };
                    break;
                }
                case BeltTarget::StopInventoryClosed:
                    // The game answered and shows no belt slot: the inventory is not
                    // open. A manual position here would click into the game world.
                    Stop(LocText{ m_settings.haveManualPoint ? I18n::Key("status_inventory_not_open_picked")
                                                             : I18n::Key("status_inventory_not_open") },
                         true);
                    return;
                case BeltTarget::StopNoAnswer:
                    Stop(LocText{ I18n::Key("status_no_belt_information") }, true);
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
            m_guard.PressLeft(m_target.x, m_target.y);
            m_tookOff = true;
            m_lastClickAt = now;
            GoTo(Step::TakeOffUp, kHoldMs);
            break;
        case Step::TakeOffUp:
            m_guard.ReleaseLeft(m_target.x, m_target.y);
            GoTo(Step::WaitBetween, delay);
            break;
        case Step::WaitBetween:
        case Step::PutOnDown:
            m_guard.PressLeft(m_target.x, m_target.y);
            m_lastClickAt = now;
            m_cursorLooks = 0;
            GoTo(Step::PutOnUp, kHoldMs);
            break;
        case Step::PutOnUp:
            m_guard.ReleaseLeft(m_target.x, m_target.y);
            if (m_settings.autoBeltDetection) {
                GoTo(Step::Verify, delay);
            } else {
                m_tookOff = false;
                GoTo(m_openedInventory ? Step::CloseDown : Step::WaitClose, m_openedInventory ? delay : 0);
            }
            break;
        case Step::Verify: {
            const BeltView v = ReadBelt();
            // Ask for a scan only now, after the delay, so it shows the slot as
            // the game has it after the click (not the moment of the click).
            if (!m_scan.Active()) {
                BeginScan(BeltInventoryId(), v.stamp, now);
                return;
            }
            const ScanAnswer answer = m_scan.Observe(v.supported, v.known, v.stamp, nowMs, kScanTimeoutMs);
            switch (DecideAfterClicks(answer, v.known, v.visible, v.equipped, Elapsed(m_lastClickAt, now), m_clicksAgain,
                                      m_cursorLooks)) {
                case AfterClicks::Wait:
                    RepeatScan(BeltInventoryId(), now);
                    break;
                case AfterClicks::Done:
                    m_tookOff = false;
                    m_beltNotChecked = false;   // checked after all (a stall while closing leads back here)
                    // Close only what this sequence opened, and only if it is still open
                    // (pressing the key on a closed inventory would open it again).
                    GoTo(m_openedInventory && v.visible ? Step::CloseDown : Step::WaitClose, 0);
                    break;
                case AfterClicks::LookAgain:
                    GoTo(Step::Verify, std::max(delay, kLookAgainMs));
                    break;
                case AfterClicks::ReadCursor: {
                    // The cursor alone: the host keeps one scan request, so asking for the
                    // belt in the same frame would leave the cursor unread.
                    ++m_cursorLooks;
                    GoTo(Step::VerifyCursor, 0);
                    BeginScan(kCursorInventoryId, ctx()->Inventory.ReadSnapshot(kCursorInventoryId).ScanStamp, now);
                    break;
                }
                case AfterClicks::GiveUp:
                    // Leave the inventory open so the player sees where the belt is.
                    Stop(LocText{ I18n::Key("status_belt_not_back") }, true);
                    break;
                case AfterClicks::NotChecked:
                    m_beltNotChecked = true;
                    GoTo(m_openedInventory ? Step::CloseDown : Step::WaitClose, 0);
                    break;
            }
            break;
        }
        case Step::VerifyCursor: {
            const PluginSDK::InventorySnapshot cur = ctx()->Inventory.ReadSnapshot(kCursorInventoryId);
            const ScanAnswer answer = m_scan.Observe(cur.Supported, cur.Ready, cur.ScanStamp, nowMs, kScanTimeoutMs);
            switch (DecideCursor(answer, cur.Ready && !cur.Value.Items.empty())) {
                case CursorAction::Wait:
                    RepeatScan(kCursorInventoryId, now);
                    break;
                case CursorAction::ClickAgain:
                    ++m_clicksAgain;
                    Input::MoveMouse(m_target.x, m_target.y);
                    GoTo(Step::PutOnDown, delay);  // hover first, then click
                    break;
                case CursorAction::LookAtBelt:
                    GoTo(Step::Verify, std::max(delay, kLookAgainMs));
                    break;
            }
            break;
        }
        case Step::CloseDown:
            m_guard.PressKey(m_settings.inventoryKey);
            GoTo(Step::CloseUp, kHoldMs);
            break;
        case Step::CloseUp:
            m_guard.ReleaseKey();
            GoTo(Step::WaitClose, delay);
            break;
        case Step::WaitClose:   // Stop also puts the cursor back
            if (m_beltNotChecked) {
                Stop(LocText{ I18n::Key("status_belt_not_checked") }, true);
                break;
            }
            Stop(LocText{ I18n::Key("status_belt_toggled") }, false);
            ctx()->Log.Info("[BeltToggle] Belt toggled");
            break;
        case Step::Idle:
            break;
    }
}

void BeltTogglePlugin::HandleTestHotkey(Clock::time_point now) {
    if (!m_settings.testHotkeyEnabled) {
        m_testKey.Reset();
        return;
    }
    const bool down = (GetAsyncKeyState(m_settings.testHotkey) & 0x8000) != 0;
    if (m_testKey.Update(down, ToMs(now)) && ctx()->Game.IsInGame() && ctx()->Game.IsForeground() &&
        !ctx()->Game.IsMenuVisible())
        TryStart(I18n::Key("start_reason_test_key"));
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
    // Without the frame event (refused, or dropped by the host after a fault) the sequence
    // still comes to its end from here.
    if (m_step != Step::Idle && (!m_frameToken.Valid() || m_guard.Expired())) Tick(now);
    if (m_step == Step::Idle) {
        UnsubscribeFrames();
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

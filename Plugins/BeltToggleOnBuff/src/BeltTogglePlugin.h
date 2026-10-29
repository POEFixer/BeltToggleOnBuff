// Belt Toggle On Buff: takes the belt off and puts it back on (inventory open,
// two clicks on the belt slot, inventory closed) when a Walker monster near
// you dies or when a new stolen-modifier buff appears on your character.
#pragma once

#include "../../../POEFixer/plugin_sdk/PluginSDK.h"
#include "../../../POEFixer/imgui/imgui.h"

#include "Detection.h"
#include "Input.h"
#include "Settings.h"
#include "Text.h"

#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>

namespace BeltToggle {

constexpr const char* kPluginName = "Belt Toggle On Buff";

class BeltTogglePlugin final : public PluginSDK::Plugin {
public:
    ~BeltTogglePlugin() override;
    const char* GetName() const override { return kPluginName; }
    void OnEnable(bool isGameAttached) override;
    void OnDisable() override;
    bool WantsOverlay() const override { return true; }
    void DrawSettings() override;
    void DrawUI() override;
    void SaveSettings() override;

private:
    using Clock = std::chrono::steady_clock;

    enum class Step {
        Idle, CheckOpen, OpenDown, OpenUp, WaitOpen, Locate, Move,
        TakeOffDown, TakeOffUp, WaitBetween, PutOnDown, PutOnUp, Verify,
        CloseDown, CloseUp, WaitClose,
    };

    // What the belt inventory looks like right now (client pixels).
    struct BeltView {
        bool known = false;     // the host answered for the belt inventory
        bool visible = false;   // the inventory panel shows the belt slot
        bool equipped = false;  // a belt is in the slot
        float x = 0, y = 0;     // slot centre, game-window client pixels
        uint64_t stamp = 0;     // host scan stamp (0 on older hosts)
        std::string item;
    };

    // ---- core (BeltToggleOnBuff.cpp) --------------------------------------------
    void SetImGuiContext() const;
    void MarkDirty();
    void FlushSettingsIfDue(bool force);
    void AdoptLoaded(LoadOrigin origin, Settings&& loaded);
    void RetryBlockedLoad();
    void ApplyKeywords();
    float Now() const;

    bool GatesOpen(const char** whyKey) const;   // *whyKey: a key of lang/en.json
    void RunTriggers(Clock::time_point now);
    void ScanWalkers(Clock::time_point now);
    void ScanStolenBuff(Clock::time_point now);
    std::string WalkerMarker(const PluginSDK::Entity& e);
    void ResetArea();

    int BeltInventoryId();
    BeltView ReadBelt(bool requestScan);
    bool ToScreen(float cx, float cy, POINT& out) const;
    std::optional<POINT> ManualPointScreen() const;

    bool TryStart(const char* reasonKey);
    void Tick(Clock::time_point now);
    void GoTo(Step next, int waitMs);
    void Stop(LocText message, bool warning);
    void HandleTestHotkey(Clock::time_point now);
    void HandleCountdowns(Clock::time_point now);
    void DumpPlayerBuffs();

    // ---- overlay message (BeltToggleOnBuff.cpp) ---------------------------------
    void DrawOnScreenMessage(Clock::time_point now);

    // ---- settings tab (SettingsUI.cpp) ------------------------------------
    void DrawSectionTrigger();
    void DrawSectionWalkers();
    void DrawSectionBelt();
    void DrawSectionSafety();
    void DrawSectionTest();
    void DrawSectionDiagnostics();
    // PluginUi::HotkeyCapture that accepts keyboard keys only; true on change.
    bool KeyField(const char* id, int& vk, const char* tip);

    Settings m_settings;
    LoadOrigin m_loadOrigin = LoadOrigin::Defaults;
    // The settings file exists but could not be read: nothing is written over it
    // until the player changes a setting; it is read again a few times meanwhile.
    bool m_loadBlocked = false;
    int m_loadRetriesLeft = 0;
    Clock::time_point m_loadRetryAt{};
    bool m_dirty = false;
    Clock::time_point m_dirtySince{};
    const char* m_saveError = nullptr;   // a key of lang/en.json; null: none
    Clock::time_point m_enabledAt{};

    // Detection
    WalkerKeywords m_keywords;
    WalkerTracker m_walkers;
    BuffAppearance m_stolenBuff;
    struct MarkerMemo { uintptr_t address = 0; bool walker = false; std::string marker; };
    std::unordered_map<uint32_t, MarkerMemo> m_markerMemo;  // monster mods never change: read once
    uint64_t m_areaCounter = 0;
    Clock::time_point m_lastScan{};
    bool m_pending = false;
    Clock::time_point m_pendingSince{};
    Clock::time_point m_lastTrigger{};
    bool m_wasInGame = false;

    // Sequence
    Step m_step = Step::Idle;
    Clock::time_point m_stepAt{};       // when the current step may run
    Clock::time_point m_stepStarted{};  // when the current step began (timeouts)
    Clock::time_point m_sequenceStarted{};
    POINT m_originalCursor{};
    POINT m_target{};
    bool m_openedInventory = false;
    bool m_tookOff = false;
    int m_putOnRetries = 0;
    bool m_verifyScanRequested = false;
    uint64_t m_scanStampBefore = 0;
    Input::HumanInputBlocker m_blocker;
    int m_beltInventoryId = 0;
    Clock::time_point m_beltLookupAt{};

    // Countdowns started from the settings tab (session only)
    Clock::time_point m_captureAt{};
    bool m_capturing = false;
    Clock::time_point m_testAt{};
    bool m_testPending = false;
    bool m_testKeyWasDown = false;

    // Status shown in the tab and on screen
    LocText m_status{ I18n::Key("status_idle") };
    bool m_statusWarning = false;
    Clock::time_point m_statusAt{};
    LocText m_lastBelt{ I18n::Key("diag_belt_not_looked") };
    LocText m_lastWalker;   // empty: none seen yet
    BeltView m_beltStatus;
    Clock::time_point m_beltStatusAt{};
};

} // namespace BeltToggle

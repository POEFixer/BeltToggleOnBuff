// Persistent settings: config/settings.json next to the DLL. The upstream
// key=value file (config/settings.txt) is imported once when no JSON exists.
#pragma once

#include <filesystem>
#include <string>

namespace BeltToggle {

enum class TriggerMode : int {
    WalkerDeath = 0,   // a tracked Walker monster nearby dies
    StolenBuff = 1,    // a new numbered stolen-modifier buff appears on you
};

struct Settings {
    // Trigger
    bool autoTrigger = false;
    int triggerMode = static_cast<int>(TriggerMode::WalkerDeath);
    bool onlyRareOrUnique = true;
    bool checkMonsterMods = true;
    bool checkMonsterBuffs = false;
    bool vanishCountsAsKill = false;
    int scanIntervalMs = 200;
    float maxScanDistance = 8000.0f;
    std::string keywordA = "Shroud Walker";
    std::string keywordB = "Shade Walker";
    std::string stolenBuffBase = "stolen_mods_buff";

    // Safety
    bool blockTownHideout = true;
    bool blockHumanInput = true;
    int cooldownMs = 5000;

    // Sequence
    int inventoryKey = 'I';
    int delayMs = 120;
    bool autoBeltDetection = true;
    bool haveManualPoint = false;
    int manualX = 0;            // game-window client pixels, or screen pixels when manualIsScreen
    int manualY = 0;
    bool manualIsScreen = false; // imported from the original plugin (screen coordinates)

    // Test and display
    bool testHotkeyEnabled = false;
    int testHotkey = 0x75;       // VK_F6
    bool showOnScreen = true;
};

// Ranges every loaded or edited value is clamped into.
constexpr int kMinScanMs = 100, kMaxScanMs = 2000;
constexpr float kMinDistance = 500.0f, kMaxDistance = 12000.0f;
constexpr int kMinDelayMs = 20, kMaxDelayMs = 1000;
constexpr int kMinCooldownMs = 500, kMaxCooldownMs = 30000;
constexpr size_t kMaxKeywordLen = 128;

void Sanitize(Settings& s);

// Unreadable: a settings file exists but could not be read (locked, access
// denied); the defaults are returned and must not be written over it.
enum class LoadOrigin { Defaults, Json, Legacy, Unreadable };

Settings ParseLegacySettings(const std::string& text);
bool ParseJsonSettings(const std::string& text, Settings& out);
std::string SerializeJsonSettings(const Settings& s);
Settings LoadSettingsFrom(const std::filesystem::path& dir, LoadOrigin& origin);
bool SaveSettingsTo(const std::filesystem::path& dir, const Settings& s);
// Best effort: copies an unreadable config/settings.json to settings.json.unreadable
// before the first save replaces it.
void KeepUnreadableCopy(const std::filesystem::path& dir);

} // namespace BeltToggle

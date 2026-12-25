#include "Settings.h"

#include "AtomicFile.h"
#include "TextUtil.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>

namespace BeltToggle {
namespace {

using nlohmann::json;

std::string Trim(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool ParseInt(const std::string& s, int& out) {
    const std::string t = Trim(s);
    int v = 0;
    const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
    if (r.ec != std::errc() || r.ptr != t.data() + t.size()) return false;
    out = v;
    return true;
}

bool ParseFloat(const std::string& s, float& out) {
    const std::string t = Trim(s);
    float v = 0.0f;
    const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
    if (r.ec != std::errc() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

template <typename T>
void Read(const json& j, const char* key, T& out) {
    const auto it = j.find(key);
    if (it == j.end()) return;
    if constexpr (std::is_same_v<T, bool>) {
        if (it->is_boolean()) out = it->get<bool>();
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (it->is_string()) out = it->get<std::string>();
    } else if constexpr (std::is_integral_v<T>) {
        if (it->is_number_integer()) {
            const long long v = it->get<long long>();
            if (v >= INT_MIN && v <= INT_MAX) out = static_cast<T>(v);
        }
    } else {
        if (it->is_number()) out = it->get<T>();
    }
}

bool ValidKey(int vk) { return vk >= 0x08 && vk <= 0xFE; }

} // namespace

void Sanitize(Settings& s) {
    s.triggerMode = std::clamp(s.triggerMode, 0, 1);
    s.scanIntervalMs = std::clamp(s.scanIntervalMs, kMinScanMs, kMaxScanMs);
    s.maxScanDistance = std::isfinite(s.maxScanDistance) ? std::clamp(s.maxScanDistance, kMinDistance, kMaxDistance) : 8000.0f;
    s.delayMs = std::clamp(s.delayMs, kMinDelayMs, kMaxDelayMs);
    s.cooldownMs = std::clamp(s.cooldownMs, kMinCooldownMs, kMaxCooldownMs);
    if (!ValidKey(s.inventoryKey)) s.inventoryKey = 'I';
    if (!ValidKey(s.testHotkey)) s.testHotkey = 0x75;
    for (std::string* k : { &s.keywordA, &s.keywordB, &s.stolenBuffBase })
        if (k->size() > kMaxKeywordLen) Utf8Truncate(*k, kMaxKeywordLen);
    if (!s.haveManualPoint) s.manualX = s.manualY = 0;
}

Settings ParseLegacySettings(const std::string& text) {
    Settings s;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq));
        const std::string val = line.substr(eq + 1);
        const bool on = Trim(val) == "1";
        int iv = 0;
        float fv = 0.0f;
        if (key == "EnableAutoTrigger") s.autoTrigger = on;
        else if (key == "EnableF6TestHotkey") s.testHotkeyEnabled = on;
        else if (key == "BlockTownHideout") s.blockTownHideout = on;
        else if (key == "BlockHumanInput") s.blockHumanInput = on;
        else if (key == "UseAutomaticBeltDetection") s.autoBeltDetection = on;
        else if (key == "TriggerOnWalkerMonsterDeath")
            s.triggerMode = static_cast<int>(on ? TriggerMode::WalkerDeath : TriggerMode::StolenBuff);
        else if (key == "OnlyRareOrUniqueWalkers") s.onlyRareOrUnique = on;
        else if (key == "CheckMonsterMods") s.checkMonsterMods = on;
        else if (key == "CheckMonsterBuffs") s.checkMonsterBuffs = on;
        else if (key == "TriggerOnTrackedWalkerDisappear") s.vanishCountsAsKill = on;
        else if (key == "MonsterScanIntervalMs") { if (ParseInt(val, iv)) s.scanIntervalMs = iv; }
        else if (key == "MaxMonsterScanDistance") { if (ParseFloat(val, fv)) s.maxScanDistance = fv; }
        else if (key == "WalkerKeywordA") s.keywordA = val;
        else if (key == "WalkerKeywordB") s.keywordB = val;
        else if (key == "OuterBuffBaseName") s.stolenBuffBase = Trim(val);
        else if (key == "DelayMs") { if (ParseInt(val, iv)) s.delayMs = iv; }
        else if (key == "CooldownMs") { if (ParseInt(val, iv)) s.cooldownMs = iv; }
        else if (key == "ManualBeltX") { if (ParseInt(val, iv)) s.manualX = iv; }
        else if (key == "ManualBeltY") { if (ParseInt(val, iv)) s.manualY = iv; }
        // RequireForeground is ignored: the plugin never sends input to another window.
    }
    // The original stored the point in screen pixels and used 0,0 for "not set".
    s.haveManualPoint = s.manualX > 0 && s.manualY > 0;
    s.manualIsScreen = s.haveManualPoint;
    Sanitize(s);
    return s;
}

bool ParseJsonSettings(const std::string& text, Settings& out) {
    const json j = json::parse(text, nullptr, /*allow_exceptions=*/false, /*ignore_comments=*/true);
    if (!j.is_object()) return false;
    Settings s;
    Read(j, "autoTrigger", s.autoTrigger);
    Read(j, "triggerMode", s.triggerMode);
    Read(j, "onlyRareOrUnique", s.onlyRareOrUnique);
    Read(j, "checkMonsterMods", s.checkMonsterMods);
    Read(j, "checkMonsterBuffs", s.checkMonsterBuffs);
    Read(j, "vanishCountsAsKill", s.vanishCountsAsKill);
    Read(j, "scanIntervalMs", s.scanIntervalMs);
    Read(j, "maxScanDistance", s.maxScanDistance);
    Read(j, "keywordA", s.keywordA);
    Read(j, "keywordB", s.keywordB);
    Read(j, "stolenBuffBase", s.stolenBuffBase);
    Read(j, "blockTownHideout", s.blockTownHideout);
    Read(j, "blockHumanInput", s.blockHumanInput);
    Read(j, "cooldownMs", s.cooldownMs);
    Read(j, "inventoryKey", s.inventoryKey);
    Read(j, "delayMs", s.delayMs);
    Read(j, "autoBeltDetection", s.autoBeltDetection);
    Read(j, "haveManualPoint", s.haveManualPoint);
    Read(j, "manualX", s.manualX);
    Read(j, "manualY", s.manualY);
    Read(j, "manualIsScreen", s.manualIsScreen);
    Read(j, "testHotkeyEnabled", s.testHotkeyEnabled);
    Read(j, "testHotkey", s.testHotkey);
    Read(j, "showOnScreen", s.showOnScreen);
    Sanitize(s);
    out = std::move(s);
    return true;
}

std::string SerializeJsonSettings(const Settings& s) {
    const json j{
        { "version", 1 },
        { "autoTrigger", s.autoTrigger },
        { "triggerMode", s.triggerMode },
        { "onlyRareOrUnique", s.onlyRareOrUnique },
        { "checkMonsterMods", s.checkMonsterMods },
        { "checkMonsterBuffs", s.checkMonsterBuffs },
        { "vanishCountsAsKill", s.vanishCountsAsKill },
        { "scanIntervalMs", s.scanIntervalMs },
        { "maxScanDistance", s.maxScanDistance },
        { "keywordA", s.keywordA },
        { "keywordB", s.keywordB },
        { "stolenBuffBase", s.stolenBuffBase },
        { "blockTownHideout", s.blockTownHideout },
        { "blockHumanInput", s.blockHumanInput },
        { "cooldownMs", s.cooldownMs },
        { "inventoryKey", s.inventoryKey },
        { "delayMs", s.delayMs },
        { "autoBeltDetection", s.autoBeltDetection },
        { "haveManualPoint", s.haveManualPoint },
        { "manualX", s.manualX },
        { "manualY", s.manualY },
        { "manualIsScreen", s.manualIsScreen },
        { "testHotkeyEnabled", s.testHotkeyEnabled },
        { "testHotkey", s.testHotkey },
        { "showOnScreen", s.showOnScreen },
    };
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

Settings LoadSettingsFrom(const std::filesystem::path& dir, LoadOrigin& origin) {
    const std::filesystem::path cfg = dir / L"config";
    Settings s;
    if (const auto text = ReadWholeFile(cfg / L"settings.json")) {
        if (ParseJsonSettings(*text, s)) {
            origin = LoadOrigin::Json;
            return s;
        }
        // Damaged: not a first start, and not a reason to import the original
        // plugin's old file again.
        origin = LoadOrigin::Corrupt;
        return s;
    }
    if (PathPresent(cfg / L"settings.json")) {
        origin = LoadOrigin::Unreadable;
        return s;
    }
    if (const auto text = ReadWholeFile(cfg / L"settings.txt")) {
        origin = LoadOrigin::Legacy;
        return ParseLegacySettings(*text);
    }
    if (PathPresent(cfg / L"settings.txt")) {
        origin = LoadOrigin::Unreadable;
        return s;
    }
    origin = LoadOrigin::Defaults;
    return s;
}

bool SaveSettingsTo(const std::filesystem::path& dir, const Settings& s, std::string& onDisk) {
    const std::filesystem::path path = dir / L"config" / L"settings.json";
    std::string text = SerializeJsonSettings(s);
    if (text == onDisk && PathPresent(path)) return true;
    if (!WriteFileAtomic(path, text)) return false;
    onDisk = std::move(text);
    return true;
}

void KeepReplacedCopy(const std::filesystem::path& dir, LoadOrigin origin) {
    const std::filesystem::path path = dir / L"config" / L"settings.json";
    std::filesystem::path copy = path;
    copy += origin == LoadOrigin::Corrupt ? L".corrupt" : L".unreadable";
    ::CopyFileW(path.c_str(), copy.c_str(), FALSE);
}

void RetireLegacyFile(const std::filesystem::path& dir) {
    const std::filesystem::path cfg = dir / L"config";
    ::MoveFileExW((cfg / L"settings.txt").c_str(), (cfg / L"settings.txt.imported").c_str(), MOVEFILE_REPLACE_EXISTING);
}

} // namespace BeltToggle

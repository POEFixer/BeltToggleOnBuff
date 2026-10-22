// Pure detection rules (no host calls, no ImGui): which monster mods count as
// a Walker, which player buff is the stolen-modifier buff, when a tracked
// Walker counts as killed, and when the stolen-modifier buff newly appears.
// tests/ builds this alone.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace BeltToggle {

inline std::string ToLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Case-insensitive substring test on pre-lowered needle. An empty needle never
// matches (upstream treated it as "matches everything", so clearing a keyword
// made every rare monster count as a Walker).
inline bool ContainsLower(const std::string& haystackLower, const std::string& needleLower) {
    return !needleLower.empty() && haystackLower.find(needleLower) != std::string::npos;
}

// Keywords lowered once when settings change, not on every comparison.
struct WalkerKeywords {
    std::vector<std::string> lowered;

    void Set(const std::string& a, const std::string& b) {
        lowered.clear();
        for (const std::string* k : { &a, &b }) {
            std::string t = ToLowerAscii(*k);
            const size_t s = t.find_first_not_of(" \t");
            const size_t e = t.find_last_not_of(" \t");
            if (s != std::string::npos) lowered.push_back(t.substr(s, e - s + 1));
        }
        // Mod ids the game uses for the two Walker modifiers, kept as a fallback
        // when the display names are localized.
        for (const char* id : { "monstershroudwalker", "monstershadewalker", "shadewalker", "shroudwalker" })
            lowered.emplace_back(id);
    }

    bool Matches(const std::string& text) const {
        if (text.empty()) return false;
        const std::string l = ToLowerAscii(text);
        for (const std::string& k : lowered)
            if (ContainsLower(l, k)) return true;
        return false;
    }
};

// "stolen_mods_buff_3": the base name, an underscore, then digits only.
inline bool IsNumberedBuffName(const std::string& name, const std::string& base) {
    if (base.empty() || name.size() <= base.size() + 1) return false;
    if (ToLowerAscii(name.substr(0, base.size())) != ToLowerAscii(base)) return false;
    if (name[base.size()] != '_') return false;
    for (size_t i = base.size() + 1; i < name.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return false;
    return true;
}

// Walkers seen near the player, and the alive -> dead transition that fires
// the toggle. Times are seconds on any monotonic clock.
class WalkerTracker {
public:
    struct Track {
        bool seenThisScan = false;
        bool wasAlive = false;
        bool triggered = false;
        float lastSeen = 0.0f;
        std::string marker;
    };

    void Clear() { m_tracks.clear(); }
    size_t Count() const { return m_tracks.size(); }
    bool IsTracked(uint32_t id) const { return m_tracks.count(id) != 0; }

    void BeginScan() {
        for (auto& [id, t] : m_tracks) t.seenThisScan = false;
    }

    // One monster of this scan. isWalker: its mods/buffs matched now (a monster
    // already tracked stays tracked). Returns true when a tracked Walker that was
    // alive is now dead (once per monster).
    bool Observe(uint32_t id, bool isWalker, const std::string& marker, bool alive, float now) {
        auto it = m_tracks.find(id);
        if (it == m_tracks.end()) {
            if (!isWalker) return false;
            it = m_tracks.emplace(id, Track{}).first;
        }
        Track& t = it->second;
        t.seenThisScan = true;
        t.lastSeen = now;
        if (isWalker && !marker.empty()) t.marker = marker;
        if (t.wasAlive && !alive && !t.triggered) {
            t.triggered = true;
            return true;
        }
        if (alive) t.wasAlive = true;
        return false;
    }

    // After the scan: optional "vanished" rule (a live Walker missing for
    // disappearAfter seconds counts as killed), then forgets old entries.
    // Returns true and the id when the vanished rule fired.
    bool EndScan(float now, bool vanishCounts, float disappearAfter, float forgetAfter, uint32_t& firedId) {
        bool fired = false;
        if (vanishCounts) {
            for (auto& [id, t] : m_tracks) {
                if (t.triggered || !t.wasAlive || t.seenThisScan) continue;
                if (now - t.lastSeen >= disappearAfter) {
                    t.triggered = true;
                    firedId = id;
                    fired = true;
                    break;
                }
            }
        }
        for (auto it = m_tracks.begin(); it != m_tracks.end();) {
            if (now - it->second.lastSeen > forgetAfter) it = m_tracks.erase(it);
            else ++it;
        }
        return fired;
    }

    const Track* Find(uint32_t id) const {
        const auto it = m_tracks.find(id);
        return it == m_tracks.end() ? nullptr : &it->second;
    }

private:
    std::unordered_map<uint32_t, Track> m_tracks;
};

// Fires when a matching buff name appears that was not there at the previous
// check. The first check after Reset() only records the baseline, so a buff
// you already had when the plugin started does not toggle the belt.
class BuffAppearance {
public:
    void Reset() { m_armed = false; m_prev.clear(); }

    bool Update(const std::vector<std::string>& matchingNow, std::string* newName = nullptr) {
        std::set<std::string> now(matchingNow.begin(), matchingNow.end());
        bool fired = false;
        if (m_armed) {
            for (const std::string& n : now) {
                if (!m_prev.count(n)) {
                    fired = true;
                    if (newName) *newName = n;
                    break;
                }
            }
        }
        m_prev = std::move(now);
        m_armed = true;
        return fired;
    }

private:
    bool m_armed = false;
    std::set<std::string> m_prev;
};

// ---- belt sequence decisions (automatic detection on) ------------------------
// `known`: the host answered for the belt inventory; `visible`: it reports the
// belt slot on screen (only while the inventory panel is open).

// Before opening: is the inventory already open, should the key be pressed?
enum class OpenAction { AlreadyOpen, PressKey, StopNoAnswer };

inline OpenAction ChooseOpenAction(bool known, bool visible, bool haveManualPoint) {
    if (visible) return OpenAction::AlreadyOpen;
    // Known and not visible: the game reports the inventory closed. Unknown with
    // a picked position: open it as the manual mode does.
    if (known || haveManualPoint) return OpenAction::PressKey;
    return OpenAction::StopNoAnswer;   // nothing to click: press nothing
}

// After opening: where to click. A picked position is used only when the host
// cannot answer at all; while it reports the inventory closed, the position
// would be a click into the game world.
enum class BeltTarget { Detected, ManualPoint, StopInventoryClosed, StopNoPosition };

inline BeltTarget ChooseBeltTarget(bool known, bool visible, bool haveManualPoint) {
    if (visible) return BeltTarget::Detected;
    if (known) return BeltTarget::StopInventoryClosed;
    return haveManualPoint ? BeltTarget::ManualPoint : BeltTarget::StopNoPosition;
}

} // namespace BeltToggle

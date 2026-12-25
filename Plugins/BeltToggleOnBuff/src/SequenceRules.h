// Pure rules of the belt sequence (no host calls, no ImGui, no Windows): waiting for the scan the
// host was asked for, what a reading means for the next step, when the player's input is blocked,
// and when a held test key counts as a new press. Times are milliseconds on one monotonic clock.
// tests/ builds this alone.
#pragma once

#include <cstdint>

namespace BeltToggle {

enum class Step {
    Idle, CheckOpen, OpenDown, OpenUp, WaitOpen, Locate, Move,
    TakeOffDown, TakeOffUp, WaitBetween, PutOnDown, PutOnUp, Verify,
    VerifyCursor, CloseDown, CloseUp, WaitClose,
};

// ---- waiting for a scan -----------------------------------------------------
// The host keeps ONE pending inventory scan for all plugins: a later request replaces an earlier
// one, and a targeted request is dropped while a full scan is pending. So a step asks for one
// inventory only, asks again every kAskAgainMs while it waits (a few worker ticks; every frame
// would starve the other plugins' scans), and takes only a reading with another stamp than the one
// seen before it asked as its answer.
enum class ScanAnswer { Waiting, Fresh, TimedOut };

class ScanWait {
public:
    static constexpr int kAskAgainMs = 50;

    // stampBefore: the stamp of the reading the host has now, 0 for none. The caller asks the host
    // for the scan at the same moment.
    void Begin(uint64_t stampBefore, int64_t nowMs) {
        m_active = true;
        m_stampBefore = stampBefore;
        m_startedMs = m_askedMs = nowMs;
    }
    void Stop() { m_active = false; }
    bool Active() const { return m_active; }

    // True when the request is due again (at most once per kAskAgainMs).
    bool AskAgain(int64_t nowMs) {
        if (!m_active || nowMs - m_askedMs < kAskAgainMs) return false;
        m_askedMs = nowMs;
        return true;
    }
    bool Over(int64_t nowMs, int timeoutMs) const { return nowMs - m_startedMs >= timeoutMs; }

    // supported: the host gives readings a stamp (an older one does not: whatever it has is the
    // answer). ready: it has a reading of this inventory from this area; without one there is
    // nothing to judge yet, which is not an answer.
    ScanAnswer Observe(bool supported, bool ready, uint64_t stamp, int64_t nowMs, int timeoutMs) const {
        if (!supported || (ready && stamp != m_stampBefore)) return ScanAnswer::Fresh;
        return Over(nowMs, timeoutMs) ? ScanAnswer::TimedOut : ScanAnswer::Waiting;
    }

private:
    bool m_active = false;
    uint64_t m_stampBefore = 0;
    int64_t m_startedMs = 0;
    int64_t m_askedMs = 0;
};

// ---- what a belt reading means ------------------------------------------------
// `known`: the host has a reading of the belt inventory from this area; `visible`: it shows the belt
// slot on screen (only while the inventory panel is open); `equipped`: a belt is in the slot (read
// whether or not the panel is open).

// Before opening: is the inventory already open, should the key be pressed?
enum class OpenAction { Wait, AlreadyOpen, PressKey, StopNoAnswer };

inline OpenAction ChooseOpenAction(ScanAnswer answer, bool known, bool visible, bool haveManualPoint) {
    if (answer == ScanAnswer::Waiting) return OpenAction::Wait;
    if (visible) return OpenAction::AlreadyOpen;
    // Known and not visible: the game reports the inventory closed (after a time-out, by the last
    // reading of this area; Locate looks again before any click). Unknown with a picked position:
    // open it as the manual mode does.
    if (known || haveManualPoint) return OpenAction::PressKey;
    return OpenAction::StopNoAnswer;   // nothing to click: press nothing
}

// After opening: where to click. The panel needs a moment to open, so a reading that shows the
// inventory closed is final only when the wait is over. A picked position is used only when the host
// cannot answer; while it reports the inventory closed, the position would be a click into the game
// world.
enum class BeltTarget { Wait, Detected, ManualPoint, StopInventoryClosed, StopNoAnswer };

inline BeltTarget ChooseBeltTarget(ScanAnswer answer, bool known, bool visible, bool waitOver, bool haveManualPoint) {
    const bool fresh = answer == ScanAnswer::Fresh;
    if (fresh && visible) return BeltTarget::Detected;
    if (!waitOver && (known || !fresh)) return BeltTarget::Wait;
    if (fresh && known) return BeltTarget::StopInventoryClosed;
    return haveManualPoint ? BeltTarget::ManualPoint : BeltTarget::StopNoAnswer;
}

// After the click that puts the belt back on. The server answers a click only after the player's
// ping, and until then the slot reads empty and the belt reads as on the cursor: a click in that
// time would take the belt off again. So nothing is clicked before kSettleMs after the last click,
// and then only while a fresh reading shows the slot empty and the cursor holding an item.
constexpr int kSettleMs = 600;
constexpr int kMaxClicksAgain = 2;
constexpr int kMaxCursorLooks = 3;   // empty slot and empty cursor, this often: give up

enum class AfterClicks { Wait, Done, LookAgain, ReadCursor, GiveUp, NotChecked };

inline AfterClicks DecideAfterClicks(ScanAnswer answer, bool known, bool visible, bool equipped, int64_t sinceClickMs,
                                     int clicksAgain, int cursorLooks) {
    if (answer == ScanAnswer::Waiting) return AfterClicks::Wait;
    // Without a reading taken after the click nothing is known: an older one shows the belt as it
    // was before the clicks.
    if (answer == ScanAnswer::TimedOut || !known) return AfterClicks::NotChecked;
    if (equipped) return AfterClicks::Done;
    if (sinceClickMs < kSettleMs) return AfterClicks::LookAgain;
    if (!visible || clicksAgain >= kMaxClicksAgain || cursorLooks >= kMaxCursorLooks) return AfterClicks::GiveUp;
    return AfterClicks::ReadCursor;
}

enum class CursorAction { Wait, ClickAgain, LookAtBelt };

inline CursorAction DecideCursor(ScanAnswer answer, bool itemOnCursor) {
    if (answer == ScanAnswer::Waiting) return CursorAction::Wait;
    return answer == ScanAnswer::Fresh && itemOnCursor ? CursorAction::ClickAgain : CursorAction::LookAtBelt;
}

// ---- after a stall ----------------------------------------------------------------
// While the overlay hung, the player had the mouse and keyboard and may have opened or closed the
// inventory or moved an item, and the scan a step waited for was answered at the start of the hang.
// Where the sequence goes on so that no click and no inventory key follows from a reading of before:
// CheckOpen, Locate and Verify are started afresh, with a scan asked for now. Any other result is the
// step itself: it presses nothing before the next reading.
inline Step StepAfterStall(Step step) {
    switch (step) {
        case Step::CheckOpen:
        case Step::OpenDown:      // the key would close an inventory opened meanwhile
            return Step::CheckOpen;
        case Step::Locate:
        case Step::Move:
        case Step::TakeOffDown:
            return Step::Locate;
        case Step::TakeOffUp:
        case Step::WaitBetween:
        case Step::PutOnDown:
        case Step::PutOnUp:
        case Step::Verify:
        case Step::VerifyCursor:
        case Step::CloseDown:     // the key would open an inventory closed meanwhile
            return Step::Verify;
        case Step::Idle:
        case Step::OpenUp:        // the key is up again; Locate comes next
        case Step::WaitOpen:
        case Step::CloseUp:
        case Step::WaitClose:
            break;
    }
    return step;
}

// ---- the player's input ---------------------------------------------------------
// The overlay must move the deadline on while a sequence runs; once it has not for this long (a
// stalled frame, a paused plugin), the player's input passes again and what the sequence holds down
// is released.
constexpr int kGuardDeadlineMs = 500;

inline bool SwallowsInput(bool blocking, int64_t deadlineMs, int64_t nowMs, bool injected, bool escape) {
    return blocking && nowMs < deadlineMs && !injected && !escape;
}

// A key that counts once per press. After a sequence the state of a key the player still holds
// reads "up" (the sequence released it, and the block swallowed its repeats) until its next repeat,
// which must not count as a new press: Hold() makes the key count as pressed until it has read up
// for settleMs without a break (Windows' slowest key repeat is about 500 ms).
constexpr int kKeyRepeatSettleMs = 600;

class PressLatch {
public:
    void Reset() { *this = {}; }
    void Hold(int settleMs) {
        m_down = true;
        m_upSinceMs = kNever;
        m_settleMs = settleMs;
    }
    // The key's state now; true once per press.
    bool Update(bool down, int64_t nowMs) {
        if (down) {
            m_upSinceMs = kNever;
            const bool pressed = !m_down;
            m_down = true;
            return pressed;
        }
        if (!m_down) return false;
        if (m_upSinceMs == kNever) m_upSinceMs = nowMs;
        if (nowMs - m_upSinceMs >= m_settleMs) Reset();
        return false;
    }

private:
    static constexpr int64_t kNever = INT64_MIN;
    bool m_down = false;
    int64_t m_upSinceMs = kNever;
    int m_settleMs = 0;
};

} // namespace BeltToggle

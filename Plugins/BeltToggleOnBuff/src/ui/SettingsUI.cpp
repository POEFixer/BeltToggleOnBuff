// Belt Toggle On Buff — the plugin's tab in the host's Plugins window.
// Cards: Automatic toggle, Walker detection, Belt slot, Safety and timing,
// Test, and a collapsed Diagnostics card.
#include "../BeltTogglePlugin.h"

#include "../../../../POEFixer/imgui/IconsFontAwesome6.h"
#include "SettingsExtras.h"

#include <shellapi.h>

#include <cmath>
#include <cstdio>

namespace BeltToggle {
namespace {

using namespace std::chrono_literals;
namespace Ui = PluginUi;
namespace Ux = UiExtra;

constexpr const char* kTriggerItems[] = { "Walker monster dies", "Stolen-modifier buff" };

void OpenFolder(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool IsModifierVk(int vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

} // namespace

// ---- key fields ----------------------------------------------------------------

bool BeltTogglePlugin::KeyField(const char* id, int& vk, const char* tip) {
    int captured = vk;
    if (!Ui::HotkeyCapture(id, &captured, tip, false)) return false;
    // The sequence presses this key through the keyboard: a mouse button or a
    // lone Ctrl / Shift / Alt cannot open the inventory or start the test.
    if (captured < 0x08 || IsModifierVk(captured)) {
        m_status = "Choose a keyboard key (not a mouse button, Ctrl, Shift or Alt).";
        m_statusWarning = true;
        m_statusAt = Clock::now();
        return false;
    }
    vk = captured;
    m_testKeyWasDown = true;  // the key that was just assigned must not fire the test
    MarkDirty();
    return true;
}

// ---- tab -----------------------------------------------------------------------

void BeltTogglePlugin::DrawSettings() {
    SetImGuiContext();
    RetryBlockedLoad();
    const Clock::time_point now = Clock::now();
    if (now - m_beltStatusAt > 500ms) {
        m_beltStatusAt = now;
        m_beltStatus = ReadBelt(true);
    }

    if (!m_saveError.empty()) Ux::ColoredWrapped(Ui::Colors().Warning, m_saveError.c_str());
    if (m_loadOrigin == LoadOrigin::Legacy)
        Ui::Hint("Your settings from the original Belt Toggle On Buff were imported into config/settings.json.");

    DrawSectionTrigger();
    DrawSectionWalkers();
    DrawSectionBelt();
    DrawSectionSafety();
    DrawSectionTest();
    DrawSectionDiagnostics();
    ImGui::Spacing();
    PluginUi::Hint("Originally created by 1k4ru5g3. Maintained by POEFixer.");
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionTrigger() {
    Ui::BeginCard("##cardTrigger");
    Ui::Heading(ICON_FA_BOLT, "Automatic toggle");
    Ui::Hint("Takes your belt off and puts it back on: opens the inventory, clicks the belt slot twice and closes "
             "the inventory again. Runs only while the game window is in front and the POEFixer menu is closed.");
    const Ui::LabelColumn col{ "Automatic toggle", "Trigger", "Buff base name", "Status" };

    col.RowNoWidth("Automatic toggle");
    if (ImGui::Checkbox("##auto", &m_settings.autoTrigger)) {
        m_pending = false;
        m_walkers.Clear();
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip("Off: the belt is only toggled by the test key or the Test button.");

    ImGui::BeginDisabled(!m_settings.autoTrigger);
    col.Row("Trigger");
    if (Ui::Combo("##trigger", m_settings.triggerMode, kTriggerItems, 2)) {
        m_pending = false;
        m_walkers.Clear();
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip("Walker monster: a rare or unique monster with the Shroud Walker or\n"
            "Shade Walker modifier dies near you (configure below).\n"
            "Stolen-modifier buff: a new buff named like stolen_mods_buff_3 appears\n"
            "on your character.");

    const bool buffMode = static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::StolenBuff;
    ImGui::BeginDisabled(!buffMode);
    col.Row("Buff base name");
    if (Ux::InputStringMax("##buffBase", "stolen_mods_buff", m_settings.stolenBuffBase, kMaxKeywordLen)) {
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip("The buff's internal name without its trailing _number. A buff counts\n"
            "when it is this name, an underscore and digits only.\n"
            "Diagnostics -> Write my buffs to the log shows the exact names.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    col.RowNoWidth("Status");
    if (!m_settings.autoTrigger) {
        Ui::Hint("Automatic toggle is off.");
    } else if (!ctx()->Game.IsInGame()) {
        Ui::Hint("Waiting until you are in an area.");
    } else if (m_pending) {
        Ux::ColoredWrapped(Ui::Colors().Warning, "Triggered: waiting for the cooldown or for the game window.");
    } else if (buffMode) {
        Ui::Hint("Watching your buffs.");
    } else {
        char line[96];
        std::snprintf(line, sizeof(line), "Watching: %zu Walker(s) tracked nearby.", m_walkers.Count());
        Ui::Hint(line);
    }
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionWalkers() {
    Ui::BeginCard("##cardWalkers");
    Ui::Heading(ICON_FA_SKULL, "Walker detection");
    const bool active = m_settings.autoTrigger && static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::WalkerDeath;
    ImGui::BeginDisabled(!active);
    const Ui::LabelColumn col{ "Rare and unique only", "Read monster modifiers", "Read monster buffs", "Vanished Walkers",
                               "Scan every", "Scan distance", "Walker name 1", "Walker name 2" };

    col.RowNoWidth("Rare and unique only");
    if (ImGui::Checkbox("##rare", &m_settings.onlyRareOrUnique)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip("Ignore normal and magic monsters. Walker modifiers come on rare and\nunique monsters, so this saves work.");

    col.RowNoWidth("Read monster modifiers");
    if (ImGui::Checkbox("##mods", &m_settings.checkMonsterMods)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip("Recognise Walkers by their modifiers (recommended). Each monster's\nmodifiers are read once.");

    col.RowNoWidth("Read monster buffs");
    if (ImGui::Checkbox("##mbuffs", &m_settings.checkMonsterBuffs)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip("Also look for the Walker names in monster buffs. Costs more on every\nscan; only turn it on if modifiers do not find them.");

    col.RowNoWidth("Vanished Walkers");
    if (ImGui::Checkbox("Count as killed###vanish", &m_settings.vanishCountsAsKill)) MarkDirty();
    Ui::Tip("A tracked Walker that disappears while alive counts as killed.\n"
            "Can fire when a monster despawns without dying; keep it off unless\n"
            "kills are missed.");

    col.Row("Scan every");
    if (ImGui::SliderInt("##scan", &m_settings.scanIntervalMs, kMinScanMs, kMaxScanMs, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip("How often monsters are checked. 200 ms reacts quickly; raise it if the\noverlay feels slow in big packs.");

    col.Row("Scan distance");
    if (ImGui::SliderFloat("##dist", &m_settings.maxScanDistance, kMinDistance, kMaxDistance, "%.0f", ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip("How far from you a Walker is noticed, in world units. A Walker that is\nalready tracked is followed at any distance.");

    col.Row("Walker name 1");
    if (Ux::InputStringMax("##kwA", "Shroud Walker", m_settings.keywordA, kMaxKeywordLen)) { ApplyKeywords(); MarkDirty(); }
    Ui::Tip("Text found in the modifier's name or id (any case). An empty field is\nignored. The game ids of both Walker modifiers are always recognised.");
    col.Row("Walker name 2");
    if (Ux::InputStringMax("##kwB", "Shade Walker", m_settings.keywordB, kMaxKeywordLen)) { ApplyKeywords(); MarkDirty(); }
    ImGui::EndDisabled();
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionBelt() {
    Ui::BeginCard("##cardBelt");
    Ui::Heading(ICON_FA_HAND_POINTER, "Belt slot");
    const Ui::LabelColumn col{ "Find automatically", "Detection", "Manual position", "Inventory key" };

    col.RowNoWidth("Find automatically");
    if (ImGui::Checkbox("##autoBelt", &m_settings.autoBeltDetection)) MarkDirty();
    Ui::Tip("Find the belt slot on screen from the open inventory (recommended).\n"
            "It also checks that the belt is back on afterwards and leaves an\n"
            "inventory that was already open as it was.\n"
            "Off: always click the manual position.");

    col.RowNoWidth("Detection");
    if (!m_beltStatus.known) {
        Ui::Hint(ctx()->Game.IsInGame() ? "No belt slot information from the game yet." : "Not in an area.");
    } else if (!m_beltStatus.visible) {
        Ui::Hint("Open your inventory to let the plugin see the belt slot.");
    } else if (!m_beltStatus.equipped) {
        Ux::ColoredWrapped(Ui::Colors().Warning, "The belt slot is empty.");
    } else {
        const std::string found = m_beltStatus.item.empty() ? "Belt found." : "Belt found: " + m_beltStatus.item;
        Ux::ColoredWrapped(Ui::Colors().Success, found.c_str());
    }

    col.RowNoWidth("Manual position");
    if (m_settings.haveManualPoint)
        ImGui::Text("%d, %d", m_settings.manualX, m_settings.manualY);
    else
        ImGui::TextDisabled("not set");
    const char* pickLabel = m_capturing ? "Hover the belt slot...###pickPos" : ICON_FA_CROSSHAIRS " Pick (3 s)###pickPos";
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(pickLabel));
    ImGui::BeginDisabled(m_capturing);
    if (Ui::SubtleButton(pickLabel)) {
        m_capturing = true;
        m_captureAt = Clock::now() + 3s;
    }
    ImGui::EndDisabled();
    Ui::Tip("Click, then within 3 seconds move the mouse over your belt slot (open\n"
            "the inventory first). The position is saved relative to the game window.\n"
            "Used when automatic detection is off, or when the game gives no\n"
            "belt slot information. Never clicked while the game reports the\n"
            "inventory closed.");
    const char* clearLabel = ICON_FA_ERASER " Clear###clearPos";
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(clearLabel));
    ImGui::BeginDisabled(!m_settings.haveManualPoint);
    if (Ui::SubtleButton(clearLabel)) {
        m_settings.haveManualPoint = false;
        m_settings.manualX = m_settings.manualY = 0;
        m_settings.manualIsScreen = false;
        MarkDirty();
    }
    ImGui::EndDisabled();

    col.RowNoWidth("Inventory key");
    KeyField("##invKey", m_settings.inventoryKey,
             "The key that opens your inventory in the game (I unless you changed it).\n"
             "Click, then press the key; Esc cancels.");
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionSafety() {
    Ui::BeginCard("##cardSafety");
    Ui::Heading(ICON_FA_SHIELD_HALVED, "Safety and timing");
    const Ui::LabelColumn col{ "Not in town or hideout", "Block my input", "Step delay", "Cooldown" };

    col.RowNoWidth("Not in town or hideout");
    if (ImGui::Checkbox("##town", &m_settings.blockTownHideout)) MarkDirty();
    Ui::Tip("Never toggle the belt in a town or hideout.");

    col.RowNoWidth("Block my input");
    if (ImGui::Checkbox("##block", &m_settings.blockHumanInput)) MarkDirty();
    Ui::Tip("While the sequence runs (well under a second with default timing) your\n"
            "own mouse and keyboard are ignored so a stray click cannot interfere.\n"
            "Esc always works and cancels the sequence.");

    col.Row("Step delay");
    if (ImGui::SliderInt("##delay", &m_settings.delayMs, kMinDelayMs, kMaxDelayMs, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip("Pause after opening the inventory, before each click and before closing.\n"
            "Raise it if the clicks happen before the game reacts (high ping).");

    col.Row("Cooldown");
    int cooldownTenths = (m_settings.cooldownMs + 50) / 100;
    if (ImGui::SliderInt("##cooldown", &cooldownTenths, kMinCooldownMs / 100, kMaxCooldownMs / 100, "", ImGuiSliderFlags_AlwaysClamp)) {
        m_settings.cooldownMs = cooldownTenths * 100;
        MarkDirty();
    }
    // Draw the value as seconds over the slider (the format string cannot divide).
    {
        char v[32];
        std::snprintf(v, sizeof(v), "%.1f s", static_cast<float>(m_settings.cooldownMs) / 1000.0f);
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const ImVec2 ts = ImGui::CalcTextSize(v);
        ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor((mn.x + mx.x - ts.x) * 0.5f), std::floor((mn.y + mx.y - ts.y) * 0.5f)),
                                            ImGui::GetColorU32(ImGuiCol_Text), v);
    }
    Ui::Tip("Shortest time between two automatic toggles. A trigger during the\ncooldown waits for it (up to 10 seconds).");
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionTest() {
    Ui::BeginCard("##cardTest");
    Ui::Heading(ICON_FA_CIRCLE_PLAY, "Test");
    const Ui::LabelColumn col{ "Test key", "Key", "Run once", "On-screen messages" };

    col.RowNoWidth("Test key");
    if (ImGui::Checkbox("##testKeyOn", &m_settings.testHotkeyEnabled)) MarkDirty();
    Ui::Tip("Pressing the key in game toggles the belt once (same safety rules).");

    ImGui::BeginDisabled(!m_settings.testHotkeyEnabled);
    col.RowNoWidth("Key");
    KeyField("##testKey", m_settings.testHotkey,
             "Pressed in game with the menu closed, it toggles the belt once.\n"
             "Click, then press the key; Esc cancels.");
    ImGui::EndDisabled();
    if (m_settings.testHotkeyEnabled && m_settings.testHotkey == m_settings.inventoryKey)
        Ux::ColoredWrapped(Ui::Colors().Warning, "The test key is the inventory key; choose another one.");

    col.RowNoWidth("Run once");
    const bool running = m_step != Step::Idle;
    ImGui::BeginDisabled(running || m_testPending);
    if (ImGui::Button(m_testPending ? "Starting in 3 s...###runTest" : ICON_FA_CIRCLE_PLAY " Run test in 3 s###runTest")) {
        m_testPending = true;
        m_testAt = Clock::now() + 3s;
    }
    ImGui::EndDisabled();
    Ui::Tip("Starts one toggle 3 seconds from now. Close the POEFixer menu and\nclick into the game before it starts.");
    const char* stopLabel = ICON_FA_STOP " Stop###stop";
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(stopLabel));
    ImGui::BeginDisabled(!running && !m_testPending);
    if (Ui::SubtleButton(stopLabel)) {
        m_testPending = false;
        if (running) Stop("Stopped from the settings.", false);
    }
    ImGui::EndDisabled();

    col.RowNoWidth("On-screen messages");
    if (ImGui::Checkbox("##onScreen", &m_settings.showOnScreen)) MarkDirty();
    Ui::Tip("A small note at the top of the screen while the belt is being swapped,\nduring the 3-second countdowns and for a moment after.");

    Ux::Indent(col);
    if (m_statusWarning) Ux::ColoredWrapped(Ui::Colors().Warning, m_status.c_str());
    else Ui::Hint(m_status.c_str());
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionDiagnostics() {
    if (Ui::BeginDiagnostics("Swap step, the last belt and Walker seen, the settings file and a dump of your buffs.")) {
        static const char* kStepNames[] = { "Idle", "Checking the inventory", "Opening the inventory", "Opening the inventory",
                                            "Waiting for the inventory", "Finding the belt slot", "Moving to the belt",
                                            "Taking the belt off", "Taking the belt off", "Waiting", "Putting the belt on",
                                            "Putting the belt on", "Checking the belt", "Closing the inventory",
                                            "Closing the inventory", "Finishing" };
        const Ui::LabelColumn col{ "State", "Last belt", "Last Walker", "Tracked Walkers", "Settings file" };
        static_assert(sizeof(kStepNames) / sizeof(kStepNames[0]) == static_cast<size_t>(Step::WaitClose) + 1);
        col.RowNoWidth("State");
        ImGui::TextUnformatted(kStepNames[static_cast<int>(m_step)]);
        col.RowNoWidth("Last belt");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(m_lastBelt.c_str());
        ImGui::PopTextWrapPos();
        col.RowNoWidth("Last Walker");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(m_lastWalker.empty() ? "none seen yet" : m_lastWalker.c_str());
        ImGui::PopTextWrapPos();
        col.RowNoWidth("Tracked Walkers");
        ImGui::Text("%zu%s", m_walkers.Count(), m_pending ? " (trigger waiting)" : "");
        col.RowNoWidth("Settings file");
        ImGui::TextDisabled("config/settings.json");
        const char* openLabel = ICON_FA_FOLDER_OPEN " Open folder###openCfg";
        Ux::SameLineOrWrap(col, Ui::ButtonWidth(openLabel));
        if (Ui::SubtleButton(openLabel)) OpenFolder(DirectoryPath() / L"config");
        Ux::Indent(col);
        if (Ui::SubtleButton(ICON_FA_FILE_LINES " Write my buffs to the log###dump")) DumpPlayerBuffs();
        Ui::Tip("Writes every buff on your character to the POEFixer log, marking the\nstolen-modifier ones. Useful to check the buff base name.");
        Ui::EndDiagnostics();
    }
    ImGui::Spacing();
}

} // namespace BeltToggle

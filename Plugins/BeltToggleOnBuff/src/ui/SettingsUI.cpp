// Belt Toggle On Buff — the plugin's tab in the host's Plugins window.
// Cards: Automatic toggle, Walker detection, Belt slot, Safety and timing,
// Test, and a collapsed Diagnostics card. Every text is a key of lang/en.json.
#include "../BeltTogglePlugin.h"

#include "../../../../POEFixer/imgui/IconsFontAwesome6.h"
#include "SettingsExtras.h"

#include <shellapi.h>

#include <cmath>
#include <string>

namespace BeltToggle {
namespace {

using namespace std::chrono_literals;
namespace Ui = PluginUi;
namespace Ux = UiExtra;

constexpr const char* kTriggerItems[] = { I18n::Key("trigger_walker_dies"), I18n::Key("trigger_stolen_buff") };

void OpenFolder(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool IsModifierVk(int vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

// "<icon> <text>###<id>": a button whose id does not change with its text.
std::string IconLabel(const char* icon, const char* text, const char* id) {
    return std::string(icon) + " " + text + "###" + id;
}

// A Walker name field. While the stored text is the shipped English default it is shown in the
// program language (display only: matching uses the stored text and the modifiers' game ids),
// and typing that shown text back stores the English default again.
bool WalkerNameField(const char* id, std::string& value, const std::string& englishDefault, const char* shownDefault) {
    std::string shown = value == englishDefault ? std::string(shownDefault) : value;
    if (!Ux::InputStringMax(id, shownDefault, shown, kMaxKeywordLen)) return false;
    value = shown == shownDefault ? englishDefault : shown;
    return true;
}

} // namespace

// ---- key fields ----------------------------------------------------------------

bool BeltTogglePlugin::KeyField(const char* id, int& vk, const char* tip) {
    int captured = vk;
    if (!Ui::HotkeyCapture(id, &captured, tip, false)) return false;
    // The sequence presses this key through the keyboard: a mouse button or a
    // lone Ctrl / Shift / Alt cannot open the inventory or start the test.
    if (captured < 0x08 || IsModifierVk(captured)) {
        m_status = LocText{ I18n::Key("status_choose_keyboard_key") };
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

    if (m_saveError) Ux::ColoredWrapped(Ui::Colors().Warning, I18n::Tr(m_saveError));
    if (m_loadOrigin == LoadOrigin::Legacy) Ui::Hint(I18n::Tr("notice_settings_imported"));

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
    const char* autoToggle = I18n::Tr("trigger_auto");
    const char* trigger = I18n::Tr("trigger_mode");
    const char* buffBase = I18n::Tr("trigger_buff_base");
    const char* status = I18n::Tr("trigger_status");
    Ui::Heading(ICON_FA_BOLT, autoToggle);
    Ui::Hint(I18n::Tr("trigger_hint"));
    const Ui::LabelColumn col{ autoToggle, trigger, buffBase, status };

    col.RowNoWidth(autoToggle);
    if (ImGui::Checkbox("##auto", &m_settings.autoTrigger)) {
        m_pending = false;
        m_walkers.Clear();
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip(I18n::Tr("trigger_auto_tip"));

    ImGui::BeginDisabled(!m_settings.autoTrigger);
    col.Row(trigger);
    const char* triggerItems[] = { I18n::Tr(kTriggerItems[0]), I18n::Tr(kTriggerItems[1]) };
    if (Ui::Combo("##trigger", m_settings.triggerMode, triggerItems, 2)) {
        m_pending = false;
        m_walkers.Clear();
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip(I18n::Tr("trigger_mode_tip"));

    const bool buffMode = static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::StolenBuff;
    ImGui::BeginDisabled(!buffMode);
    col.Row(buffBase);
    if (Ux::InputStringMax("##buffBase", "stolen_mods_buff", m_settings.stolenBuffBase, kMaxKeywordLen)) {
        m_stolenBuff.Reset();
        MarkDirty();
    }
    Ui::Tip(I18n::Tr("trigger_buff_base_tip"));
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    col.RowNoWidth(status);
    if (!m_settings.autoTrigger) {
        Ui::Hint(I18n::Tr("trigger_status_off"));
    } else if (!ctx()->Game.IsInGame()) {
        Ui::Hint(I18n::Tr("trigger_status_not_in_area"));
    } else if (m_pending) {
        Ux::ColoredWrapped(Ui::Colors().Warning, I18n::Tr("trigger_status_pending"));
    } else if (buffMode) {
        Ui::Hint(I18n::Tr("trigger_status_buffs"));
    } else {
        Ui::Hint(I18n::TrF("trigger_status_walkers", { { "count", Num("%zu", m_walkers.Count()) } }).c_str());
    }
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionWalkers() {
    Ui::BeginCard("##cardWalkers");
    Ui::Heading(ICON_FA_SKULL, I18n::Tr("walkers_heading"));
    const bool active = m_settings.autoTrigger && static_cast<TriggerMode>(m_settings.triggerMode) == TriggerMode::WalkerDeath;
    ImGui::BeginDisabled(!active);
    const char* rare = I18n::Tr("walkers_rare_only");
    const char* mods = I18n::Tr("walkers_read_mods");
    const char* buffs = I18n::Tr("walkers_read_buffs");
    const char* vanished = I18n::Tr("walkers_vanished");
    const char* scanEvery = I18n::Tr("walkers_scan_every");
    const char* scanDistance = I18n::Tr("walkers_scan_distance");
    const char* name1 = I18n::Tr("walkers_name_1");
    const char* name2 = I18n::Tr("walkers_name_2");
    const Ui::LabelColumn col{ rare, mods, buffs, vanished, scanEvery, scanDistance, name1, name2 };

    col.RowNoWidth(rare);
    if (ImGui::Checkbox("##rare", &m_settings.onlyRareOrUnique)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip(I18n::Tr("walkers_rare_only_tip"));

    col.RowNoWidth(mods);
    if (ImGui::Checkbox("##mods", &m_settings.checkMonsterMods)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip(I18n::Tr("walkers_read_mods_tip"));

    col.RowNoWidth(buffs);
    if (ImGui::Checkbox("##mbuffs", &m_settings.checkMonsterBuffs)) { m_markerMemo.clear(); MarkDirty(); }
    Ui::Tip(I18n::Tr("walkers_read_buffs_tip"));

    col.RowNoWidth(vanished);
    if (ImGui::Checkbox(I18n::TrId("walkers_count_as_killed"), &m_settings.vanishCountsAsKill)) MarkDirty();
    Ui::Tip(I18n::Tr("walkers_vanished_tip"));

    col.Row(scanEvery);
    if (ImGui::SliderInt("##scan", &m_settings.scanIntervalMs, kMinScanMs, kMaxScanMs,
                         UnitFormat(I18n::Tr("unit_ms"), "%d").c_str(), ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip(I18n::Tr("walkers_scan_every_tip"));

    col.Row(scanDistance);
    if (ImGui::SliderFloat("##dist", &m_settings.maxScanDistance, kMinDistance, kMaxDistance, "%.0f", ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip(I18n::Tr("walkers_scan_distance_tip"));

    const Settings defaults;
    col.Row(name1);
    if (WalkerNameField("##kwA", m_settings.keywordA, defaults.keywordA, I18n::Tr("walkers_default_name_1"))) {
        ApplyKeywords();
        MarkDirty();
    }
    Ui::Tip(I18n::Tr("walkers_name_tip"));
    col.Row(name2);
    if (WalkerNameField("##kwB", m_settings.keywordB, defaults.keywordB, I18n::Tr("walkers_default_name_2"))) {
        ApplyKeywords();
        MarkDirty();
    }
    ImGui::EndDisabled();
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionBelt() {
    Ui::BeginCard("##cardBelt");
    Ui::Heading(ICON_FA_HAND_POINTER, I18n::Tr("belt_heading"));
    const char* findAuto = I18n::Tr("belt_find_auto");
    const char* detection = I18n::Tr("belt_detection");
    const char* manual = I18n::Tr("belt_manual_position");
    const char* inventoryKey = I18n::Tr("belt_inventory_key");
    const Ui::LabelColumn col{ findAuto, detection, manual, inventoryKey };

    col.RowNoWidth(findAuto);
    if (ImGui::Checkbox("##autoBelt", &m_settings.autoBeltDetection)) MarkDirty();
    Ui::Tip(I18n::Tr("belt_find_auto_tip"));

    col.RowNoWidth(detection);
    if (!m_beltStatus.known) {
        Ui::Hint(ctx()->Game.IsInGame() ? I18n::Tr("belt_status_no_information") : I18n::Tr("belt_status_not_in_area"));
    } else if (!m_beltStatus.visible) {
        Ui::Hint(I18n::Tr("belt_status_open_inventory"));
    } else if (!m_beltStatus.equipped) {
        Ux::ColoredWrapped(Ui::Colors().Warning, I18n::Tr("belt_status_empty"));
    } else {
        const std::string found = m_beltStatus.item.empty()
                                      ? std::string(I18n::Tr("belt_status_found"))
                                      : I18n::TrF("belt_status_found_item", { { "item", m_beltStatus.item } });
        Ux::ColoredWrapped(Ui::Colors().Success, found.c_str());
    }

    col.RowNoWidth(manual);
    if (m_settings.haveManualPoint)
        ImGui::Text("%d, %d", m_settings.manualX, m_settings.manualY);
    else
        ImGui::TextDisabled("%s", I18n::Tr("belt_not_set"));
    const std::string pickLabel = m_capturing ? std::string(I18n::Tr("belt_pick_hover")) + "###pickPos"
                                              : IconLabel(ICON_FA_CROSSHAIRS, I18n::Tr("belt_pick"), "pickPos");
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(pickLabel.c_str()));
    ImGui::BeginDisabled(m_capturing);
    if (Ui::SubtleButton(pickLabel.c_str())) {
        m_capturing = true;
        m_captureAt = Clock::now() + 3s;
    }
    ImGui::EndDisabled();
    Ui::Tip(I18n::Tr("belt_pick_tip"));
    const std::string clearLabel = IconLabel(ICON_FA_ERASER, I18n::Tr("belt_clear"), "clearPos");
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(clearLabel.c_str()));
    ImGui::BeginDisabled(!m_settings.haveManualPoint);
    if (Ui::SubtleButton(clearLabel.c_str())) {
        m_settings.haveManualPoint = false;
        m_settings.manualX = m_settings.manualY = 0;
        m_settings.manualIsScreen = false;
        MarkDirty();
    }
    ImGui::EndDisabled();

    col.RowNoWidth(inventoryKey);
    KeyField("##invKey", m_settings.inventoryKey, I18n::Tr("belt_inventory_key_tip"));
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionSafety() {
    Ui::BeginCard("##cardSafety");
    Ui::Heading(ICON_FA_SHIELD_HALVED, I18n::Tr("safety_heading"));
    const char* town = I18n::Tr("safety_not_in_town");
    const char* block = I18n::Tr("safety_block_input");
    const char* delay = I18n::Tr("safety_step_delay");
    const char* cooldown = I18n::Tr("safety_cooldown");
    const Ui::LabelColumn col{ town, block, delay, cooldown };

    col.RowNoWidth(town);
    if (ImGui::Checkbox("##town", &m_settings.blockTownHideout)) MarkDirty();
    Ui::Tip(I18n::Tr("safety_not_in_town_tip"));

    col.RowNoWidth(block);
    if (ImGui::Checkbox("##block", &m_settings.blockHumanInput)) MarkDirty();
    Ui::Tip(I18n::Tr("safety_block_input_tip"));

    col.Row(delay);
    if (ImGui::SliderInt("##delay", &m_settings.delayMs, kMinDelayMs, kMaxDelayMs,
                         UnitFormat(I18n::Tr("unit_ms"), "%d").c_str(), ImGuiSliderFlags_AlwaysClamp))
        MarkDirty();
    Ui::Tip(I18n::Tr("safety_step_delay_tip"));

    col.Row(cooldown);
    int cooldownTenths = (m_settings.cooldownMs + 50) / 100;
    if (ImGui::SliderInt("##cooldown", &cooldownTenths, kMinCooldownMs / 100, kMaxCooldownMs / 100, "", ImGuiSliderFlags_AlwaysClamp)) {
        m_settings.cooldownMs = cooldownTenths * 100;
        MarkDirty();
    }
    // Draw the value as seconds over the slider (the format string cannot divide).
    {
        const std::string v =
            I18n::TrF("unit_seconds", { { "value", Num("%.1f", static_cast<float>(m_settings.cooldownMs) / 1000.0f) } });
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const ImVec2 ts = ImGui::CalcTextSize(v.c_str());
        ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor((mn.x + mx.x - ts.x) * 0.5f), std::floor((mn.y + mx.y - ts.y) * 0.5f)),
                                            ImGui::GetColorU32(ImGuiCol_Text), v.c_str());
    }
    Ui::Tip(I18n::Tr("safety_cooldown_tip"));
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionTest() {
    Ui::BeginCard("##cardTest");
    Ui::Heading(ICON_FA_CIRCLE_PLAY, I18n::Tr("test_heading"));
    const char* testKey = I18n::Tr("test_key_enabled");
    const char* key = I18n::Tr("test_key");
    const char* runOnce = I18n::Tr("test_run_once");
    const char* onScreen = I18n::Tr("test_on_screen");
    const Ui::LabelColumn col{ testKey, key, runOnce, onScreen };

    col.RowNoWidth(testKey);
    if (ImGui::Checkbox("##testKeyOn", &m_settings.testHotkeyEnabled)) MarkDirty();
    Ui::Tip(I18n::Tr("test_key_enabled_tip"));

    ImGui::BeginDisabled(!m_settings.testHotkeyEnabled);
    col.RowNoWidth(key);
    KeyField("##testKey", m_settings.testHotkey, I18n::Tr("test_key_tip"));
    ImGui::EndDisabled();
    if (m_settings.testHotkeyEnabled && m_settings.testHotkey == m_settings.inventoryKey)
        Ux::ColoredWrapped(Ui::Colors().Warning, I18n::Tr("test_key_is_inventory_key"));

    col.RowNoWidth(runOnce);
    const bool running = m_step != Step::Idle;
    ImGui::BeginDisabled(running || m_testPending);
    const std::string runLabel = m_testPending ? std::string(I18n::Tr("test_starting")) + "###runTest"
                                               : IconLabel(ICON_FA_CIRCLE_PLAY, I18n::Tr("test_run"), "runTest");
    if (ImGui::Button(runLabel.c_str())) {
        m_testPending = true;
        m_testAt = Clock::now() + 3s;
    }
    ImGui::EndDisabled();
    Ui::Tip(I18n::Tr("test_run_tip"));
    const std::string stopLabel = IconLabel(ICON_FA_STOP, I18n::Tr("test_stop"), "stop");
    Ux::SameLineOrWrap(col, Ui::ButtonWidth(stopLabel.c_str()));
    ImGui::BeginDisabled(!running && !m_testPending);
    if (Ui::SubtleButton(stopLabel.c_str())) {
        m_testPending = false;
        if (running) Stop(LocText{ I18n::Key("status_stopped_from_settings") }, false);
    }
    ImGui::EndDisabled();

    col.RowNoWidth(onScreen);
    if (ImGui::Checkbox("##onScreen", &m_settings.showOnScreen)) MarkDirty();
    Ui::Tip(I18n::Tr("test_on_screen_tip"));

    Ux::Indent(col);
    const std::string statusText = Render(m_status);
    if (m_statusWarning) Ux::ColoredWrapped(Ui::Colors().Warning, statusText.c_str());
    else Ui::Hint(statusText.c_str());
    Ui::EndCard();
    ImGui::Spacing();
}

void BeltTogglePlugin::DrawSectionDiagnostics() {
    if (Ui::BeginDiagnostics(I18n::Tr("diag_tip"))) {
        static constexpr const char* kStepNames[] = {
            I18n::Key("step_idle"), I18n::Key("step_checking_inventory"), I18n::Key("step_opening_inventory"),
            I18n::Key("step_opening_inventory"), I18n::Key("step_waiting_inventory"), I18n::Key("step_finding_slot"),
            I18n::Key("step_moving_to_belt"), I18n::Key("step_taking_off"), I18n::Key("step_taking_off"),
            I18n::Key("step_waiting"), I18n::Key("step_putting_on"), I18n::Key("step_putting_on"),
            I18n::Key("step_checking_belt"), I18n::Key("step_closing_inventory"), I18n::Key("step_closing_inventory"),
            I18n::Key("step_finishing") };
        static_assert(sizeof(kStepNames) / sizeof(kStepNames[0]) == static_cast<size_t>(Step::WaitClose) + 1);
        const char* state = I18n::Tr("diag_state");
        const char* lastBelt = I18n::Tr("diag_last_belt");
        const char* lastWalker = I18n::Tr("diag_last_walker");
        const char* tracked = I18n::Tr("diag_tracked_walkers");
        const char* settingsFile = I18n::Tr("diag_settings_file");
        const Ui::LabelColumn col{ state, lastBelt, lastWalker, tracked, settingsFile };
        col.RowNoWidth(state);
        ImGui::TextUnformatted(I18n::Tr(kStepNames[static_cast<int>(m_step)]));
        col.RowNoWidth(lastBelt);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(Render(m_lastBelt).c_str());
        ImGui::PopTextWrapPos();
        col.RowNoWidth(lastWalker);
        const std::string walker = m_lastWalker.Empty() ? std::string(I18n::Tr("diag_none_seen")) : Render(m_lastWalker);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(walker.c_str());
        ImGui::PopTextWrapPos();
        col.RowNoWidth(tracked);
        ImGui::Text("%zu", m_walkers.Count());
        if (m_pending) {
            ImGui::SameLine();
            ImGui::TextUnformatted(I18n::Tr("diag_trigger_waiting"));
        }
        col.RowNoWidth(settingsFile);
        ImGui::TextDisabled("config/settings.json");
        const std::string openLabel = IconLabel(ICON_FA_FOLDER_OPEN, I18n::Tr("diag_open_folder"), "openCfg");
        Ux::SameLineOrWrap(col, Ui::ButtonWidth(openLabel.c_str()));
        if (Ui::SubtleButton(openLabel.c_str())) OpenFolder(DirectoryPath() / L"config");
        Ux::Indent(col);
        if (Ui::SubtleButton(IconLabel(ICON_FA_FILE_LINES, I18n::Tr("diag_dump_buffs"), "dump").c_str())) DumpPlayerBuffs();
        Ui::Tip(I18n::Tr("diag_dump_buffs_tip"));
        Ui::EndDiagnostics();
    }
    ImGui::Spacing();
}

} // namespace BeltToggle

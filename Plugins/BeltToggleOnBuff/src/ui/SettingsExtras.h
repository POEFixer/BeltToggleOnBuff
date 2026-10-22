// The few settings-tab helpers the SDK kit (POEFixer/plugin_sdk/PluginUi.h)
// does not have: a row continuation in a label column, wrap-if-it-does-not-fit
// for button rows, coloured wrapped text, a length-capped text field and a
// folding heading. Everything else comes from PluginUi.
#pragma once

#include "../../../../POEFixer/plugin_sdk/PluginUi.h"

#include <cstdio>
#include <string>

namespace BeltToggle::UiExtra {

// Starts a row without a label: the cursor goes to the column's control edge.
inline void Indent(const PluginUi::LabelColumn& col) { col.RowNoWidth(""); }

// Next item on the same line when it fits, else on a new line at the column's
// control edge.
inline void SameLineOrWrap(const PluginUi::LabelColumn& col, float itemWidth) {
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < itemWidth) {
        ImGui::NewLine();
        Indent(col);
    }
}

// Text in a colour, wrapped at the region edge (warnings, confirmations).
inline void ColoredWrapped(const ImVec4& color, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text ? text : "");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

// PluginUi::InputString, cut to maxLen bytes after an edit.
inline bool InputStringMax(const char* id, const char* hint, std::string& text, size_t maxLen) {
    const bool changed = PluginUi::InputString(id, hint, text);
    if (changed && text.size() > maxLen) text.resize(maxLen);
    return changed;
}

// A heading that folds the rest of its card (closed until clicked): the
// accent title with an arrow and no filled bar, so it stays inside the card's
// padding like PluginUi::Heading. Returns true while open.
inline bool CollapsibleHeading(const char* icon, const char* title, const char* id) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s  %s###%s", icon ? icon : "", title ? title : "", id ? id : "");
    ImGui::PushStyleColor(ImGuiCol_Text, PluginUi::Colors().Accent);
    const bool open = ImGui::TreeNodeEx(buf, ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
    ImGui::PopStyleColor();
    return open;
}

} // namespace BeltToggle::UiExtra

/*
	Copyright 2019 flyinghead
	Portions Copyright 2026 The Hollycast Authors

	This file is part of reicast.

    reicast is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    reicast is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with reicast.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "gui_font.h"
#include "gui_util.h"
#include "types.h"
#include "stdclass.h"
#include "oslib/oslib.h"
#include "oslib/directory.h"
#include "oslib/storage.h"
#include "oslib/http_client.h"
#include "oslib/i18n.h"
#include "imgui_driver.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "stdclass.h"
#include "rend/osd.h"
#include <nowide/utf/utf.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <string>
#include <string_view>
#include <vector>
#include "IconsFontAwesome6.h"

using namespace i18n;

static std::string select_current_directory = "**home**";
static std::vector<hostfs::FileInfo> subfolders;
static std::vector<hostfs::FileInfo> folderFiles;
bool subfolders_read;

extern int insetLeft, insetRight, insetTop, insetBottom;
void error_popup();

namespace hostfs
{
	bool operator<(const FileInfo& a, const FileInfo& b) {
		return locale()(a.name, b.name);
	}
}

void select_file_popup(const char *prompt, StringCallback callback,
		bool selectFile, const std::string& selectExtension)
{
	fullScreenWindow(true);
	ImguiStyleVar _(ImGuiStyleVar_WindowRounding, 0);
	ImguiStyleVar _1(ImGuiStyleVar_FramePadding, ImVec2(4, 3)); // default

	if (ImGui::BeginPopup(prompt, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize ))
	{
		static std::string error_message;

		if (select_current_directory == "**home**")
			select_current_directory = hostfs::storage().getDefaultDirectory();

		if (!subfolders_read)
		{
			subfolders.clear();
            folderFiles.clear();
			error_message.clear();

			try {
				for (const hostfs::FileInfo& entry : hostfs::storage().listContent(select_current_directory))
				{
					if (entry.isDirectory)
					{
						subfolders.push_back(entry);
					}
					else
					{
						std::string extension = get_file_extension(entry.name);
						if (selectFile)
						{
							if (extension == selectExtension)
								folderFiles.push_back(entry);
						}
						else if (extension == "zip" || extension == "7z" || extension == "chd"
								|| extension == "gdi" || extension == "cdi" || extension == "cue"
								|| (!config::HideLegacyNaomiRoms
										&& (extension == "bin" || extension == "dat")))
							folderFiles.push_back(entry);
					}
				}
			} catch (const hostfs::StorageException& e) {
				error_message = e.what();
			}

			std::sort(subfolders.begin(), subfolders.end());
			std::sort(folderFiles.begin(), folderFiles.end());
			subfolders_read = true;
		}
		if (prompt != nullptr) {
			ImguiStyleVar _(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.f, 0.5f)); // Left
			ImguiStyleVar _1(ImGuiStyleVar_DisabledAlpha, 1.0f);
			ImGui::BeginDisabled();
			ImGui::PushFont(nullptr, uiLargeFontSize());
			ImGui::ButtonEx(prompt, ImVec2(-1, 0));
			ImGui::PopFont();
			ImGui::EndDisabled();
		}
		std::string title;
		if (!error_message.empty())
			title = error_message;
		else if (select_current_directory.empty())
			title = T("Storage");
		else
			title = select_current_directory;

		ImGui::Text("%s", title.c_str());
		ImGui::BeginChild(ImGui::GetID("dir_list"), ImVec2(0, - uiScaled(30) - ImGui::GetStyle().ItemSpacing.y),
				ImGuiChildFlags_Borders, ImGuiWindowFlags_DragScrolling | ImGuiChildFlags_NavFlattened);
		{
			ImguiStyleVar _(ImGuiStyleVar_ItemSpacing, ScaledVec2(8, 20));

			if (!select_current_directory.empty() && select_current_directory != "/")
			{
				if (ImGui::Selectable(T(".. Up to Parent Folder")))
				{
					subfolders_read = false;
					select_current_directory = hostfs::storage().getParentPath(select_current_directory);
				}
			}

			for (const auto& entry : subfolders)
			{
				if (ImGui::Selectable(entry.name.c_str()))
				{
					subfolders_read = false;
					select_current_directory = entry.path;
				}
			}
			ImguiStyleColor _1(ImGuiCol_Text, { 1, 1, 1, selectFile ? 1.f : 0.3f });
			for (const auto& entry : folderFiles)
			{
				if (selectFile)
				{
					if (ImGui::Selectable(entry.name.c_str()))
					{
						subfolders_read = false;
						if (callback(false, entry.path))
							ImGui::CloseCurrentPopup();
					}
				}
				else
				{
					ImGui::Text("%s", entry.name.c_str());
				}
			}
			scrollWhenDraggingOnVoid();
			windowDragScroll();
		}
		ImGui::EndChild();
		if (!selectFile)
		{
			if (ImGui::Button(T("Select Current Folder"), ScaledVec2(0, 30)))
			{
				if (callback(false, select_current_directory))
				{
					subfolders_read = false;
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SameLine();
		}
		if (ImGui::Button(T("Cancel"), ScaledVec2(0, 30)))
		{
			subfolders_read = false;
			callback(true, "");
			ImGui::CloseCurrentPopup();
		}
		error_popup();
		ImGui::EndPopup();
	}
}

// See https://github.com/ocornut/imgui/issues/3379
void scrollWhenDraggingOnVoid(ImGuiMouseButton mouse_button)
{
	ImGuiContext& g = *ImGui::GetCurrentContext();
	ImGuiWindow* window = g.CurrentWindow;
	while (window != nullptr
			&& (window->Flags & ImGuiWindowFlags_ChildWindow)
			&& !(window->Flags & ImGuiWindowFlags_DragScrolling)
			&& window->ScrollMax.x == 0.0f
			&& window->ScrollMax.y == 0.0f)
		window = window->ParentWindow;
	if (window == nullptr || !(window->Flags & ImGuiWindowFlags_DragScrolling))
		return;
    bool hovered = false;
    bool held = false;
    ImGuiButtonFlags button_flags = (mouse_button == ImGuiMouseButton_Left) ? ImGuiButtonFlags_MouseButtonLeft
    		: (mouse_button == ImGuiMouseButton_Right) ? ImGuiButtonFlags_MouseButtonRight : ImGuiButtonFlags_MouseButtonMiddle;
    // If nothing hovered so far in the frame (not same as IsAnyItemHovered()!) or item is disabled
	if (g.HoveredId == 0 || g.HoveredIdIsDisabled)
    {
    	bool hoveredAllowOverlap = g.HoveredIdAllowOverlap;
    	g.HoveredIdAllowOverlap = true;
    	ImGuiID overlayId = window->GetID("##scrolldraggingoverlay");
    	ImGui::ButtonBehavior(window->Rect(), overlayId, &hovered, &held, button_flags);
    	ImGui::KeepAliveID(overlayId);
    	g.HoveredIdAllowOverlap = hoveredAllowOverlap;
    }
    const ImVec2& delta = ImGui::GetIO().MouseDelta;
    if (held && delta != ImVec2())
    {
    	window->DragScrolling = true;
    	window->ScrollSpeed = delta;
    }
}

// Helper to display a little (?) mark which shows a tooltip when hovered.
void ShowHelpMarker(const char* desc)
{
    ImGui::TextDisabled("%s", T("(?)"));
    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 25.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

float gui_centerIn(float containerSize, float itemSize)
{
	return (containerSize - itemSize) / 2;
}

ImVec2 gui_centerIn(ImVec2 containerSize, ImVec2 itemSize)
{
	return (containerSize - itemSize) / 2;
}

// Put the next item on the same line, unless there is not enough horizontal space for it
void gui_FlowLine(float nextItemWidth)
{
	ImGui::SameLine();
	if (ImGui::GetContentRegionAvail().x <= nextItemWidth + ImGui::GetStyle().ItemSpacing.x)
		ImGui::NewLine();
}

bool renderSelectable(const char* name, const char* help, bool selected, std::function<void(ImRect)> renderValue);

bool CheckboxRow(const char* name, bool* value, const char* help)
{
	std::function<void(ImRect)> renderValue = [value](ImRect rect) {
		float checkboxSpacingSize = ImGui::GetFrameHeightWithSpacing();
		ImVec2 checkboxPos = ImVec2(
			rect.Max.x - checkboxSpacingSize,
			rect.Min.y + (rect.GetHeight() - checkboxSpacingSize) / 2
		);
		ImGui::SetCursorScreenPos(checkboxPos);
		ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
		ImGui::Checkbox("##value", value); // Render 'value'
		ImGui::PopItemFlag();
	};
	bool pressed = renderSelectable(name, help, false, renderValue);
	*value ^= pressed;
	return pressed;
}

template<bool PerGameOption>
bool OptionCheckbox(const char *name, config::Option<bool, PerGameOption>& option, const char *help)
{
	bool pressed;
	{
		DisabledScope scope(option.isReadOnly());

		bool b = option;
		pressed = CheckboxRow(name, &b, help);
		if (pressed)
			option.set(b);
	}
	return pressed;
}
template bool OptionCheckbox(const char *name, config::Option<bool, true>& option, const char *help);
template bool OptionCheckbox(const char *name, config::Option<bool, false>& option, const char *help);

float gui_RowHeight()
{
	return uiScaled(40.0f);
}

float gui_SelectableWidth()
{
	// Preconditions:
	// - Should not be called in a container which decides its width based on width of its children (e.g. popup)
	//   (This check doesn't catch all such situations but works as a starting point)
	verify(
		(ImGui::GetCurrentWindowRead()->Flags & ImGuiWindowFlags_AlwaysAutoResize) == 0
		|| (ImGui::GetCurrentWindowRead()->ChildFlags & ImGuiChildFlags_AutoResizeX) == 0);

	// Calculate a width such that values and tooltips are aligned even for indented rows.
	//    ┌──────────────────────────────────┐
	//    │ ┌────────────────────────┐ ┌───┐ │
	//    │ │ name             value │ │ i │ │
	//    │ └────────────────────────┘ └───┘ │
	//    │    ┌─────────────────────┐ ┌───┐ │
	//    │    │ name          value │ │ i │ │
	//    │    └─────────────────────┘ └───┘ │
	//    └──────────────────────────────────┘
	//                               ▲       ▲
	//                               │       │
	//                   selectableEndX     endX
	float endX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
	float selectableEndX = endX - gui_RowHeight() - ImGui::GetStyle().ItemSpacing.x;
	float selectableWidth = selectableEndX - ImGui::GetCursorScreenPos().x;
	return selectableWidth;
}

float uiSettingTitleFontSize()
{
	return uiScaled(20.0f);
}

void renderRowSeparator()
{
	float thickness = 1.0f;
	ImVec2 pos = ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - ImGui::GetStyle().FramePadding.y - thickness);
	ImGui::GetWindowDrawList()->AddLine( // Render 'separator'
        pos,
        ImVec2(pos.x + ImGui::GetContentRegionAvail().x, pos.y),
        ImGui::GetColorU32(ImGuiCol_Separator),
		thickness
    );
}

void renderRowTooltip(const char* help, float rowHeight)
{
	verify(help != nullptr);

	float tooltipSize = gui_RowHeight();
	ImVec2 tooltipPos = ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + gui_centerIn(rowHeight, tooltipSize));
	ImGui::SetCursorScreenPos(tooltipPos);
	ImGui::InvisibleButton("##tooltip", ImVec2(tooltipSize, tooltipSize));
	if (ImGui::BeginItemTooltip())
	{
		ImGui::PushFont(settingsTitleFont, uiNormalFontSize());

		float tooltipWrapPos = ImMin(
			ImGui::GetMainViewport()->Size.x,
			uiScaled(400.0f) - gui_RowHeight() - ImGui::GetStyle().ItemSpacing.x
		);
		ImGui::PushTextWrapPos(tooltipWrapPos);
		ImGui::TextWrapped("%s", help); // Render 'help'
		ImGui::PopTextWrapPos();
		ImGui::PopFont();
		ImGui::EndTooltip();
	}

	ImGui::PushFont(nullptr, uiScaled(21.0f));
	ImVec2 tooltipTextSize = ImGui::CalcTextSize(ICON_FA_CIRCLE_INFO);
	ImGui::SetCursorScreenPos(tooltipPos + gui_centerIn(ImVec2(tooltipSize, tooltipSize), tooltipTextSize));
	ImGui::AlignTextToFramePadding();
	ImGui::TextDisabled(ICON_FA_CIRCLE_INFO); // Render 'tooltip'
	ImGui::PopFont();
}

bool SliderIntRow(const char* name, int* v, int v_min, int v_max, const char* format, const char* help)
{
	ImguiID id(name);

	// |----row---------------------|
	// |----selectable----|
	// ┌──────────────────┐─────────┐
	// │ name             │         │
	// │ [====slider====] │ tooltip │
	// │ separator        │         │
	// └──────────────────┘─────────┘
	// Space is reserved for 'tooltip' even if it is not used
	ImGui::Spacing();
	ImGui::PushFont(regularFont, uiScaled(21.0f));
	ImGui::TextUnformatted(name); // Render 'name'
	ImGui::PopFont();

	const float selectableWidth = gui_SelectableWidth();
	ImGui::SetNextItemWidth(selectableWidth);
	// Render 'slider'
	bool valueChanged = ImGui::SliderInt("", v, v_min, v_max, format, ImGuiSliderFlags_None);

	if (help != nullptr)
	{
		ImGui::SameLine();
		renderRowTooltip(help, ImGui::GetFrameHeight());
	}

	ImGui::Spacing();
	renderRowSeparator();
	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0);
	ImGui::Dummy(ImVec2(0, 0)); // Avoid 'ImGui::ErrorCheckUsingSetCursorPosToExtendParentBoundaries()' failure
	ImGui::PopStyleVar();

	return valueChanged;
}

template<bool PerGameOption>
bool OptionSlider(const char *name, config::Option<int, PerGameOption>& option, int min, int max, const char *help, const char *format)
{
	bool valueChanged;
	{
		DisabledScope scope(option.isReadOnly());

		int v = option;
		valueChanged = SliderIntRow(name, &v, min, max, format, help);
		if (valueChanged)
			option.set(v);
	}
	return valueChanged;
}
template bool OptionSlider(const char *name, config::Option<int, true>& option, int min, int max, const char *help, const char *format);
template bool OptionSlider(const char *name, config::Option<int, false>& option, int min, int max, const char *help, const char *format);

bool OptionArrowButtons(const char *name, config::Option<int>& option, int min, int max, const char *help, const char *format)
{
	ImguiID id(name);

	// |----row---------------------|
	// |----selectable-------|
	// ┌─────────────────────┐─────────┐
	// │ name  value [<] [>] │ tooltip │
	// │ separator           │         │
	// └─────────────────────┘─────────┘
	ImGui::Spacing();
	ImGui::PushFont(regularFont, uiSettingTitleFontSize());
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(name); // Render 'name'

	float buttonsAndSpacingWidth =
		ImGui::GetStyle().ItemSpacing.x * 3 // 3 spacings: value_[<]_[>]_
		+ ImGui::GetFrameHeight() * 2; // 2 frames: [<] [>]

	// 'value' uses slightly larger font size than other items in 'selectable'
	ImGui::PushFont(settingsValueFont, uiLargeFontSize());
	std::string valueText = strprintf(format, option.get());
	float helpOffset = gui_SelectableWidth() + ImGui::GetStyle().ItemSpacing.x;
	float valueOffset = helpOffset - ImGui::CalcTextSize(valueText.c_str()).x - buttonsAndSpacingWidth;
	ImGui::SameLine(valueOffset);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(valueText.c_str()); // Render 'value'
	ImGui::PopFont();

	bool valueChanged = false;
	{
		DisabledScope scope(option.isReadOnly());
		ImGui::PushButtonRepeat(true);
		ImGui::SameLine();
		if (ImGui::ArrowButton("leftButton", ImGuiDir_Left))
		{
			option.set(std::max(min, option - 1));
			valueChanged = true;
		}
		ImGui::SameLine();
		if (ImGui::ArrowButton("rightButton", ImGuiDir_Right))
		{
			option.set(std::min(max, option + 1));
			valueChanged = true;
		}
		ImGui::PopButtonRepeat();
	}

	if (help != nullptr)
	{
		ImGui::SameLine(helpOffset);
		renderRowTooltip(help, ImGui::GetFrameHeight());
	}

	ImGui::Spacing();
	renderRowSeparator();
	ImGui::PopFont();
	return valueChanged;
}

/// Render contents of a selectable option row
/// @param renderValue function which renders the value right-justified in the given rect
bool renderSelectable(const char* name, const char* help, bool selected, std::function<void(ImRect)> renderValue)
{
	ImguiID id(name);

	// |----row---------------------|
	// |----selectable----|
	// ┌──────────────────┐─────────┐
	// │                  │         │
	// │ name       value │ tooltip │
	// │                  │         │
	// │ separator        │         │
	// └──────────────────┘─────────┘
	// Space is reserved for 'tooltip' even if it is not used
	ImVec2 initialScreenPos = ImGui::GetCursorScreenPos();

	const float selectableHeight = gui_RowHeight();
	const float selectableWidth = gui_SelectableWidth();

	ImGui::PushFont(regularFont, uiSettingTitleFontSize());
	ImGui::PushStyleVarY(ImGuiStyleVar_SelectableTextAlign, 0.5f);
	// Render 'name' (in entire 'selectable' box)
	ImGui::AlignTextToFramePadding();
	bool pressed = ImGui::Selectable(name, selected, ImGuiSelectableFlags_None, ImVec2(selectableWidth, selectableHeight));
	ImGui::PopStyleVar();
	ImGui::PopFont();
	ImVec2 finalScreenPos = ImGui::GetCursorScreenPos();

	if (help != nullptr)
	{
		ImGui::SameLine();
		renderRowTooltip(help, selectableHeight);
	}

	renderValue(ImRect(initialScreenPos, ImVec2(finalScreenPos.x + selectableWidth, finalScreenPos.y)));

	// Finalize CursorScreenPos
	ImGui::SetCursorScreenPos(finalScreenPos);
	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0);
	ImGui::Dummy(ImVec2(0, 0)); // Avoid 'ImGui::ErrorCheckUsingSetCursorPosToExtendParentBoundaries()' failure
	ImGui::PopStyleVar();
	renderRowSeparator();

	return pressed;
}

bool ComboBoxRow::BeginCombo(const char* name, const char* value, const char* help)
{
	std::function<void(ImRect)> renderValue = [value](ImRect rect) {
		ImGui::PushFont(settingsValueFont, uiLargeFontSize());
		ImVec2 valueSize = ImGui::CalcTextSize(value);
		ImVec2 valuePos(
			rect.Max.x - valueSize.x,
			rect.Min.y + (rect.GetHeight() - valueSize.y - ImGui::GetStyle().ItemSpacing.x) / 2);
		ImGui::SetCursorScreenPos(valuePos);
		ImGui::TextUnformatted(value); // Render 'value'
		ImGui::PopFont();
	};

	bool selected = ImGui::IsPopupOpen(name);
	bool pressed = renderSelectable(name, help, selected, renderValue);
	if (pressed) {
		ImGui::OpenPopup(name);
	}

	return ImGui::BeginPopup(name);
}

void ComboBoxRow::EndCombo()
{
	ImGui::EndPopup();
}

bool ComboBoxRow::Selectable(const char* label, bool* selected, const ImVec2& size)
{
	ImGui::PushFont(settingsValueFont, uiLargeFontSize());
	ImGui::PushStyleVarY(ImGuiStyleVar_SelectableTextAlign, 0.5f);
	bool pressed = ImGui::Selectable(label, selected, ImGuiSelectableFlags_None, size);
	ImGui::PopStyleVar();
	ImGui::PopFont();
	return pressed;
}

bool ComboBoxRow::Selectable(const char* label, bool selected, const ImVec2& size)
{
	return Selectable(label, &selected, size);
}

const char* ComboBox2Col::Preview(int selected, std::initializer_list<const char*> values)
{
	auto index = static_cast<size_t>(selected);
	return index < values.size() ? values.begin()[index] : "";
}

bool ComboBox2Col::BeginCombo(const char *name, const char *value, const char *help)
{
	if (ComboBoxRow::BeginCombo(name, value, help))
	{
		if (ImGui::BeginTable("table", 2))
		{
			// Selectables generally use a larger render box than layout box. i.e. they intentionally overflow the bounds by a certain amount.
			// We avoid this overflowing effect on the vertical axis, and ensure there are neither gaps nor overlaps between rows,
			// by using 0 vertical CellPadding, then 0 vertical ItemSpacing on the Selectable
			ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, 0);
			return true;
		}

		ComboBoxRow::EndCombo();
	}

    return false;
}

void ComboBox2Col::EndCombo()
{
	ImGui::PopStyleVar(); // ImGuiStyleVar_CellPadding
	ImGui::EndTable();
	ComboBoxRow::EndCombo();
}

template<typename T>
bool ComboBox2Col::Selectable(const char *label, T *v, T v_button, const char *help)
{
	ImguiID id(label);

	ImGui::TableNextColumn();
	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, 0.0f);
	bool selected = *v == v_button;
	bool pressed = ComboBoxRow::Selectable(label, selected, ImVec2(0, gui_RowHeight()));
	ImGui::PopStyleVar();
	if (selected)
	{
		ImGui::SetItemDefaultFocus();
	}
	if (pressed)
	{
		*v = v_button;
	}

	ImGui::TableNextColumn();
	if (help != nullptr)
	{
		renderRowTooltip(help, gui_RowHeight());
	}

    return pressed;
}

// Explicit template instantiations
template bool ComboBox2Col::Selectable<int>(const char *label, int *v, int v_button, const char *help);
template bool ComboBox2Col::Selectable<bool>(const char *label, bool *v, bool v_button, const char *help);

template<typename T, bool PerGameOption>
bool ComboBox2Col::Selectable(const char *label, config::Option<T, PerGameOption>& option, T value, const char *help)
{
	DisabledScope scope(option.isReadOnly());
	return Selectable(label, &option.get(), value, help);
}

// Explicit template instantiations
template bool ComboBox2Col::Selectable<int, true>(const char *label, config::Option<int, true>& option, int value, const char *help);
template bool ComboBox2Col::Selectable<int, false>(const char *label, config::Option<int, false>& option, int value, const char *help);
template bool ComboBox2Col::Selectable<bool, true>(const char *label, config::Option<bool, true>& option, bool value, const char *help);
template bool ComboBox2Col::Selectable<bool, false>(const char *label, config::Option<bool, false>& option, bool value, const char *help);

template<bool PerGameOption>
void OptionComboBox(const char *name, config::Option<int, PerGameOption>& option, const char *values[], int count,
			const char *help)
{
	{
		DisabledScope scope(option.isReadOnly());

		const char *value = option >= 0 && option < count ? values[option] : "?";
		if (ComboBoxRow::BeginCombo(name, value, help))
		{
			for (int i = 0; i < count; i++)
			{
				bool is_selected = option == i;
				if (ComboBoxRow::Selectable(values[i], &is_selected))
					option = i;
				if (is_selected)
					ImGui::SetItemDefaultFocus();
			}
			ComboBoxRow::EndCombo();
		}
	}
}

// Explicit template instantiations
template void OptionComboBox<true>(const char *name, config::Option<int, true>& option, const char *values[], int count, const char *help);
template void OptionComboBox<false>(const char *name, config::Option<int, false>& option, const char *values[], int count, const char *help);

static void renderHeaderAddRefresh(const char* name, const char* help, bool enableButtons, bool* outAdd, bool* outRefresh)
{
	ImGui::PushID(name);
	float selectableWidth = gui_SelectableWidth();

	ImGui::PushFont(regularFont, uiSettingTitleFontSize());
	ImGui::Spacing();
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(name);
	ImGui::PopFont();

	ImGui::PushFont(nullptr, uiLargeFontSize());
	float buttonsWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_PLUS).x
		+ ImGui::GetStyle().FramePadding.x * 2;
	if (outRefresh != nullptr)
	{
		buttonsWidth += ImGui::CalcTextSize(ICON_FA_ARROWS_ROTATE).x
			+ ImGui::GetStyle().FramePadding.x * 2
			+ ImGui::GetStyle().ItemSpacing.x;
	}

	ImGui::BeginDisabled(!enableButtons);
	ImGui::SameLine(selectableWidth - buttonsWidth);
	*outAdd = ImGui::Button(ICON_FA_FOLDER_PLUS);
	ImGui::PushFont(settingsTitleFont, uiNormalFontSize());
	ImGui::SetItemTooltip("%s", T("Add"));
	ImGui::PopFont();

	if (outRefresh != nullptr)
	{
		ImGui::SameLine();
		*outRefresh = ImGui::Button(ICON_FA_ARROWS_ROTATE);
		ImGui::PushFont(settingsTitleFont, uiNormalFontSize());
		ImGui::SetItemTooltip("%s", T("Rescan Content"));
		ImGui::PopFont();
	}
	ImGui::PopFont();
	ImGui::EndDisabled();

	if (help != nullptr)
	{
		ImGui::SameLine(selectableWidth + ImGui::GetStyle().ItemSpacing.x);
		renderRowTooltip(help, ImGui::GetFrameHeight());
	}
}

void FolderList::HeaderAdd(const char* name, const char* help, bool enableAdd, bool& outAdd)
{
	renderHeaderAddRefresh(name, help, enableAdd, &outAdd, nullptr);
}

void FolderList::HeaderAddRefresh(const char* name, const char* help, bool& outAdd, bool& outRefresh)
{
	renderHeaderAddRefresh(name, help, true, &outAdd, &outRefresh);
}

void FolderList::HeaderImportExport(const char* name, const char* help, bool useSafFilePicker, bool& outImport, bool& outExport)
{
	ImGui::PushID(name);
	float selectableWidth = gui_SelectableWidth();

	ImGui::PushFont(regularFont, uiSettingTitleFontSize());
	ImGui::Spacing();
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(name);
	ImGui::PopFont();

	{
		DisabledScope _(!useSafFilePicker);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ScaledVec2(6.0f, 4.0f));
		const char* labelImport = i18n::translateCtx("action", "Import");
		const char* labelExport = i18n::translateCtx("action", "Export");
		float buttonsWidth = ImGui::CalcTextSize(labelImport).x
			+ ImGui::CalcTextSize(labelExport).x
			+ ImGui::GetStyle().FramePadding.x * 4
			+ ImGui::GetStyle().ItemSpacing.x;

		ImGui::SameLine(selectableWidth - buttonsWidth);
		outImport = ImGui::Button(labelImport);

		ImGui::SameLine();
		outExport = ImGui::Button(labelExport);
		ImGui::PopStyleVar();
	}

	if (help != nullptr)
	{
		ImGui::SameLine(selectableWidth + ImGui::GetStyle().ItemSpacing.x);
		renderRowTooltip(help, ImGui::GetFrameHeight());
	}
}

void FolderList::Header(const char* name, const char* help)
{
	ImGui::PushID(name);
	float selectableWidth = gui_SelectableWidth();

	ImGui::PushFont(regularFont, uiSettingTitleFontSize());
	ImGui::Spacing();
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(name);
	ImGui::PopFont();

	if (help != nullptr)
	{
		ImGui::SameLine(selectableWidth + ImGui::GetStyle().ItemSpacing.x);
		renderRowTooltip(help, ImGui::GetFrameHeight());
	}
}

struct FolderListAction
{
	const char* label;
	const char* tooltip;
	// 'true' after rendering, if the action should be performed (associated button was clicked).
	bool outAction;
};

static void renderFolderListEntry(const char* path, FolderListAction* actionOpt)
{
	assert(actionOpt == nullptr
		|| (actionOpt->label != nullptr && actionOpt->tooltip != nullptr));
	float selectableWidth = gui_SelectableWidth();

	// A splitter allows us to draw the group widgets and get the overall size,
	// then draw a background rectangle of that size underneath afterwards
	ImDrawListSplitter splitter;
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	splitter.Split(drawList, 2);
	splitter.SetCurrentChannel(drawList, 1);

	ImGui::PushFont(regularFont, uiLargeFontSize());
	ImGui::BeginGroup();
	float groupPaddingV = uiScaled(4.0f);
	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, groupPaddingV);
	ImGui::Dummy(ImVec2(0, 0)); // Top padding (via ItemSpacing)
	ImGui::PopStyleVar();
	float groupPaddingH = ImGui::GetFrameHeight() / 2;
	ImGui::Indent(groupPaddingH); // Left padding

	float buttonsWidth = 0;
	if (os_OpenFolderSupported)
	{
		buttonsWidth += ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x
			+ ImGui::GetStyle().FramePadding.x * 2
			+ ImGui::GetStyle().ItemSpacing.x;
	}
	if (actionOpt != nullptr)
	{
		buttonsWidth += ImGui::CalcTextSize(actionOpt->label).x
			+ ImGui::GetStyle().FramePadding.x * 2
			+ ImGui::GetStyle().ItemSpacing.x;
	}

	float buttonHeight = ImGui::GetFrameHeight();
	ImGui::PushFont(settingsTitleFont, uiNormalFontSize());
	std::string pathEllipsis = middleEllipsis(std::string(path),
			selectableWidth - buttonsWidth - groupPaddingH * 2 - ImGui::GetStyle().ItemSpacing.x);

	float pathTextWidth = ImGui::CalcTextSize(pathEllipsis.c_str()).x;
	ImVec2 beforePathPos = ImGui::GetCursorScreenPos();
	ImGui::SetCursorScreenPos(beforePathPos - ImGui::GetStyle().FramePadding);
	// This has 2 effects: makes the tooltip easier to hit, and gives the group the same height regardless of whether any visible buttons are present
	ImGui::InvisibleButton("pathTooltip", ImVec2(pathTextWidth, buttonHeight) + ImGui::GetStyle().FramePadding * 2);
	ImGui::SetItemTooltip("%s", path);

	ImGui::SetCursorScreenPos(beforePathPos);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(pathEllipsis.c_str());
	ImGui::PopFont();

	// Stretch the entry to the full row width, pushing the buttons to the right
	ImGui::SameLine();
	ImGui::Dummy(ImVec2(ImMax(0.f, selectableWidth - groupPaddingH * 2 - pathTextWidth
			- ImGui::GetStyle().ItemSpacing.x - buttonsWidth), 0));

	if (os_OpenFolderSupported)
	{
		ImGui::SameLine();
		if (ImGui::Button(ICON_FA_FOLDER_OPEN))
		{
			os_OpenFolder(path);
		}
		ImGui::PushFont(settingsTitleFont, uiNormalFontSize());
		ImGui::SetItemTooltip("%s", T("Open Folder"));
		ImGui::PopFont();
	}

	if (actionOpt != nullptr)
	{
		ImGui::SameLine();
		actionOpt->outAction = ImGui::Button(actionOpt->label);
		ImGui::PushFont(settingsTitleFont, uiNormalFontSize());
		ImGui::SetItemTooltip("%s", actionOpt->tooltip);
		ImGui::PopFont();
	}

	ImGui::SameLine(0, 0);
	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, groupPaddingV);
	ImGui::Dummy(ImVec2(groupPaddingH, 0)); // Right padding
	ImGui::Dummy(ImVec2(0, 0)); // Bottom padding (via ItemSpacing)
	ImGui::PopStyleVar();
	ImGui::Unindent(groupPaddingH);
	ImGui::EndGroup();

	splitter.SetCurrentChannel(drawList, 0);
	drawList->AddRectFilled(
		ImGui::GetItemRectMin(),
		ImGui::GetItemRectMax(),
		ImGui::GetColorU32(ImGuiCol_FrameBg),
		ImGui::GetItemRectSize().y / 2);
	drawList->AddRect(
		ImGui::GetItemRectMin(),
		ImGui::GetItemRectMax(),
		ImGui::GetColorU32(ImGuiCol_Border),
		ImGui::GetItemRectSize().y / 2);
	splitter.Merge(drawList);

	ImGui::PopFont();
}

void FolderList::EntryDelete(const char* path, bool& outDelete)
{
	FolderListAction action
	{
		ICON_FA_TRASH_CAN,
		T("Remove"),
		false,
	};
	renderFolderListEntry(path, &action);
	outDelete = action.outAction;
}

void FolderList::EntryRefresh(const char* path, bool& outRefresh)
{
	FolderListAction action
	{
		ICON_FA_ARROWS_ROTATE,
		T("Rescan Content"),
		false,
	};
	renderFolderListEntry(path, &action);
	outRefresh = action.outAction;
}

void FolderList::Entry(const char* path)
{
	renderFolderListEntry(path, nullptr);
}

void FolderList::End()
{
	ImGui::Spacing();
	renderRowSeparator();
	ImGui::PopID(); // name
}

void fullScreenWindow(bool modal)
{
	if (!modal)
	{
		ImguiStyleVar _(ImGuiStyleVar_WindowRounding, 0);
		ImguiStyleVar _1(ImGuiStyleVar_WindowBorderSize, 0);

		if (insetLeft > 0)
		{
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(insetLeft, ImGui::GetIO().DisplaySize.y));
			ImGui::Begin("##insetLeft", nullptr, ImGuiWindowFlags_NoDecoration);
			ImGui::End();
		}
		if (insetRight > 0)
		{
			ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - insetRight, 0));
			ImGui::SetNextWindowSize(ImVec2(insetRight, ImGui::GetIO().DisplaySize.y));
			ImGui::Begin("##insetRight", nullptr, ImGuiWindowFlags_NoDecoration);
			ImGui::End();
		}
		if (insetTop > 0)
		{
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x, insetTop));
			ImGui::Begin("##insetTop", nullptr, ImGuiWindowFlags_NoDecoration);
			ImGui::End();
		}
		if (insetBottom > 0)
		{
			ImGui::SetNextWindowPos(ImVec2(0, ImGui::GetIO().DisplaySize.y - insetBottom));
			ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x, insetBottom));
			ImGui::Begin("##insetBottom", nullptr, ImGuiWindowFlags_NoDecoration);
			ImGui::End();
		}
	}
	ImGui::SetNextWindowPos(ImVec2(insetLeft, insetTop));
	ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x - insetLeft - insetRight, ImGui::GetIO().DisplaySize.y - insetTop - insetBottom));
}

static void computeScrollSpeed(float &v)
{
	constexpr float friction = 3.f;
	if (std::abs(v) > friction)
	{
		float sign = (v > 0.f) - (v < 0.f);
		v -= friction * sign;
	}
	else
	{
		v = 0.f;
	}
}

void windowDragScroll()
{
	ImGuiWindow *window = ImGui::GetCurrentWindow();
	if (window->DragScrolling)
	{
		if (!ImGui::GetIO().MouseDown[ImGuiMouseButton_Left])
		{
			computeScrollSpeed(window->ScrollSpeed.x);
			computeScrollSpeed(window->ScrollSpeed.y);
			if (window->ScrollSpeed == ImVec2())
			{
				window->DragScrolling = false;
				// FIXME we should really move the mouse off-screen after a touch up and this wouldn't be necessary
				// the only problem is tool tips
				gui_set_mouse_position(-1, -1, true);
			}
		}
		else
		{
			ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
			if (delta != ImVec2())
				ImGui::ResetMouseDragDelta();
			window->ScrollSpeed = delta;
		}
		if (window->DragScrolling)
		{
			ImGui::SetScrollX(window, window->Scroll.x - window->ScrollSpeed.x);
			ImGui::SetScrollY(window, window->Scroll.y - window->ScrollSpeed.y);
		}
	}
}

static void setUV(float ar, ImVec2& uv0, ImVec2& uv1)
{
	uv0 = { 0.f, 0.f };
	uv1 = { 1.f, 1.f };
	if (ar > 1)
	{
		uv0.y = -(ar - 1) / 2;
		uv1.y = 1 + (ar - 1) / 2;
	}
	else if (ar != 0)
	{
		ar = 1 / ar;
		uv0.x = -(ar - 1) / 2;
		uv1.x = 1 + (ar - 1) / 2;
	}
}

void ImguiTexture::draw(const ImVec2& size, const ImVec4& tint_col, const ImVec4& border_col)
{
	ImTextureID id = getId();
	if (id == ImTextureID{})
		ImGui::Dummy(size);
	else
	{
		const float ar = imguiDriver->getAspectRatio(id);
		ImVec2 drawSize(size);
		if (size.x == 0.f)
			drawSize.x = size.y * ar;
		else if (size.y == 0.f)
			drawSize.y = size.x / ar;
		ImVec2 uv0, uv1;
		setUV(ar / drawSize.x * drawSize.y, uv0, uv1);
		ImGui::Image(id, drawSize, uv0, uv1, tint_col, border_col);
	}
}

void ImguiTexture::draw(ImDrawList *drawList, const ImVec2& pos, const ImVec2& size, float alpha)
{
	ImTextureID id = getId();
	if (id == ImTextureID{})
		return;
	const float ar = imguiDriver->getAspectRatio(id);
	ImVec2 uv0, uv1;
	setUV(ar / size.x * size.y, uv0, uv1);
	u32 col = alphaOverride(0xffffff, alpha);
	drawList->AddImage(id, pos, pos + size, uv0, uv1, col);
}

void ImguiTexture::draw(ImDrawList *drawList, const ImVec2& pos, const ImVec2& size,
		const ImVec2& uv0, const ImVec2& uv1, const ImVec4& color)
{
	ImTextureID id = getId();
	if (id == ImTextureID{})
		return;
	u32 col = ImGui::ColorConvertFloat4ToU32(color);
	drawList->AddImage(id, pos, pos + size, uv0, uv1, col);
}

bool ImguiTexture::button(const char* str_id, const ImVec2& image_size, const std::string& title,
		const ImVec4& bg_col, const ImVec4& tint_col)
{
	const std::string label = title + str_id;
	if (ImGui::IsRectVisible(image_size))
	{
		ImTextureID id = getId();
		if (id != ImTextureID{})
		{
			const float ar = imguiDriver->getAspectRatio(id);
			const ImVec2 size = image_size - ImGui::GetStyle().FramePadding * 2;
			ImVec2 uv0, uv1;
			setUV(ar / size.x * size.y, uv0, uv1);
			return ImGui::ImageButton(label.c_str(), id, size, uv0, uv1, bg_col, tint_col);
		}
	}
	return ImGui::Button(label.c_str(), image_size);
}

static u8 *loadImage(const std::string& path, int& width, int& height)
{
	FILE *file = nowide::fopen(path.c_str(), "rb");
	if (file == nullptr)
		return nullptr;

	int channels;
	stbi_set_flip_vertically_on_load_thread(0);
	u8 *imgData = stbi_load_from_file(file, &width, &height, &channels, STBI_rgb_alpha);
	std::fclose(file);
	return imgData;
}

int ImguiFileTexture::textureLoadCount;

ImTextureID ImguiFileTexture::getId()
{
	if (path.empty())
		return {};
	ImTextureID id = imguiDriver->getTexture(path);
	if (id == ImTextureID() && textureLoadCount < 10)
	{
		textureLoadCount++;
		int width, height;
		u8 *imgData = loadImage(path, width, height);
		if (imgData != nullptr)
		{
			try {
				id = imguiDriver->updateTextureAndAspectRatio(path, imgData, width, height, nearestSampling);
			} catch (...) {
				// vulkan can throw during resizing
			}
			free(imgData);
		}
	}
	return id;
}

std::future<ImguiStateTexture::LoadedPic> ImguiStateTexture::asyncLoad;

bool ImguiStateTexture::exists()
{
	std::string path = hostfs::getSavestatePath(config::SavestateSlot, false);
	return hostfs::storage().exists(path);
}

ImTextureID ImguiStateTexture::getId()
{
	std::string path = hostfs::getSavestatePath(config::SavestateSlot, false);
	ImTextureID texid = imguiDriver->getTexture(path);
	if (texid != ImTextureID())
		return texid;
	if (asyncLoad.valid())
	{
		if (asyncLoad.wait_for(std::chrono::seconds::zero()) == std::future_status::timeout)
			return {};
		LoadedPic loadedPic = asyncLoad.get();
		if (loadedPic.data != nullptr)
		{
			try {
				texid = imguiDriver->updateTextureAndAspectRatio(path, loadedPic.data, loadedPic.width, loadedPic.height, nearestSampling);
			} catch (...) {
				// vulkan can throw during resizing
			}
			free(loadedPic.data);
		}
		return texid;
	}
	asyncLoad = std::async(std::launch::async, []() {
		LoadedPic loadedPic{};
		// load savestate info
		std::vector<u8> pngData;
		dc_getStateScreenshot(config::SavestateSlot, pngData);
		if (pngData.empty())
			return loadedPic;

		int channels;
		stbi_set_flip_vertically_on_load_thread(0);
		loadedPic.data = stbi_load_from_memory(&pngData[0], pngData.size(), &loadedPic.width, &loadedPic.height, &channels, STBI_rgb_alpha);

		return loadedPic;
	});
	return {};
}

void ImguiStateTexture::invalidate()
{
	if (imguiDriver)
	{
		std::string path = hostfs::getSavestatePath(config::SavestateSlot, false);
		imguiDriver->deleteTexture(path);
	}
}

std::array<ImguiVmuTexture, 8> ImguiVmuTexture::Vmus { 0, 1, 2, 3, 4, 5, 6, 7 };
constexpr float VMU_WIDTH = 96.f;
constexpr float VMU_HEIGHT = 64.f;
constexpr float VMU_PADDING = 8.f;

ImTextureID ImguiVmuTexture::getId()
{
	if (!vmu_lcd_status[index])
		return {};
	if (idPath.empty())
		idPath = ":vmu:" + std::to_string(index);
	ImTextureID texid = imguiDriver->getTexture(idPath);
	if (texid == ImTextureID() || vmuLastChanged != ::vmuLastChanged[index])
	{
		try {
			texid = imguiDriver->updateTexture(idPath, (const u8 *)vmu_lcd_data[index], 48, 32, true);
			vmuLastChanged = ::vmuLastChanged[index];
		} catch (...) {
		}
	}
	return texid;
}

void ImguiVmuTexture::displayVmus(const ImVec2& pos)
{
	const ScaledVec2 size(VMU_WIDTH, VMU_HEIGHT);
	const float padding = uiScaled(VMU_PADDING);
	ImDrawList *dl = ImGui::GetWindowDrawList();
	dl->PushClipRect(ImVec2(0, 0), ImGui::GetIO().DisplaySize, false);
	ImVec2 cpos(pos + ScaledVec2(2.f, 0));	// 96 pixels wide + 2 * 2 -> 100
	for (int i = 0; i < 8; i++)
	{
		if (!vmu_lcd_status[i])
			continue;

		ImTextureID texid = Vmus[i].getId();
		if (texid == ImTextureID())
			continue;
		ImVec2 pos_b = cpos + size;
		dl->AddImage(texid, cpos, pos_b, ImVec2(0, 1), ImVec2(1, 0), 0x80ffffff);
		cpos.y += size.y + padding;
	}
	dl->PopClipRect();
}

ImTextureID ImguiVmsFileTexture::getId()
{
	ImTextureID texid = imguiDriver->getTexture(name);
	if (texid == ImTextureID())
	{
		try {
			// https://github.com/OrangeFox86/Hollycast/issues/111: adjust 'ReadIconData' so it uses 'iconIndex'
			bool success = false;
			std::array<u32, vmufs::VMSData::IconSizePixels> iconData;
			if (auto vmsHeader = vmsData.GetHeader(); vmsHeader.has_value() && vmsHeader->GetIconCount() > iconIndex)
			{
				if (auto vmsIconData = vmsData.ReadIconData(); vmsIconData.has_value())
				{
					iconData = *vmsIconData;
					success = true;
				}
			}
			if (!success)
				iconData.fill(0xAAAAAAAA); // No icon available, show a gray box instead.

			texid = imguiDriver->updateTexture(name, (const u8 *)iconData.data(), 32, 32, false);
			allFileNames->push_back(name);
		} catch (...) {
		}
	}
	return texid;
}

void ImguiVmsFileTexture::deferDeleteTextures(std::vector<std::string>& names)
{
	for (auto& name : names)
		toDelete.push_back(std::move(name));

	names.clear();
}

void ImguiVmsFileTexture::deleteTextures()
{
	for (std::string& name : toDelete)
		imguiDriver->deleteTexture(name);

	toDelete.clear();
}

std::vector<std::string> ImguiVmsFileTexture::toDelete;

void Toast::show(const std::string& title, const std::string& message, u32 durationMs)
{
	const u64 now = getTimeMs();
	std::lock_guard<std::mutex> _{mutex};
	// no start anim if still visible
	if (now > endTime + END_ANIM_TIME)
		startTime = getTimeMs();
	endTime = now + durationMs;
	this->title = title;
	this->message = message;
}

bool Toast::draw()
{
	const u64 now = getTimeMs();
	std::lock_guard<std::mutex> _{mutex};
	if (now > endTime + END_ANIM_TIME) {
		title.clear();
		message.clear();
	}
	if (title.empty() && message.empty())
		return false;
	float alpha = 1.f;
	if (now > endTime)
		// Fade out
		alpha = (std::cos((now - endTime) / (float)END_ANIM_TIME * (float)M_PI) + 1.f) / 2.f;

	const ImVec2 displaySize(ImGui::GetIO().DisplaySize);
	const float maxW = std::min(uiScaled(640.f), displaySize.x);
	ImFont *regularFont = ImGui::GetFont();
	const ImVec2 titleSize = title.empty() ? ImVec2()
			: ImGui::GetFont()->CalcTextSizeA(uiLargeFontSize(), FLT_MAX, maxW, &title.front(), &title.back() + 1);
	const float regularFontSize = ImGui::GetStyle().FontSizeBase;
	const ImVec2 msgSize = message.empty() ? ImVec2()
			: regularFont->CalcTextSizeA(regularFontSize, FLT_MAX, maxW, &message.front(), &message.back() + 1);
	const ScaledVec2 padding(5.f, 4.f);
	const ScaledVec2 spacing(0.f, 2.f);
	ImVec2 totalSize(std::max(titleSize.x, msgSize.x), titleSize.y + msgSize.y);
	totalSize += padding * 2.f + spacing * (float)(!title.empty() && !message.empty());

	ImVec2 pos(insetLeft, displaySize.y - totalSize.y);
	if (now - startTime < START_ANIM_TIME)
		// Slide up
		pos.y += totalSize.y * (std::cos((now - startTime) / (float)START_ANIM_TIME * (float)M_PI) + 1.f) / 2.f;
	ImDrawList *dl = ImGui::GetForegroundDrawList();
	const ImU32 bg_col = alphaOverride(ImGui::GetColorU32(ImGuiCol_WindowBg), alpha / 2.f);
	dl->AddRectFilled(pos, pos + totalSize, bg_col, 0.f);
	const ImU32 col = alphaOverride(ImGui::GetColorU32(ImGuiCol_Border), alpha);
	dl->AddRect(pos, pos + totalSize, col, 0.f);

	pos += padding;
	if (!title.empty())
	{
		const ImU32 col = alphaOverride(ImGui::GetColorU32(ImGuiCol_Text), alpha);
		dl->AddText(nullptr, uiLargeFontSize(), pos, col, &title.front(), &title.back() + 1, maxW);
		pos.y += spacing.y + titleSize.y;
	}
	if (!message.empty())
	{
		const ImU32 col = alphaOverride(0xFF00FFFF, alpha);	// yellow
		dl->AddText(regularFont, regularFontSize, pos, col, &message.front(), &message.back() + 1, maxW);
	}

	return true;
}

void Toast::clear() {
	endTime = 0;
}

std::string middleEllipsis(std::string s, float width)
{
#ifdef _WIN32
	const char* home = std::getenv("USERPROFILE");
#else
	const char* home = std::getenv("HOME");
#endif
	if (home != nullptr && home[0] != '\0')
	{
		std::filesystem::path homePath(home);
		std::filesystem::path path(s);
		auto [homeIt, it] = std::mismatch(homePath.begin(), homePath.end(), path.begin(), path.end());
		if (homeIt == homePath.end())
		{
			s.replace(0, strlen(home), "~");
		}
	}

	float tw = ImGui::CalcTextSize(s.c_str()).x;
	if (tw <= width)
		return s;
	char buf[5];
	ImTextCharToUtf8(buf, ImGui::GetFont()->EllipsisChar);
	std::string ellipsis = buf;

	int l = s.length() / 2;
	int d = l;

	while (true)
	{
		std::string ss = s.substr(0, l / 2) + ellipsis + s.substr(s.length() - l / 2 - (l & 1));
		tw = ImGui::CalcTextSize(ss.c_str()).x;
		if (tw == width)
			return ss;
		d /= 2;
		if (d == 0)
			return ss;
		if (tw > width)
			l -= d;
		else
			l += d;
	}
}

bool beginFrame(const char *label, const ImVec2& size_arg, ImVec2 *out_size)
{
	using namespace ImGui;
    ImGuiContext& g = *GImGui;
    ImGuiWindow* window = GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const ImGuiStyle& style = g.Style;
	const ImVec2 label_size = CalcTextSize(label, nullptr, true);
    ImVec2 size = ImTrunc(CalcItemSize(size_arg, CalcItemWidth(), GetTextLineHeightWithSpacing() * 7.25f + style.FramePadding.y * 2.0f));
    ImVec2 frame_size = ImVec2(size.x, ImMax(size.y, label_size.y));
    ImRect frame_bb(window->DC.CursorPos, window->DC.CursorPos + frame_size);
    ImRect bb(frame_bb.Min, frame_bb.Max + ImVec2(label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f, 0.0f));
    window->DC.CursorMaxPos = ImMax(window->DC.CursorMaxPos, bb.Max);

    BeginGroup();
    if (label_size.x > 0.0f)
    {
        ImVec2 label_pos = ImVec2(frame_bb.Max.x + style.ItemInnerSpacing.x, frame_bb.Min.y + style.FramePadding.y);
        RenderText(label_pos, label);
        window->DC.CursorMaxPos = ImMax(window->DC.CursorMaxPos, label_pos + label_size);
    }

    const ImU32 bg_col = GetColorU32(ImGuiCol_FrameBg);
    window->DrawList->AddRectFilled(frame_bb.Min, frame_bb.Max, bg_col, g.Style.FrameRounding, 0);
    window->DC.CursorPos += style.FramePadding;
    PushClipRect(frame_bb.Min + style.FramePadding, frame_bb.Max - style.FramePadding, false);
    if (out_size != nullptr)
    	*out_size = frame_size - style.FramePadding * 2.f;
    BeginGroup();

    return true;
}

void endFrame()
{
	using namespace ImGui;
	EndGroup();
	PopClipRect();
	EndGroup();
}

//! A utility structure which helps manage and render wrapped text within a specified width
struct WrappedTextBlock
{
    //! Contains each line of the wrapped text
    //! @note: each line is not guaranteed to be null-terminated, so size() should be used to determine its length
    std::vector<std::string_view> lines = {};
    //! The size of the wrapped text block including padding
    ImVec2 size = {};
    //! The vertical offset to visibly center the text within the block
    float topOffset = 0.0f;
    //! The font used for the wrapped text
    ImFont *font = nullptr;
    //! The font size used for the wrapped text
    float fontSize = 0.0f;

    //! Create a WrappedTextBlock from a line of text, automatically wrapping based on static width
    //! @param font The font to use for the wrapped text (pointer must be valid through the lifetime of this object)
    //! @param fontSize The font size to use for the wrapped text
    //! @param text The text to wrap (pointer must be valid through the lifetime of this object)
    //! @param width The width to wrap the text within
    //! @param minHeight The minimum height of the text block
    static WrappedTextBlock FromText(
        ImFont *font,
        float fontSize,
        const char *text,
        float width,
        float minHeight = 0.0f
    ) {
        WrappedTextBlock block;
        block.font = font;
        block.fontSize = fontSize;

        // Trim beginning of the string, leaving newlines intact
        while (std::isspace(*text) && *text != '\n') {
            ++text;
        }
        const char *end = text + std::strlen(text);
        // Trim trailing whitespace, leaving newlines intact
        while (end > text && std::isspace(end[-1]) && end[-1] != '\n') {
            --end;
        }

        const ImGuiStyle &style = ImGui::GetStyle();
        const float wrapWidth = std::max(1.0f, width - style.FramePadding.x * 2);
        ImFontBaked *baked = font->GetFontBaked(fontSize);
        const float glyphScale = fontSize / baked->Size;
        float inkTop = FLT_MAX;
        float inkBottom = -FLT_MAX;
        float textHeight = 0.0f; // Allocated height for the text block
        for (const char *line = text; line < end;)
        {
            const char *next = font->CalcWordWrapPosition(fontSize, line, end, wrapWidth);
            const char *lineEnd = next;

            // Trim trailing whitespace from the line
            while (lineEnd > line && std::isspace(lineEnd[-1])) {
                --lineEnd;
            }

            const float lineY = block.lines.size() * fontSize;
            block.lines.push_back(std::string_view(line, lineEnd - line));

            // Loop character-by-character to calculate inkTop and inkBottom
            for (const char *p = line; p < lineEnd;)
            {
                // Decode the next UTF-8 character
                auto codepoint = nowide::utf::utf_traits<char>::decode(p, lineEnd);
                if (codepoint == nowide::utf::illegal || codepoint == nowide::utf::incomplete) {
                    codepoint = IM_UNICODE_CODEPOINT_INVALID;
                }
                const ImFontGlyph *glyph = baked->FindGlyph(static_cast<ImWchar>(codepoint));
                if (glyph != nullptr && glyph->Visible)
                {
                    inkTop = std::min(inkTop, lineY + glyph->Y0 * glyphScale);
                    inkBottom = std::max(inkBottom, lineY + glyph->Y1 * glyphScale);
                }
            }

            line = next;

            // Trim leading whitespace for the next line
            while (line < end && std::isspace(*line)) {
                ++line;
            }

            textHeight += fontSize;
        }

        if (inkTop > inkBottom) {
            // No visible glyphs were found, set inkTop and inkBottom to 0 to avoid negative height
            inkTop = inkBottom = 0;
        }

        const float inkHeight = inkBottom - inkTop; // Visible height of the text block

        block.size = ImVec2(width, std::max(textHeight + style.FramePadding.y * 2, minHeight));
        block.topOffset = gui_centerIn(block.size.y, inkHeight) - inkTop;
        return block;
    }

    //! Draw the wrapped text block at the specified position within the current ImGui window
    //! @param dl The ImDrawList to draw on
    //! @param pos The top-left position to start drawing the text block
    void DrawText(ImDrawList *dl, const ImVec2& pos) const
    {
        const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
        float y = pos.y + topOffset;
        for (const std::string_view& line : lines)
        {
            const float lineWidth = ImGui::CalcTextSize(line.data(), line.data() + line.size()).x;
            dl->AddText(
                font,
                fontSize,
                ImVec2(pos.x + gui_centerIn(size.x, lineWidth), y), col, line.data(), line.data() + line.size()
            );
            y += fontSize;
        }
    }
};

bool VariableHeightButton(const char *label, ImVec2 size)
{
    float width = size.x;
    ImFont *font = ImGui::GetFont();
    const auto wrappedText = WrappedTextBlock::FromText(font, ImGui::GetFontSize(), label, width, size.y);

    // Draw the button without a label but use the label to form its unique ID
    ImGui::PushID(label);
    const bool clicked = ImGui::Button("##btn", wrappedText.size);
    ImGui::PopID();

    // Cache the location of the above button's rectangle
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();

    // Draw the label text centered within the button's rectangle, handling word wrapping and multiline text
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(min, max, true);
    wrappedText.DrawText(dl, min);
    dl->PopClipRect();

    return clicked;
}

#ifdef __SWITCH__

static constexpr unsigned Flags_Multiline = 1 << 31;

bool switchEditText(char *value, size_t capacity, ImGuiInputTextFlags flags, bool multiline);

static int switchInputTextCallback(ImGuiInputTextCallbackData *data)
{
	if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways && (data->Flags & ImGuiInputTextFlags_ReadOnly) == 0)
	{
		data->Buf[data->BufTextLen] = '\0';
		if (switchEditText(data->Buf, data->BufSize, data->Flags, (data->Flags & Flags_Multiline) != 0))
		{
			data->BufDirty = true;
			data->BufTextLen = strlen(data->Buf);
			ImGui::ClearActiveID();
			return 1;
		}
		ImGui::ClearActiveID();
	}
	return 0;
}
#endif

bool InputText(const char *label, std::string *str, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data)
{
#ifdef __SWITCH__
	if ((flags & ImGuiInputTextFlags_ReadOnly) == 0)
	{
		// TODO This doesn't handle growing the string capacity dynamically
		str->reserve(512);
		return ImGui::InputText(label, str, flags | ImGuiInputTextFlags_CallbackAlways, switchInputTextCallback);
	}
#endif
	return ImGui::InputText(label, str, flags, callback, user_data);
}

bool InputText(const char *label, char *str, size_t size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data)
{
#ifdef __SWITCH__
	if ((flags & ImGuiInputTextFlags_ReadOnly) == 0)
		return ImGui::InputText(label, str, size, flags | ImGuiInputTextFlags_CallbackAlways, switchInputTextCallback);
#endif
	return ImGui::InputText(label, str, size, flags, callback, user_data);
}

bool InputTextMultiline(const char* label, char* buf, size_t buf_size, const ImVec2& size, ImGuiInputTextFlags flags, ImGuiInputTextCallback callback, void* user_data)
{
#ifdef __SWITCH__
	if ((flags & ImGuiInputTextFlags_ReadOnly) == 0)
		return ImGui::InputTextMultiline(label, buf, buf_size, size, flags | ImGuiInputTextFlags_CallbackAlways | Flags_Multiline, switchInputTextCallback);
#endif
	return ImGui::InputTextMultiline(label, buf, buf_size, size, flags, callback, user_data);
}

bool TextFilter::Draw(const char* label, float width)
{
    if (width != 0.0f)
        ImGui::SetNextItemWidth(width);
    bool value_changed = InputText(label, InputBuf, IM_COUNTOF(InputBuf));
    if (value_changed)
        Build();
    return value_changed;
}

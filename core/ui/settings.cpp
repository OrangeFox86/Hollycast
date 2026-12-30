/*
	Copyright 2025 flyinghead
	Portions Copyright 2026 The Hollycast Authors

	This file is part of Flycast.

    Flycast is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    Flycast is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Flycast.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "settings.h"
#include "gui.h"
#include "gui_font.h"
#include "IconsFontAwesome6.h"
#include "mainui.h"
#include "log/LogManager.h"
#include "hw/maple/maple_if.h"
#include "imgui_stdlib.h"
#include "input/dreamlink/dreampotato.h"

#ifdef GDB_SERVER
#include "hw/mem/addrspace.h"
#endif

static void gui_settings_advanced()
{
#if FEAT_SHREC != DYNAREC_NONE
	const char* cpuModeValue = config::DynarecEnabled ? T("Dynarec") : T("Interpreter");
    if (ComboBox2Col::BeginCombo(T("CPU Mode"), cpuModeValue))
    {
		ComboBox2Col::Selectable(T("Dynarec"), config::DynarecEnabled, true,
				T("Use the dynamic recompiler. Recommended in most cases"));
		ComboBox2Col::Selectable(T("Interpreter"), config::DynarecEnabled, false,
				T("Use the interpreter. Very slow but may help in case of a dynarec problem"));
		ComboBox2Col::EndCombo();
	}

	OptionSlider(T("SH4 Clock"), config::Sh4Clock, 100, 300,
			T("Over/Underclock the main SH4 CPU. Default is 200 MHz. Other values may crash, freeze or trigger unexpected nuclear reactions."),
			"%d MHz");
#ifdef GDB_SERVER
	ImGui::Spacing();
	header("Virtual memory addresses");
	{
		void *ram_base, *ram, *vram, *aram;
		addrspace::getAddress(&ram_base, &ram, &vram, &aram);

		ImGui::Text("Base Address: %p", ram_base);

		if (ram == nullptr) {
			const ImVec4 gray(0.75f, 0.75f, 0.75f, 1.f);
			ImGui::TextColored(gray, "%s", "RAM adresses are not available until the emulation is started");
		} else {
			ImGui::Columns(3, "virtualMemoryAddress", false);
			ImGui::Text("RAM: %p", ram);
			ImGui::NextColumn();
			ImGui::Text("VRAM64: %p", vram);
			ImGui::NextColumn();
			ImGui::Text("ARAM: %p", aram);
			ImGui::Columns(1, nullptr, false);
		}

	}
	ImGui::Spacing();
	header("Debugging");
	{
		OptionCheckbox("Enable GDB", config::GDB, "GDB debugging support, disables Dynarec and dramatically reduces performance when a debugger is connected.");
		OptionCheckbox("Wait for connection", config::GDBWaitForConnection, "Start emulation once the debugger is connected.");
#ifndef __ANDROID
		OptionCheckbox("Serial Console", config::SerialConsole, "Dump the Dreamcast serial console to stdout");
		OptionCheckbox("Serial PTY", config::SerialPTY, "Requires the option \"Serial Console\" to work");
#endif

		static int gdbport = config::GDBPort;
		if (ImGui::InputInt("GDB port", &gdbport))
		{
			config::GDBPort = gdbport;
		}
		const ImGuiStyle& style = ImGui::GetStyle();
		ImGui::SameLine(0, style.ItemInnerSpacing.x);
		ShowHelpMarker("Default port is 3263");
	}
#endif
	ImGui::Spacing();
#endif
    header(T("Other"));
    {
    	OptionCheckbox(T("HLE BIOS"), config::UseReios, T("Force high-level BIOS emulation"));
        OptionCheckbox(T("Multi-threaded emulation"), config::ThreadedRendering,
        		T("Run the emulated CPU and GPU on different threads"));
#if !defined(__ANDROID) && !defined(GDB_SERVER)
        OptionCheckbox(T("Serial Console"), config::SerialConsole,
        		T("Dump the Dreamcast serial console to stdout"));
#endif
		{
			DisabledScope scope(game_started);
			OptionCheckbox(T("Dreamcast 32MB RAM Mod"), config::RamMod32MB,
					T("Enables 32MB RAM Mod for Dreamcast. May affect compatibility"));
		}
        OptionCheckbox(T("Dump Textures"), config::DumpTextures,
        		T("Dump all textures into data/texdump/<game id>"));
		ImGui::Indent();
		{
			DisabledScope scope(!config::DumpTextures.get());
			OptionCheckbox(T("Dump Replaced Textures"), config::DumpReplacedTextures,
					T("Always dump textures that are already replaced by custom textures"));
			OptionCheckbox(T("Discard Video and Animated Textures"), config::DumpUniqueTextures,
					T("Skip dumping video (YUV) and already updated textures"));
		}
		ImGui::Unindent();
        bool logToFile = config::loadBool("log", "LogToFile", false);
		if (CheckboxRow(T("Log to File"), &logToFile, T("Log debug information to flycast.log")))
			config::saveBool("log", "LogToFile", logToFile);
#ifdef SENTRY_UPLOAD
        OptionCheckbox(T("Automatically Report Crashes"), config::UploadCrashLogs,
        		T("Automatically upload crash reports to sentry.io to help in troubleshooting. No personal information is included."));
#endif
    }

#ifdef USE_LUA
	header(T("Lua Scripting"));
	{
		InputText(T("Lua Filename"), &config::LuaFileName.get(), ImGuiInputTextFlags_CharsNoBlank);
		ImGui::SameLine();
		ShowHelpMarker(T("Specify lua filename to use. Should be located in Flycast config folder. Defaults to flycast.lua when empty."));
	}
#endif
}

#if !defined(NDEBUG) || defined(DEBUGFAST) || FC_PROFILER

static void gui_debug_tab()
{
	header("Logging");
	{
		LogManager *logManager = LogManager::GetInstance();
		for (LogTypes::LOG_TYPE type = LogTypes::AICA; type < LogTypes::NUMBER_OF_LOGS; type = (LogTypes::LOG_TYPE)(type + 1))
		{
			bool enabled = logManager->IsEnabled(type, logManager->GetLogLevel());
			std::string name = std::string(logManager->GetShortName(type)) + " - " + logManager->GetFullName(type);
			if (ImGui::Checkbox(name.c_str(), &enabled) && logManager->GetLogLevel() > LogTypes::LWARNING) {
				logManager->SetEnable(type, enabled);
				config::saveBool("log", logManager->GetShortName(type), enabled);
			}
		}
		ImGui::Spacing();

		static const char *levels[] = { "Notice", "Error", "Warning", "Info", "Debug" };
		if (ComboBoxRow::BeginCombo("Log Verbosity", levels[logManager->GetLogLevel() - 1]))
		{
			for (std::size_t i = 0; i < std::size(levels); i++)
			{
				bool is_selected = logManager->GetLogLevel() - 1 == (int)i;
				if (ComboBoxRow::Selectable(levels[i], &is_selected)) {
					logManager->SetLogLevel((LogTypes::LOG_LEVELS)(i + 1));
					config::saveInt("log", "Verbosity", i + 1);
				}
				if (is_selected)
					ImGui::SetItemDefaultFocus();
			}
			ComboBoxRow::EndCombo();
		}
		InputText("Log Server", &config::LogServer.get(), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_CallbackCharFilter, dnsCharFilter);
        ImGui::SameLine();
        ShowHelpMarker("Log to this hostname[:port] with UDP. Default port is 31667.");
	}
#if FC_PROFILER
	ImGui::Spacing();
	header("Profiling");
	{

		OptionCheckbox("Enable", config::ProfilerEnabled, "Enable the profiler.");
		if (!config::ProfilerEnabled)
		{
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
		}
		OptionCheckbox("Display", config::ProfilerDrawToGUI, "Draw the profiler output in an overlay.");
		OptionCheckbox("Output to terminal", config::ProfilerOutputTTY, "Write the profiler output to the terminal");
		// TODO frame warning time
		if (!config::ProfilerEnabled)
		{
			ImGui::PopItemFlag();
			ImGui::PopStyleVar();
		}
	}
#endif
}
#endif

class VerticalTabBar
{
private:
	// Label of the currently selected tab.
	// Note: we don't want a translated label here, it should remain stable when locale changes.
	const char* activeLabel = nullptr;
	const char* nextFrameActiveLabel = nullptr;
	const float tabWidth;
	const float maxContentWidth;

	void EndHelper()
	{
		ImGui::EndChild(); // ##verticalTabBar
		ImGui::PopID();
	}

public:
	VerticalTabBar() = delete;

	VerticalTabBar(float tabWidth, float maxContentWidth):
		tabWidth(tabWidth),
		maxContentWidth(maxContentWidth)
	{}

	float TabBarWidth() const
	{
		return uiScaled(tabWidth);
	}

	float MaxContentWidth() const
	{
		return uiScaled(maxContentWidth);
	}

	bool BeginTabBar(const char* id)
	{
		ImGui::PushID(id);
		// Tab bar structure: tab list on left, active tab content on the right.
		// The right child is added when we encounter it in BeginTab().
		bool ret = ImGui::BeginChild("##verticalTabBar", ImVec2(TabBarWidth(), 0), ImGuiChildFlags_NavFlattened | ImGuiChildFlags_Borders);
		if (!ret)
			EndHelper();

		return ret;
	}

	void EndTabBar()
	{
		EndHelper();

		activeLabel = nextFrameActiveLabel;
	}

	bool BeginTab(const char* icon, const char* label)
	{
		std::string fullLabel = std::string(icon) + " " + T(label);

		// When we have no activeLabel stored, then the first tab becomes the active tab automatically
		if (activeLabel == nullptr) {
			activeLabel = label;
		}

		bool isActiveTab = activeLabel == label;
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ScaledVec2(6, 12));
		ImGui::PushFont(settingsTitleFont, 0.0f);
		bool pressed = ImGui::Selectable(fullLabel.c_str(), isActiveTab);
		ImGui::PopFont();
		ImGui::PopStyleVar();
		if (pressed) {
			// Delay changing the active selectable until the next frame.
			// This prevents accidentally rendering multiple tab contents in a single frame.
			nextFrameActiveLabel = label;
		}

		if (isActiveTab) {
			ImGui::EndChild(); // ##verticalTabBar
			ImGui::SameLine();
			ImGui::BeginChild(label, ImVec2(0, 0), ImGuiChildFlags_NavFlattened | ImGuiChildFlags_Borders,
					ImGuiWindowFlags_DragScrolling);

			// GetContentRegionAvail already subtracted the scrollbar width, but only when the scrollbar is visible.
            // To keep content from shifting over, subtract the scrollbar width ourselves when scrollbar is hidden.
			float availableWidth = ImGui::GetContentRegionAvail().x
					- (ImGui::GetScrollMaxY() > 0.0f ? 0.0f : ImGui::GetStyle().ScrollbarSize);
			float contentMargin = ImMax(availableWidth - MaxContentWidth(), 0.0f) / 2;
			float contentWidth = availableWidth - (contentMargin * 2);
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + contentMargin);
			ImGui::BeginChild("##contentContainer", ImVec2(contentWidth, 0), ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AutoResizeY);
		}

		return isActiveTab;
	}

	void EndTab()
	{
		// Calling the scroll funcs for each child allows drag scrolling to work in both the '##contentContainer' area and in the 'label' margins.
		scrollWhenDraggingOnVoid();
		windowDragScroll();
		ImGui::EndChild(); // ##contentContainer
		scrollWhenDraggingOnVoid();
		windowDragScroll();
		ImGui::EndChild(); // 'label' (active tab)
		ImGui::BeginChild("##verticalTabBar");
	}
};

static std::array<bool, 4> mapleDevicesChanges;
static std::array<std::array<bool, 2>, 4> expDevicesChanges;

void FinalizeMapleChanges()
{
	dreampotato::update();
	// Don't change device configuration if an arcade game is running
	if (!game_started || settings.platform.isConsole())
	{
		// Destroy changed devices, then create all devices, then reconnect changed devices
		for (unsigned bus = 0; bus < mapleDevicesChanges.size(); bus++)
		{
			if (mapleDevicesChanges[bus]) {
				mcfg_DestroyDevice(bus, 5); // also destroys expansion devices
			}
			else
			{
				if (expDevicesChanges[bus][0]) {
					mcfg_DestroyDevice(bus, 0);
					reset_vmus();
				}
				if (expDevicesChanges[bus][1]) {
					mcfg_DestroyDevice(bus, 1);
					reset_vmus();
				}
			}
		}

		mcfg_CreateDevices();
		for (unsigned bus = 0; bus < mapleDevicesChanges.size(); bus++)
		{
			bool busChanged = mapleDevicesChanges[bus];
			if (busChanged) {
				if (auto& device = MapleDevices[bus][5]; device != nullptr)
					device->requestReconnect();
			}

			if (busChanged || expDevicesChanges[bus][0]) {
				if (auto& device = MapleDevices[bus][0]; device != nullptr)
					device->requestReconnect();
			}
			if (busChanged || expDevicesChanges[bus][1]) {
				if (auto& device = MapleDevices[bus][1]; device != nullptr)
					device->requestReconnect();
			}
		}
	}
	mapleDevicesChanges = {};
	expDevicesChanges = {};
}

void gui_display_settings_header(ImVec2 normal_padding)
{
	ImguiStyleVar _(ImGuiStyleVar_FramePadding, normal_padding);
	ImGui::PushFont(settingsTitleFont, 0.0f);

	auto availableWidth = ImGui::GetContentRegionAvail().x;
    if (VariableHeightButton(T("Done"), ImVec2(availableWidth, uiScaled(30))))
    {
    	if (uiUserScaleUpdated)
    	{
    		uiUserScaleUpdated = false;
    		mainui_reinit();
    	}

		gui_hide_settings();

		FinalizeMapleChanges();
       	SaveSettings();
    }
	if (game_started)
	{
		if (config::Settings::instance().hasPerGameConfig())
		{
			if (VariableHeightButton(T("Delete Game Config"), ImVec2(availableWidth, uiScaled(30))))
			{
				config::Settings::instance().setPerGameConfig(false);
				config::Settings::instance().load(false);
				loadGameSpecificSettings();
			}
		}
		else
		{
			if (VariableHeightButton(T("Make Game Config"), ImVec2(availableWidth, uiScaled(30))))
				config::Settings::instance().setPerGameConfig(true);
		}
	}

	ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, uiScaled(14.f));
	ImGui::Separator();
	ImGui::PopStyleVar();
	ImGui::PopFont();
}

// Width of left panel (tab bar) in the settings dialog
static const float settingsTabBarWidth = 160.0f;
// Maximum width of the content area in the settings dialog
static const float settingsMaxContentWidth = 680.0f;
// Maximum width of the entire settings dialog (excess area for settings content is padded)
static const float settingsMaxDialogWidth = 1350.0f;
static VerticalTabBar settingsTabBar(settingsTabBarWidth, settingsMaxContentWidth);
static bool settingsVisible = false;
static constexpr const char *settingsPopupName = "###SettingsPopup";

void gui_show_settings()
{
	settingsVisible = true;
}

void gui_hide_settings()
{
	if (settingsVisible) {
		settingsVisible = false;
		if (ImGui::IsPopupOpen(settingsPopupName)) {
			ImGui::CloseCurrentPopup();
		}
	}
}

bool gui_is_settings_visible()
{
	return settingsVisible;
}

class SettingsDialog
{
public:
	SettingsDialog(VerticalTabBar& settingsTabBar, float maxDialogWidth) :
		minFloatingWidth(
			settingsTabBar.TabBarWidth() +
			(ImGui::GetStyle().ItemSpacing.x * 3) + // 3: left, right, and between tab bar and content
			settingsTabBar.MaxContentWidth() +
			ImGui::GetStyle().ScrollbarSize
		),
		maxSettingsWidth(uiScaled(maxDialogWidth))
	{}

	bool Begin()
	{
		// Floating window over the dimmed previous pane. The caller draws the previous pane first.
		const float topBottomMargin = uiScaled(60.f); // Total margin, split evenly above and below
		const float sideMargin = uiScaled(60.f);      // Total margin, split evenly left and right
		const float areaWidth = ImGui::GetIO().DisplaySize.x - insetLeft - insetRight;
		const float areaHeight = ImGui::GetIO().DisplaySize.y - insetTop - insetBottom;
		const float windowPadding = ImGui::GetStyle().WindowPadding.x * 2;
		const float minWindowWidth = minFloatingWidth + windowPadding;
		const float maxWindowWidth = maxSettingsWidth + windowPadding;
		const float windowHeight = areaHeight - topBottomMargin;
		// Float only when the minimum width fits; otherwise fill the whole area
		const bool floating = areaWidth >= minWindowWidth + sideMargin && windowHeight >= uiScaled(500.f);

		ImVec2 windowSize;
		float windowRounding = 0.0f;
		if (floating)
		{
			// When floating, grow with the available width up to the maximum
			const float windowWidth = std::min(areaWidth - sideMargin, maxWindowWidth);
			windowSize = ImVec2(windowWidth, windowHeight);
			windowRounding = ImGui::GetStyle().WindowRounding;
		}
		else
		{
			windowSize = ImVec2(areaWidth, areaHeight);
		}

		ImGui::SetNextWindowPos(ImVec2(insetLeft + areaWidth * 0.5f, insetTop + areaHeight * 0.5f),
				ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(windowSize);

		ImguiStyleVar _(ImGuiStyleVar_PopupRounding, windowRounding);
		ImguiStyleVar titleAlign(ImGuiStyleVar_WindowTitleAlign, ImVec2(0.5f, 0.5f));

		if (!ImGui::IsPopupOpen(ImGui::GetID(settingsPopupName), ImGuiPopupFlags_None))
			ImGui::OpenPopup(ImGui::GetID(settingsPopupName));
		ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.f, 0.f, 0.f, 0.5f));
		ImGui::PushStyleColor(ImGuiCol_PopupBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
		const std::string popupName = std::string(T("Settings")) + settingsPopupName;
		popupVisible = ImGui::BeginPopupModal(popupName.c_str(), nullptr,
				ImGuiWindowFlags_DragScrolling | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
				| ImGuiWindowFlags_NoCollapse);
		ImGui::PopStyleColor(2);
		if (!popupVisible)
			return false;

		return true;
	}

	~SettingsDialog()
	{
		if (popupVisible) {
			ImGui::EndPopup();
		}
	}

private:
	const float minFloatingWidth;
	const float maxSettingsWidth;
	bool popupVisible = false;
};

void gui_display_settings()
{
	SettingsDialog settingsDialog(settingsTabBar, settingsMaxDialogWidth);

	if (!settingsDialog.Begin())
		return;

	ImVec2 normal_padding = ImGui::GetStyle().FramePadding;

	if (ImGui::GetContentRegionAvail().x >= uiScaled(650.f))
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ScaledVec2(16, 6));
	else
		// low width
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ScaledVec2(4, 6));

    if (settingsTabBar.BeginTabBar("settings"))
    {
		gui_display_settings_header(normal_padding);

		if (settingsTabBar.BeginTab(ICON_FA_TOOLBOX, "General"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_general();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		if (settingsTabBar.BeginTab(ICON_FA_GAMEPAD, "Controls"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_controls(mapleDevicesChanges, expDevicesChanges);
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		if (settingsTabBar.BeginTab(ICON_FA_DISPLAY, "Video"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_video();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		if (settingsTabBar.BeginTab(ICON_FA_MUSIC, "Audio"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_audio();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		if (settingsTabBar.BeginTab(ICON_FA_WIFI, "Network"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_network();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		if (settingsTabBar.BeginTab(ICON_FA_MICROCHIP, "Advanced"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_advanced();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
#if !defined(NDEBUG) || defined(DEBUGFAST) || FC_PROFILER
		if (settingsTabBar.BeginTab(ICON_FA_BUG, "Debug"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_debug_tab();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
#endif
		if (settingsTabBar.BeginTab(ICON_FA_CIRCLE_INFO, "About"))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, normal_padding);
			gui_settings_about();
			ImGui::PopStyleVar();
			settingsTabBar.EndTab();
		}
		settingsTabBar.EndTabBar();
	}
	ImGui::PopStyleVar();

	scrollWhenDraggingOnVoid();
	windowDragScroll();
}


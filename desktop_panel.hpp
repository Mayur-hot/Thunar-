#pragma once
#include <gtk/gtk.h>
#include <string>
#include <vector>
#include "app_state.hpp"

struct PanelPluginItem {
	std::string id;      // "whisker", "show_desktop", "window_buttons", "separator", "systray", "volume", "battery", "clock"
	std::string label;
	bool enabled = true;
};

struct DesktopPanelConfig {
	std::string mode = "auto";      // "auto", "always", "never"
	std::string position = "bottom"; // "bottom", "top", "left", "right"
	int size = 34;
	bool clock_24h = false;
	std::vector<PanelPluginItem> plugins;

	static std::vector<PanelPluginItem> default_plugins();
	void load();
	void save() const;
};

bool is_external_panel_running();
void init_desktop_panel(AppState* app, const std::string& cli_panel_mode = "");
void destroy_desktop_panel();
void reposition_desktop_panel(AppState* app);
void show_panel_preferences_dialog(AppState* app);

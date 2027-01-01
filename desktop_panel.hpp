#pragma once
#include <gtk/gtk.h>
#include <string>
#include <vector>
#include <unordered_set>
#include "app_state.hpp"
struct AppState;

struct PanelPluginItem {
	std::string id;      // "whisker", "show_desktop", "window_buttons", "separator", "systray", "volume", "battery", "clock"
	std::string label;
	bool enabled = true;
};

struct DesktopPanelConfig {
	std::string mode = "auto";      // "auto", "always", "never"
	std::string position = "bottom";
	int monitor_index = -1; // "bottom", "top", "left", "right"
	int size = 34;
	bool clock_24h = false;
	bool autohide = false;
	bool peek_desktop_hover = false;
	bool show_date = false;
	bool show_battery_pct = false;
	bool hide_battery_pct_when_full = false;
	bool led_font = true;
	bool sysmon_cpu = true, sysmon_ram = true, sysmon_disk = true, sysmon_net = true, sysmon_gpu = true, sysmon_graph = false;
	bool win11_style = false;
	bool hide_window_titles = false;
	std::string window_grouping = "none"; // "none", "full", "always"
	bool wheel_switch_windows = true;
	bool show_hidden_apps = false;
	std::unordered_set<std::string> hidden_apps;
	int brightness_pct = -1;
	int night_light_pct = 100;
	int volume_pct = -1;
	bool volume_muted = false;
	int volume_hp_pct = -1;
	bool volume_hp_muted = false;
	int volume_spk_pct = -1;
	bool volume_spk_muted = false;
	std::string bt_preferred_codec = "aac";
	bool touchpad_enabled = true;
	bool auto_sleep_enabled = true;
	int auto_sleep_mins = 15;
	std::string power_mode = "balanced";
	std::string start_style = "icon"; // "icon_text", "icon", "text"
	std::string start_icon;
	bool start_icon_round = false;
	std::vector<std::string> quick_apps;
	std::vector<std::string> favorite_apps;
	bool favorites_init = false;
	bool safe_mode = false;
	std::vector<PanelPluginItem> plugins;

	static std::vector<PanelPluginItem> default_plugins();
	void load();
	void save() const;
	static void flush_now();
};

bool is_external_panel_running();
void init_desktop_panel(AppState* app, const std::string& cli_panel_mode = "", bool safe_mode = false);
void destroy_desktop_panel();
void get_desktop_panel_insets(int* top, int* bottom, int* left, int* right);
void get_desktop_panel_visible_insets(int* top, int* bottom, int* left, int* right);
void show_panel_preferences_dialog(AppState* app);
void show_desktop_logout_dialog(GtkWindow* parent);
void resync_desktop_panel_wm();
void refresh_panel_tray_backgrounds();
bool get_panel_peek_hover();
void set_panel_peek_hover(bool enable);
void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent, const std::string& display_desc);
void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent);

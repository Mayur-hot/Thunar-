#pragma once
#include <string>
#include <charconv>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <filesystem>
#include <cstdlib>
#include <glib.h>

namespace fs = std::filesystem;

inline std::string shell_quote_arg(const std::string& arg) {
	gchar* q = g_shell_quote(arg.c_str());
	std::string out = q ? q : arg;
	g_free(q);
	return out;
}

inline std::string detect_thunarx_extensions_dir() {
	std::vector<std::string> candidates;
#ifdef THUNARX_EXTENSIONS_DIR
	candidates.emplace_back(THUNARX_EXTENSIONS_DIR);
#endif
	candidates.emplace_back("/usr/lib/x86_64-linux-gnu/thunarx-3");
	candidates.emplace_back("/usr/lib/aarch64-linux-gnu/thunarx-3");
	candidates.emplace_back("/usr/lib64/thunarx-3");
	candidates.emplace_back("/usr/lib/thunarx-3");
	candidates.emplace_back("/usr/local/lib/thunarx-3");

	std::error_code ec;
	for (const auto& dir : candidates) {
		if (!dir.empty() && fs::exists(dir, ec) && fs::is_directory(dir, ec)) return dir;
		ec.clear();
	}
	for (const auto& dir : candidates) {
		if (!dir.empty()) return dir;
	}
	return "/usr/lib/thunarx-3";
}

struct ThunarConfig {
	bool show_hidden = false;
	bool show_unmounted_volumes = false;
	bool close_window_on_last_tab = true;
	bool restore_session_tabs = false;
	bool show_delete_in_context_menu = false;
	bool show_preview_pane = true;
	int icon_size = 48;
	std::string view_mode = "icon";
	std::string side_pane_mode = "places";
	int window_width = 1024;
	int window_height = 650;
	bool window_maximized = false;
	int separator_position = 200;
	int preview_width = 260;
	int dir_cache_max = 5;
	bool debug_copy_throttle = false;
	int debug_copy_kbps = 100;
	bool col_show_type = false;
	bool col_show_created = false;
	bool col_show_perms = false;
	bool col_show_owner = false;

	static fs::path get_ini_path() {
		const char* xdg = std::getenv("XDG_CONFIG_HOME");
		if (xdg && *xdg) return fs::path(xdg) / "thunar-cpp/settings.ini";
		const char* home = std::getenv("HOME");
		return fs::path(home ? home : "/tmp") / ".config/thunar-cpp/settings.ini";
	}

	static std::unordered_map<std::string, std::string> read_ini_map() {
		std::unordered_map<std::string, std::string> out;
		std::ifstream in(get_ini_path());
		if (!in) return out;
		std::string line;
		while (std::getline(in, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			if (line.empty() || line[0] == '#' || line[0] == '[') continue;
			size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			out[line.substr(0, eq)] = line.substr(eq + 1);
		}
		return out;
	}

	static void write_ini_value(const std::string& prop, const std::string& val) {
		auto kv = read_ini_map();
		kv[prop] = val;
		std::vector<std::string> keys;
		keys.reserve(kv.size());
		for (const auto& it : kv) keys.push_back(it.first);
		std::sort(keys.begin(), keys.end());
		fs::path ini = get_ini_path();
		std::error_code ec;
		fs::create_directories(ini.parent_path(), ec);
		fs::path tmp = ini.string() + ".tmp." + std::to_string(g_get_monotonic_time());
		std::ofstream out(tmp);
		if (!out) return;
		out << "[thunar]\n";
		for (const auto& k : keys) out << k << "=" << kv[k] << "\n";
		out.close();
		fs::rename(tmp, ini, ec);
		if (ec) fs::remove(tmp, ec);
	}

	static void set_ini_int(const std::string& prop, int val) {
		write_ini_value(prop, std::to_string(val));
	}

	static void set_ini_bool(const std::string& prop, bool val) {
		write_ini_value(prop, val ? "true" : "false");
	}

	static void set_ini_string(const std::string& prop, const std::string& val) {
		write_ini_value(prop, val);
	}

	void load() {
		auto props = read_ini_map();

		if (!props.empty()) {
			auto get_p = [&](const std::string& k) -> std::string {
				auto it = props.find(k);
				return (it != props.end()) ? it->second : "";
			};
			if (auto v = get_p("/last-show-hidden"); !v.empty()) show_hidden = (v == "true");
			if (auto v = get_p("/misc-show-unmounted-volumes"); !v.empty()) show_unmounted_volumes = (v == "true");
			if (auto v = get_p("/misc-close-window-on-last-tab"); !v.empty()) close_window_on_last_tab = (v == "true");
			if (auto v = get_p("/misc-restore-session-tabs"); !v.empty()) restore_session_tabs = (v == "true");
			if (auto v = get_p("/misc-show-delete-in-context-menu"); !v.empty()) show_delete_in_context_menu = (v == "true");
			if (auto v = get_p("/misc-show-preview-pane"); !v.empty()) show_preview_pane = (v == "true");
			auto parse_i = [](const std::string& str, int& out) {
				int tmp = 0;
				if (!str.empty() && std::from_chars(str.data(), str.data() + str.size(), tmp).ec == std::errc{}) out = tmp;
			};
			parse_i(get_p("/last-window-width"), window_width); window_width = std::max(400, window_width);
			parse_i(get_p("/last-window-height"), window_height); window_height = std::max(300, window_height);
			if (auto v = get_p("/last-window-maximized"); !v.empty()) window_maximized = (v == "true");
			parse_i(get_p("/last-separator-position"), separator_position); separator_position = std::max(100, separator_position);
			parse_i(get_p("/last-preview-width"), preview_width); preview_width = std::clamp(preview_width, 180, 1200);
			parse_i(get_p("/misc-dir-cache-max"), dir_cache_max); dir_cache_max = std::clamp(dir_cache_max, 0, 50);
			if (auto v = get_p("/misc-debug-copy-throttle"); !v.empty()) debug_copy_throttle = (v == "true");
			parse_i(get_p("/misc-debug-copy-kbps"), debug_copy_kbps); debug_copy_kbps = std::clamp(debug_copy_kbps, 1, 1024);
			if (auto v = get_p("/misc-col-type"); !v.empty()) col_show_type = (v == "true");
			if (auto v = get_p("/misc-col-created"); !v.empty()) col_show_created = (v == "true");
			if (auto v = get_p("/misc-col-perms"); !v.empty()) col_show_perms = (v == "true");
			if (auto v = get_p("/misc-col-owner"); !v.empty()) col_show_owner = (v == "true");
			if (auto v = get_p("/last-view"); !v.empty()) {
				if (v == "ThunarDetailsView") view_mode = "details";
				else if (v == "ThunarCompactView") view_mode = "compact";
				else view_mode = "icon";
			}
			if (auto v = get_p("/last-side-pane"); !v.empty()) {
				if (v == "ThunarTreeView" || v == "tree") side_pane_mode = "tree";
				else if (v == "void" || v == "hidden" || v == "none") side_pane_mode = "hidden";
				else side_pane_mode = "places";
			}
		}
	}

	void save_window_state() const {
		std::string thunar_v = (view_mode == "details") ? "ThunarDetailsView"
			: ((view_mode == "compact") ? "ThunarCompactView" : "ThunarIconView");
		std::string sp = (side_pane_mode == "tree") ? "ThunarTreeView"
			: ((side_pane_mode == "hidden") ? "void" : "ThunarShortcutsView");
		auto kv = read_ini_map();
		kv["/last-window-width"] = std::to_string(window_width);
		kv["/last-window-height"] = std::to_string(window_height);
		kv["/last-window-maximized"] = window_maximized ? "true" : "false";
		kv["/last-separator-position"] = std::to_string(separator_position);
		kv["/last-preview-width"] = std::to_string(preview_width);
		kv["/last-view"] = thunar_v;
		kv["/last-side-pane"] = sp;
		std::vector<std::string> keys;
		keys.reserve(kv.size());
		for (const auto& it : kv) keys.push_back(it.first);
		std::sort(keys.begin(), keys.end());
		fs::path ini = get_ini_path();
		std::error_code ec;
		fs::create_directories(ini.parent_path(), ec);
		fs::path tmp = ini.string() + ".tmp." + std::to_string(g_get_monotonic_time());
		std::ofstream out(tmp);
		if (!out) return;
		out << "[thunar]\n";
		for (const auto& k : keys) out << k << "=" << kv[k] << "\n";
		out.close();
		fs::rename(tmp, ini, ec);
		if (ec) fs::remove(tmp, ec);
	}

	void save_side_pane() const {
		std::string sp = (side_pane_mode == "tree") ? "ThunarTreeView"
			: ((side_pane_mode == "hidden") ? "void" : "ThunarShortcutsView");
		set_ini_string("/last-side-pane", sp);
	}

	void save() const {
		set_ini_bool("/last-show-hidden", show_hidden);
	}
};


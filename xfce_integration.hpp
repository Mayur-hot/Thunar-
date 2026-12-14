#pragma once
#include <string>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <filesystem>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>
#include <glib.h>

namespace fs = std::filesystem;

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
	int icon_size = 48;
	std::string view_mode = "icon";
	std::string side_pane_mode = "places"; // "places", "tree", or "hidden"
	int window_width = 1024;
	int window_height = 650;
	bool window_maximized = false;
	int separator_position = 200;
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
		std::ofstream out(ini);
		if (!out) return;
		out << "[thunar]\n";
		for (const auto& k : keys) out << k << "=" << kv[k] << "\n";
	}

	static bool has_xfconf_query() {
		static int cached = -1;
		if (cached != -1) return cached == 1;
		const char* path_env = std::getenv("PATH");
		if (path_env) {
			size_t start = 0;
			std::string pstr(path_env);
			while (start <= pstr.size()) {
				size_t colon = pstr.find(':', start);
				std::string dir = (colon == std::string::npos) ? pstr.substr(start) : pstr.substr(start, colon - start);
				if (!dir.empty() && access((dir + "/xfconf-query").c_str(), X_OK) == 0) {
					cached = 1;
					return true;
				}
				if (colon == std::string::npos) break;
				start = colon + 1;
			}
		}
		cached = 0;
		return false;
	}

	static void spawn_xfconf_set(const std::string& channel, const std::string& prop,
	                             const char* type_name, const std::string& val) {
		gchar* argv[] = {
			const_cast<gchar*>("xfconf-query"),
			const_cast<gchar*>("-c"), const_cast<gchar*>(channel.c_str()),
			const_cast<gchar*>("-p"), const_cast<gchar*>(prop.c_str()),
			const_cast<gchar*>("-n"),
			const_cast<gchar*>("-t"), const_cast<gchar*>(type_name),
			const_cast<gchar*>("-s"), const_cast<gchar*>(val.c_str()),
			nullptr
		};
		g_spawn_sync(nullptr, argv, nullptr,
		             static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
		             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
	}

	static void set_xfconf_int(const std::string& prop, int val) {
		std::string s = std::to_string(val);
		write_ini_value(prop, s);
		if (!has_xfconf_query()) return;
		spawn_xfconf_set("thunar", prop, "int", s);
	}

	static void set_xfconf_bool(const std::string& prop, bool val) {
		std::string s = val ? "true" : "false";
		write_ini_value(prop, s);
		if (!has_xfconf_query()) return;
		spawn_xfconf_set("thunar", prop, "bool", s);
	}

	static void set_xfconf_string(const std::string& prop, const std::string& val) {
		write_ini_value(prop, val);
		if (!has_xfconf_query()) return;
		spawn_xfconf_set("thunar", prop, "string", val);
	}

	static std::unordered_map<std::string, std::string> read_xfconf_map() {
		std::unordered_map<std::string, std::string> out;
		if (!has_xfconf_query()) return out;
		gchar* raw = nullptr;
		gchar* argv[] = {
			const_cast<gchar*>("xfconf-query"),
			const_cast<gchar*>("-c"), const_cast<gchar*>("thunar"),
			const_cast<gchar*>("-l"), const_cast<gchar*>("-v"), nullptr
		};
		if (g_spawn_sync(nullptr, argv, nullptr,
		                 static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
		                 nullptr, nullptr, &raw, nullptr, nullptr, nullptr) && raw) {
			std::string s(raw);
			size_t pos = 0;
			while (pos < s.size()) {
				size_t nl = s.find('\n', pos);
				std::string line = (nl == std::string::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
				pos = (nl == std::string::npos) ? s.size() : (nl + 1);
				size_t sp = line.find_first_of(" \t");
				if (sp == std::string::npos) continue;
				std::string key = line.substr(0, sp);
				size_t vs = line.find_first_not_of(" \t", sp);
				if (vs == std::string::npos) continue;
				std::string val = line.substr(vs);
				while (!val.empty() && (val.back() == '\r' || val.back() == '\n')) val.pop_back();
				out[key] = std::move(val);
			}
		}
		g_free(raw);
		return out;
	}

	void load() {
		std::unordered_map<std::string, std::string> props = read_xfconf_map();
		for (const auto& kv : read_ini_map()) {
			if (!props.count(kv.first)) props[kv.first] = kv.second;
		}

		const char* home = std::getenv("HOME");
		if (home) {
			fs::path cfg = fs::path(home) / ".config/xfce4/xfconf/xfce-perchannel-xml/thunar.xml";
			std::ifstream f(cfg);
			std::string line;
			while (std::getline(f, line)) {
				size_t np = line.find("name=\"");
				size_t vp = line.find("value=\"");
				if (np == std::string::npos || vp == std::string::npos) continue;
				np += 6;
				size_t ne = line.find('"', np);
				vp += 7;
				size_t ve = line.find('"', vp);
				if (ne == std::string::npos || ve == std::string::npos) continue;
				std::string key = line.substr(np, ne - np);
				if (!key.empty() && key[0] != '/') key = "/" + key;
				if (!props.count(key)) props[key] = line.substr(vp, ve - vp);
			}
		}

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
			try { if (auto v = get_p("/last-window-width"); !v.empty()) window_width = std::max(400, std::stoi(v)); } catch (...) {}
			try { if (auto v = get_p("/last-window-height"); !v.empty()) window_height = std::max(300, std::stoi(v)); } catch (...) {}
			if (auto v = get_p("/last-window-maximized"); !v.empty()) window_maximized = (v == "true");
			try { if (auto v = get_p("/last-separator-position"); !v.empty()) separator_position = std::max(100, std::stoi(v)); } catch (...) {}
			try { if (auto v = get_p("/misc-dir-cache-max"); !v.empty()) dir_cache_max = std::clamp(std::stoi(v), 0, 50); } catch (...) {}
			if (auto v = get_p("/misc-debug-copy-throttle"); !v.empty()) debug_copy_throttle = (v == "true");
			try { if (auto v = get_p("/misc-debug-copy-kbps"); !v.empty()) debug_copy_kbps = std::clamp(std::stoi(v), 1, 1024); } catch (...) {}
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
		set_xfconf_int("/last-window-width", window_width);
		set_xfconf_int("/last-window-height", window_height);
		set_xfconf_bool("/last-window-maximized", window_maximized);
		set_xfconf_int("/last-separator-position", separator_position);
		set_xfconf_string("/last-view", thunar_v);
		save_side_pane();
	}

	void save_side_pane() const {
		std::string sp = (side_pane_mode == "tree") ? "ThunarTreeView"
			: ((side_pane_mode == "hidden") ? "void" : "ThunarShortcutsView");
		set_xfconf_string("/last-side-pane", sp);
	}

	void save() const {
		set_xfconf_bool("/last-show-hidden", show_hidden);
	}
};

inline void set_xfce_wallpaper(const std::string& image_path) {
	if (!ThunarConfig::has_xfconf_query()) return;
	gchar* out = nullptr;
	gchar* list_argv[] = {
		const_cast<gchar*>("xfconf-query"),
		const_cast<gchar*>("-c"), const_cast<gchar*>("xfce4-desktop"),
		const_cast<gchar*>("-l"), nullptr
	};
	if (!g_spawn_sync(nullptr, list_argv, nullptr,
	                  static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
	                  nullptr, nullptr, &out, nullptr, nullptr, nullptr) || !out) {
		g_free(out);
		return;
	}
	std::string listing(out);
	g_free(out);
	size_t pos = 0;
	while (pos < listing.size()) {
		size_t nl = listing.find('\n', pos);
		std::string prop = (nl == std::string::npos) ? listing.substr(pos) : listing.substr(pos, nl - pos);
		pos = (nl == std::string::npos) ? listing.size() : (nl + 1);
		while (!prop.empty() && (prop.back() == '\r' || prop.back() == ' ' || prop.back() == '\t')) prop.pop_back();
		if (prop.size() < 11 || prop.compare(prop.size() - 11, 11, "/last-image") != 0) continue;
		ThunarConfig::spawn_xfconf_set("xfce4-desktop", prop, "string", image_path);
	}
}
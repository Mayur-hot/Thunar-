#pragma once
#include <string>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <cstdlib>
#include <dlfcn.h>

namespace fs = std::filesystem;

struct ThunarConfig {
	bool show_hidden = false;
	bool show_unmounted_volumes = true;
	int icon_size = 48;
	std::string view_mode = "icon";
	int window_width = 1024;
	int window_height = 650;
	int window_x = -1;
	int window_y = -1;
	bool window_maximized = false;
	int separator_position = 200;
	int dir_cache_max = 5;
	bool debug_copy_throttle = false;
	int debug_copy_kbps = 100;
	bool col_show_type = false;
	bool col_show_created = false;
	bool col_show_perms = false;
	bool col_show_owner = false;

	static std::string query_xfconf(const std::string& prop) {
		std::string cmd = "xfconf-query -c thunar -p " + prop + " 2>/dev/null";
		FILE* pipe = popen(cmd.c_str(), "r");
		if (!pipe) return "";
		char buf[128] = {0};
		std::string res;
		if (fgets(buf, sizeof(buf), pipe) != nullptr) res = buf;
		pclose(pipe);
		while (!res.empty() && (res.back() == '\n' || res.back() == '\r')) res.pop_back();
		return res;
	}

	static void set_xfconf_int(const std::string& prop, int val) {
		std::string cmd = "xfconf-query -c thunar -p " + prop + " -n -t int -s " + std::to_string(val) + " 2>/dev/null";
		int r = std::system(cmd.c_str()); (void)r;
	}

	static void set_xfconf_bool(const std::string& prop, bool val) {
		std::string cmd = "xfconf-query -c thunar -p " + prop + " -n -t bool -s " + std::string(val ? "true" : "false") + " 2>/dev/null";
		int r = std::system(cmd.c_str()); (void)r;
	}

	void load() {
		std::unordered_map<std::string, std::string> props;
		FILE* pipe = popen("xfconf-query -c thunar -l -v 2>/dev/null", "r");
		if (pipe) {
			char buf[512] = {0};
			while (fgets(buf, sizeof(buf), pipe) != nullptr) {
				std::string line(buf);
				while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
				if (line.empty() || line[0] != '/') continue;
				size_t sp = line.find_first_of(" \t");
				if (sp == std::string::npos) continue;
				std::string key = line.substr(0, sp);
				size_t val_start = line.find_first_not_of(" \t", sp);
				std::string val = (val_start == std::string::npos) ? "" : line.substr(val_start);
				props[std::move(key)] = std::move(val);
			}
			pclose(pipe);
		}

		if (!props.empty()) {
			auto get_p = [&](const std::string& k) -> std::string {
				auto it = props.find(k);
				return (it != props.end()) ? it->second : "";
			};
			if (auto v = get_p("/last-show-hidden"); !v.empty()) show_hidden = (v == "true");
			if (auto v = get_p("/misc-show-unmounted-volumes"); !v.empty()) show_unmounted_volumes = (v == "true");
			try { if (auto v = get_p("/last-window-width"); !v.empty()) window_width = std::max(400, std::stoi(v)); } catch (...) {}
			try { if (auto v = get_p("/last-window-height"); !v.empty()) window_height = std::max(300, std::stoi(v)); } catch (...) {}
			if (auto v = get_p("/last-window-maximized"); !v.empty()) window_maximized = (v == "true");
			try { if (auto v = get_p("/last-separator-position"); !v.empty()) separator_position = std::max(100, std::stoi(v)); } catch (...) {}
			try { if (auto v = get_p("/last-window-x"); !v.empty()) window_x = std::stoi(v); } catch (...) {}
			try { if (auto v = get_p("/last-window-y"); !v.empty()) window_y = std::stoi(v); } catch (...) {}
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
			return;
		}

		// Fallback to reading thunar.xml directly if xfconfd is unavailable
		const char* home = std::getenv("HOME");
		if (!home) return;
		fs::path cfg = fs::path(home) / ".config/xfce4/xfconf/xfce-perchannel-xml/thunar.xml";
		if (!fs::exists(cfg)) return;
		std::ifstream f(cfg);
		std::string line;
		while (std::getline(f, line)) {
			if (line.find("last-show-hidden") != std::string::npos)
				show_hidden = (line.find("true") != std::string::npos);
			if (line.find("last-view") != std::string::npos) {
				if (line.find("ThunarDetailsView") != std::string::npos) view_mode = "details";
				else if (line.find("ThunarCompactView") != std::string::npos) view_mode = "compact";
				else view_mode = "icon";
			}
		}
	}

	void save_window_state() const {
		std::string thunar_v = (view_mode == "details") ? "ThunarDetailsView"
			: ((view_mode == "compact") ? "ThunarCompactView" : "ThunarIconView");
		std::string batch =
			"xfconf-query -c thunar -p /last-window-width -n -t int -s " + std::to_string(window_width) + " 2>/dev/null; "
			"xfconf-query -c thunar -p /last-window-height -n -t int -s " + std::to_string(window_height) + " 2>/dev/null; "
			"xfconf-query -c thunar -p /last-window-maximized -n -t bool -s " + std::string(window_maximized ? "true" : "false") + " 2>/dev/null; "
			"xfconf-query -c thunar -p /last-separator-position -n -t int -s " + std::to_string(separator_position) + " 2>/dev/null; "
			"xfconf-query -c thunar -p /last-view -n -t string -s " + thunar_v + " 2>/dev/null";
		if (window_x >= 0) batch += "; xfconf-query -c thunar -p /last-window-x -n -t int -s " + std::to_string(window_x) + " 2>/dev/null";
		if (window_y >= 0) batch += "; xfconf-query -c thunar -p /last-window-y -n -t int -s " + std::to_string(window_y) + " 2>/dev/null";
		int r = std::system(batch.c_str()); (void)r;
	}

	void save() const {
		std::string val = show_hidden ? "true" : "false";
		std::string cmd = "xfconf-query -c thunar -p /last-show-hidden -n -t bool -s " + val + " 2>/dev/null";
		int ret = std::system(cmd.c_str());
		(void)ret;

		const char* home = std::getenv("HOME");
		if (!home) return;
		fs::path dir = fs::path(home) / ".config/xfce4/xfconf/xfce-perchannel-xml";
		fs::path cfg = dir / "thunar.xml";
		if (!fs::exists(cfg)) {
			std::error_code ec;
			fs::create_directories(dir, ec);
			std::ofstream out(cfg);
			out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
			    << "<channel name=\"thunar\" version=\"1.0\">\n"
			    << "  <property name=\"last-show-hidden\" type=\"bool\" value=\"" << val << "\"/>\n"
			    << "</channel>\n";
		}
	}
};

inline void set_xfce_wallpaper(const std::string& image_path) {
	auto sh_quote = [](const std::string& s) {
		std::string q = "'";
		for (char c : s) {
			if (c == '\'') q += "'\\''";
			else q += c;
		}
		q += "'";
		return q;
	};
	FILE* pipe = popen("xfconf-query -c xfce4-desktop -l | grep last-image", "r");
	if (!pipe) return;
	char buffer[512];
	while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
		std::string prop(buffer);
		size_t end = prop.find_last_not_of(" \n\r\t");
		if (end != std::string::npos) prop.erase(end + 1);
		std::string cmd = "xfconf-query -c xfce4-desktop -p " + sh_quote(prop) + " -s " + sh_quote(image_path);
		int ret = std::system(cmd.c_str());
		(void)ret;
	}
	pclose(pipe);
}

class PluginManager {
	std::vector<void*> handles;
public:
	std::vector<std::string> loaded_names;

	void load_plugins(const std::string& dir) {
		std::error_code ec;
		if (!fs::exists(dir, ec)) return;
		for (const auto& entry : fs::directory_iterator(dir, ec)) {
			if (entry.path().extension() == ".so") {
				loaded_names.push_back(entry.path().filename().string());
			}
		}
	}

	~PluginManager() {
		for (void* h : handles) dlclose(h);
	}
};
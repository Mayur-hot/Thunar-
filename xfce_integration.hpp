#pragma once
#include <string>
#include <algorithm>
#include <vector>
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
		// 1. Try live xfconf-query first
		FILE* pipe = popen("xfconf-query -c thunar -p /last-show-hidden 2>/dev/null", "r");
		if (pipe) {
			char buf[64] = {0};
			if (fgets(buf, sizeof(buf), pipe) != nullptr) {
				std::string out(buf);
				show_hidden = (out.find("true") != std::string::npos);
				pclose(pipe);
				goto load_view;
			}
			pclose(pipe);
		}

		// 2. Fallback to reading thunar.xml directly
		{
			const char* home = std::getenv("HOME");
			if (!home) return;
			fs::path cfg = fs::path(home) / ".config/xfce4/xfconf/xfce-perchannel-xml/thunar.xml";
			if (!fs::exists(cfg)) return;
			std::ifstream f(cfg);
			std::string line;
			while (std::getline(f, line)) {
				if (line.find("last-show-hidden") != std::string::npos)
					show_hidden = (line.find("true") != std::string::npos);
			}
		}

	load_view:
		{
			std::string unm_str = query_xfconf("/misc-show-unmounted-volumes");
			if (!unm_str.empty()) show_unmounted_volumes = (unm_str == "true");
			std::string w_str = query_xfconf("/last-window-width");
			std::string h_str = query_xfconf("/last-window-height");
			std::string max_str = query_xfconf("/last-window-maximized");
			std::string sep_str = query_xfconf("/last-separator-position");
			std::string x_str = query_xfconf("/last-window-x");
			std::string y_str = query_xfconf("/last-window-y");

			try { if (!w_str.empty()) window_width = std::max(400, std::stoi(w_str)); } catch (...) {}
			try { if (!h_str.empty()) window_height = std::max(300, std::stoi(h_str)); } catch (...) {}
			if (!max_str.empty()) window_maximized = (max_str == "true");
			try { if (!sep_str.empty()) separator_position = std::max(100, std::stoi(sep_str)); } catch (...) {}
			try { if (!x_str.empty()) window_x = std::stoi(x_str); } catch (...) {}
			try { if (!y_str.empty()) window_y = std::stoi(y_str); } catch (...) {}
			std::string cache_str = query_xfconf("/misc-dir-cache-max");
			try { if (!cache_str.empty()) dir_cache_max = std::clamp(std::stoi(cache_str), 0, 50); } catch (...) {}
			std::string dbg_en_str = query_xfconf("/misc-debug-copy-throttle");
			if (!dbg_en_str.empty()) debug_copy_throttle = (dbg_en_str == "true");
			std::string dbg_kb_str = query_xfconf("/misc-debug-copy-kbps");
			try { if (!dbg_kb_str.empty()) debug_copy_kbps = std::clamp(std::stoi(dbg_kb_str), 1, 1024); } catch (...) {}
		}

		const char* home = std::getenv("HOME");
		if (!home) return;
		fs::path cfg = fs::path(home) / ".config/xfce4/xfconf/xfce-perchannel-xml/thunar.xml";
		if (!fs::exists(cfg)) return;
		std::ifstream f(cfg);
		std::string line;
		while (std::getline(f, line)) {
			if (line.find("last-view") != std::string::npos) {
				if (line.find("ThunarDetailsView") != std::string::npos) view_mode = "details";
				else if (line.find("ThunarCompactView") != std::string::npos) view_mode = "compact";
				else view_mode = "icon";
			}
		}
	}

	void save_window_state() const {
		set_xfconf_int("/last-window-width", window_width);
		set_xfconf_int("/last-window-height", window_height);
		set_xfconf_bool("/last-window-maximized", window_maximized);
		set_xfconf_int("/last-separator-position", separator_position);
		if (window_x >= 0) set_xfconf_int("/last-window-x", window_x);
		if (window_y >= 0) set_xfconf_int("/last-window-y", window_y);
		std::string thunar_v = (view_mode == "details") ? "ThunarDetailsView"
			: ((view_mode == "compact") ? "ThunarCompactView" : "ThunarIconView");
		std::string vcmd = "xfconf-query -c thunar -p /last-view -n -t string -s " + thunar_v + " 2>/dev/null";
		int r = std::system(vcmd.c_str()); (void)r;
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
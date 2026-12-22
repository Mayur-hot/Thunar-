#pragma once
#include <gtk/gtk.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>
#include "xfce_integration.hpp"

namespace folder_color_service {

inline bool& enabled_ref() { static bool e = false; return e; }
inline bool& loaded_ref() { static bool l = false; return l; }
inline std::unordered_map<std::string, std::string>& colors_map() {
	static std::unordered_map<std::string, std::string> m;
	return m;
}
inline DebouncedDiskFile& disk_file() { static DebouncedDiskFile f; return f; }

inline fs::path ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "folder_colors.ini";
}

inline void load() {
	colors_map().clear();
	loaded_ref() = true;
	std::ifstream in(ini_path());
	std::string line;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		size_t tab = line.find('\t');
		if (tab == std::string::npos || tab == 0) continue;
		std::string col = line.substr(0, tab), p = line.substr(tab + 1);
		if (!col.empty() && !p.empty()) colors_map()[p] = col;
	}
}

inline void save() {
	std::ostringstream out;
	for (const auto& kv : colors_map()) out << kv.second << "\t" << kv.first << "\n";
	disk_file().queue(ini_path(), out.str());
}

inline void set_enabled(bool en) {
	enabled_ref() = en;
	if (en && !loaded_ref()) load();
	if (!en) { colors_map().clear(); loaded_ref() = false; }
}

inline std::string get_color(const std::string& path) {
	if (!enabled_ref()) return "";
	if (!loaded_ref()) load();
	auto it = colors_map().find(path);
	return (it != colors_map().end()) ? it->second : "";
}

inline void set_color(const std::string& path, const std::string& color) {
	if (!enabled_ref() || path.empty()) return;
	if (!loaded_ref()) load();
	if (color.empty()) colors_map().erase(path);
	else colors_map()[path] = color;
	save();
}

inline GdkPixbuf* tint_folder_pixbuf(GdkPixbuf* base, const std::string& color) {
	if (!base || color.empty()) return nullptr;
	double tr = 1.0, tg = 1.0, tb = 1.0;
	if (color == "blue")        { tr = 0.28; tg = 0.58; tb = 0.96; }
	else if (color == "green")  { tr = 0.24; tg = 0.78; tb = 0.48; }
	else if (color == "orange") { tr = 0.96; tg = 0.56; tb = 0.16; }
	else if (color == "purple") { tr = 0.68; tg = 0.36; tb = 0.88; }
	else if (color == "red")    { tr = 0.92; tg = 0.28; tb = 0.30; }
	else return nullptr;
	GdkPixbuf* out = gdk_pixbuf_copy(base);
	if (!out) return nullptr;
	int w = gdk_pixbuf_get_width(out), h = gdk_pixbuf_get_height(out);
	int rs = gdk_pixbuf_get_rowstride(out), nc = gdk_pixbuf_get_n_channels(out);
	guchar* px = gdk_pixbuf_get_pixels(out);
	for (int y = 0; y < h; ++y) {
		guchar* row = px + y * rs;
		for (int x = 0; x < w; ++x) {
			guchar* p = row + x * nc;
			if (nc == 4 && p[3] == 0) continue;
			double lum = (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0;
			double boost = std::min(1.0, lum * 1.25);
			p[0] = static_cast<guchar>(std::clamp(boost * tr * 255.0, 0.0, 255.0));
			p[1] = static_cast<guchar>(std::clamp(boost * tg * 255.0, 0.0, 255.0));
			p[2] = static_cast<guchar>(std::clamp(boost * tb * 255.0, 0.0, 255.0));
		}
	}
	return out;
}

} // namespace folder_color_service

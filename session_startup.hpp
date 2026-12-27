#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_set>
#include <algorithm>
#include <functional>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

struct StartupEntryItem {
	std::string id;          // filename e.g. "polkit-gnome-authentication-agent-1.desktop"
	std::string name;
	std::string comment;
	std::string exec;
	std::string icon;
	std::string category;    // "GNOME Services", "KDE Services", "User Startup"
	fs::path user_file;
	fs::path sys_file;
	bool enabled = true;
	bool is_user_only = false;
};

inline std::string classify_autostart_category(const std::string& fn, const std::string& only_in, bool is_user_only) {
	std::string low_fn = to_lower(fn);
	std::string low_only = to_lower(only_in);
	if (low_only.find("gnome") != std::string::npos || low_fn.find("gnome") != std::string::npos ||
	    low_fn.rfind("gsd-", 0) == 0 || low_fn.find("evolution-alarm") != std::string::npos ||
	    low_fn.find("at-spi") != std::string::npos) {
		return "GNOME Services";
	}
	if (low_only.find("kde") != std::string::npos || low_fn.find("kde") != std::string::npos ||
	    low_fn.rfind("org.kde.", 0) == 0 || low_fn.find("kwallet") != std::string::npos ||
	    low_fn.find("plasma") != std::string::npos) {
		return "KDE Services";
	}
	return is_user_only ? "User Startup" : "User Startup";
}

inline std::vector<StartupEntryItem> scan_xdg_autostart_entries() {
	std::vector<StartupEntryItem> out;
	fs::path user_dir = fs::path(g_get_user_config_dir()) / "autostart";
	fs::path sys_dir = "/etc/xdg/autostart";
	std::unordered_set<std::string> seen;
	std::error_code ec;

	auto parse_desktop = [&](const fs::path& fp, bool in_user) -> StartupEntryItem {
		StartupEntryItem it;
		it.id = fp.filename().string();
		it.name = fp.stem().string();
		it.icon = "application-x-executable";
		it.enabled = true;
		GKeyFile* kf = g_key_file_new();
		if (g_key_file_load_from_file(kf, fp.c_str(), G_KEY_FILE_NONE, nullptr)) {
			if (gchar* nm = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", nullptr, nullptr)) { it.name = nm; g_free(nm); }
			if (gchar* cm = g_key_file_get_locale_string(kf, "Desktop Entry", "Comment", nullptr, nullptr)) { it.comment = cm; g_free(cm); }
			if (gchar* ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", nullptr)) { it.exec = ex; g_free(ex); }
			if (gchar* ic = g_key_file_get_string(kf, "Desktop Entry", "Icon", nullptr)) { it.icon = ic; g_free(ic); }
			if (g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", nullptr)) it.enabled = false;
			gchar* only = g_key_file_get_string(kf, "Desktop Entry", "OnlyShowIn", nullptr);
			std::string only_s = only ? only : "";
			g_free(only);
			it.category = classify_autostart_category(it.id, only_s, in_user);
		}
		g_key_file_free(kf);
		return it;
	};

	if (fs::is_directory(user_dir, ec)) {
		for (const auto& de : fs::directory_iterator(user_dir, fs::directory_options::skip_permission_denied, ec)) {
			if (de.path().extension() != ".desktop") continue;
			std::string fn = de.path().filename().string();
			if (fn.find("thunar-cpp") != std::string::npos || fn == "xfdesktop.desktop") continue;
			seen.insert(fn);
			fs::path sys_cand = sys_dir / fn;
			bool has_sys = fs::is_regular_file(sys_cand, ec);
			StartupEntryItem it = parse_desktop(de.path(), !has_sys);
			it.user_file = de.path();
			if (has_sys) it.sys_file = sys_cand;
			it.is_user_only = !has_sys;
			if (it.is_user_only && it.category == "User Startup") it.category = "User Startup";
			out.push_back(std::move(it));
		}
	}
	if (fs::is_directory(sys_dir, ec)) {
		for (const auto& de : fs::directory_iterator(sys_dir, fs::directory_options::skip_permission_denied, ec)) {
			if (de.path().extension() != ".desktop") continue;
			std::string fn = de.path().filename().string();
			if (seen.count(fn)) continue;
			if (fn.find("thunar-cpp") != std::string::npos || fn == "xfdesktop.desktop") continue;
			StartupEntryItem it = parse_desktop(de.path(), false);
			it.user_file = user_dir / fn;
			it.sys_file = de.path();
			it.is_user_only = false;
			if (it.exec.empty()) continue;
			out.push_back(std::move(it));
		}
	}
	std::sort(out.begin(), out.end(), [](const StartupEntryItem& a, const StartupEntryItem& b) {
		return g_ascii_strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
	});
	return out;
}

inline void set_xdg_autostart_enabled(const StartupEntryItem& item, bool enable) {
	std::error_code ec;
	fs::path udir = fs::path(g_get_user_config_dir()) / "autostart";
	fs::create_directories(udir, ec);
	fs::path target = item.user_file.empty() ? (udir / item.id) : item.user_file;
	fs::path src = fs::is_regular_file(target, ec) ? target : item.sys_file;

	GKeyFile* kf = g_key_file_new();
	bool loaded = (!src.empty() && fs::is_regular_file(src, ec) &&
	               g_key_file_load_from_file(kf, src.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr));
	if (!loaded) {
		g_key_file_set_string(kf, "Desktop Entry", "Type", "Application");
		g_key_file_set_string(kf, "Desktop Entry", "Name", item.name.c_str());
		g_key_file_set_string(kf, "Desktop Entry", "Exec", item.exec.c_str());
	}
	g_key_file_set_boolean(kf, "Desktop Entry", "Hidden", enable ? FALSE : TRUE);
	if (enable && g_key_file_has_key(kf, "Desktop Entry", "OnlyShowIn", nullptr)) {
		g_key_file_remove_key(kf, "Desktop Entry", "OnlyShowIn", nullptr);
	}
	gsize len = 0;
	gchar* data = g_key_file_to_data(kf, &len, nullptr);
	if (data) {
		atomic_write_file(target, std::string(data, len));
		g_free(data);
	}
	g_key_file_free(kf);
}

inline bool add_user_autostart_entry(const std::string& name, const std::string& cmd, const std::string& comment) {
	if (name.empty() || cmd.empty()) return false;
	std::string slug;
	for (char c : name) {
		if (g_ascii_isalnum(c)) slug += static_cast<char>(g_ascii_tolower(c));
		else if (c == ' ' || c == '-' || c == '_') slug += '-';
	}
	if (slug.empty()) slug = "custom-app";
	fs::path udir = fs::path(g_get_user_config_dir()) / "autostart";
	std::error_code ec;
	fs::create_directories(udir, ec);
	fs::path dst = udir / (slug + ".desktop");
	int idx = 2;
	while (fs::exists(dst, ec)) dst = udir / (slug + "-" + std::to_string(idx++) + ".desktop");

	GKeyFile* kf = g_key_file_new();
	g_key_file_set_string(kf, "Desktop Entry", "Type", "Application");
	g_key_file_set_string(kf, "Desktop Entry", "Name", name.c_str());
	g_key_file_set_string(kf, "Desktop Entry", "Exec", cmd.c_str());
	if (!comment.empty()) g_key_file_set_string(kf, "Desktop Entry", "Comment", comment.c_str());
	g_key_file_set_string(kf, "Desktop Entry", "Icon", "application-x-executable");
	g_key_file_set_boolean(kf, "Desktop Entry", "Hidden", FALSE);
	gsize len = 0;
	gchar* data = g_key_file_to_data(kf, &len, nullptr);
	bool ok = false;
	if (data) { ok = atomic_write_file(dst, std::string(data, len)); g_free(data); }
	g_key_file_free(kf);
	return ok;
}

#pragma once
#include "startmenu_service.hpp"
void save_desktop_prefs_only(AppState* app);
#include "network_service.hpp"
#include <gtk/gtk.h>
#include <filesystem>
#include <vector>
#include <string>
#include <sstream>
#include <cstdio>
#include <malloc.h>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <sys/utsname.h>
#include <sys/sysinfo.h>
#include <sys/statvfs.h>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include "app_state.hpp"
#include "desktop_panel.hpp"
#include "i18n.hpp"
#include "win7_theme.hpp"
#include "unity_service.hpp"
#include "window_snap_service.hpp"
#include "clipboard_service.hpp"
#include "eq_dsp_service.hpp"
#include "wm_switcher_service.hpp"
#include "task_manager_service.hpp"
#include "compositor_service.hpp"
#include "wm_theme_gallery.hpp"
#include "disk_monitor.hpp"
#include "net_monitor.hpp"
#include "session_startup.hpp"
#include "session_dialogs.hpp"

namespace fs = std::filesystem;

std::string get_freedesktop_thumb_path(const std::string& filepath, bool large);
void set_desktop_wallpaper_live(AppState* app, const std::string& img_path);
void set_desktop_wallpaper_mode_live(AppState* app, const std::string& mode);
void set_desktop_bg_color_live(AppState* app, const std::string& hex_col);
void spotlight_prev_wallpaper(AppState* app);
void spotlight_next_wallpaper(AppState* app);
char get_spotlight_pref(const std::string& path);
void set_spotlight_pref(const std::string& path, char vote);
std::string pick_random_spotlight_wallpaper(const std::string& exclude_path, const std::string& source = "local");
void load_desktop_prefs(AppState* app);
void persist_desktop_prefs_and_refresh(AppState* app);
void refresh_sidebar(AppState* app);
void show_desktop_osd(AppState* app, const std::string& msg);
void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent, const std::string& display_desc = "");
inline void sync_desktop_props_ui(AppState* app);

struct XrandrOutputInfo {
	std::string name;
	std::string current_mode;
	std::vector<std::string> modes;
};

inline std::vector<XrandrOutputInfo> query_xrandr_outputs() {
	std::vector<XrandrOutputInfo> out_list;
	gchar* stdout_buf = nullptr;
	gchar* argv[] = { const_cast<gchar*>("xrandr"), const_cast<gchar*>("--query"), nullptr };
	if (!g_spawn_sync(nullptr, argv, nullptr,
	                  static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
	                  nullptr, nullptr, &stdout_buf, nullptr, nullptr, nullptr) || !stdout_buf) {
		g_free(stdout_buf);
		return out_list;
	}

	std::istringstream all_lines(stdout_buf);
	g_free(stdout_buf);
	std::string line;
	XrandrOutputInfo* cur = nullptr;
	while (std::getline(all_lines, line)) {
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
		if (line.empty()) continue;

		if (line[0] != ' ' && line[0] != '\t') {
			size_t sp = line.find(' ');
			if (sp != std::string::npos && line.find(" connected", sp) != std::string::npos) {
				out_list.push_back({line.substr(0, sp), "", {}});
				cur = &out_list.back();
			} else {
				cur = nullptr;
			}
		} else if (cur) {
			std::istringstream iss(line);
			std::string mode_str;
			iss >> mode_str;
			if (mode_str.find('x') != std::string::npos) {
				if (std::find(cur->modes.begin(), cur->modes.end(), mode_str) == cur->modes.end()) {
					cur->modes.push_back(mode_str);
				}
				if (line.find('*') != std::string::npos) {
					cur->current_mode = mode_str;
				}
			}
		}
	}
	return out_list;
}

inline double query_current_dpi() {
	if (GtkSettings* gs = gtk_settings_get_default()) {
		gint xft = 0;
		g_object_get(gs, "gtk-xft-dpi", &xft, nullptr);
		if (xft > 0) return static_cast<double>(xft) / 1024.0;
	}
	GdkScreen* scr = gdk_screen_get_default();
	if (scr) {
		double r = gdk_screen_get_resolution(scr);
		if (r > 0.0) return r;
	}
	return 96.0;
}

inline void apply_display_res_and_dpi(const std::string& output_name, const std::string& mode, double dpi) {
	if (!output_name.empty() && !mode.empty()) {
		gchar* argv[] = {
			const_cast<gchar*>("xrandr"),
			const_cast<gchar*>("--output"), const_cast<gchar*>(output_name.c_str()),
			const_cast<gchar*>("--mode"), const_cast<gchar*>(mode.c_str()),
			nullptr
		};
		g_spawn_sync(nullptr, argv, nullptr,
		             static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
		             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
	}
	if (dpi >= 48.0 && dpi <= 480.0) {
		int xft_dpi = static_cast<int>(dpi * 1024.0 + 0.5);
		if (GtkSettings* gs = gtk_settings_get_default())
			g_object_set(gs, "gtk-xft-dpi", xft_dpi, nullptr);
		if (GdkScreen* scr = gdk_screen_get_default())
			gdk_screen_set_resolution(scr, dpi);
		fs::path ini = fs::path(g_get_user_config_dir()) / "gtk-3.0/settings.ini";
		std::error_code ec; fs::create_directories(ini.parent_path(), ec);
		std::vector<std::string> lns;
		if (std::ifstream in{ini}) {
			std::string ln;
			while (std::getline(in, ln)) {
				while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
				if (ln == "[Settings]" || ln.rfind("gtk-xft-dpi=", 0) == 0 || ln.empty()) continue;
				lns.push_back(ln);
			}
		}
		fs::path tmp = ini.string() + ".tmp." + std::to_string(g_get_monotonic_time());
		if (std::ofstream out{tmp}) {
			out << "[Settings]\ngtk-xft-dpi=" << xft_dpi << "\n";
			for (const auto& l : lns) out << l << "\n";
			out.close(); fs::rename(tmp, ini, ec); if (ec) fs::remove(tmp, ec);
		}
		char dpi_buf[32];
		std::snprintf(dpi_buf, sizeof(dpi_buf), "%.2f", dpi);
		std::string dcmd = std::string("xrandr --dpi ") + dpi_buf + " 2>/dev/null; "
		                 + "printf 'Xft.dpi: %s\\n' " + dpi_buf + " | xrdb -merge 2>/dev/null; "
		                 + "xfconf-query -c xsettings -p /Xft/DPI -s " + dpi_buf + " 2>/dev/null; "
		                 + "true";
		gchar* d_argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(dcmd.c_str()), nullptr };
		g_spawn_async(nullptr, d_argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

inline void confirm_resolution_change(
	GtkWindow* parent,
	const std::string& output_name,
	const std::string& prev_mode,
	const std::string& new_mode,
	std::function<void(bool kept)> on_done
) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		"Keep New Resolution?",
		parent,
		GTK_DIALOG_MODAL,
		"_Revert", GTK_RESPONSE_CANCEL,
		"_Keep Resolution", GTK_RESPONSE_ACCEPT,
		nullptr
	);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);

	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 14);

	std::string hdr_txt = "Switched " + output_name + " to " + new_mode + ".";
	GtkWidget* hdr_lbl = gtk_label_new(nullptr);
	gchar* esc = g_markup_escape_text(hdr_txt.c_str(), -1);
	gchar* mk = g_strdup_printf("<b>%s</b>", esc);
	gtk_label_set_markup(GTK_LABEL(hdr_lbl), mk);
	gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
	g_free(esc);
	g_free(mk);

	GtkWidget* count_lbl = gtk_label_new("Reverting to previous resolution in 10 seconds...");
	gtk_widget_set_halign(count_lbl, GTK_ALIGN_START);

	gtk_box_pack_start(GTK_BOX(vbox), hdr_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), count_lbl, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(content), vbox);
	gtk_widget_show_all(dlg);

	struct CountdownCtx {
		GtkDialog* dlg;
		GtkLabel* lbl;
		int secs_left = 10;
	};
	CountdownCtx ctx{GTK_DIALOG(dlg), GTK_LABEL(count_lbl), 10};

	guint timer_id = g_timeout_add_seconds(1, +[](gpointer d) -> gboolean {
		auto* c = static_cast<CountdownCtx*>(d);
		c->secs_left--;
		if (c->secs_left <= 0) {
			gtk_dialog_response(c->dlg, GTK_RESPONSE_CANCEL);
			return G_SOURCE_REMOVE;
		}
		std::string msg = "Reverting to previous resolution in " + std::to_string(c->secs_left) +
			(c->secs_left == 1 ? " second..." : " seconds...");
		gtk_label_set_text(c->lbl, msg.c_str());
		return G_SOURCE_CONTINUE;
	}, &ctx);

	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	if (timer_id != 0) g_source_remove(timer_id);
	gtk_widget_destroy(dlg);

	bool kept = (resp == GTK_RESPONSE_ACCEPT);
	if (!kept && !prev_mode.empty()) {
		apply_display_res_and_dpi(output_name, prev_mode, query_current_dpi());
		resync_desktop_panel_wm();
	}
	if (on_done) on_done(kept);
}

struct AppearanceLists {
	std::vector<std::string> gtk_themes;
	std::vector<std::string> icon_themes;
	std::vector<std::string> cursor_themes;
};

inline AppearanceLists scan_system_appearance() {
	AppearanceLists out;
	std::unordered_set<std::string> seen_g, seen_i, seen_c;
	const char* hm = std::getenv("HOME");
	std::vector<fs::path> tdirs = {"/usr/share/themes", "/usr/local/share/themes"};
	std::vector<fs::path> idirs = {"/usr/share/icons", "/usr/local/share/icons"};
	if (hm) {
		tdirs.push_back(fs::path(hm) / ".themes"); tdirs.push_back(fs::path(hm) / ".local/share/themes");
		idirs.push_back(fs::path(hm) / ".icons"); idirs.push_back(fs::path(hm) / ".local/share/icons");
	}
	std::error_code ec;
	for (const auto& d : tdirs) {
		if (!fs::is_directory(d, ec)) continue;
		for (const auto& de : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
			std::string nm = de.path().filename().string();
			if (!nm.empty() && nm[0] != '.' && (fs::exists(de.path() / "gtk-3.0", ec) || fs::exists(de.path() / "gtk-3.20", ec)))
				if (seen_g.insert(nm).second) out.gtk_themes.push_back(nm);
		}
	}
	for (const auto& d : idirs) {
		if (!fs::is_directory(d, ec)) continue;
		for (const auto& de : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
			std::string nm = de.path().filename().string();
			if (nm.empty() || nm[0] == '.' || nm == "default" || nm == "hicolor") continue;
			if (fs::is_directory(de.path() / "cursors", ec) && seen_c.insert(nm).second) out.cursor_themes.push_back(nm);
			if (fs::exists(de.path() / "index.theme", ec) && seen_i.insert(nm).second) out.icon_themes.push_back(nm);
		}
	}
	auto ci_sort = [](std::vector<std::string>& v) {
		std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) { return g_ascii_strcasecmp(a.c_str(), b.c_str()) < 0; });
	};
	ci_sort(out.gtk_themes); ci_sort(out.icon_themes); ci_sort(out.cursor_themes);
	out.cursor_themes.insert(out.cursor_themes.begin(), "Default");
	return out;
}

inline bool theme_has_wm_decor(const std::string& name, const char* subdir) {
	if (name.empty()) return false;
	const char* hm = std::getenv("HOME");
	std::error_code ec;
	std::vector<fs::path> dirs = {"/usr/share/themes", "/usr/local/share/themes"};
	if (hm) { dirs.insert(dirs.begin(), fs::path(hm) / ".local/share/themes"); dirs.insert(dirs.begin(), fs::path(hm) / ".themes"); }
	for (const auto& d : dirs) if (fs::is_directory(d / name / subdir, ec)) return true;
	return false;
}

inline std::string read_openbox_rc_theme() {
	std::string xml = read_openbox_rc();
	if (xml.empty()) return "";
	size_t tp = xml.find("<theme>");
	size_t n1 = (tp != std::string::npos) ? xml.find("<name>", tp) : std::string::npos;
	size_t n2 = (n1 != std::string::npos) ? xml.find("</name>", n1) : std::string::npos;
	return (n2 != std::string::npos) ? xml.substr(n1 + 6, n2 - (n1 + 6)) : "";
}

inline void apply_wm_decoration_theme(const std::string& preferred, bool dark_fallback = false) {
	std::string wm_thm;
	if (theme_has_wm_decor(preferred, "xfwm4")) wm_thm = preferred;
	else {
		const char* cands[] = { dark_fallback ? "Adwaita-dark" : "Adwaita", dark_fallback ? "Arc-Dark" : "Arc", "Greybird", "Default", "Kokodi" };
		for (const char* c : cands) if (theme_has_wm_decor(c, "xfwm4")) { wm_thm = c; break; }
	}
	std::string ob_thm;
	if (theme_has_wm_decor(preferred, "openbox-3")) ob_thm = preferred;
	else {
		const char* ob_cands[] = {
			dark_fallback ? "Onyx" : "Clearlooks",
			dark_fallback ? "Nightmare" : "Natura",
			dark_fallback ? "Onyx-Citrus" : "Bear2",
			dark_fallback ? "Mikachu" : "Orang",
			"Syscrash"
		};
		for (const char* c : ob_cands) if (theme_has_wm_decor(c, "openbox-3")) { ob_thm = c; break; }
	}
	if (!ob_thm.empty() && ob_thm != read_openbox_rc_theme()) {
		std::string xml = read_openbox_rc();
		size_t tp = xml.find("<theme>");
		size_t n1 = (tp != std::string::npos) ? xml.find("<name>", tp) : std::string::npos;
		size_t n2 = (n1 != std::string::npos) ? xml.find("</name>", n1) : std::string::npos;
		if (n2 != std::string::npos) {
			xml.replace(n1 + 6, n2 - (n1 + 6), ob_thm);
			write_openbox_rc(xml, false);
		}
	}
	if (!ob_thm.empty()) reconfigure_openbox();
	if (!wm_thm.empty()) {
		gchar* qw = g_shell_quote(wm_thm.c_str());
		std::string cmd = std::string("xfconf-query -c xfwm4 -p /general/theme -s ") + qw + " 2>/dev/null; "
		                + "gsettings set org.gnome.Marco.general theme " + qw + " 2>/dev/null; true";
		g_free(qw);
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
	}
	const char* hm = std::getenv("HOME");
	fs::path fb_init = wm_switcher_service::fluxbox_isolated_dir() / "init";
	std::error_code fec;
	if (!fb_init.empty() && fs::is_regular_file(fb_init, fec)) {
		std::vector<fs::path> fb_dirs = { fs::path(hm) / ".fluxbox/styles", "/usr/share/fluxbox/styles", "/usr/local/share/fluxbox/styles" };
		std::string fb_style;
		const char* fb_cands[] = {
			dark_fallback ? "bora_black" : "Clean",
			dark_fallback ? "NightRun" : "bora_blue",
			dark_fallback ? "ubuntu-dark" : "ubuntu-light",
			dark_fallback ? "zimek_darkblue" : "Results",
			"Meta"
		};
		for (const auto& d : fb_dirs) {
			if (!fb_style.empty()) break;
			if (fs::exists(d / preferred, fec)) { fb_style = (d / preferred).string(); break; }
			for (const char* c : fb_cands) if (fs::exists(d / c, fec)) { fb_style = (d / c).string(); break; }
		}
		if (!fb_style.empty()) {
			std::ifstream in(fb_init); std::vector<std::string> lns; std::string ln; bool found = false;
			while (std::getline(in, ln)) {
				if (ln.rfind("session.styleFile:", 0) == 0) { lns.push_back("session.styleFile:	" + fb_style); found = true; }
				else lns.push_back(ln);
			}
			if (!found) lns.push_back("session.styleFile:	" + fb_style);
			fs::path tmp = fb_init.string() + ".tmp." + std::to_string(g_get_monotonic_time());
			if (std::ofstream out{tmp}) { for (const auto& l : lns) out << l << "\n"; out.close(); fs::rename(tmp, fb_init, fec); if (fec) fs::remove(tmp, fec); }
			gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>("pgrep -x fluxbox >/dev/null 2>&1 && pkill -HUP -x fluxbox 2>/dev/null || true"), nullptr };
			g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
		}
	}
	fs::path ic_dir = wm_switcher_service::prepare_icewm_config();
	if (!ic_dir.empty() && fs::is_directory(ic_dir, fec)) {
		std::vector<fs::path> ic_dirs = { ic_dir / "themes", "/usr/share/icewm/themes", "/usr/local/share/icewm/themes" };
		if (hm) ic_dirs.insert(ic_dirs.begin(), fs::path(hm) / ".icewm/themes");
		const char* ic_cands[] = {
			dark_fallback ? "icedesert/default.theme" : "metal2/default.theme",
			dark_fallback ? "infadel2/default.theme" : "motif/default.theme",
			"win95/default.theme"
		};
		for (const char* cand : ic_cands) {
			bool hit = false;
			for (const auto& d : ic_dirs) if (fs::is_regular_file(d / cand, fec)) { hit = true; break; }
			if (hit) {
				atomic_write_file(ic_dir / "theme", std::string("Theme=\"") + cand + "\"\n");
				std::string rcmd = "pgrep -u $(id -u) -x icewm >/dev/null 2>&1 && ICEWM_PRIVCFG=" + shell_quote_arg(ic_dir.string()) + " pkill -u $(id -u) -HUP -x icewm >/dev/null 2>&1 || true";
				gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(rcmd.c_str()), nullptr };
				g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
				break;
			}
		}
	}
}

inline std::string resolve_paired_icon_theme(
	const std::string& base_ico, bool want_dark,
	const std::vector<std::string>& installed
) {
	if (base_ico.empty()) return base_ico;
	std::string stem = base_ico;
	for (const char* suf : {"-Dark", "-dark", "-Light", "-light"}) {
		size_t n = std::strlen(suf);
		if (stem.size() > n && stem.compare(stem.size() - n, n, suf) == 0) {
			stem.resize(stem.size() - n);
			break;
		}
	}
	auto find_ic = [&](const std::string& cand) -> std::string {
		for (const auto& it : installed)
			if (g_ascii_strcasecmp(it.c_str(), cand.c_str()) == 0) return it;
		return "";
	};
	if (want_dark) {
		for (const char* s : {"-Dark", "-dark"})
			if (auto m = find_ic(stem + s); !m.empty()) return m;
	} else {
		for (const char* s : {"-Light", "-light", ""})
			if (auto m = find_ic(stem + s); !m.empty()) return m;
	}
	return base_ico;
}

inline void apply_overlay_scrollbars_setting(bool enable) {
	if (GtkSettings* gs = gtk_settings_get_default())
		g_object_set(gs, "gtk-overlay-scrolling", enable ? TRUE : FALSE, nullptr);
	setenv("GTK_OVERLAY_SCROLLING", enable ? "1" : "0", 1);
	fs::path ini = fs::path(g_get_user_config_dir()) / "gtk-3.0/settings.ini";
	std::error_code ec; fs::create_directories(ini.parent_path(), ec);
	std::vector<std::string> lines;
	if (std::ifstream in{ini}) {
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln == "[Settings]" || ln.rfind("gtk-overlay-scrolling=", 0) == 0 || ln.empty()) continue;
			lines.push_back(ln);
		}
	}
	std::ostringstream out;
	out << "[Settings]\ngtk-overlay-scrolling=" << (enable ? "1" : "0") << "\n";
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(ini, out.str());
	g_spawn_command_line_async("dbus-update-activation-environment GTK_OVERLAY_SCROLLING 2>/dev/null; [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd GTK_OVERLAY_SCROLLING 2>/dev/null || true", nullptr);
}

inline void save_and_apply_gtk_appearance(const std::string& gtk_thm, const std::string& ico_thm, const std::string& cur_thm, bool dark_pref) {
	if (GtkSettings* gs = gtk_settings_get_default()) {
		if (!gtk_thm.empty()) g_object_set(gs, "gtk-theme-name", gtk_thm.c_str(), nullptr);
		if (!ico_thm.empty()) g_object_set(gs, "gtk-icon-theme-name", ico_thm.c_str(), nullptr);
		if (!cur_thm.empty()) {
			if (cur_thm == "Default") unsetenv("XCURSOR_THEME");
			else setenv("XCURSOR_THEME", cur_thm.c_str(), 1);
			g_object_set(gs, "gtk-cursor-theme-name", (cur_thm == "Default" ? "" : cur_thm.c_str()), nullptr);
			if (GdkWindow* rw = gdk_get_default_root_window()) {
				if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_display_get_default(), "left_ptr")) {
					gdk_window_set_cursor(rw, cur);
					g_object_unref(cur);
				}
			}
		}
		g_object_set(gs, "gtk-application-prefer-dark-theme", dark_pref ? TRUE : FALSE, nullptr);
	}
	std::string eff_cur = (cur_thm == "Default") ? "Adwaita" : cur_thm;
	if (!cur_thm.empty()) {
		if (const char* hm = std::getenv("HOME")) {
			std::error_code cec;
			fs::path def_dir = fs::path(hm) / ".icons/default";
			fs::path def_idx = def_dir / "index.theme";
			fs::path loc_dir = fs::path(hm) / ".local/share/icons/default";
			if (cur_thm == "Default") {
				fs::remove(def_idx, cec);
				fs::remove(loc_dir / "index.theme", cec);
			} else {
				std::string idx_body = "[Icon Theme]\nName=Default\nComment=Default Cursor Theme\nInherits=" + cur_thm + "\n";
				for (const auto& d : {def_dir, loc_dir}) {
					atomic_write_file(d / "index.theme", idx_body);
				}
			}
		}
	}
	fs::path ini = fs::path(g_get_user_config_dir()) / "gtk-3.0/settings.ini";
	std::error_code ec; fs::create_directories(ini.parent_path(), ec);
	std::vector<std::string> lines;
	{ std::ifstream in(ini); std::string ln;
	  while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		if (ln.rfind("gtk-theme-name=", 0) == 0 || ln.rfind("gtk-icon-theme-name=", 0) == 0 ||
		    ln.rfind("gtk-cursor-theme-name=", 0) == 0 || ln.rfind("gtk-application-prefer-dark-theme=", 0) == 0 || ln == "[Settings]") continue;
		if (!ln.empty()) lines.push_back(ln);
	  }
	}
	std::ostringstream out;
	out << "[Settings]\n";
	if (!gtk_thm.empty()) out << "gtk-theme-name=" << gtk_thm << "\n";
	if (!ico_thm.empty()) out << "gtk-icon-theme-name=" << ico_thm << "\n";
	if (!cur_thm.empty()) out << "gtk-cursor-theme-name=" << cur_thm << "\n";
	out << "gtk-application-prefer-dark-theme=" << (dark_pref ? "1" : "0") << "\n";
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(ini, out.str());
	gchar *qg = g_shell_quote(gtk_thm.c_str()), *qi = g_shell_quote(ico_thm.c_str()), *qc = g_shell_quote(eff_cur.c_str());
	const char* cscheme = dark_pref ? "'prefer-dark'" : "'default'";
	std::string xcmd = std::string("xfconf-query -c xsettings -p /Net/ThemeName -s ") + qg + " 2>/dev/null; "
	                 + "xfconf-query -c xsettings -p /Net/IconThemeName -s " + qi + " 2>/dev/null; "
	                 + "xfconf-query -c xsettings -p /Gtk/CursorThemeName -s " + qc + " 2>/dev/null; "
	                 + "gsettings set org.gnome.desktop.interface gtk-theme " + qg + " 2>/dev/null; "
	                 + "gsettings set org.gnome.desktop.interface icon-theme " + qi + " 2>/dev/null; "
	                 + "gsettings set org.gnome.desktop.interface color-scheme " + cscheme + " 2>/dev/null; "
	                 + "gsettings set org.gnome.desktop.interface cursor-theme " + qc + " 2>/dev/null; "
	                 + "printf 'Xcursor.theme: %s\\n' " + qc + " | xrdb -merge 2>/dev/null; "
	                 + "if [ -f \"$HOME/.Xresources\" ]; then sed -i '/^Xcursor\\.theme:/d' \"$HOME/.Xresources\"; fi; "
	                 + "printf 'Xcursor.theme: %s\\n' " + qc + " >> \"$HOME/.Xresources\"; "
	                 + "XCURSOR_THEME=" + std::string(qc) + " xsetroot -cursor_name left_ptr 2>/dev/null; "
	                 + "if pgrep -u $(id -u) -x icewm >/dev/null 2>&1; then ICEWM_PRIVCFG=" + shell_quote_arg(wm_switcher_service::icewm_isolated_dir().string()) + " XCURSOR_THEME=" + std::string(qc) + " pkill -u $(id -u) -HUP -x icewm >/dev/null 2>&1 || true; fi; "
	                 + "pgrep -u $(id -u) -x openbox >/dev/null 2>&1 && openbox --reconfigure 2>/dev/null || true";
	g_free(qg); g_free(qi); g_free(qc);
	gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(xcmd.c_str()), nullptr };
	g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
}


inline GtkWidget* build_about_pc_tab() {
	auto run_cmd = [](const char* cmd) -> std::string {
		gchar* out = nullptr; std::string res;
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
		if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
			res = out;
			while (!res.empty() && (res.back() == '\n' || res.back() == '\r' || res.back() == ' ')) res.pop_back();
		}
		g_free(out); return res;
	};
	GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget* stack = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	GtkWidget* sidebar = gtk_stack_sidebar_new();
	gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(stack));
	gtk_widget_set_size_request(sidebar, 160, -1);
	gtk_box_pack_start(GTK_BOX(hbox), sidebar, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), stack, TRUE, TRUE, 0);
	GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(bar), 6);
	GtkWidget* copy_btn = gtk_button_new_with_label("Copy Specs");
	GtkWidget* ref_btn = gtk_button_new_with_label("Refresh");
	gtk_box_pack_end(GTK_BOX(bar), copy_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(bar), ref_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), hbox, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), bar, FALSE, FALSE, 0);

	auto populate = [stack, outer, run_cmd]() {
		GList* ch = gtk_container_get_children(GTK_CONTAINER(stack));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		g_object_set_data_full(G_OBJECT(outer), "about_pc_report", g_strdup("Probing system hardware..."), g_free);
		GtkWidget* load_lbl = gtk_label_new("Probing system hardware...");
		gtk_stack_add_titled(GTK_STACK(stack), load_lbl, "pc_loading", "Loading...");
		gtk_widget_show_all(stack);
		g_object_ref(stack); g_object_ref(outer);
		std::thread([stack, outer, run_cmd]() {
			std::string gpus = run_cmd("lspci 2>/dev/null | grep -iE 'vga|3d|display' | sed 's/^[^:]*: //'");
			std::string glr = run_cmd("glxinfo -B 2>/dev/null | awk -F': ' '/OpenGL renderer string|OpenGL version string/{print $2}' | paste -sd ' | ' -");
			std::string xr = run_cmd("xrandr --query 2>/dev/null | awk '/ connected/{print $1 \" \" $3}' | paste -sd ', ' -");
			std::string disks = run_cmd("lsblk -dn -o NAME,SIZE,MODEL 2>/dev/null | grep -v '^loop'");
			std::string ips = run_cmd("ip -br -4 addr 2>/dev/null | awk '$1!=\"lo\"{print $1 \": \" $3}' | paste -sd ', ' -");
			std::string pa = run_cmd("pactl info 2>/dev/null | awk -F': ' '/Server Name|Default Sink/{print $2}' | paste -sd ' — ' -");
			struct ProbeRes { GtkWidget *stack, *outer; std::string gpus, glr, xr, disks, ips, pa; };
			auto* pr = new ProbeRes{stack, outer, std::move(gpus), std::move(glr), std::move(xr), std::move(disks), std::move(ips), std::move(pa)};
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				std::unique_ptr<ProbeRes> h(static_cast<ProbeRes*>(d));
				if (!GTK_IS_STACK(h->stack) || !GTK_IS_WIDGET(h->outer)) {
					if (h->stack) g_object_unref(h->stack);
					if (h->outer) g_object_unref(h->outer);
					return G_SOURCE_REMOVE;
				}
				GtkWidget *stack = h->stack, *outer = h->outer;
				std::string gpus = std::move(h->gpus), glr = std::move(h->glr), xr = std::move(h->xr);
				std::string disks = std::move(h->disks), ips = std::move(h->ips), pa = std::move(h->pa);
				GList* ch2 = gtk_container_get_children(GTK_CONTAINER(stack));
				for (GList* l = ch2; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
				g_list_free(ch2);
		struct utsname uts{}; uname(&uts);
		std::string os_name = "Linux";
		if (std::ifstream f("/etc/os-release"); f) {
			std::string ln;
			while (std::getline(f, ln)) if (ln.rfind("PRETTY_NAME=", 0) == 0) {
				os_name = ln.substr(12);
				if (os_name.size() >= 2 && os_name.front() == '"' && os_name.back() == '"') os_name = os_name.substr(1, os_name.size() - 2);
				break;
			}
		}
		struct sysinfo si{}; sysinfo(&si);
		char up_b[64]; std::snprintf(up_b, sizeof(up_b), "%ldd %ldh %ldm", si.uptime / 86400, (si.uptime % 86400) / 3600, (si.uptime % 3600) / 60);
		std::string wm = wm_switcher_service::detect_running_wm();
		std::string cpu = "Unknown CPU"; int cores = 0;
		if (std::ifstream f("/proc/cpuinfo"); f) {
			std::string ln;
			while (std::getline(f, ln)) {
				if (ln.rfind("processor", 0) == 0) ++cores;
				else if (cpu == "Unknown CPU" && (ln.rfind("model name", 0) == 0 || ln.rfind("Hardware", 0) == 0))
					if (size_t c = ln.find(':'); c != std::string::npos) { cpu = ln.substr(c + 1); while (!cpu.empty() && (cpu.front() == ' ' || cpu.front() == '\t')) cpu.erase(0, 1); }
			}
		}
		uint64_t mtot = 0, mavail = 0, stot = 0, sfree = 0;
		if (std::ifstream f("/proc/meminfo"); f) {
			std::string k, u; uint64_t v = 0;
			while (f >> k >> v >> u) { if (k == "MemTotal:") mtot = v * 1024ULL; else if (k == "MemAvailable:") mavail = v * 1024ULL; else if (k == "SwapTotal:") stot = v * 1024ULL; else if (k == "SwapFree:") sfree = v * 1024ULL; }
		}
		struct statvfs vfs{}; std::string root_u = "N/A";
		if (statvfs("/", &vfs) == 0 && vfs.f_blocks > 0) {
			uint64_t tot = static_cast<uint64_t>(vfs.f_blocks) * vfs.f_frsize, fb = static_cast<uint64_t>(vfs.f_bavail) * vfs.f_frsize;
			root_u = format_compact_file_size(tot - fb) + " used / " + format_compact_file_size(tot) + " (" + format_compact_file_size(fb) + " free)";
		}
		std::vector<std::pair<std::string, std::string>> bat_rows;
		std::error_code bec;
		if (fs::is_directory("/sys/class/power_supply", bec)) {
			auto r_str = [](const fs::path& f) -> std::string { std::ifstream in(f); std::string s; std::getline(in, s); return s; };
			auto r_ll = [](const fs::path& f) -> long long { std::ifstream in(f); long long v = -1; in >> v; return v; };
			for (const auto& de : fs::directory_iterator("/sys/class/power_supply", bec)) {
				std::string bn = de.path().filename().string();
				if (bn.rfind("BAT", 0) != 0) continue;
				std::string st = r_str(de.path() / "status"), cap = r_str(de.path() / "capacity");
				long long cyc = r_ll(de.path() / "cycle_count");
				long long ef = r_ll(de.path() / "energy_full"), efd = r_ll(de.path() / "energy_full_design");
				if (ef <= 0 || efd <= 0) { ef = r_ll(de.path() / "charge_full"); efd = r_ll(de.path() / "charge_full_design"); }
				long long pwr = r_ll(de.path() / "power_now"), volt = r_ll(de.path() / "voltage_now");
				if (pwr <= 0 && volt > 0) { long long cur = r_ll(de.path() / "current_now"); if (cur > 0) pwr = (cur * volt) / 1000000LL; }
				bat_rows.push_back({bn + " Status", (cap.empty() ? "" : (cap + "% ")) + (st.empty() ? "Present" : "(" + st + ")")});
				if (ef > 0 && efd > 0) {
					char hb[64]; std::snprintf(hb, sizeof(hb), "%.1f%%  (%.1f / %.1f Wh)", (ef * 100.0) / efd, ef / 1e6, efd / 1e6);
					bat_rows.push_back({bn + " Health (Battery Life)", hb});
				}
				bat_rows.push_back({bn + " Cycle Count", cyc >= 0 ? std::to_string(cyc) : "Not reported by firmware"});
				if (pwr > 0) { char pb[32]; std::snprintf(pb, sizeof(pb), "%.1f W", pwr / 1e6); bat_rows.push_back({bn + " Power Draw", pb}); }
			}
		}
		if (bat_rows.empty()) bat_rows.push_back({"Power Source", "AC Power (No battery detected)"});
		using Cat = std::pair<std::string, std::vector<std::pair<std::string, std::string>>>;
		std::vector<Cat> cats = {
			{"Overview & OS", {{"Device Name", uts.nodename}, {"Operating System", os_name}, {"Kernel", std::string(uts.sysname) + " " + uts.release}, {"Architecture", uts.machine}, {"Window Manager", wm.empty() ? "X11 Session" : wm}, {"Uptime", up_b}}},
			{"CPU & Memory", {{"Processor", cpu}, {"Logical Cores", std::to_string(std::max(1, cores))}, {"Memory (RAM)", format_compact_file_size(mtot - std::min(mtot, mavail)) + " used / " + format_compact_file_size(mtot)}, {"Swap", stot > 0 ? (format_compact_file_size(stot - std::min(stot, sfree)) + " used / " + format_compact_file_size(stot)) : "Disabled"}}},
			{"Graphics & Display", {{"GPU Adapter", gpus.empty() ? "Standard Graphics" : gpus}, {"OpenGL Renderer", glr.empty() ? "N/A" : glr}, {"Connected Displays", xr.empty() ? "X11 Primary" : xr}}},
			{"Storage", {{"Physical Disks", disks.empty() ? "N/A" : disks}, {"Root (/) Usage", root_u}}},
			{"Battery & Power", std::move(bat_rows)},
			{"Network & Audio", {{"IPv4 Interfaces", ips.empty() ? "Offline / None" : ips}, {"Audio Backend", pa.empty() ? "ALSA / System" : pa}}}
		};
		std::ostringstream rep;
		for (size_t i = 0; i < cats.size(); ++i) {
			rep << "=== " << cats[i].first << " ===\n";
			GtkWidget* grid = gtk_grid_new();
			gtk_grid_set_row_spacing(GTK_GRID(grid), 10); gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
			gtk_container_set_border_width(GTK_CONTAINER(grid), 14);
			for (size_t r = 0; r < cats[i].second.size(); ++r) {
				rep << cats[i].second[r].first << ": " << cats[i].second[r].second << "\n";
				GtkWidget* kl = gtk_label_new(nullptr);
				gchar* ek = g_markup_escape_text(cats[i].second[r].first.c_str(), -1);
				gchar* mk = g_strdup_printf("<b>%s:</b>", ek); gtk_label_set_markup(GTK_LABEL(kl), mk); g_free(ek); g_free(mk);
				gtk_widget_set_halign(kl, GTK_ALIGN_START); gtk_widget_set_valign(kl, GTK_ALIGN_START);
				GtkWidget* vl = gtk_label_new(cats[i].second[r].second.c_str());
				gtk_label_set_selectable(GTK_LABEL(vl), TRUE); gtk_label_set_line_wrap(GTK_LABEL(vl), TRUE);
				gtk_widget_set_halign(vl, GTK_ALIGN_START); gtk_widget_set_hexpand(vl, TRUE);
				gtk_grid_attach(GTK_GRID(grid), kl, 0, static_cast<int>(r), 1, 1);
				gtk_grid_attach(GTK_GRID(grid), vl, 1, static_cast<int>(r), 1, 1);
			}
			rep << "\n";
			GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
			gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
			gtk_container_add(GTK_CONTAINER(sc), grid);
			gtk_stack_add_titled(GTK_STACK(stack), sc, ("pc_cat_" + std::to_string(i)).c_str(), cats[i].first.c_str());
		}
		g_object_set_data_full(G_OBJECT(outer), "about_pc_report", g_strdup(rep.str().c_str()), g_free);
		gtk_widget_show_all(stack);
		g_object_unref(stack); g_object_unref(outer);
		return G_SOURCE_REMOVE;
		}, pr);
		}).detach();
	};
	populate();
	auto* pop_fn = new std::function<void()>(populate);
	g_object_set_data_full(G_OBJECT(outer), "pop_fn", pop_fn, [](gpointer d){ delete static_cast<std::function<void()>*>(d); });
	g_signal_connect(copy_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		if (const char* txt = static_cast<const char*>(g_object_get_data(G_OBJECT(d), "about_pc_report")))
			gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), txt, -1);
	})), outer);
	g_signal_connect(ref_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		if (auto* fn = static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(d), "pop_fn"))) (*fn)();
	})), outer);
	return outer;
}

inline void show_desktop_properties_dialog(AppState* app) {
	if (!app) return;
	if (!ThunarConfig::safe_mode_ref() && !(app->window && g_object_get_data(G_OBJECT(app->window), "tpp_safe_mode")))
		load_desktop_prefs(app);

	static GtkWidget* active_win = nullptr;
	static double saved_bg_scroll = 0.0;
	static double saved_svc_scroll = 0.0;
	if (active_win && GTK_IS_WINDOW(active_win)) {
		gtk_window_present(GTK_WINDOW(active_win));
		return;
	}

	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	active_win = win;
	gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_keep_above(GTK_WINDOW(win), FALSE);
	gtk_window_set_title(GTK_WINDOW(win), tr("Desktop Properties"));
	gtk_window_set_icon_name(GTK_WINDOW(win), "preferences-desktop-wallpaper");
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	gtk_window_set_default_size(GTK_WINDOW(win), 580, 460);

	GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(outer), 10);
	gtk_container_add(GTK_CONTAINER(win), outer);

	GtkWidget* notebook = gtk_notebook_new();
	gtk_box_pack_start(GTK_BOX(outer), notebook, TRUE, TRUE, 0);

	// Tab 1: General Settings (Show/Hide Desktop Icons)
	GtkWidget* gen_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(gen_vbox), 16);

	GtkWidget* gen_hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(gen_hdr), "<b>Show or Hide Desktop Icons</b>");
	gtk_widget_set_halign(gen_hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(gen_vbox), gen_hdr, FALSE, FALSE, 4);

	std::vector<std::pair<GtkWidget*, bool*>> icon_chks;
	auto add_icon_toggle = [&](const char* label, bool* flag_ptr) {
		GtkWidget* chk = gtk_check_button_new_with_label(label);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), *flag_ptr);
		icon_chks.emplace_back(chk, flag_ptr);
		auto* pair = new std::pair<AppState*, bool*>(app, flag_ptr);
		g_signal_connect_data(chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			if (g_object_get_data(G_OBJECT(b), "syncing")) return;
			auto* p = static_cast<std::pair<AppState*, bool*>*>(d);
			*(p->second) = gtk_toggle_button_get_active(b);
			persist_desktop_prefs_and_refresh(p->first);
		})), pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(gen_vbox), chk, FALSE, FALSE, 0);
	};

	add_icon_toggle(tr("Computer"), &app->desktop_show_computer);
	add_icon_toggle("User Directory (Home)", &app->desktop_show_user);
	add_icon_toggle(tr("Trash"), &app->desktop_show_trash);
	add_icon_toggle(tr("Mounted Volumes"), &app->desktop_show_mounted);
	add_icon_toggle(tr("Unmounted Volumes"), &app->desktop_show_unmounted);

	gtk_box_pack_start(GTK_BOX(gen_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
	GtkWidget* ico_sz_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_box_pack_start(GTK_BOX(ico_sz_row), gtk_label_new("Desktop Icon Size:"), FALSE, FALSE, 0);
	GtkWidget* isz_cb = gtk_combo_box_text_new();
	const int isz_vals[] = {36, 48, 64, 80, 96};
	const char* isz_lbls[] = {"Small (36px)", "Medium (48px - Default)", "Large (64px)", "Extra Large (80px)", "Huge (96px)", "Custom"};
	for (const char* l : isz_lbls) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(isz_cb), l);
	int active_isz = 5;
	for (int i = 0; i < 5; ++i) if (app->config.icon_size == isz_vals[i]) { active_isz = i; break; }
	gtk_combo_box_set_active(GTK_COMBO_BOX(isz_cb), active_isz);
	g_signal_connect(isz_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		if (g_object_get_data(G_OBJECT(cb), "syncing")) return;
		auto* a = static_cast<AppState*>(d);
		const int vals[] = {36, 48, 64, 80, 96};
		int i = gtk_combo_box_get_active(cb);
		if (i >= 0 && i < 5 && a->config.icon_size != vals[i]) {
			a->config.icon_size = vals[i];
			persist_desktop_prefs_and_refresh(a);
		}
	})), app);
	auto* sync_fn = new std::function<void()>([app, icon_chks, isz_cb, win]() {
		if (GTK_IS_WIDGET(win)) {
			if (GtkWidget* pb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(win), "spot_prev_btn")))
				gtk_widget_set_sensitive(pb, app->service_spotlight && app->spotlight_hist_idx > 0);
			if (GtkWidget* pkc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(win), "peek_chk_ref")))
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pkc), get_panel_peek_hover());
			if (GtkWidget* sc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(win), "spot_chk_ref"))) {
				g_object_set_data(G_OBJECT(sc), "syncing", GINT_TO_POINTER(1));
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sc), app->service_spotlight);
				g_object_set_data(G_OBJECT(sc), "syncing", nullptr);
			}
		}
		for (const auto& kv : icon_chks) {
			if (GTK_IS_TOGGLE_BUTTON(kv.first)) {
				g_object_set_data(G_OBJECT(kv.first), "syncing", GINT_TO_POINTER(1));
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(kv.first), *kv.second);
				g_object_set_data(G_OBJECT(kv.first), "syncing", nullptr);
			}
		}
		if (GTK_IS_COMBO_BOX(isz_cb)) {
			const int vals[] = {36, 48, 64, 80, 96};
			int idx = 5;
			for (int i = 0; i < 5; ++i) if (app->config.icon_size == vals[i]) { idx = i; break; }
			g_object_set_data(G_OBJECT(isz_cb), "syncing", GINT_TO_POINTER(1));
			gtk_combo_box_set_active(GTK_COMBO_BOX(isz_cb), idx);
			g_object_set_data(G_OBJECT(isz_cb), "syncing", nullptr);
		}
	});
	g_object_set_data_full(G_OBJECT(win), "sync_gen_fn", sync_fn, [](gpointer d){ delete static_cast<std::function<void()>*>(d); });
	if (app->window) g_object_set_data(G_OBJECT(app->window), "tpp_props_win", win);
	gtk_box_pack_start(GTK_BOX(ico_sz_row), isz_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gen_vbox), ico_sz_row, FALSE, FALSE, 0);
	GtkWidget* peek_chk = gtk_check_button_new_with_label(tr("Peek at Desktop on mouse hover (Show Desktop edge strip)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(peek_chk), get_panel_peek_hover());
	g_signal_connect(peek_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer) {
		set_panel_peek_hover(gtk_toggle_button_get_active(b));
	})), nullptr);
	gtk_box_pack_start(GTK_BOX(gen_vbox), peek_chk, FALSE, FALSE, 0);
	g_object_set_data(G_OBJECT(win), "peek_chk_ref", peek_chk);
	gtk_box_pack_start(GTK_BOX(gen_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
	GtkWidget* def_hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(def_hdr), "<b>Default Applications</b>");
	gtk_widget_set_halign(def_hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(gen_vbox), def_hdr, FALSE, FALSE, 2);

	GtkWidget* term_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_box_pack_start(GTK_BOX(term_row), gtk_label_new("Default Terminal:"), FALSE, FALSE, 0);
	GtkWidget* term_cb = gtk_combo_box_text_new();
	auto terms = installed_terminals();
	gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(term_cb), "auto", ("Auto-detect (" + resolve_terminal_bin() + ")").c_str());
	for (const auto& t : terms) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(term_cb), t.c_str(), t.c_str());
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(term_cb), preferred_terminal_ref().c_str());
	if (gtk_combo_box_get_active(GTK_COMBO_BOX(term_cb)) < 0) gtk_combo_box_set_active(GTK_COMBO_BOX(term_cb), 0);
	g_signal_connect(term_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		const char* id = gtk_combo_box_get_active_id(cb);
		if (!id) return;
		preferred_terminal_ref() = id;
		ThunarConfig::set_ini_string("/misc-default-terminal", id);
		ThunarConfig::flush_ini_now();
		if (auto* a = static_cast<AppState*>(d)) {
			persist_desktop_prefs_and_refresh(a);
			resync_desktop_panel_wm();
		}
	})), app);
	gtk_box_pack_start(GTK_BOX(term_row), term_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gen_vbox), term_row, FALSE, FALSE, 0);






	// Tab 2: Backgrounds (Spotlight Cache + Local Wallpapers) — Viewport-Lazy Thumbnails
	GtkWidget* bg_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(bg_vbox), 12);

	GtkWidget* bg_cat_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(bg_cat_hbox), gtk_label_new("Category:"), FALSE, FALSE, 0);
	GtkWidget* bg_cat_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(bg_cat_cb), "Spotlight Cache");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(bg_cat_cb), "All Wallpapers");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(bg_cat_cb), "Local Backgrounds");
	fs::path spot_cache_dir = fs::path(g_get_user_cache_dir()) / "thunar-cpp/spotlight";
	std::error_code sc_ec;
	bool has_spot_imgs = false;
	if (fs::is_directory(spot_cache_dir, sc_ec)) {
		for (const auto& de : fs::directory_iterator(spot_cache_dir, sc_ec))
			if (de.is_regular_file(sc_ec)) { has_spot_imgs = true; break; }
	}
	int init_cat = (app->service_spotlight && has_spot_imgs) ? 0 : (has_spot_imgs ? 1 : 2);
	gtk_combo_box_set_active(GTK_COMBO_BOX(bg_cat_cb), init_cat);
	gtk_box_pack_start(GTK_BOX(bg_cat_hbox), bg_cat_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bg_vbox), bg_cat_hbox, FALSE, FALSE, 0);

	GtkListStore* bg_store = gtk_list_store_new(4, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
	GtkWidget* bg_icon_view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(bg_store));
	gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(bg_icon_view), 0);
	gtk_icon_view_set_text_column(GTK_ICON_VIEW(bg_icon_view), 1);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(bg_icon_view), 130);
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(bg_icon_view), GTK_SELECTION_SINGLE);
	gtk_icon_view_set_tooltip_column(GTK_ICON_VIEW(bg_icon_view), 1);
	g_signal_connect(bg_icon_view, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
		auto* a = static_cast<AppState*>(d);
		GtkIconView* iv = GTK_ICON_VIEW(w);
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(iv, static_cast<gint>(ev->x), static_cast<gint>(ev->y));
		if (!tp) return FALSE;
		gtk_icon_view_unselect_all(iv);
		gtk_icon_view_select_path(iv, tp);
		GtkTreeModel* mdl = gtk_icon_view_get_model(iv);
		GtkTreeIter iter;
		gchar* wp_raw = nullptr;
		if (gtk_tree_model_get_iter(mdl, &iter, tp)) gtk_tree_model_get(mdl, &iter, 2, &wp_raw, -1);
		gtk_tree_path_free(tp);
		if (!wp_raw) return TRUE;
		std::string wp_path(wp_raw);
		g_free(wp_raw);

		GtkWidget* m = create_self_unreffing_menu();
		auto add_it = [&](const char* lbl, auto cb) {
			GtkWidget* it = gtk_menu_item_new_with_label(lbl);
			using Fn = decltype(cb);
			auto* fn = new Fn(std::move(cb));
			g_signal_connect_data(it, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer p) { (*static_cast<Fn*>(p))(); }),
				fn, [](gpointer p, GClosure*) { delete static_cast<Fn*>(p); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
			return it;
		};
		add_it("Apply Wallpaper", [a, wp_path]() {
			if (!a) return;
			if (a->desktop_wp_mode == "color" || a->desktop_wp_mode == "none") set_desktop_wallpaper_mode_live(a, "fit");
			set_desktop_wallpaper_live(a, wp_path);
		});
		add_it("Open Image", [wp_path]() {
			if (gchar* uri = g_filename_to_uri(wp_path.c_str(), nullptr, nullptr)) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
		});
		add_it("Show in File Manager", [wp_path]() {
			void open_new_window_select_file(const std::string& file_path);
			open_new_window_select_file(wp_path);
		});
		add_it("Copy Image Path", [wp_path]() {
			gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), wp_path.c_str(), -1);
		});
		if (a && a->service_spotlight) {
			gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
			char cur_v = get_spotlight_pref(wp_path);
			add_it(cur_v == 'L' ? "♥ Liked Wallpaper (Clear)" : "♥ Like Wallpaper", [a, wp_path]() {
				char nxt = (get_spotlight_pref(wp_path) == 'L') ? 0 : 'L';
				set_spotlight_pref(wp_path, nxt);
				show_desktop_osd(a, nxt == 'L' ? "Spotlight: Liked Wallpaper" : "Spotlight: Preference Cleared");
			});
			add_it("✕ Dislike & Skip Wallpaper", [a, iv, wp_path]() {
				set_spotlight_pref(wp_path, 'D');
				if (wp_path.find("/thunar-cpp/spotlight/") != std::string::npos) {
					std::error_code ec;
					fs::remove(wp_path, ec);
				}
				GtkTreeModel* md = gtk_icon_view_get_model(iv);
				GtkTreeIter it;
				for (gboolean v = gtk_tree_model_get_iter_first(md, &it); v; ) {
					gchar* rp = nullptr;
					gtk_tree_model_get(md, &it, 2, &rp, -1);
					bool match = (rp && wp_path == rp);
					g_free(rp);
					if (match) { v = gtk_list_store_remove(GTK_LIST_STORE(md), &it); break; }
					else v = gtk_tree_model_iter_next(md, &it);
				}
				show_desktop_osd(a, "Spotlight: Disliked & Skipped");
				if (a->desktop_wallpaper == wp_path) spotlight_next_wallpaper(a);
			});
		}
		std::string spot_dir = (fs::path(g_get_user_cache_dir()) / "thunar-cpp/spotlight").string();
		if (wp_path.rfind(spot_dir, 0) == 0) {
			gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
			add_it("Remove Wallpaper", [a, iv, wp_path]() {
				std::error_code ec;
				fs::remove(wp_path, ec);
				GtkTreeModel* md = gtk_icon_view_get_model(iv);
				GtkTreeIter it;
				for (gboolean v = gtk_tree_model_get_iter_first(md, &it); v; ) {
					gchar* rp = nullptr;
					gtk_tree_model_get(md, &it, 2, &rp, -1);
					bool match = (rp && wp_path == rp);
					g_free(rp);
					if (match) { v = gtk_list_store_remove(GTK_LIST_STORE(md), &it); break; }
					else v = gtk_tree_model_iter_next(md, &it);
				}
				if (a && a->desktop_wallpaper == wp_path) spotlight_next_wallpaper(a);
			});
		}
		gtk_widget_show_all(m);
		safe_popup_menu_at_pointer(m, ev);
		return TRUE;
	})), app);

	GdkPixbuf* placeholder_pb = gtk_icon_theme_load_icon(
		gtk_icon_theme_get_default(), "image-x-generic", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);

	struct BgLoaderCtx {
		GtkListStore* store = nullptr;
		GtkIconView* iv = nullptr;
		GdkPixbuf* placeholder = nullptr;
		std::string current_wp;
		std::vector<fs::path> scan_dirs;
		size_t dir_idx = 0;
		fs::recursive_directory_iterator dir_it;
		bool scanning_dir = false;
		size_t listed_count = 0;
		std::atomic<bool> alive{true};
		guint idle_id = 0;
		guint scroll_timer_id = 0;
		std::mutex mtx;
		std::condition_variable cv;
		std::vector<std::pair<int, std::string>> pending_jobs;
		uint64_t batch_gen = 0;
	};
	auto bg_ctx = std::make_shared<BgLoaderCtx>();
	bg_ctx->store = bg_store;
	bg_ctx->iv = GTK_ICON_VIEW(bg_icon_view);
	bg_ctx->placeholder = placeholder_pb;
	bg_ctx->current_wp = app->desktop_wallpaper;
	auto set_cat_dirs = [spot_cache_dir](const std::shared_ptr<BgLoaderCtx>& c, int cat) {
		const char* hm = std::getenv("HOME");
		fs::path user_wp = (hm && *hm) ? (fs::path(hm) / "Pictures/Wallpapers") : fs::path();
		if (cat == 0) c->scan_dirs = {spot_cache_dir};
		else if (cat == 1) c->scan_dirs = {spot_cache_dir, "/usr/share/backgrounds", "/usr/share/xfce4/backdrops", user_wp};
		else c->scan_dirs = {"/usr/share/backgrounds", "/usr/share/xfce4/backdrops", user_wp};
	};
	set_cat_dirs(bg_ctx, init_cat);

	std::thread([bg_ctx]() {
		while (bg_ctx->alive.load()) {
			std::vector<std::pair<int, std::string>> batch;
			uint64_t gen = 0;
			{
				std::unique_lock<std::mutex> lk(bg_ctx->mtx);
				bg_ctx->cv.wait(lk, [&]() { return !bg_ctx->alive.load() || !bg_ctx->pending_jobs.empty(); });
				if (!bg_ctx->alive.load()) break;
				batch.swap(bg_ctx->pending_jobs);
				gen = bg_ctx->batch_gen;
			}
			for (auto& job : batch) {
				if (!bg_ctx->alive.load()) break;
				{ std::lock_guard<std::mutex> lk(bg_ctx->mtx); if (bg_ctx->batch_gen != gen) break; }
				std::string tp = get_freedesktop_thumb_path(job.second, false);
				std::error_code tec;
				bool fresh = !tp.empty() && fs::exists(tp, tec) && (fs::last_write_time(tp, tec) >= fs::last_write_time(job.second, tec));
				GdkPixbuf* thumb = fresh ? gdk_pixbuf_new_from_file_at_scale(tp.c_str(), 112, 68, TRUE, nullptr) : nullptr;
				std::string jext = fs::path(job.second).extension().string();
				for (char& ch : jext) ch = static_cast<char>(g_ascii_tolower(ch));
				if (!thumb && jext != ".svg") {
					thumb = gdk_pixbuf_new_from_file_at_scale(job.second.c_str(), 112, 68, TRUE, nullptr);
					if (thumb && !tp.empty()) {
						fs::create_directories(fs::path(tp).parent_path(), tec);
						std::string tmp_tp = tp + ".tmp." + std::to_string(getpid()) + "." + std::to_string(g_get_monotonic_time());
						if (gdk_pixbuf_save(thumb, tmp_tp.c_str(), "png", nullptr, nullptr)) {
							fs::rename(tmp_tp, tp, tec);
							if (tec) fs::remove(tmp_tp, tec);
						}
					}
				}
				GtkListStore* st_ref = bg_ctx->store ? GTK_LIST_STORE(g_object_ref(bg_ctx->store)) : nullptr;
				struct DecWp { std::shared_ptr<BgLoaderCtx> ctx; GtkListStore* store; int row; std::string fpath; GdkPixbuf* pb; };
				auto* res = new DecWp{bg_ctx, st_ref, job.first, job.second, thumb};
				g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
					std::unique_ptr<DecWp> h(static_cast<DecWp*>(d));
					if (h->ctx->alive.load() && h->store && GTK_IS_LIST_STORE(h->store)) {
						if (!h->pb && h->fpath.size() > 4 && g_ascii_strcasecmp(h->fpath.c_str() + h->fpath.size() - 4, ".svg") == 0)
							h->pb = gdk_pixbuf_new_from_file_at_scale(h->fpath.c_str(), 112, 68, TRUE, nullptr);
						GtkTreeIter it;
						if (gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(h->store), &it, nullptr, h->row)) {
							gchar* rp = nullptr;
							gtk_tree_model_get(GTK_TREE_MODEL(h->store), &it, 2, &rp, -1);
							bool same = (rp && h->fpath == rp);
							g_free(rp);
							if (same) {
								if (h->pb) gtk_list_store_set(h->store, &it, 0, h->pb, 3, TRUE, -1);
								else gtk_list_store_set(h->store, &it, 3, TRUE, -1);
							}
						}
					}
					if (h->pb) g_object_unref(h->pb);
					if (h->store) g_object_unref(h->store);
					return G_SOURCE_REMOVE;
				}, res);
			}
		}
	}).detach();

	auto queue_visible_wallpapers = [](const std::shared_ptr<BgLoaderCtx>& c) {
		if (!c || !c->alive.load() || !c->store || !c->iv) return;
		GtkTreeModel* mdl = GTK_TREE_MODEL(c->store);
		int total = gtk_tree_model_iter_n_children(mdl, nullptr);
		if (total <= 0) return;
		int start_idx = 0, end_idx = std::min(total - 1, 20);
		GtkTreePath *p_start = nullptr, *p_end = nullptr;
		if (gtk_icon_view_get_visible_range(c->iv, &p_start, &p_end)) {
			start_idx = std::max(0, gtk_tree_path_get_indices(p_start)[0] - 4);
			end_idx = std::min(total - 1, gtk_tree_path_get_indices(p_end)[0] + 12);
			gtk_tree_path_free(p_start); gtk_tree_path_free(p_end);
		}
		std::vector<std::pair<int, std::string>> jobs;
		GtkTreeIter iter;
		if (!gtk_tree_model_iter_nth_child(mdl, &iter, nullptr, start_idx)) return;
		for (int idx = start_idx; idx <= end_idx; ++idx) {
			gchar* fpath = nullptr; gboolean has_thumb = FALSE;
			gtk_tree_model_get(mdl, &iter, 2, &fpath, 3, &has_thumb, -1);
			if (fpath && !has_thumb) jobs.emplace_back(idx, fpath);
			g_free(fpath);
			if (!gtk_tree_model_iter_next(mdl, &iter)) break;
		}
		if (!jobs.empty()) {
			std::lock_guard<std::mutex> lk(c->mtx);
			c->batch_gen++; c->pending_jobs = std::move(jobs); c->cv.notify_one();
		}
	};

	auto schedule_wp_decode = [queue_visible_wallpapers](const std::shared_ptr<BgLoaderCtx>& c) {
		if (!c || !c->alive.load() || c->scroll_timer_id != 0) return;
		struct TimerWrap { std::shared_ptr<BgLoaderCtx> ctx; decltype(queue_visible_wallpapers) fn; };
		auto* tw = new TimerWrap{c, queue_visible_wallpapers};
		c->scroll_timer_id = g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 40, +[](gpointer d) -> gboolean {
			auto* w = static_cast<TimerWrap*>(d); w->ctx->scroll_timer_id = 0; w->fn(w->ctx); return G_SOURCE_REMOVE;
		}, tw, [](gpointer d) { delete static_cast<TimerWrap*>(d); });
	};

	struct IdleWrap {
		std::shared_ptr<BgLoaderCtx> ctx;
		decltype(schedule_wp_decode) sched;
	};
	auto start_bg_scan = [bg_ctx, schedule_wp_decode]() {
		if (bg_ctx->idle_id != 0) { g_source_remove(bg_ctx->idle_id); bg_ctx->idle_id = 0; }
		{ std::lock_guard<std::mutex> lk(bg_ctx->mtx); bg_ctx->batch_gen++; bg_ctx->pending_jobs.clear(); }
		gtk_list_store_clear(bg_ctx->store);
		bg_ctx->dir_idx = 0;
		bg_ctx->scanning_dir = false;
		bg_ctx->listed_count = 0;
		auto* holder = new IdleWrap{bg_ctx, schedule_wp_decode};
		bg_ctx->idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer d) -> gboolean {
		auto* w = static_cast<IdleWrap*>(d);
		auto& c = w->ctx;
		if (!c->alive.load() || c->listed_count >= 1000) {
			c->idle_id = 0;
			if (c->alive.load() && c->iv && saved_bg_scroll > 0.0) {
				if (GtkWidget* sc = gtk_widget_get_parent(GTK_WIDGET(c->iv)); GTK_IS_SCROLLED_WINDOW(sc))
					if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)))
						gtk_adjustment_set_value(va, saved_bg_scroll);
			}
			w->sched(c);
			return G_SOURCE_REMOVE;
		}

		std::error_code ec;
		int steps = 0;
		bool added_any = false;
		while (steps++ < 48 && c->listed_count < 1000) {
			if (!c->scanning_dir) {
				if (c->dir_idx >= c->scan_dirs.size()) {
					c->idle_id = 0;
					if (c->alive.load() && c->iv && saved_bg_scroll > 0.0) {
						if (GtkWidget* sc = gtk_widget_get_parent(GTK_WIDGET(c->iv)); GTK_IS_SCROLLED_WINDOW(sc))
							if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)))
								gtk_adjustment_set_value(va, saved_bg_scroll);
					}
					if (auto* idx_buf = static_cast<std::string*>(g_object_get_data(G_OBJECT(c->store), "spot_idx_buf"))) {
						atomic_write_file(fs::path(g_get_user_cache_dir()) / "thunar-cpp/spotlight_local_index.txt", *idx_buf);
					}
					w->sched(c);
					return G_SOURCE_REMOVE;
				}
				const fs::path& dir = c->scan_dirs[c->dir_idx++];
				if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) { ec.clear(); continue; }
				c->dir_it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
				if (ec) { ec.clear(); continue; }
				c->scanning_dir = true;
			}

			if (c->dir_it == fs::recursive_directory_iterator()) {
				c->scanning_dir = false;
				continue;
			}

			fs::path fp = c->dir_it->path();
			bool is_reg = c->dir_it->is_regular_file(ec);
			ec.clear();
			c->dir_it.increment(ec);
			if (ec || c->dir_it == fs::recursive_directory_iterator()) { ec.clear(); c->scanning_dir = false; }

			if (!is_reg) continue;
			std::string ext = fp.extension().string();
			std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
			if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".bmp" && ext != ".svg") continue;

			std::string fpath = fp.string();
			if (get_spotlight_pref(fpath) == 'D') continue;
			if (fpath.find("/thunar-cpp/spotlight/") == std::string::npos) {
				auto* idx_buf = static_cast<std::string*>(g_object_get_data(G_OBJECT(c->store), "spot_idx_buf"));
				if (!idx_buf) {
					idx_buf = new std::string();
					g_object_set_data_full(G_OBJECT(c->store), "spot_idx_buf", idx_buf, [](gpointer d){ delete static_cast<std::string*>(d); });
				}
				*idx_buf += fpath + "\n";
			}
			GtkTreeIter iter;
			gtk_list_store_append(c->store, &iter);
			gtk_list_store_set(c->store, &iter, 0, c->placeholder, 1, fp.filename().c_str(), 2, fpath.c_str(), 3, FALSE, -1);
			c->listed_count++;
			added_any = true;
			if (fpath == c->current_wp) {
				GtkTreePath* tp = gtk_tree_model_get_path(GTK_TREE_MODEL(c->store), &iter);
				gtk_icon_view_select_path(c->iv, tp);
				if (saved_bg_scroll <= 0.0) gtk_icon_view_scroll_to_path(c->iv, tp, FALSE, 0.0f, 0.0f);
				gtk_tree_path_free(tp);
			}
		}
		if (added_any && c->listed_count <= 24) w->sched(c);
		return G_SOURCE_CONTINUE;
	}, holder, [](gpointer d) { delete static_cast<IdleWrap*>(d); });
	};
	start_bg_scan();
	struct CatChangeCtx { std::shared_ptr<BgLoaderCtx> ctx; decltype(set_cat_dirs) set_fn; decltype(start_bg_scan) scan_fn; };
	auto* cat_ctx = new CatChangeCtx{bg_ctx, set_cat_dirs, start_bg_scan};
	g_signal_connect_data(bg_cat_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* cc = static_cast<CatChangeCtx*>(d);
		cc->set_fn(cc->ctx, gtk_combo_box_get_active(cb));
		cc->scan_fn();
	})), cat_ctx, [](gpointer d, GClosure*) { delete static_cast<CatChangeCtx*>(d); }, static_cast<GConnectFlags>(0));

	g_signal_connect(bg_icon_view, "selection-changed", G_CALLBACK((+[](GtkIconView* iv, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		GList* sel = gtk_icon_view_get_selected_items(iv);
		if (sel) {
			GtkTreeModel* mdl = gtk_icon_view_get_model(iv);
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(mdl, &iter, static_cast<GtkTreePath*>(sel->data))) {
				gchar* wp_path = nullptr;
				gtk_tree_model_get(mdl, &iter, 2, &wp_path, -1);
				if (wp_path) {
					if (a && (a->desktop_wp_mode == "color" || a->desktop_wp_mode == "none")) {
						set_desktop_wallpaper_mode_live(a, "fit");
						if (GtkWidget* mcb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(iv), "mode_cb")))
							gtk_combo_box_set_active(GTK_COMBO_BOX(mcb), 2);
					}
					if (a && a->desktop_wallpaper != wp_path) set_desktop_wallpaper_live(a, wp_path);
					g_free(wp_path);
				}
			}
			g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
		}
	})), app);

	GtkWidget* bg_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(bg_scroll), app->desktop_overlay_scrollbars);
	gtk_container_add(GTK_CONTAINER(bg_scroll), bg_icon_view);

	struct ScrollWrap {
		std::shared_ptr<BgLoaderCtx> ctx;
		decltype(schedule_wp_decode) sched;
	};
	auto* swrap = new ScrollWrap{bg_ctx, schedule_wp_decode};
	g_object_set_data_full(G_OBJECT(bg_scroll), "wp_scroll_wrap", swrap, [](gpointer d) { delete static_cast<ScrollWrap*>(d); });
	if (GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(bg_scroll))) {
		g_signal_connect(vadj, "value-changed", G_CALLBACK((+[](GtkAdjustment* adj, gpointer d) {
			auto* w = static_cast<ScrollWrap*>(d);
			if (!w->ctx->idle_id) saved_bg_scroll = gtk_adjustment_get_value(adj);
			w->sched(w->ctx);
		})), swrap);
	}
	g_signal_connect(bg_scroll, "size-allocate", G_CALLBACK((+[](GtkWidget*, GdkRectangle*, gpointer d) {
		auto* w = static_cast<ScrollWrap*>(d);
		w->sched(w->ctx);
	})), swrap);
	gtk_box_pack_start(GTK_BOX(bg_vbox), bg_scroll, TRUE, TRUE, 0);

	GtkWidget* bg_ctrl_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), gtk_label_new("Style:"), FALSE, FALSE, 0);

	GtkWidget* mode_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Center");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Stretch");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Fit");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Solid Color");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "None");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Spotlight (Change on Login)");
	int m_idx = (app->service_spotlight || app->desktop_wp_mode == "spotlight") ? 5 : ((app->desktop_wp_mode == "center") ? 0 : (app->desktop_wp_mode == "stretch" ? 1 : (app->desktop_wp_mode == "color" ? 3 : (app->desktop_wp_mode == "none" ? 4 : 2))));
	gtk_combo_box_set_active(GTK_COMBO_BOX(mode_combo), m_idx);
	GdkRGBA init_col{0.11, 0.14, 0.19, 1.0};
	gdk_rgba_parse(&init_col, app->desktop_bg_color.c_str());
	GtkWidget* col_btn = gtk_color_button_new_with_rgba(&init_col);
	gtk_widget_set_tooltip_text(col_btn, "Choose Desktop Background Color");
	gtk_widget_set_sensitive(col_btn, m_idx != 4);
	GtkWidget* next_sp_btn = gtk_button_new_with_label("Next Wallpaper");
	gtk_widget_set_tooltip_text(next_sp_btn, "Pick another random Spotlight wallpaper now");
	gtk_widget_set_no_show_all(next_sp_btn, m_idx != 5);
	g_object_set_data(G_OBJECT(next_sp_btn), "bg_iv", bg_icon_view);
	g_signal_connect(next_sp_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (!a) return;
		spotlight_next_wallpaper(a);
		GtkIconView* iv = GTK_ICON_VIEW(g_object_get_data(G_OBJECT(b), "bg_iv"));
		if (iv && !a->desktop_wallpaper.empty()) {
			GtkTreeModel* mdl = gtk_icon_view_get_model(iv);
			GtkTreeIter it;
			for (gboolean v = gtk_tree_model_get_iter_first(mdl, &it); v; v = gtk_tree_model_iter_next(mdl, &it)) {
				gchar* wp = nullptr;
				gtk_tree_model_get(mdl, &it, 2, &wp, -1);
				bool hit = (wp && a->desktop_wallpaper == wp);
				g_free(wp);
				if (hit) {
					GtkTreePath* tp = gtk_tree_model_get_path(mdl, &it);
					gtk_icon_view_select_path(iv, tp);
					gtk_icon_view_scroll_to_path(iv, tp, FALSE, 0.0f, 0.0f);
					gtk_tree_path_free(tp);
					break;
				}
			}
		}
	})), app);
	g_object_set_data(G_OBJECT(mode_combo), "col_btn", col_btn);
	g_object_set_data(G_OBJECT(mode_combo), "next_sp_btn", next_sp_btn);
	g_object_set_data(G_OBJECT(col_btn), "mode_cb", mode_combo);
	g_signal_connect(col_btn, "color-set", G_CALLBACK((+[](GtkColorButton* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		GdkRGBA c{}; gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(cb), &c);
		char hex[16];
		std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", int(c.red * 255 + 0.5), int(c.green * 255 + 0.5), int(c.blue * 255 + 0.5));
		if (a && a->desktop_wp_mode != "color" && a->desktop_wp_mode != "center" && a->desktop_wp_mode != "fit" && a->desktop_wp_mode != "spotlight") {
			set_desktop_wallpaper_mode_live(a, "color");
			if (GtkWidget* mcb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "mode_cb")))
				gtk_combo_box_set_active(GTK_COMBO_BOX(mcb), 3);
		}
		set_desktop_bg_color_live(a, hex);
	})), app);
	g_object_set_data(G_OBJECT(bg_icon_view), "mode_cb", mode_combo);
	g_signal_connect(mode_combo, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int idx = gtk_combo_box_get_active(cb);
		const char* modes[5] = {"center", "stretch", "fit", "color", "none"};
		if (idx == 5 && a) {
			a->service_spotlight = true;
			if (a->desktop_wp_mode == "color" || a->desktop_wp_mode == "none" || a->desktop_wp_mode == "spotlight")
				set_desktop_wallpaper_mode_live(a, "fit");
			spotlight_next_wallpaper(a);
			persist_desktop_prefs_and_refresh(a);
		} else if (idx >= 0 && idx < 5 && a) {
			a->service_spotlight = false;
			set_desktop_wallpaper_mode_live(a, modes[idx]);
			persist_desktop_prefs_and_refresh(a);
		}
		if (GtkWidget* cbtn = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "col_btn")))
			gtk_widget_set_sensitive(cbtn, idx != 4);
		if (GtkWidget* nbtn = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "next_sp_btn"))) {
			gtk_widget_set_no_show_all(nbtn, idx != 5);
			gtk_widget_set_visible(nbtn, idx == 5);
		}
	})), app);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), mode_combo, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), col_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), next_sp_btn, FALSE, FALSE, 0);

	GtkWidget* browse_wp_btn = gtk_button_new_with_label("Browse Other Image...");
	g_signal_connect(browse_wp_btn, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
		GtkWidget* fc = gtk_file_chooser_dialog_new("Select Wallpaper Image",
			GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
			GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
		GtkFileFilter* flt = gtk_file_filter_new();
		gtk_file_filter_set_name(flt, "Images (PNG, JPG, BMP, SVG)");
		gtk_file_filter_add_pixbuf_formats(flt);
		gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
			if (fn) { set_desktop_wallpaper_live(a, fn); g_free(fn); }
		}
		gtk_widget_destroy(fc);
	})), app);
	gtk_box_pack_end(GTK_BOX(bg_ctrl_hbox), browse_wp_btn, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(bg_vbox), bg_ctrl_hbox, FALSE, FALSE, 4);

	// Tab 3: Display (Resolution & DPI)
	GtkWidget* disp_grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(disp_grid), 12);
	gtk_grid_set_column_spacing(GTK_GRID(disp_grid), 12);
	gtk_container_set_border_width(GTK_CONTAINER(disp_grid), 16);

	auto outputs = query_xrandr_outputs();
	GtkWidget* out_combo = gtk_combo_box_text_new();
	GtkWidget* res_combo = gtk_combo_box_text_new();

	int sel_out = 0;
	for (size_t i = 0; i < outputs.size(); ++i) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(out_combo), outputs[i].name.c_str());
		if (!app->desktop_output.empty() && outputs[i].name == app->desktop_output) sel_out = static_cast<int>(i);
	}
	if (!outputs.empty()) {
		gtk_combo_box_set_active(GTK_COMBO_BOX(out_combo), sel_out);
		int active_res = 0;
		for (size_t i = 0; i < outputs[sel_out].modes.size(); ++i) {
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(res_combo), outputs[sel_out].modes[i].c_str());
			if (outputs[sel_out].modes[i] == outputs[sel_out].current_mode) active_res = static_cast<int>(i);
		}
		if (!outputs[sel_out].modes.empty()) gtk_combo_box_set_active(GTK_COMBO_BOX(res_combo), active_res);
	}

	struct DispCtx {
		AppState* app;
		std::vector<XrandrOutputInfo> outputs;
		GtkWidget* out_cb;
		GtkWidget* res_cb;
		GtkWidget* scale_cb;
		GtkWidget* dpi_spin;
		bool syncing = false;
		bool alive = true;
	};
	auto dctx = std::make_shared<DispCtx>(DispCtx{app, std::move(outputs), out_combo, res_combo, nullptr, nullptr, false, true});

	g_signal_connect(out_combo, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* c = static_cast<DispCtx*>(d);
		if (!c->alive) return;
		int idx = gtk_combo_box_get_active(cb);
		gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->res_cb));
		if (idx >= 0 && idx < static_cast<int>(c->outputs.size())) {
			const auto& o = c->outputs[idx];
			int sel = 0;
			for (size_t i = 0; i < o.modes.size(); ++i) {
				gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->res_cb), o.modes[i].c_str());
				if (o.modes[i] == o.current_mode) sel = static_cast<int>(i);
			}
			if (!o.modes.empty()) gtk_combo_box_set_active(GTK_COMBO_BOX(c->res_cb), sel);
		}
	})), dctx.get());

	GtkWidget* dpi_spin = gtk_spin_button_new_with_range(48.0, 384.0, 0.5);
	gtk_spin_button_set_digits(GTK_SPIN_BUTTON(dpi_spin), 2);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(dpi_spin), (app->desktop_dpi >= 48.0) ? app->desktop_dpi : query_current_dpi());
	dctx->dpi_spin = dpi_spin;

	GtkWidget* apply_disp_btn = gtk_button_new_with_label("Apply Resolution & DPI");
	auto* dctx_apply = new std::shared_ptr<DispCtx>(dctx);
	g_signal_connect_data(apply_disp_btn, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer d) {
		auto c = *static_cast<std::shared_ptr<DispCtx>*>(d);
		if (!c || !c->alive) return;
		int out_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(c->out_cb));
		gchar* out_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->out_cb));
		gchar* res_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->res_cb));
		std::string out_name = out_raw ? out_raw : "";
		std::string new_mode = res_raw ? res_raw : "";
		g_free(out_raw);
		g_free(res_raw);

		double dpi_val = gtk_spin_button_get_value(GTK_SPIN_BUTTON(c->dpi_spin));
		std::string prev_mode;
		if (out_idx >= 0 && out_idx < static_cast<int>(c->outputs.size())) {
			prev_mode = c->outputs[out_idx].current_mode;
		}

		bool res_changed = (!out_name.empty() && !new_mode.empty() && !prev_mode.empty() && new_mode != prev_mode);
		bool dpi_changed = (std::abs(dpi_val - query_current_dpi()) > 0.05);
		apply_display_res_and_dpi(res_changed ? out_name : "", res_changed ? new_mode : "", dpi_changed ? dpi_val : 0.0);
		if (c->app) {
			c->app->desktop_dpi = dpi_val;
			persist_desktop_prefs_and_refresh(c->app);
		}

		if (res_changed) {
			GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
			GtkWindow* pwin = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr;
			confirm_resolution_change(pwin, out_name, prev_mode, new_mode, [c, out_idx, out_name, prev_mode, new_mode](bool kept) {
				if (kept && c && c->app) {
					c->app->desktop_output = out_name;
					c->app->desktop_res_mode = new_mode;
					persist_desktop_prefs_and_refresh(c->app);
				}
				if (!c || !c->alive || !GTK_IS_COMBO_BOX_TEXT(c->res_cb)) return;
				if (out_idx >= 0 && out_idx < static_cast<int>(c->outputs.size())) {
					if (kept) {
						c->outputs[out_idx].current_mode = new_mode;
					} else {
						const auto& modes = c->outputs[out_idx].modes;
						for (size_t i = 0; i < modes.size(); ++i) {
							if (modes[i] == prev_mode) {
								gtk_combo_box_set_active(GTK_COMBO_BOX(c->res_cb), static_cast<int>(i));
								break;
							}
						}
					}
				}
			});
		}
	})), dctx_apply, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DispCtx>*>(d); }, static_cast<GConnectFlags>(0));

	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Display Output:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), out_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Screen Resolution:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), res_combo, 1, 1, 1, 1);
	GtkWidget* dpi_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* dpi_def_btn = gtk_button_new_with_label("Default (96)");
	auto* dctx_def = new std::shared_ptr<DispCtx>(dctx);
	g_signal_connect_data(dpi_def_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto c = *static_cast<std::shared_ptr<DispCtx>*>(d);
		if (!c || !c->alive) return;
		gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->dpi_spin), 96.0);
		apply_display_res_and_dpi("", "", 96.0);
		if (c->app) {
			c->app->desktop_dpi = 96.0;
			persist_desktop_prefs_and_refresh(c->app);
		}
	})), dctx_def, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DispCtx>*>(d); }, static_cast<GConnectFlags>(0));
	gtk_box_pack_start(GTK_BOX(dpi_box), dpi_spin, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(dpi_box), dpi_def_btn, FALSE, FALSE, 0);
	GtkWidget* scale_cb = gtk_combo_box_text_new();
	const char* preset_lbls[] = {"100% (96 DPI)", "125% (120 DPI)", "150% (144 DPI)", "175% (168 DPI)", "200% (192 DPI)", "Custom"};
	for (const char* pl : preset_lbls) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(scale_cb), pl);
	dctx->scale_cb = scale_cb;
	auto sync_scale_from_dpi = [](DispCtx* c, double v) {
		if (!c || c->syncing || !GTK_IS_COMBO_BOX(c->scale_cb)) return;
		c->syncing = true;
		const double vals[] = {96.0, 120.0, 144.0, 168.0, 192.0};
		int idx = 5;
		for (int i = 0; i < 5; ++i) if (std::abs(v - vals[i]) < 0.1) { idx = i; break; }
		gtk_combo_box_set_active(GTK_COMBO_BOX(c->scale_cb), idx);
		c->syncing = false;
	};
	sync_scale_from_dpi(dctx.get(), gtk_spin_button_get_value(GTK_SPIN_BUTTON(dpi_spin)));
	g_signal_connect(scale_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* c = static_cast<DispCtx*>(d);
		if (!c || !c->alive || c->syncing) return;
		const double vals[] = {96.0, 120.0, 144.0, 168.0, 192.0};
		int i = gtk_combo_box_get_active(cb);
		if (i >= 0 && i < 5) {
			c->syncing = true;
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->dpi_spin), vals[i]);
			c->syncing = false;
		}
	})), dctx.get());
	g_signal_connect(dpi_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer d) {
		auto* c = static_cast<DispCtx*>(d);
		if (!c || !c->alive || c->syncing || !GTK_IS_COMBO_BOX(c->scale_cb)) return;
		c->syncing = true;
		double v = gtk_spin_button_get_value(sb);
		const double vals[] = {96.0, 120.0, 144.0, 168.0, 192.0};
		int idx = 5;
		for (int i = 0; i < 5; ++i) if (std::abs(v - vals[i]) < 0.1) { idx = i; break; }
		gtk_combo_box_set_active(GTK_COMBO_BOX(c->scale_cb), idx);
		c->syncing = false;
	})), dctx.get());
	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Scale Preset:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), scale_cb, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Font / UI DPI (Default 96):"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), dpi_box, 1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), apply_disp_btn, 1, 4, 1, 1);

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), bg_vbox, gtk_label_new("Backgrounds"));

	// Tab 4: Appearance (LXAppearance-style GTK3 Theme, Icon Theme & Cursor)
	GtkWidget* app_grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(app_grid), 12);
	gtk_grid_set_column_spacing(GTK_GRID(app_grid), 12);
	gtk_container_set_border_width(GTK_CONTAINER(app_grid), 16);

	auto alist = scan_system_appearance();
	gchar *cur_gt = nullptr, *cur_it = nullptr, *cur_ct = nullptr; gboolean cur_dk = FALSE;
	if (GtkSettings* gs = gtk_settings_get_default()) {
		g_object_get(gs, "gtk-theme-name", &cur_gt, "gtk-icon-theme-name", &cur_it, "gtk-cursor-theme-name", &cur_ct, "gtk-application-prefer-dark-theme", &cur_dk, nullptr);
	}
	auto fill_combo = [](GtkWidget* cb, const std::vector<std::string>& items, const gchar* active) {
		int sel = -1;
		for (size_t i = 0; i < items.size(); ++i) {
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), items[i].c_str());
			if (active && items[i] == active) sel = static_cast<int>(i);
		}
		if (sel >= 0) gtk_combo_box_set_active(GTK_COMBO_BOX(cb), sel);
		else if (!items.empty()) gtk_combo_box_set_active(GTK_COMBO_BOX(cb), 0);
	};
	GtkWidget* gtk_cb = gtk_combo_box_text_new(); fill_combo(gtk_cb, alist.gtk_themes, cur_gt);
	GtkWidget* ico_cb = gtk_combo_box_text_new(); fill_combo(ico_cb, alist.icon_themes, cur_it);
	GtkWidget* cur_cb = gtk_combo_box_text_new(); fill_combo(cur_cb, alist.cursor_themes, cur_ct);
	GtkWidget* dark_chk = gtk_check_button_new_with_label("Prefer Dark Theme Variant");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dark_chk), cur_dk);
	g_free(cur_gt); g_free(cur_it); g_free(cur_ct);

	GtkWidget* prev_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
	const char* pnames[4] = {"folder", "user-home", "utilities-terminal", "text-x-generic"};
	GtkWidget* pimgs[4];
	for (int i = 0; i < 4; ++i) {
		pimgs[i] = gtk_image_new_from_icon_name(pnames[i], GTK_ICON_SIZE_DIALOG);
		gtk_image_set_pixel_size(GTK_IMAGE(pimgs[i]), 36);
		gtk_box_pack_start(GTK_BOX(prev_box), pimgs[i], FALSE, FALSE, 0);
	}

	struct AppTabCtx { AppState* app; GtkWidget *gcb, *icb, *ccb, *dk, *thm_cb; GtkWidget* imgs[4]; };
	auto* actx = new AppTabCtx{app, gtk_cb, ico_cb, cur_cb, dark_chk, nullptr, {pimgs[0], pimgs[1], pimgs[2], pimgs[3]}};
	g_object_set_data_full(G_OBJECT(app_grid), "actx", actx, [](gpointer d) { delete static_cast<AppTabCtx*>(d); });
	auto on_app_changed = +[](gpointer d) {
		auto* c = static_cast<AppTabCtx*>(d);
		gchar* gt = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->gcb));
		gchar* it = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->icb));
		gchar* ct = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->ccb));
		bool dk = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->dk));
		auto al = scan_system_appearance();
		std::string paired_ico = resolve_paired_icon_theme(it ? it : "", dk, al.icon_themes);
		if (!paired_ico.empty() && it && paired_ico != it) {
			for (size_t k = 0; k < al.icon_themes.size(); ++k) {
				if (al.icon_themes[k] == paired_ico) {
					g_signal_handlers_block_matched(c->icb, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, c);
					gtk_combo_box_set_active(GTK_COMBO_BOX(c->icb), static_cast<int>(k));
					g_signal_handlers_unblock_matched(c->icb, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, c);
					break;
				}
			}
		}
		save_and_apply_gtk_appearance(gt ? gt : "", paired_ico, ct ? ct : "", dk);
		if (c->app && ct) c->app->desktop_cursor_theme = ct;
		if (c->app && !c->app->desktop_ob_theme.empty()) apply_wm_decoration_theme(c->app->desktop_ob_theme, dk);
		else if (!theme_has_wm_decor(read_openbox_rc_theme(), "openbox-3")) apply_wm_decoration_theme(gt ? gt : "", dk);
		if (c->app) {
			if (gt && *gt) c->app->desktop_gtk_theme = gt;
			if (!paired_ico.empty()) c->app->desktop_icon_theme = paired_ico;
			if (ct && *ct) c->app->desktop_cursor_theme = ct;
			c->app->desktop_prefer_dark = dk;
			apply_win7_or_system_theme(c->app->desktop_theme, c->app->desktop_mode);
		}
		const char* names[4] = {"folder", "user-home", "utilities-terminal", "text-x-generic"};
		for (int i = 0; i < 4; ++i) gtk_image_set_from_icon_name(GTK_IMAGE(c->imgs[i]), names[i], GTK_ICON_SIZE_DIALOG);
		if (c->app) { persist_desktop_prefs_and_refresh(c->app); DebouncedDiskFile::flush_all(); }
		g_free(gt); g_free(it); g_free(ct);
	};
	g_signal_connect_swapped(gtk_cb, "changed", G_CALLBACK(on_app_changed), actx);
	g_signal_connect_swapped(ico_cb, "changed", G_CALLBACK(on_app_changed), actx);
	g_signal_connect_swapped(cur_cb, "changed", G_CALLBACK(on_app_changed), actx);
	g_signal_connect_swapped(dark_chk, "toggled", G_CALLBACK(on_app_changed), actx);

	GtkWidget* thm_combo = gtk_combo_box_text_new();
	const auto& themes = get_classic_themes();
	int active_idx = static_cast<int>(themes.size()) - 1;
	for (size_t i = 0; i < themes.size(); ++i) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(thm_combo), themes[i].label);
		if (app->desktop_theme == themes[i].id) active_idx = static_cast<int>(i);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(thm_combo), active_idx);
	g_signal_connect(thm_combo, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int idx = gtk_combo_box_get_active(cb);
		const auto& list = get_classic_themes();
		if (idx >= 0 && idx < static_cast<int>(list.size())) {
			a->desktop_theme = list[idx].id;
			apply_win7_or_system_theme(a->desktop_theme, a->desktop_mode);
			bool is_dk = (a->desktop_theme == "win7_dark") || (a->desktop_theme == "system" && a->desktop_prefer_dark);
			if (!a->desktop_ob_theme.empty()) apply_wm_decoration_theme(a->desktop_ob_theme, is_dk);
			else apply_wm_decoration_theme(a->desktop_gtk_theme, is_dk); 
			persist_desktop_prefs_and_refresh(a);
		}
	})), app);
	actx->thm_cb = thm_combo;

	gtk_grid_attach(GTK_GRID(app_grid), gtk_label_new("Window / Panel Theme:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), thm_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), gtk_label_new("GTK3 Widget Theme:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), gtk_cb, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), gtk_label_new("Icon Theme:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), ico_cb, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), gtk_label_new("Icon Preview:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), prev_box, 1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), gtk_label_new("Mouse Cursor Theme:"), 0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), cur_cb, 1, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(app_grid), dark_chk, 1, 5, 1, 1);
	GtkWidget* ov_scroll_chk = gtk_check_button_new_with_label("Auto-Hide Scrollbars (Overlay Scrolling)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ov_scroll_chk), app->desktop_overlay_scrollbars);
	g_signal_connect(ov_scroll_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool en = gtk_toggle_button_get_active(b);
		a->desktop_overlay_scrollbars = en;
		apply_overlay_scrollbars_setting(en);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		if (GTK_IS_CONTAINER(top)) {
			auto upd_sw = +[](GtkWidget* w, gpointer d) {
				bool on = (GPOINTER_TO_INT(d) != 0);
				if (GTK_IS_SCROLLED_WINDOW(w) && !g_object_get_data(G_OBJECT(w), "fixed_scroll")) gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(w), on);
				else if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), +[](GtkWidget* ch, gpointer p) {
					if (GTK_IS_SCROLLED_WINDOW(ch) && !g_object_get_data(G_OBJECT(ch), "fixed_scroll")) gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(ch), GPOINTER_TO_INT(p) != 0);
				}, d);
			};
			gtk_container_forall(GTK_CONTAINER(top), upd_sw, GINT_TO_POINTER(en ? 1 : 0));
		}
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_grid_attach(GTK_GRID(app_grid), ov_scroll_chk, 1, 6, 1, 1);
	auto procs = scan_running_proc_comms();
	bool is_xfce = procs.count("xfce4-session") || procs.count("xfwm4");
	int wm_row = 7;
	if (is_xfce) {
		if (gchar* xf_bin = g_find_program_in_path("xfwm4-settings")) {
			g_free(xf_bin);
			GtkWidget* xf_btn = gtk_button_new_with_label("XFCE Window Manager (xfwm4-settings)...");
			g_signal_connect(xf_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				gchar* av[] = { const_cast<gchar*>("xfwm4-settings"), nullptr };
				g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
			})), nullptr);
			gtk_grid_attach(GTK_GRID(app_grid), xf_btn, 1, wm_row++, 1, 1);
		}
	}
	GtkWidget *ob_btn = nullptr, *ic_btn = nullptr, *fb_btn = nullptr;
	int wm_slot_row = wm_row;
	if (has_program_in_path("openbox")) {
		ob_btn = gtk_button_new_with_label("Openbox Window Borders...");
		g_signal_connect(ob_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
			const char* hm = std::getenv("HOME");
			std::vector<fs::path> tdirs = { "/usr/share/themes", "/usr/local/share/themes" };
			if (hm) { tdirs.insert(tdirs.begin(), fs::path(hm) / ".local/share/themes"); tdirs.insert(tdirs.begin(), fs::path(hm) / ".themes"); }
			std::vector<WmThemeEntry> entries;
			std::unordered_set<std::string> seen;
			std::error_code ec;
			for (const auto& dir : tdirs) {
				if (!fs::is_directory(dir, ec)) continue;
				for (const auto& de : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
					std::string nm = de.path().filename().string();
					fs::path trc = de.path() / "openbox-3/themerc";
					if (!nm.empty() && nm[0] != '.' && fs::is_regular_file(trc, ec) && seen.insert(nm).second)
						entries.push_back({nm, nm, trc});
				}
			}
			std::sort(entries.begin(), entries.end(), [](const WmThemeEntry& x, const WmThemeEntry& y) { return g_ascii_strcasecmp(x.label.c_str(), y.label.c_str()) < 0; });
			show_wm_theme_gallery_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, "Openbox Window Borders", std::move(entries), read_openbox_rc_theme(), [a](const WmThemeEntry& chosen) {
				std::string xml = read_openbox_rc();
				size_t tp = xml.find("<theme>"), n1 = (tp != std::string::npos) ? xml.find("<name>", tp) : std::string::npos, n2 = (n1 != std::string::npos) ? xml.find("</name>", n1) : std::string::npos;
				if (n2 != std::string::npos) { xml.replace(n1 + 6, n2 - (n1 + 6), chosen.value); write_openbox_rc(xml, true); }
				if (a) { a->desktop_ob_theme = chosen.value; persist_desktop_prefs_and_refresh(a); }
			});
		})), app);
		gtk_grid_attach(GTK_GRID(app_grid), ob_btn, 1, wm_slot_row, 1, 1);
	}
	if (has_program_in_path("icewm")) {
		ic_btn = gtk_button_new_with_label("IceWM Window Theme...");
		g_signal_connect(ic_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer) {
			GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
			const char* hm = std::getenv("HOME");
			std::vector<fs::path> tdirs = { "/usr/share/icewm/themes", "/usr/local/share/icewm/themes" };
			if (hm) tdirs.insert(tdirs.begin(), fs::path(hm) / ".icewm/themes");
			std::vector<WmThemeEntry> entries;
			std::error_code ec;
			for (const auto& d : tdirs) {
				if (!fs::is_directory(d, ec)) continue;
				for (const auto& de : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
					if (!de.is_directory(ec)) continue;
					std::string nm = de.path().filename().string();
					if (nm.empty() || nm[0] == '.') continue;
					if (fs::is_regular_file(de.path() / "default.theme", ec)) entries.push_back({nm, nm + "/default.theme", de.path() / "default.theme"});
					for (const auto& sub : fs::directory_iterator(de.path(), fs::directory_options::skip_permission_denied, ec))
						if (sub.path().extension() == ".theme" && sub.path().filename() != "default.theme")
							entries.push_back({nm + " (" + sub.path().stem().string() + ")", nm + "/" + sub.path().filename().string(), sub.path()});
				}
			}
			std::sort(entries.begin(), entries.end(), [](const WmThemeEntry& x, const WmThemeEntry& y) { return g_ascii_strcasecmp(x.label.c_str(), y.label.c_str()) < 0; });
			std::string cur_ic;
			if (hm) { std::ifstream tin(wm_switcher_service::icewm_isolated_dir() / "theme"); std::string ln; while (std::getline(tin, ln)) if (ln.rfind("Theme=\"", 0) == 0 && ln.size() > 8) cur_ic = ln.substr(7, ln.rfind('"') - 7); }
			show_wm_theme_gallery_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, "IceWM Window Theme", std::move(entries), cur_ic, [hm](const WmThemeEntry& chosen) {
				if (!hm) return;
				fs::path icd = wm_switcher_service::prepare_icewm_config();
				atomic_write_file(icd / "theme", "Theme=\"" + chosen.value + "\"\n");
				std::string rcmd = "ICEWM_PRIVCFG=" + shell_quote_arg(icd.string()) + " pkill -u $(id -u) -HUP -x icewm >/dev/null 2>&1 || true";
				gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(rcmd.c_str()), nullptr };
				g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
			});
		})), nullptr);
		gtk_grid_attach(GTK_GRID(app_grid), ic_btn, 1, wm_slot_row, 1, 1);
	}
	if (has_program_in_path("fluxbox")) {
		fb_btn = gtk_button_new_with_label("Fluxbox Window Style...");
		g_signal_connect(fb_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer) {
			GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
			const char* hm = std::getenv("HOME");
			std::vector<fs::path> sdirs = { "/usr/share/fluxbox/styles", "/usr/local/share/fluxbox/styles" };
			if (hm) sdirs.insert(sdirs.begin(), fs::path(hm) / ".fluxbox/styles");
			std::vector<WmThemeEntry> entries;
			std::error_code ec;
			for (const auto& d : sdirs) {
				if (!fs::is_directory(d, ec)) continue;
				for (const auto& de : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
					std::string nm = de.path().filename().string();
					if (nm.empty() || nm[0] == '.') continue;
					fs::path tf = fs::is_directory(de.path(), ec) ? (de.path() / "theme.cfg") : de.path();
					entries.push_back({nm, de.path().string(), tf});
				}
			}
			std::sort(entries.begin(), entries.end(), [](const WmThemeEntry& x, const WmThemeEntry& y) { return g_ascii_strcasecmp(x.label.c_str(), y.label.c_str()) < 0; });
			std::string cur_fb;
			if (hm) { std::ifstream fin(wm_switcher_service::fluxbox_isolated_dir() / "init"); std::string ln; while (std::getline(fin, ln)) if (ln.rfind("session.styleFile:", 0) == 0) { cur_fb = ln.substr(18); while (!cur_fb.empty() && (cur_fb.front() == ' ' || cur_fb.front() == '\t')) cur_fb.erase(0, 1); } }
			show_wm_theme_gallery_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, "Fluxbox Window Style", std::move(entries), cur_fb, [hm](const WmThemeEntry& chosen) {
				if (!hm) return;
				fs::path ini = wm_switcher_service::fluxbox_isolated_dir() / "init"; std::error_code fec;
				std::ifstream in(ini); std::vector<std::string> lns; std::string ln; bool fnd = false;
				while (std::getline(in, ln)) { if (ln.rfind("session.styleFile:", 0) == 0) { lns.push_back("session.styleFile:\t" + chosen.value); fnd = true; } else lns.push_back(ln); }
				if (!fnd) lns.push_back("session.styleFile:\t" + chosen.value);
				std::ostringstream out; for (const auto& l : lns) out << l << "\n";
				atomic_write_file(ini, out.str());
				g_spawn_command_line_async("pkill -HUP -x fluxbox", nullptr);
			});
		})), nullptr);
		gtk_grid_attach(GTK_GRID(app_grid), fb_btn, 1, wm_slot_row, 1, 1);
	}
	struct WmBtnSet { GtkWidget *ob, *ic, *fb; };
	auto wbs = std::make_shared<WmBtnSet>(WmBtnSet{ob_btn, ic_btn, fb_btn});
	for (GtkWidget** wp : {&wbs->ob, &wbs->ic, &wbs->fb})
		if (*wp) g_object_add_weak_pointer(G_OBJECT(*wp), reinterpret_cast<gpointer*>(wp));
	auto sync_wm_btns = +[](const std::shared_ptr<WmBtnSet>& b) {
		if (!b) return;
		auto pr = scan_running_proc_comms();
		std::string sel = wm_switcher_service::selected_wm_ref();
		bool show_ob = (sel == "openbox") || (sel == "auto" && pr.count("openbox"));
		bool show_ic = (sel == "icewm") || (sel == "auto" && pr.count("icewm"));
		bool show_fb = (sel == "fluxbox") || (sel == "auto" && pr.count("fluxbox"));
		if (b->ob && GTK_IS_WIDGET(b->ob)) { gtk_widget_set_no_show_all(b->ob, !show_ob); gtk_widget_set_visible(b->ob, show_ob); }
		if (b->ic && GTK_IS_WIDGET(b->ic)) { gtk_widget_set_no_show_all(b->ic, !show_ic); gtk_widget_set_visible(b->ic, show_ic); }
		if (b->fb && GTK_IS_WIDGET(b->fb)) { gtk_widget_set_no_show_all(b->fb, !show_fb); gtk_widget_set_visible(b->fb, show_fb); }
	};
	auto* wbs_h = new std::shared_ptr<WmBtnSet>(wbs);
	g_signal_connect_data(notebook, "switch-page", G_CALLBACK((+[](GtkNotebook*, GtkWidget*, guint, gpointer d) {
		auto& b = *static_cast<std::shared_ptr<WmBtnSet>*>(d);
		auto pr = scan_running_proc_comms();
		std::string sel = wm_switcher_service::selected_wm_ref();
		bool show_ob = (sel == "openbox") || (sel == "auto" && pr.count("openbox"));
		bool show_ic = (sel == "icewm") || (sel == "auto" && pr.count("icewm"));
		bool show_fb = (sel == "fluxbox") || (sel == "auto" && pr.count("fluxbox"));
		if (b->ob && GTK_IS_WIDGET(b->ob)) { gtk_widget_set_no_show_all(b->ob, !show_ob); gtk_widget_set_visible(b->ob, show_ob); }
		if (b->ic && GTK_IS_WIDGET(b->ic)) { gtk_widget_set_no_show_all(b->ic, !show_ic); gtk_widget_set_visible(b->ic, show_ic); }
		if (b->fb && GTK_IS_WIDGET(b->fb)) { gtk_widget_set_no_show_all(b->fb, !show_fb); gtk_widget_set_visible(b->fb, show_fb); }
	})), wbs_h, [](gpointer d, GClosure*) {
		auto* sp = static_cast<std::shared_ptr<WmBtnSet>*>(d);
		for (GtkWidget** wp : {&(*sp)->ob, &(*sp)->ic, &(*sp)->fb})
			if (*wp) g_object_remove_weak_pointer(G_OBJECT(*wp), reinterpret_cast<gpointer*>(wp));
		delete sp;
	}, static_cast<GConnectFlags>(0));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), app_grid, gtk_label_new("Appearance"));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), gen_vbox, gtk_label_new("General Settings"));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), disp_grid, gtk_label_new("Display"));

	// Tab 5: Services (Optional Background Integrations)
	GtkWidget* svc_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(svc_vbox), 16);

	{
		GtkWidget* sh = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(sh), "<span size='large' weight='bold'>Desktop &amp; UI Services</span>");
		gtk_widget_set_halign(sh, GTK_ALIGN_START);
		gtk_widget_set_margin_top(sh, 6);
		gtk_box_pack_start(GTK_BOX(svc_vbox), sh, FALSE, FALSE, 2);
	}
	GtkWidget* wms_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* wm_lbl = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(wm_lbl), "<b>Window Manager Service (Live X11 WM Switcher):</b>");
	GtkWidget* wm_cb = gtk_combo_box_text_new();
	std::vector<std::string> wm_ids = {"auto"};
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(wm_cb), "Session Default (Keep Current)");
	for (const auto& opt : std::vector<std::pair<const char*, const char*>>{{"openbox", "Openbox"}, {"icewm", "IceWM (Auto-Hides IceWM Taskbar)"}, {"fluxbox", "Fluxbox (Auto-Hides Fluxbox Toolbar)"}}) {
		if (has_program_in_path(opt.first)) {
			wm_ids.emplace_back(opt.first);
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(wm_cb), opt.second);
		}
	}
	int sel_wm = 0;
	for (size_t i = 0; i < wm_ids.size(); ++i) if (app->service_window_manager == wm_ids[i]) { sel_wm = static_cast<int>(i); break; }
	gtk_combo_box_set_active(GTK_COMBO_BOX(wm_cb), sel_wm);
	struct WmSwitchCtx { AppState* app; std::vector<std::string> ids; };
	auto* wm_ctx = new WmSwitchCtx{app, std::move(wm_ids)};
	g_signal_connect_data(wm_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<WmSwitchCtx*>(d);
		int idx = gtk_combo_box_get_active(cb);
		if (idx >= 0 && idx < static_cast<int>(p->ids.size())) {
			p->app->service_window_manager = p->ids[idx];
			if (p->app->service_window_manager == "auto") {
				wm_switcher_service::selected_wm_ref() = "auto";
				
			} else {
				wm_switcher_service::switch_to_wm(p->app->service_window_manager, true);
			}

			persist_desktop_prefs_and_refresh(p->app);
		}
	})), wm_ctx, [](gpointer d, GClosure*) { delete static_cast<WmSwitchCtx*>(d); }, static_cast<GConnectFlags>(0));
	gtk_box_pack_start(GTK_BOX(wms_row), wm_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(wms_row), wm_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), wms_row, FALSE, FALSE, 0);

	GtkWidget* wm_desc = gtk_label_new("Switch between Openbox, IceWM, and Fluxbox live without logging out. Automatically backs up and disables conflicting WM toolbars, edge-snapping, and Super keybindings, and restores original configs when switched back.");
	gtk_label_set_line_wrap(GTK_LABEL(wm_desc), TRUE);
	gtk_widget_set_halign(wm_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(wm_desc, 22);
	gtk_widget_set_opacity(wm_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), wm_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* spot_chk = gtk_check_button_new_with_label(tr("Enable Spotlight Wallpaper Service (Change Wallpaper on Login)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(spot_chk), app->service_spotlight);
	GtkWidget* spot_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(spot_row, 22);
	GtkWidget* spot_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "Local Backgrounds");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "Bing Daily Wallpaper (Online)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "Windows Spotlight (Online)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "Custom URL 1...");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "Custom URL 2...");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_cb), "All Enabled + Local Mix");
	int sp_idx = (app->service_spotlight_source == "bing") ? 1 : (app->service_spotlight_source == "spotlight" ? 2 : ((app->service_spotlight_source == "custom" || app->service_spotlight_source == "custom1") ? 3 : (app->service_spotlight_source == "custom2" ? 4 : (app->service_spotlight_source == "mix" ? 5 : 0))));
	gtk_combo_box_set_active(GTK_COMBO_BOX(spot_cb), sp_idx);
	GtkWidget* spot_max_cb = gtk_combo_box_text_new();
	const int spot_max_vals[] = {10, 20, 30, 40, 50};
	int sel_smax = 0;
	for (int i = 0; i < 5; ++i) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(spot_max_cb), std::to_string(spot_max_vals[i]).c_str());
		if (app->service_spotlight_cache_max == spot_max_vals[i]) sel_smax = i;
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(spot_max_cb), sel_smax);
	gtk_widget_set_tooltip_text(spot_max_cb, "Maximum number of downloaded Spotlight wallpapers kept in cache (max 50)");
	gtk_widget_set_sensitive(spot_max_cb, app->service_spotlight);
	g_signal_connect(spot_max_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		const int vals[] = {10, 20, 30, 40, 50};
		int i = gtk_combo_box_get_active(cb);
		if (i >= 0 && i < 5) {
			a->service_spotlight_cache_max = vals[i];
			persist_desktop_prefs_and_refresh(a);
		}
	})), app);
	GtkWidget* spot_prev_btn = gtk_button_new_with_label("◀ Previous");
	GtkWidget* spot_next_btn = gtk_button_new_with_label("Next ▶");
	gtk_widget_set_sensitive(spot_cb, app->service_spotlight);
	gtk_widget_set_sensitive(spot_prev_btn, app->service_spotlight && app->spotlight_hist_idx > 0);
	gtk_widget_set_sensitive(spot_next_btn, app->service_spotlight);
	gtk_box_pack_start(GTK_BOX(spot_row), gtk_label_new(tr("Wallpaper Source:")), FALSE, FALSE, 0);

	GtkWidget* sm_chk = gtk_check_button_new_with_label("Advanced Start Menu Service (Notes, Win7 Calc, Alarm, Timer & Android Drawer)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sm_chk), app->service_startmenu);
	GtkWidget* sm_sub = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(sm_sub, 22);
	gtk_widget_set_sensitive(sm_sub, app->service_startmenu);
	auto mk_sm_sub = [&](const char* lbl, bool* flag, bool* cfg_ptr) {
		GtkWidget* b = gtk_check_button_new_with_label(lbl);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), *flag);
		auto* pr = new std::tuple<AppState*, bool*, bool*>(app, flag, cfg_ptr);
		g_signal_connect_data(b, "toggled", G_CALLBACK((+[](GtkToggleButton* tb, gpointer d) {
			auto* t = static_cast<std::tuple<AppState*, bool*, bool*>*>(d);
			bool v = gtk_toggle_button_get_active(tb);
			*std::get<1>(*t) = v; *std::get<2>(*t) = v;
			startmenu_service::on_config_changed();
			save_desktop_prefs_only(std::get<0>(*t));
			resync_desktop_panel_wm();
		})), pr, [](gpointer d, GClosure*){ delete static_cast<std::tuple<AppState*, bool*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(sm_sub), b, FALSE, FALSE, 0);
	};
	mk_sm_sub("Notes", &app->service_sm_notes, &startmenu_service::cfg().notes);
	mk_sm_sub("Win7 Calc", &app->service_sm_calc, &startmenu_service::cfg().calculator);
	mk_sm_sub("Alarm", &app->service_sm_alarm, &startmenu_service::cfg().alarm);
	mk_sm_sub("Alarm Actions", &app->service_sm_alarm_actions, &startmenu_service::cfg().alarm_actions);
	mk_sm_sub("Timer/Counter", &app->service_sm_timer, &startmenu_service::cfg().timer);
	mk_sm_sub("Android Drawer", &app->service_sm_android, &startmenu_service::cfg().android_menu);
	GtkWidget* sm_web_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_widget_set_margin_start(sm_web_row, 22);
	gtk_widget_set_sensitive(sm_web_row, app->service_startmenu);
	GtkWidget* sm_web_chk = gtk_check_button_new_with_label("Web Search:");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sm_web_chk), app->service_sm_web);
	GtkWidget* sm_eng_cb = gtk_combo_box_text_new();
	const char* eng_ids[5] = {"google", "duckduckgo", "bing", "brave", "wikipedia"};
	const char* eng_lbls[5] = {"Google", "DuckDuckGo", "Bing", "Brave Search", "Wikipedia"};
	int sel_eng = 0;
	for (int ei = 0; ei < 5; ++ei) {
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sm_eng_cb), eng_ids[ei], eng_lbls[ei]);
		if (app->service_sm_web_engine == eng_ids[ei]) sel_eng = ei;
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(sm_eng_cb), sel_eng);
	gtk_widget_set_sensitive(sm_eng_cb, app->service_startmenu && app->service_sm_web);
	auto* wchk_ctx = new std::tuple<AppState*, GtkWidget*>(app, sm_eng_cb);
	g_signal_connect_data(sm_web_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* c = static_cast<std::tuple<AppState*, GtkWidget*>*>(d);
		bool v = gtk_toggle_button_get_active(b);
		std::get<0>(*c)->service_sm_web = v; startmenu_service::cfg().web_search = v;
		gtk_widget_set_sensitive(std::get<1>(*c), v);
		save_desktop_prefs_only(std::get<0>(*c)); resync_desktop_panel_wm();
	})), wchk_ctx, [](gpointer d, GClosure*){ delete static_cast<std::tuple<AppState*, GtkWidget*>*>(d); }, static_cast<GConnectFlags>(0));
	g_signal_connect(sm_eng_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		const char* id = gtk_combo_box_get_active_id(cb);
		if (id) { a->service_sm_web_engine = id; startmenu_service::cfg().web_engine = id; save_desktop_prefs_only(a); }
	})), app);
	gtk_box_pack_start(GTK_BOX(sm_web_row), sm_web_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(sm_web_row), sm_eng_cb, FALSE, FALSE, 0);
	GtkWidget* sm_wc_chk = gtk_check_button_new_with_label("World Clock");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sm_wc_chk), app->service_sm_worldclock);
	auto* wc_pr = new std::tuple<AppState*, bool*, bool*>(app, &app->service_sm_worldclock, &startmenu_service::cfg().world_clock);
	g_signal_connect_data(sm_wc_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* tb, gpointer d) {
		auto* t = static_cast<std::tuple<AppState*, bool*, bool*>*>(d);
		bool v = gtk_toggle_button_get_active(tb);
		*std::get<1>(*t) = v; *std::get<2>(*t) = v;
		startmenu_service::on_config_changed();
		save_desktop_prefs_only(std::get<0>(*t)); resync_desktop_panel_wm();
	})), wc_pr, [](gpointer d, GClosure*){ delete static_cast<std::tuple<AppState*, bool*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
	GtkWidget* sm_tr_chk = gtk_check_button_new_with_label("Translator");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sm_tr_chk), app->service_sm_translator);
	auto* tr_pr = new std::tuple<AppState*, bool*, bool*>(app, &app->service_sm_translator, &startmenu_service::cfg().translator);
	g_signal_connect_data(sm_tr_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* tb, gpointer d) {
		auto* t = static_cast<std::tuple<AppState*, bool*, bool*>*>(d);
		bool v = gtk_toggle_button_get_active(tb);
		*std::get<1>(*t) = v; *std::get<2>(*t) = v;
		save_desktop_prefs_only(std::get<0>(*t)); resync_desktop_panel_wm();
	})), tr_pr, [](gpointer d, GClosure*){ delete static_cast<std::tuple<AppState*, bool*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
	gtk_box_pack_start(GTK_BOX(sm_web_row), sm_wc_chk, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(sm_web_row), sm_tr_chk, FALSE, FALSE, 0);
	g_object_set_data(G_OBJECT(sm_sub), "web_row", sm_web_row);
	auto* sm_ctx = new std::pair<AppState*, GtkWidget*>(app, sm_sub);
	g_signal_connect_data(sm_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* c = static_cast<std::pair<AppState*, GtkWidget*>*>(d);
		bool on = gtk_toggle_button_get_active(b);
		c->first->service_startmenu = on;
		startmenu_service::cfg().enabled = on;
		gtk_widget_set_sensitive(c->second, on);
		if (GtkWidget* wr = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(c->second), "web_row"))) gtk_widget_set_sensitive(wr, on);
		if (on) { if (startmenu_service::cfg().notes) startmenu_service::load_notes(); if (startmenu_service::cfg().android_menu) startmenu_service::load_priorities(); if (startmenu_service::cfg().alarm) startmenu_service::load_alarms(); }
		else startmenu_service::on_config_changed();
		save_desktop_prefs_only(c->first);
		save_desktop_prefs_only(c->first);
		resync_desktop_panel_wm();
	})), sm_ctx, [](gpointer d, GClosure*){ delete static_cast<std::pair<AppState*, GtkWidget*>*>(d); }, static_cast<GConnectFlags>(0));

	gtk_box_pack_start(GTK_BOX(spot_row), spot_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(spot_row), gtk_label_new("Max Cached:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(spot_row), spot_max_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(spot_row), spot_prev_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(spot_row), spot_next_btn, FALSE, FALSE, 0);

	g_object_set_data(G_OBJECT(win), "spot_chk_ref", spot_chk);
	g_object_set_data(G_OBJECT(win), "spot_prev_btn", spot_prev_btn);
	g_object_set_data(G_OBJECT(spot_chk), "spot_cb", spot_cb);
	g_object_set_data(G_OBJECT(spot_chk), "spot_max", spot_max_cb);
	g_object_set_data(G_OBJECT(spot_chk), "spot_prev", spot_prev_btn);
	g_object_set_data(G_OBJECT(spot_chk), "spot_next", spot_next_btn);
	g_signal_connect(spot_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		if (g_object_get_data(G_OBJECT(b), "syncing")) return;
		auto* a = static_cast<AppState*>(d);
		bool en = gtk_toggle_button_get_active(b);
		a->service_spotlight = en;
		if (GtkWidget* cb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_cb"))) gtk_widget_set_sensitive(cb, en);
		if (GtkWidget* mb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_max"))) gtk_widget_set_sensitive(mb, en);
		if (GtkWidget* pb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_prev"))) gtk_widget_set_sensitive(pb, en && a->spotlight_hist_idx > 0);
		if (GtkWidget* nb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_next"))) gtk_widget_set_sensitive(nb, en);
		if (GtkWidget* ue = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_url"))) gtk_widget_set_sensitive(ue, en && (a->service_spotlight_source == "custom" || a->service_spotlight_source == "custom1"));
		if (GtkWidget* ue2 = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "spot_url2"))) gtk_widget_set_sensitive(ue2, en && a->service_spotlight_source == "custom2");
		if (en) {
			if (a->desktop_wp_mode == "color" || a->desktop_wp_mode == "none" || a->desktop_wp_mode == "spotlight") set_desktop_wallpaper_mode_live(a, "fit");
			spotlight_next_wallpaper(a);
		} else if (a->desktop_wp_mode == "spotlight") {
			set_desktop_wallpaper_mode_live(a, "fit");
		}
		persist_desktop_prefs_and_refresh(a);
	})), app);
	GtkWidget* spot_url_ent = gtk_entry_new();
	gtk_widget_set_margin_start(spot_url_ent, 22);
	gtk_entry_set_placeholder_text(GTK_ENTRY(spot_url_ent), "Custom URL 1: Enter direct image URL or JSON/XML feed URL...");
	gtk_entry_set_text(GTK_ENTRY(spot_url_ent), app->service_spotlight_custom_url.c_str());
	gtk_widget_set_sensitive(spot_url_ent, app->service_spotlight && sp_idx == 3);
	gtk_widget_set_no_show_all(spot_url_ent, sp_idx != 3);
	GtkWidget* spot_url_ent2 = gtk_entry_new();
	gtk_widget_set_margin_start(spot_url_ent2, 22);
	gtk_entry_set_placeholder_text(GTK_ENTRY(spot_url_ent2), "Custom URL 2: Enter direct image URL or JSON/XML feed URL...");
	gtk_entry_set_text(GTK_ENTRY(spot_url_ent2), app->service_spotlight_custom_url2.c_str());
	gtk_widget_set_sensitive(spot_url_ent2, app->service_spotlight && sp_idx == 4);
	gtk_widget_set_no_show_all(spot_url_ent2, sp_idx != 4);
	g_object_set_data(G_OBJECT(spot_chk), "spot_url", spot_url_ent);
	g_object_set_data(G_OBJECT(spot_chk), "spot_url2", spot_url_ent2);
	g_object_set_data(G_OBJECT(spot_cb), "spot_url", spot_url_ent);
	g_object_set_data(G_OBJECT(spot_cb), "spot_url2", spot_url_ent2);
	g_signal_connect(spot_url_ent, "changed", G_CALLBACK((+[](GtkEditable* ed, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_spotlight_custom_url = gtk_entry_get_text(GTK_ENTRY(ed));
		persist_desktop_prefs_and_refresh(a);
	})), app);
	g_signal_connect(spot_url_ent2, "changed", G_CALLBACK((+[](GtkEditable* ed, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_spotlight_custom_url2 = gtk_entry_get_text(GTK_ENTRY(ed));
		persist_desktop_prefs_and_refresh(a);
	})), app);
	g_signal_connect(spot_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int i = gtk_combo_box_get_active(cb);
		a->service_spotlight_source = (i == 1) ? "bing" : (i == 2 ? "spotlight" : (i == 3 ? "custom1" : (i == 4 ? "custom2" : (i == 5 ? "mix" : "local"))));
		if (GtkWidget* ue = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "spot_url"))) {
			gtk_widget_set_no_show_all(ue, i != 3); gtk_widget_set_visible(ue, i == 3);
			gtk_widget_set_sensitive(ue, a->service_spotlight && i == 3);
		}
		if (GtkWidget* ue2 = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "spot_url2"))) {
			gtk_widget_set_no_show_all(ue2, i != 4); gtk_widget_set_visible(ue2, i == 4);
			gtk_widget_set_sensitive(ue2, a->service_spotlight && i == 4);
		}
		if (a->service_spotlight && (i == 0 || i == 1 || i == 2 || i == 5 ||
		    (i == 3 && !a->service_spotlight_custom_url.empty()) ||
		    (i == 4 && !a->service_spotlight_custom_url2.empty()))) {
			spotlight_next_wallpaper(a);
		}
		persist_desktop_prefs_and_refresh(a);
	})), app);
	g_object_set_data(G_OBJECT(spot_prev_btn), "next_btn", spot_next_btn);
	g_object_set_data(G_OBJECT(spot_next_btn), "prev_btn", spot_prev_btn);
	g_signal_connect(spot_prev_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		spotlight_prev_wallpaper(a);
		gtk_widget_set_sensitive(GTK_WIDGET(b), a && a->spotlight_hist_idx > 0);
	})), app);
	g_signal_connect(spot_next_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		spotlight_next_wallpaper(a);
		if (GtkWidget* pb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "prev_btn")))
			gtk_widget_set_sensitive(pb, a && a->spotlight_hist_idx >= 0);
	})), app);
	GtkWidget* spot_desc = gtk_label_new("Automatically rotates your desktop wallpaper at login from Local Backgrounds or Bing Daily Wallpapers without running any background timer.");
	gtk_label_set_line_wrap(GTK_LABEL(spot_desc), TRUE);
	gtk_widget_set_halign(spot_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(spot_desc, 22);
	gtk_widget_set_opacity(spot_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), spot_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), spot_row, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(svc_vbox), spot_url_ent, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(svc_vbox), spot_url_ent2, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(svc_vbox), sm_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), sm_sub, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), sm_web_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), spot_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* comp_chk = gtk_check_button_new_with_label("Enable Window Compositor Service (Shadows, Fading & RGBA Transparency)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(comp_chk), app->service_compositor);
	GtkWidget* comp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(comp_row, 22);
	GtkWidget* comp_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_cb), "Auto-detect (picom -> xcompmgr)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_cb), "picom");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_cb), "xcompmgr");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_cb), "Custom Command...");
	int c_idx = (app->service_compositor_backend == "picom") ? 1 : (app->service_compositor_backend == "xcompmgr" ? 2 : (app->service_compositor_backend == "custom" ? 3 : 0));
	gtk_combo_box_set_active(GTK_COMBO_BOX(comp_cb), c_idx);

	GtkWidget* comp_pre = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_pre), "Balanced (Shadows + Fade)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_pre), "Minimal (Fade Only)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(comp_pre), "Performance (Transparency Only)");
	int p_pre = (app->service_compositor_preset == "fade") ? 1 : (app->service_compositor_preset == "minimal" ? 2 : 0);
	gtk_combo_box_set_active(GTK_COMBO_BOX(comp_pre), p_pre);
	gtk_widget_set_sensitive(comp_cb, app->service_compositor);
	gtk_widget_set_sensitive(comp_pre, app->service_compositor && c_idx != 3);
	gtk_box_pack_start(GTK_BOX(comp_row), gtk_label_new("Compositor:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(comp_row), comp_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(comp_row), comp_pre, FALSE, FALSE, 0);

	GtkWidget* comp_ent = gtk_entry_new();
	gtk_widget_set_margin_start(comp_ent, 22);
	gtk_entry_set_placeholder_text(GTK_ENTRY(comp_ent), "Custom command (e.g. picom --backend glx --vsync)...");
	gtk_entry_set_text(GTK_ENTRY(comp_ent), app->service_compositor_cmd.c_str());
	gtk_widget_set_sensitive(comp_ent, app->service_compositor && c_idx == 3);

	GtkWidget* comp_stat = gtk_label_new("");
	gtk_label_set_line_wrap(GTK_LABEL(comp_stat), TRUE);
	gtk_widget_set_halign(comp_stat, GTK_ALIGN_START);
	gtk_widget_set_margin_start(comp_stat, 22);
	auto upd_comp_stat = [](GtkWidget* lbl) {
		gchar* esc = g_markup_escape_text(compositor_service::last_status_ref().c_str(), -1);
		gchar* mk = compositor_service::last_warn_flag_ref()
			? g_strdup_printf("<span foreground='#f59e0b' weight='bold'>⚠ %s</span>", esc)
			: g_strdup_printf("<span alpha='78%%'>Status: %s</span>", esc);
		gtk_label_set_markup(GTK_LABEL(lbl), mk);
		g_free(esc); g_free(mk);
	};
	upd_comp_stat(comp_stat);

	struct CompCtx { AppState* app; GtkWidget *cb, *pre, *ent, *stat; void (*upd)(GtkWidget*); };
	auto* cctx = new CompCtx{app, comp_cb, comp_pre, comp_ent, comp_stat, upd_comp_stat};
	g_object_set_data_full(G_OBJECT(svc_vbox), "cctx", cctx, [](gpointer d) { delete static_cast<CompCtx*>(d); });

	g_signal_connect(comp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* c = static_cast<CompCtx*>(d);
		bool en = gtk_toggle_button_get_active(b);
		c->app->service_compositor = en;
		compositor_service::enabled_ref() = en;
		bool is_cust = (gtk_combo_box_get_active(GTK_COMBO_BOX(c->cb)) == 3);
		gtk_widget_set_sensitive(c->cb, en);
		gtk_widget_set_sensitive(c->pre, en && !is_cust);
		gtk_widget_set_sensitive(c->ent, en && is_cust);
		compositor_service::apply();
		c->upd(c->stat);
		persist_desktop_prefs_and_refresh(c->app);
	})), cctx);
	g_signal_connect(comp_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* c = static_cast<CompCtx*>(d);
		int i = gtk_combo_box_get_active(cb);
		c->app->service_compositor_backend = (i == 1) ? "picom" : (i == 2 ? "xcompmgr" : (i == 3 ? "custom" : "auto"));
		compositor_service::backend_ref() = c->app->service_compositor_backend;
		gtk_widget_set_sensitive(c->pre, c->app->service_compositor && i != 3);
		gtk_widget_set_sensitive(c->ent, c->app->service_compositor && i == 3);
		compositor_service::apply();
		c->upd(c->stat);
		persist_desktop_prefs_and_refresh(c->app);
	})), cctx);
	g_signal_connect(comp_pre, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* c = static_cast<CompCtx*>(d);
		int i = gtk_combo_box_get_active(cb);
		c->app->service_compositor_preset = (i == 1) ? "fade" : (i == 2 ? "minimal" : "balanced");
		compositor_service::preset_ref() = c->app->service_compositor_preset;
		compositor_service::apply();
		c->upd(c->stat);
		persist_desktop_prefs_and_refresh(c->app);
	})), cctx);
	g_signal_connect(comp_ent, "changed", G_CALLBACK((+[](GtkEditable* ed, gpointer d) {
		auto* c = static_cast<CompCtx*>(d);
		c->app->service_compositor_cmd = gtk_entry_get_text(GTK_ENTRY(ed));
		compositor_service::custom_cmd_ref() = c->app->service_compositor_cmd;
		if (c->app->service_compositor && c->app->service_compositor_backend == "custom") {
			compositor_service::apply();
			c->upd(c->stat);
		}
		persist_desktop_prefs_and_refresh(c->app);
	})), cctx);

	gtk_box_pack_start(GTK_BOX(svc_vbox), comp_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), comp_row, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(svc_vbox), comp_ent, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), comp_stat, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* snap_chk = gtk_check_button_new_with_label("Enable Aero Window Snapping (Mouse Drag-to-Edge Half / Quarter Tiling)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(snap_chk), app->service_window_snap || window_snap_service::is_active_on_disk());
	g_signal_connect(snap_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_window_snap = gtk_toggle_button_get_active(b);
		window_snap_service::set_enabled(a->service_window_snap);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), snap_chk, FALSE, FALSE, 0);

	GtkWidget* snap_desc = gtk_label_new("Drag any window to the left or right screen edge for half-screen tiling, top/bottom corners for quarter tiling, or top edge to maximize (disables Openbox edge workspace switching).");
	gtk_label_set_line_wrap(GTK_LABEL(snap_desc), TRUE);
	gtk_widget_set_halign(snap_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(snap_desc, 22);
	gtk_widget_set_opacity(snap_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), snap_desc, FALSE, FALSE, 0);

	GtkWidget* snap_key_chk = gtk_check_button_new_with_label("Enable Super + Arrow Keys Snapping (Left / Right / Up / Down)");
	gtk_widget_set_margin_start(snap_key_chk, 22);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(snap_key_chk), app->service_window_snap_keys);
	g_signal_connect(snap_key_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_window_snap_keys = gtk_toggle_button_get_active(b);
		window_snap_service::key_enabled_ref() = a->service_window_snap_keys;
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), snap_key_chk, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* tm_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* tm_lbl = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(tm_lbl), "<b>System Monitor Service (Panel Right-Click):</b>");
	GtkWidget* tm_cb = gtk_combo_box_text_new();
	const std::vector<std::pair<const char*, const char*>> all_tm_opts = {
		{"auto", "Auto-detect Installed"},
		{"lxtask", "lxtask"},
		{"xfce4-taskmanager", "xfce4-taskmanager"},
		{"mate-system-monitor", "mate-system-monitor"},
		{"gnome-system-monitor", "gnome-system-monitor"},
		{"ksysmonitor", "ksysmonitor (plasma-systemmonitor / ksysguard)"},
		{"htop", "htop / top (Terminal)"},
		{"custom", "Custom Command..."}
	};
	std::vector<std::string> tm_ids;
	int sel_tm = 0;
	for (const auto& opt : all_tm_opts) {
		if (!task_manager_service::is_mode_installed(opt.first) && app->service_task_manager != opt.first) continue;
		if (app->service_task_manager == opt.first) sel_tm = static_cast<int>(tm_ids.size());
		tm_ids.emplace_back(opt.first);
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tm_cb), opt.second);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(tm_cb), sel_tm);
	GtkWidget* tm_ent = gtk_entry_new();
	gtk_widget_set_margin_start(tm_ent, 22);
	gtk_entry_set_placeholder_text(GTK_ENTRY(tm_ent), "Custom command (e.g. btop, mate-system-monitor)...");
	gtk_entry_set_text(GTK_ENTRY(tm_ent), app->service_task_manager_cmd.c_str());
	gtk_widget_set_sensitive(tm_ent, app->service_task_manager == "custom");

	struct TmCtx { AppState* app; GtkWidget* ent; std::vector<std::string> ids; };
	auto* tm_ctx = new TmCtx{app, tm_ent, std::move(tm_ids)};
	g_signal_connect_data(tm_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* pr = static_cast<TmCtx*>(d);
		int i = gtk_combo_box_get_active(cb);
		if (i >= 0 && i < static_cast<int>(pr->ids.size())) {
			pr->app->service_task_manager = pr->ids[i];
			task_manager_service::mode_ref() = pr->ids[i];
			gtk_widget_set_sensitive(pr->ent, pr->ids[i] == "custom");
			persist_desktop_prefs_and_refresh(pr->app);
		}
	})), tm_ctx, [](gpointer d, GClosure*) { delete static_cast<TmCtx*>(d); }, static_cast<GConnectFlags>(0));
	g_signal_connect(tm_ent, "changed", G_CALLBACK((+[](GtkEditable* ed, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_task_manager_cmd = gtk_entry_get_text(GTK_ENTRY(ed));
		task_manager_service::custom_cmd_ref() = a->service_task_manager_cmd;
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(tm_row), tm_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tm_row), tm_cb, FALSE, FALSE, 0);
	GtkWidget* mon_chk = gtk_check_button_new_with_label("Show Disk & Network Activity Monitors in Panel Right-Click Menu");
	gtk_widget_set_margin_start(mon_chk, 22);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mon_chk), app->service_sysmon_monitors);
	g_signal_connect(mon_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_sysmon_monitors = gtk_toggle_button_get_active(b);
		task_manager_service::monitors_enabled_ref() = a->service_sysmon_monitors;
		if (!a->service_sysmon_monitors) {
			destroy_disk_monitor_dialog();
			destroy_network_monitor_dialog();
		}
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), tm_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), tm_ent, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), mon_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	{
		GtkWidget* sh = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(sh), "<span size='large' weight='bold'>File Manager Services</span>");
		gtk_widget_set_halign(sh, GTK_ALIGN_START);
		gtk_widget_set_margin_top(sh, 6);
		gtk_box_pack_start(GTK_BOX(svc_vbox), sh, FALSE, FALSE, 2);
	}
	GtkWidget* fcol_chk = gtk_check_button_new_with_label("Enable Folder Color Tags Service (Right-Click Folder Tinting)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fcol_chk), app->service_folder_colors);
	g_signal_connect(fcol_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_folder_colors = gtk_toggle_button_get_active(b);
		folder_color_service::set_enabled(a->service_folder_colors);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), fcol_chk, FALSE, FALSE, 0);

	GtkWidget* fcol_desc = gtk_label_new("Adds a Folder Color submenu (Blue, Green, Orange, Purple, Red) when right-clicking folders in the file manager or desktop grid.");
	gtk_label_set_line_wrap(GTK_LABEL(fcol_desc), TRUE);
	gtk_widget_set_halign(fcol_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(fcol_desc, 22);
	gtk_widget_set_opacity(fcol_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), fcol_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* mprev_chk = gtk_check_button_new_with_label("Enable Media Preview Player Service (Inline Audio & Video Preview)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mprev_chk), app->service_media_preview);
	GtkWidget* mprev_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(mprev_row, 22);
	GtkWidget* mprev_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mprev_cb), "mpv");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mprev_cb), "vlc");
	gtk_combo_box_set_active(GTK_COMBO_BOX(mprev_cb), app->service_media_backend == "vlc" ? 1 : 0);
	gtk_widget_set_sensitive(mprev_cb, app->service_media_preview);
	gtk_box_pack_start(GTK_BOX(mprev_row), gtk_label_new("Player Backend:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(mprev_row), mprev_cb, FALSE, FALSE, 0);

	auto* mp_pair = new std::pair<AppState*, GtkWidget*>(app, mprev_cb);
	g_signal_connect_data(mprev_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* pr = static_cast<std::pair<AppState*, GtkWidget*>*>(d);
		bool en = gtk_toggle_button_get_active(b);
		pr->first->service_media_preview = en;
		media_preview_service::enabled_ref() = en;
		gtk_widget_set_sensitive(pr->second, en);
		if (!en) {
			if (MpvPreviewPlayer::active_player()) MpvPreviewPlayer::active_player()->stop();
			MpvPreviewPlayer::tray_singleton().stop();
		}
		persist_desktop_prefs_and_refresh(pr->first);
	})), mp_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, GtkWidget*>*>(d); }, static_cast<GConnectFlags>(0));

	g_signal_connect(mprev_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		std::string be = (gtk_combo_box_get_active(cb) == 1) ? "vlc" : "mpv";
		a->service_media_backend = be;
		media_preview_service::backend_ref() = be;
		if (MpvPreviewPlayer::active_player()) MpvPreviewPlayer::active_player()->stop();
		persist_desktop_prefs_and_refresh(a);
	})), app);

	GtkWidget* mprev_desc = gtk_label_new("Embeds an inline media player with seekbar and folder playlist inside the File Preview Pane using either mpv or vlc.");
	gtk_label_set_line_wrap(GTK_LABEL(mprev_desc), TRUE);
	gtk_widget_set_halign(mprev_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(mprev_desc, 22);
	gtk_widget_set_opacity(mprev_desc, 0.78);

	GtkWidget* mkeys_chk = gtk_check_button_new_with_label("Enable Multimedia Keyboard Support (Play/Pause, Next/Prev, Volume Keys)");
	gtk_widget_set_margin_start(mkeys_chk, 22);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mkeys_chk), app->service_media_keys);
	g_signal_connect(mkeys_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_media_keys = gtk_toggle_button_get_active(b);
		media_preview_service::keys_enabled_ref() = a->service_media_keys;
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), mprev_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), mprev_row, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(svc_vbox), mkeys_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), mprev_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* fm1_chk = gtk_check_button_new_with_label("Enable Browser \"Show in Folder\" Service (org.freedesktop.FileManager1)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fm1_chk), app->service_filemanager1);
	g_signal_connect(fm1_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_filemanager1 = gtk_toggle_button_get_active(b);
		filemanager1_service::set_enabled(a->service_filemanager1);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), fm1_chk, FALSE, FALSE, 0);

	GtkWidget* fm1_desc = gtk_label_new("Claims org.freedesktop.FileManager1 on D-Bus so browser downloads (\"Show in folder\") open in Thunar++ and highlight the downloaded file instead of stock Thunar.");
	gtk_label_set_line_wrap(GTK_LABEL(fm1_desc), TRUE);
	gtk_widget_set_halign(fm1_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(fm1_desc, 22);
	gtk_widget_set_opacity(fm1_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), fm1_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* net_chk = gtk_check_button_new_with_label("Enable Network Browsing & Connect to Server Service (SMB / SFTP / DNS-SD)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(net_chk), app->service_network);
	g_signal_connect(net_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_network = gtk_toggle_button_get_active(b);
		network_service::enabled_ref() = a->service_network;
		if (a->sidebar_list) refresh_sidebar(a);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), net_chk, FALSE, FALSE, 0);

	GtkWidget* net_desc = gtk_label_new("Adds Network (network:///) and Connect to Server... to the File Manager sidebar and Start Menu for browsing SMB/Windows shares, SFTP/SSH, FTP, and WebDAV via GIO/GVFS.");
	gtk_label_set_line_wrap(GTK_LABEL(net_desc), TRUE);
	gtk_widget_set_halign(net_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(net_desc, 22);
	gtk_widget_set_opacity(net_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), net_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* thx_chk = gtk_check_button_new_with_label(tr("Enable Thunarx-3 Plugins Service (Load .so Extensions & Settings Tab)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(thx_chk), app->service_thunarx);
	g_signal_connect(thx_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_thunarx = gtk_toggle_button_get_active(b);
		if (a->service_thunarx) a->thunarx_host.load_directory(detect_thunarx_extensions_dir(), a->plugin_cfg.disabled_plugins);
		persist_desktop_prefs_and_refresh(a);
		a->uca_mgr.load();
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), thx_chk, FALSE, FALSE, 0);

	GtkWidget* thx_desc = gtk_label_new("Loads native libthunarx-3 (.so) plugins (e.g. git, media-tags, archive) and shows the Thunarx Plugins tab in Thunar++ Settings.");
	gtk_label_set_line_wrap(GTK_LABEL(thx_desc), TRUE);
	gtk_widget_set_halign(thx_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(thx_desc, 22);
	gtk_widget_set_opacity(thx_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), thx_desc, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
	{
		GtkWidget* sh = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(sh), "<span size='large' weight='bold'>System &amp; Utilities</span>");
		gtk_widget_set_halign(sh, GTK_ALIGN_START);
		gtk_widget_set_margin_top(sh, 6);
		gtk_box_pack_start(GTK_BOX(svc_vbox), sh, FALSE, FALSE, 2);
	}
	GtkWidget* unity_chk = gtk_check_button_new_with_label("Enable libunity LauncherEntry Service (Browser Download Progress Bars)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(unity_chk), app->service_libunity);
	g_signal_connect(unity_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_libunity = gtk_toggle_button_get_active(b);
		unity_service::set_enabled(a->service_libunity);
		resync_desktop_panel_wm();
		const char* want_xdg = a->service_libunity ? "Unity:Thunar++:XFCE" : "Thunar++:XFCE";
		setenv("XDG_CURRENT_DESKTOP", want_xdg, 1);
		g_spawn_command_line_async("dbus-update-activation-environment XDG_CURRENT_DESKTOP LD_LIBRARY_PATH 2>/dev/null; [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd XDG_CURRENT_DESKTOP LD_LIBRARY_PATH", nullptr);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), unity_chk, FALSE, FALSE, 0);

	GtkWidget* unity_desc = gtk_label_new("Simulates libunity.so.9 (no libunity9 package required) and listens for com.canonical.Unity.LauncherEntry D-Bus signals to render live download progress bars on browser taskbar buttons. Launch a new browser window after enabling.");
	gtk_label_set_line_wrap(GTK_LABEL(unity_desc), TRUE);
	gtk_widget_set_halign(unity_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(unity_desc, 22);
	gtk_widget_set_opacity(unity_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), unity_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* clip_chk = gtk_check_button_new_with_label("Enable Clipboard History Service (Last 20 Copied Text Items in Panel)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(clip_chk), app->service_clipboard);
	g_signal_connect(clip_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->service_clipboard = gtk_toggle_button_get_active(b);
		clipboard_service::set_enabled(a->service_clipboard);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), clip_chk, FALSE, FALSE, 0);

	GtkWidget* clip_desc = gtk_label_new("Keeps your last 20 copied text snippets in memory (never written to disk) and adds a quick-paste Clipboard icon to the taskbar panel.");
	gtk_label_set_line_wrap(GTK_LABEL(clip_desc), TRUE);
	gtk_widget_set_halign(clip_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(clip_desc, 22);
	gtk_widget_set_opacity(clip_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), clip_desc, FALSE, FALSE, 0);

	GtkWidget* eq_chk = gtk_check_button_new_with_label(tr("Enable Equalizer & DSP Service (10-Band EQ, DDC, Convolver, STFT Denoiser)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(eq_chk), app->service_equalizer);
	g_signal_connect(eq_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool want = gtk_toggle_button_get_active(b);
		std::string err;
		if (want && !eq_dsp_service::check_runtime_deps(&err)) {
			gtk_toggle_button_set_active(b, FALSE);
			show_desktop_osd(a, "⚠ " + err);
			return;
		}
		a->service_equalizer = want;
		eq_dsp_service::set_enabled(a->service_equalizer);
		persist_desktop_prefs_and_refresh(a);
	})), app);
	gtk_box_pack_start(GTK_BOX(svc_vbox), eq_chk, FALSE, FALSE, 0);

	GtkWidget* eq_desc = gtk_label_new("Adds a dedicated Equalizer & DSP icon to the panel for 10-band Winamp EQ and JamesDSP .vdc / .irs / .eel effects (zero overhead when disabled).");
	gtk_label_set_line_wrap(GTK_LABEL(eq_desc), TRUE);
	gtk_widget_set_halign(eq_desc, GTK_ALIGN_START);
	gtk_widget_set_margin_start(eq_desc, 22);
	gtk_widget_set_opacity(eq_desc, 0.78);
	gtk_box_pack_start(GTK_BOX(svc_vbox), eq_desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(svc_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);

	GtkWidget* svc_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(svc_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(svc_scroll), FALSE);
	gtk_container_add(GTK_CONTAINER(svc_scroll), svc_vbox);
	if (GtkAdjustment* sva = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(svc_scroll))) {
		g_signal_connect(sva, "value-changed", G_CALLBACK((+[](GtkAdjustment* adj, gpointer d) {
			*static_cast<double*>(d) = gtk_adjustment_get_value(adj);
		})), &saved_svc_scroll);
	}
	g_signal_connect(svc_scroll, "map", G_CALLBACK((+[](GtkWidget* sw, gpointer d) {
		double target = *static_cast<double*>(d);
		if (target > 0.0) {
			if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)))
				gtk_adjustment_set_value(va, target);
		}
	})), &saved_svc_scroll);
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), svc_scroll, gtk_label_new(tr("Services")));

	// Tab 6: Session Startup
	GtkWidget* st_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(st_vbox), 12);
	GtkWidget* st_top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* st_cat_cb = gtk_combo_box_text_new();
	for (const char* cat : {"All Categories", "Our Own Desktop", "GNOME Services", "KDE Services", "User Startup"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st_cat_cb), cat);
	gtk_combo_box_set_active(GTK_COMBO_BOX(st_cat_cb), 0);
	GtkWidget* st_search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(st_search), "Filter startup services...");
	GtkWidget* st_add_btn = gtk_button_new_with_label("+ Add App...");
	GtkWidget* st_ref_btn = gtk_button_new_from_icon_name("view-refresh-symbolic", GTK_ICON_SIZE_BUTTON);
	gtk_box_pack_start(GTK_BOX(st_top), st_cat_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(st_top), st_search, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(st_top), st_add_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(st_top), st_ref_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(st_vbox), st_top, FALSE, FALSE, 0);
	GtkWidget* st_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(st_list), GTK_SELECTION_NONE);
	GtkWidget* st_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(st_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(st_scroll), FALSE);
	g_object_set_data(G_OBJECT(st_scroll), "fixed_scroll", GINT_TO_POINTER(1));
	gtk_container_add(GTK_CONTAINER(st_scroll), st_list);
	gtk_box_pack_start(GTK_BOX(st_vbox), st_scroll, TRUE, TRUE, 0);

	struct StartupTabCtx {
		AppState* app; GtkWidget *list, *cat_cb, *search;
		std::vector<StartupEntryItem> xdg_items;
	};
	auto* st_ctx = new StartupTabCtx{app, st_list, st_cat_cb, st_search, scan_xdg_autostart_entries()};
	g_object_set_data_full(G_OBJECT(st_vbox), "st_ctx", st_ctx, [](gpointer d) { delete static_cast<StartupTabCtx*>(d); });

	auto rebuild_startup_list = +[](StartupTabCtx* c) {
		if (!c || !c->list || !GTK_IS_LIST_BOX(c->list)) return;
		GList* ch = gtk_container_get_children(GTK_CONTAINER(c->list));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		int cat_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(c->cat_cb));
		std::string q = to_lower(gtk_entry_get_text(GTK_ENTRY(c->search)));
		auto match_q = [&](const std::string& n, const std::string& d, const std::string& cmd) {
			return q.empty() || to_lower(n).find(q) != std::string::npos || to_lower(d).find(q) != std::string::npos || to_lower(cmd).find(q) != std::string::npos;
		};
		auto add_sec_hdr = [&](const char* title, const char* sub) {
			GtkWidget* r = gtk_list_box_row_new();
			gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), FALSE);
			GtkWidget* bx = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
			gtk_container_set_border_width(GTK_CONTAINER(bx), 6);
			GtkWidget* l1 = gtk_label_new(nullptr);
			gchar *et = g_markup_escape_text(title, -1), *es = g_markup_escape_text(sub, -1);
			gchar* mk = g_strdup_printf("<span size='large' weight='bold'>%s</span>  <span alpha='70%%' size='small'>(%s)</span>", et, es);
			gtk_label_set_markup(GTK_LABEL(l1), mk); g_free(et); g_free(es); g_free(mk);
			gtk_widget_set_halign(l1, GTK_ALIGN_START);
			gtk_box_pack_start(GTK_BOX(bx), l1, FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(r), bx);
			gtk_list_box_insert(GTK_LIST_BOX(c->list), r, -1);
		};
		if (cat_idx == 0 || cat_idx == 1) {
			struct OwnSvc { const char* name; const char* desc; const char* ico; bool* flag; std::function<void(AppState*, bool)> on_set; };
			std::vector<OwnSvc> own_list = {
				{"Polkit Authentication Agent", "Privilege elevation agent for mounting drives & package installs", "dialog-password-symbolic", &c->app->our_desktop_polkit, nullptr},
				{"Spotlight Wallpaper Rotation", "Rotate desktop wallpaper automatically on login", "preferences-desktop-wallpaper-symbolic", &c->app->service_spotlight, nullptr},
				{"Window Compositor Service", "Shadows, fading & RGBA transparency (picom / xcompmgr)", "preferences-system-windows-symbolic", &c->app->service_compositor, [](AppState*, bool on){ compositor_service::enabled_ref() = on; compositor_service::apply(); }},
				{"Clipboard History Manager", "Keep last 20 copied text items in panel", "edit-paste-symbolic", &c->app->service_clipboard, [](AppState*, bool on){ clipboard_service::set_enabled(on); }},
				{"Equalizer & DSP Service", "PipeWire 10-band EQ & JamesDSP audio effects", "multimedia-volume-control-symbolic", &c->app->service_equalizer, [](AppState*, bool on){ eq_dsp_service::set_enabled(on); }},
				{"FileManager1 D-Bus Host", "Handle browser Show in Folder requests", "system-file-manager-symbolic", &c->app->service_filemanager1, [](AppState*, bool on){ filemanager1_service::set_enabled(on); }},
				{"Network & GVFS Shares", "SMB / SFTP / WebDAV network browsing", "network-workgroup-symbolic", &c->app->service_network, [](AppState* a, bool on){ network_service::enabled_ref() = on; if (a->sidebar_list) refresh_sidebar(a); }},
				{"Thunarx-3 Extensions Host", "Load native .so file manager plugins", "application-x-addon-symbolic", &c->app->service_thunarx, [](AppState* a, bool on){ if (on) a->thunarx_host.load_directory(detect_thunarx_extensions_dir(), a->plugin_cfg.disabled_plugins); }}
			};
			bool hdr_added = false;
			for (const auto& os : own_list) {
				if (!match_q(os.name, os.desc, "thunarcpp")) continue;
				if (!hdr_added) { add_sec_hdr("Our Own Desktop", "Thunar++ Built-in Session Services"); hdr_added = true; }
				GtkWidget *row = gtk_list_box_row_new(), *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
				gtk_container_set_border_width(GTK_CONTAINER(hb), 6);
				GtkWidget* sw = gtk_switch_new(); gtk_widget_set_valign(sw, GTK_ALIGN_CENTER); gtk_switch_set_active(GTK_SWITCH(sw), *os.flag);
				GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *nl = gtk_label_new(nullptr);
				gchar* en = g_markup_escape_text(os.name, -1); gchar* mk = g_strdup_printf("<b>%s</b>", en); gtk_label_set_markup(GTK_LABEL(nl), mk); g_free(en); g_free(mk); gtk_widget_set_halign(nl, GTK_ALIGN_START);
				GtkWidget* dl = gtk_label_new(os.desc); gtk_widget_set_halign(dl, GTK_ALIGN_START); gtk_widget_set_opacity(dl, 0.75); gtk_label_set_ellipsize(GTK_LABEL(dl), PANGO_ELLIPSIZE_END);
				gtk_box_pack_start(GTK_BOX(vb), nl, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(vb), dl, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name(os.ico, GTK_ICON_SIZE_LARGE_TOOLBAR), FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0); gtk_box_pack_end(GTK_BOX(hb), sw, FALSE, FALSE, 0);
				gtk_container_add(GTK_CONTAINER(row), hb);
				struct OwnCb { AppState* app; bool* flag; std::function<void(AppState*, bool)> fn; };
				auto* ocb = new OwnCb{c->app, os.flag, os.on_set};
				g_signal_connect_data(sw, "notify::active", G_CALLBACK((+[](GObject* obj, GParamSpec*, gpointer d) {
					auto* x = static_cast<OwnCb*>(d); bool act = gtk_switch_get_active(GTK_SWITCH(obj));
					*x->flag = act; if (x->fn) x->fn(x->app, act); persist_desktop_prefs_and_refresh(x->app);
				})), ocb, [](gpointer d, GClosure*){ delete static_cast<OwnCb*>(d); }, static_cast<GConnectFlags>(0));
				gtk_list_box_insert(GTK_LIST_BOX(c->list), row, -1);
			}
		}
		const std::pair<const char*, int> xdg_cats[3] = {{"GNOME Services", 2}, {"KDE Services", 3}, {"User Startup", 4}};
		for (const auto& xc : xdg_cats) {
			if (cat_idx != 0 && cat_idx != xc.second) continue;
			bool hdr_added = false;
			for (size_t i = 0; i < c->xdg_items.size(); ++i) {
				const auto& it = c->xdg_items[i];
				if (it.category != xc.first || !match_q(it.name, it.comment, it.exec)) continue;
				if (!hdr_added) {
					add_sec_hdr(xc.first, (xc.second == 4) ? "~/.config/autostart & General XDG" : "/etc/xdg/autostart & ~/.config/autostart");
					hdr_added = true;
				}
				GtkWidget *row = gtk_list_box_row_new(), *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
				gtk_container_set_border_width(GTK_CONTAINER(hb), 6);
				GtkWidget* sw = gtk_switch_new(); gtk_widget_set_valign(sw, GTK_ALIGN_CENTER); gtk_switch_set_active(GTK_SWITCH(sw), it.enabled);
				GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *nl = gtk_label_new(nullptr);
				gchar* esc_n = g_markup_escape_text(it.name.c_str(), -1);
				gchar* mk = g_strdup_printf("<b>%s</b>  <span alpha='60%%' size='small'>[%s]</span>", esc_n, it.id.c_str());
				gtk_label_set_markup(GTK_LABEL(nl), mk); g_free(esc_n); g_free(mk); gtk_widget_set_halign(nl, GTK_ALIGN_START);
				std::string sub_txt = it.comment.empty() ? it.exec : (it.comment + "  •  " + it.exec);
				GtkWidget* dl = gtk_label_new(sub_txt.c_str()); gtk_widget_set_halign(dl, GTK_ALIGN_START); gtk_widget_set_opacity(dl, 0.75); gtk_label_set_ellipsize(GTK_LABEL(dl), PANGO_ELLIPSIZE_END);
				gtk_box_pack_start(GTK_BOX(vb), nl, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(vb), dl, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name(it.icon.c_str(), GTK_ICON_SIZE_LARGE_TOOLBAR), FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0);
				if (it.is_user_only) {
					GtkWidget* del_b = gtk_button_new_from_icon_name("user-trash-symbolic", GTK_ICON_SIZE_MENU);
					gtk_button_set_relief(GTK_BUTTON(del_b), GTK_RELIEF_NONE);
					struct DelCtx { StartupTabCtx* c; fs::path ufile; };
					auto* dc = new DelCtx{c, it.user_file};
					g_signal_connect_data(del_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
						auto* x = static_cast<DelCtx*>(d); std::error_code ec; fs::remove(x->ufile, ec);
						gtk_button_clicked(GTK_BUTTON(g_object_get_data(G_OBJECT(x->c->list), "ref_proxy")));
					})), dc, [](gpointer d, GClosure*){ delete static_cast<DelCtx*>(d); }, static_cast<GConnectFlags>(0));
					gtk_box_pack_end(GTK_BOX(hb), del_b, FALSE, FALSE, 0);
				}
				gtk_box_pack_end(GTK_BOX(hb), sw, FALSE, FALSE, 0);
				gtk_container_add(GTK_CONTAINER(row), hb);
				struct XdgToggleCtx { StartupTabCtx* c; size_t idx; };
				auto* xtc = new XdgToggleCtx{c, i};
				g_signal_connect_data(sw, "notify::active", G_CALLBACK((+[](GObject* obj, GParamSpec*, gpointer d) {
					auto* x = static_cast<XdgToggleCtx*>(d);
					if (x->idx < x->c->xdg_items.size()) {
						bool act = gtk_switch_get_active(GTK_SWITCH(obj));
						x->c->xdg_items[x->idx].enabled = act; set_xdg_autostart_enabled(x->c->xdg_items[x->idx], act);
					}
				})), xtc, [](gpointer d, GClosure*){ delete static_cast<XdgToggleCtx*>(d); }, static_cast<GConnectFlags>(0));
				gtk_list_box_insert(GTK_LIST_BOX(c->list), row, -1);
			}
		}
		gtk_widget_show_all(c->list);
	};
	g_object_set_data(G_OBJECT(st_list), "ref_proxy", st_ref_btn);
	rebuild_startup_list(st_ctx);
	g_signal_connect_swapped(st_cat_cb, "changed", G_CALLBACK(rebuild_startup_list), st_ctx);
	g_signal_connect_swapped(st_search, "search-changed", G_CALLBACK(rebuild_startup_list), st_ctx);
	auto* st_ref_fn = new std::function<void()>([st_ctx, rebuild_startup_list]() {
		st_ctx->xdg_items = scan_xdg_autostart_entries();
		rebuild_startup_list(st_ctx);
	});
	g_object_set_data_full(G_OBJECT(st_vbox), "st_ref_fn", st_ref_fn, [](gpointer d){ delete static_cast<std::function<void()>*>(d); });
	g_signal_connect(st_ref_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { (*static_cast<std::function<void()>*>(d))(); })), st_ref_fn);
	g_signal_connect(st_add_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		auto* ref_fn = static_cast<std::function<void()>*>(d);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		GtkWidget* dlg = gtk_dialog_new_with_buttons("Add Startup Application (~/.config/autostart)",
			GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Add", GTK_RESPONSE_ACCEPT, nullptr);
		GtkWidget* gr = gtk_grid_new();
		gtk_grid_set_row_spacing(GTK_GRID(gr), 8); gtk_grid_set_column_spacing(GTK_GRID(gr), 10); gtk_container_set_border_width(GTK_CONTAINER(gr), 12);
		GtkWidget* en = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(en), "Name (e.g. Flameshot)");
		GtkWidget* ec = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(ec), "Command (e.g. flameshot)");
		GtkWidget* ed = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(ed), "Description (optional)");
		gtk_widget_set_size_request(ec, 280, -1);
		gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Name:"), 0, 0, 1, 1); gtk_grid_attach(GTK_GRID(gr), en, 1, 0, 1, 1);
		gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Command:"), 0, 1, 1, 1); gtk_grid_attach(GTK_GRID(gr), ec, 1, 1, 1, 1);
		gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Comment:"), 0, 2, 1, 1); gtk_grid_attach(GTK_GRID(gr), ed, 1, 2, 1, 1);
		gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), gr);
		gtk_widget_show_all(dlg);
		if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT &&
		    add_user_autostart_entry(gtk_entry_get_text(GTK_ENTRY(en)), gtk_entry_get_text(GTK_ENTRY(ec)), gtk_entry_get_text(GTK_ENTRY(ed)))) {
			(*ref_fn)();
		}
		gtk_widget_destroy(dlg);
	})), st_ref_fn);
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), st_vbox, gtk_label_new("Session Startup"));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_about_pc_tab(), gtk_label_new("About PC"));





	// Bottom Close button
	GtkWidget* btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	if (app->window && g_object_get_data(G_OBJECT(app->window), "tpp_safe_mode")) {
		GtkWidget* safe_lbl = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(safe_lbl), "<span foreground='#f59e0b' weight='bold'>⚠ Safe Mode Active</span>");
		gtk_widget_set_tooltip_text(safe_lbl, "Running with clean default settings (user configs, services, and plugins are skipped)");
		gtk_box_pack_start(GTK_BOX(btn_box), safe_lbl, FALSE, FALSE, 4);
	}
	GtkWidget* close_btn = gtk_button_new_with_label(tr("Close"));
	g_signal_connect_swapped(close_btn, "clicked", G_CALLBACK(gtk_widget_destroy), win);
	g_signal_connect(win, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
		return FALSE;
	})), nullptr);
	gtk_box_pack_end(GTK_BOX(btn_box), close_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), btn_box, FALSE, FALSE, 0);

	struct WinCleanupCtx {
		std::shared_ptr<BgLoaderCtx> bg;
		std::shared_ptr<DispCtx> disp;
	};
	auto* wclean = new WinCleanupCtx{bg_ctx, dctx};
	g_signal_connect_data(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		auto* wc = static_cast<WinCleanupCtx*>(d);
		if (wc->disp) wc->disp->alive = false;
		active_win = nullptr;
		wc->bg->alive.store(false);
		wc->bg->cv.notify_all();
		if (wc->bg->idle_id != 0) { g_source_remove(wc->bg->idle_id); wc->bg->idle_id = 0; }
		if (wc->bg->scroll_timer_id != 0) { g_source_remove(wc->bg->scroll_timer_id); wc->bg->scroll_timer_id = 0; }
		if (wc->bg->placeholder) { g_object_unref(wc->bg->placeholder); wc->bg->placeholder = nullptr; }
		if (wc->bg->store) { g_object_unref(wc->bg->store); wc->bg->store = nullptr; }
		wc->bg->iv = nullptr;
		malloc_trim(0);
	})), wclean, [](gpointer d, GClosure*) { delete static_cast<WinCleanupCtx*>(d); }, static_cast<GConnectFlags>(0));

	gtk_widget_show_all(win);
	sync_wm_btns(wbs);
	gtk_window_present(GTK_WINDOW(win));
}

inline void sync_desktop_props_ui(AppState* app) {
	if (!app || !app->window) return;
	GtkWidget* pw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app->window), "tpp_props_win"));
	if (!pw || !GTK_IS_WINDOW(pw)) return;
	if (auto* fn = static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(pw), "sync_gen_fn"))) (*fn)();
}

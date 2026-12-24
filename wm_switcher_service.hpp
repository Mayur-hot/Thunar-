#pragma once
#include <glib.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <functional>
#include <cstdlib>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

namespace wm_switcher_service {

inline std::string& selected_wm_ref() { static std::string wm = "auto"; return wm; }
inline std::function<void()>& on_wm_switched_ref() { static std::function<void()> cb; return cb; }

inline void backup_if_needed(const fs::path& orig) {
	std::error_code ec;
	fs::path bak = orig.string() + ".thunarcpp";
	if (fs::is_regular_file(orig, ec) && !fs::is_regular_file(bak, ec)) {
		fs::copy_file(orig, bak, fs::copy_options::overwrite_existing, ec);
	}
}

inline void restore_backup(const fs::path& orig) {
	std::error_code ec;
	fs::path bak = orig.string() + ".thunarcpp";
	if (fs::is_regular_file(bak, ec)) {
		fs::rename(bak, orig, ec);
	}
}

inline std::string detect_running_wm() {
	auto procs = scan_running_proc_comms();
	if (procs.count("icewm")) return "icewm";
	if (procs.count("fluxbox")) return "fluxbox";
	if (procs.count("openbox")) return "openbox";
	return "";
}

inline void prepare_icewm_config() {
	const char* hm = std::getenv("HOME");
	if (!hm) return;
	fs::path dir = fs::path(hm) / ".icewm";
	std::error_code ec;
	fs::create_directories(dir, ec);
	fs::path pref = dir / "preferences";
	if (!fs::is_regular_file(pref, ec)) {
		for (const char* sp : {"/etc/X11/icewm/preferences", "/etc/icewm/preferences", "/usr/share/icewm/preferences", "/usr/local/share/icewm/preferences", "/etc/xdg/icewm/preferences"}) {
			if (fs::is_regular_file(sp, ec)) { fs::copy_file(sp, pref, ec); break; }
		}
	}
	backup_if_needed(pref);
	std::vector<std::string> lines;
	if (std::ifstream in{pref}) {
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.rfind("ShowTaskBar=", 0) == 0 || ln.rfind("TaskBarShowWindows=", 0) == 0 ||
			    ln.rfind("EdgeSwitch=", 0) == 0 || ln.rfind("DesktopBackgroundImage=", 0) == 0 ||
			    ln.rfind("DesktopBackgroundColor=", 0) == 0 || ln.rfind("Win95Keys=", 0) == 0 ||
			    ln.rfind("KeySysWinMenu", 0) == 0 || ln.rfind("UseThemeCursors=", 0) == 0) continue;
			lines.push_back(ln);
		}
	}
	lines.push_back("ShowTaskBar=0");
	lines.push_back("TaskBarShowWindows=0");
	lines.push_back("EdgeSwitch=0");
	lines.push_back("Win95Keys=0");
	lines.push_back("KeySysWinMenu=\"\"");
	lines.push_back("DesktopBackgroundImage=\"\"");
	lines.push_back("DesktopBackgroundColor=\"rgb:00/00/00\"");
	lines.push_back("UseThemeCursors=0");
	std::ostringstream out;
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(pref, out.str());

	fs::path keys = dir / "keys";
	if (!fs::is_regular_file(keys, ec)) {
		for (const char* sk : {"/etc/X11/icewm/keys", "/etc/icewm/keys", "/usr/share/icewm/keys", "/usr/local/share/icewm/keys", "/etc/xdg/icewm/keys"}) {
			if (fs::is_regular_file(sk, ec)) { fs::copy_file(sk, keys, ec); break; }
		}
	}
	if (fs::is_regular_file(keys, ec)) {
		backup_if_needed(keys);
		std::ifstream kin(keys);
		std::ostringstream kout;
		std::string ln;
		while (std::getline(kin, ln)) {
			std::string low = to_lower(ln);
			if (low.find("super+e") != std::string::npos || low.find("super+r") != std::string::npos ||
			    low.find("super+d") != std::string::npos || low.find("ctrl+alt+d") != std::string::npos || low.find("print") != std::string::npos) {
				kout << "# " << ln << "\n";
			} else {
				kout << ln << "\n";
			}
		}
		atomic_write_file(keys, kout.str());
	}
}

inline void prepare_fluxbox_config() {
	const char* hm = std::getenv("HOME");
	if (!hm) return;
	fs::path dir = fs::path(hm) / ".fluxbox";
	std::error_code ec;
	fs::create_directories(dir, ec);
	fs::path init = dir / "init";
	if (!fs::is_regular_file(init, ec)) {
		for (const char* si : {"/usr/share/fluxbox/init", "/usr/local/share/fluxbox/init", "/etc/X11/fluxbox/init", "/etc/xdg/fluxbox/init"}) {
			if (fs::is_regular_file(si, ec)) { fs::copy_file(si, init, ec); break; }
		}
	}
	backup_if_needed(init);
	std::vector<std::string> lines;
	if (std::ifstream in{init}) {
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.rfind("session.screen0.toolbar.visible:", 0) == 0 ||
			    ln.rfind("session.screen0.edgeSnapThreshold:", 0) == 0 ||
			    ln.rfind("session.screen0.workspacewarping:", 0) == 0 ||
			    ln.rfind("session.screen0.rootCommand:", 0) == 0) continue;
			lines.push_back(ln);
		}
	}
	lines.push_back("session.screen0.toolbar.visible:\tfalse");
	lines.push_back("session.screen0.edgeSnapThreshold:\t0");
	lines.push_back("session.screen0.workspacewarping:\tfalse");
	lines.push_back("session.screen0.rootCommand:\txsetroot -solid '#000000'");
	bool has_keyfile = false;
	for (const auto& l : lines) if (l.rfind("session.keyFile:", 0) == 0) { has_keyfile = true; break; }
	if (!has_keyfile) lines.push_back("session.keyFile:\t" + (dir / "keys").string());
	std::ostringstream out;
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(init, out.str());

	fs::path keys = dir / "keys";
	if (!fs::is_regular_file(keys, ec)) {
		for (const char* sys_k : {"/usr/share/fluxbox/keys", "/usr/local/share/fluxbox/keys", "/etc/X11/fluxbox/keys", "/etc/xdg/fluxbox/keys"}) {
			if (fs::is_regular_file(sys_k, ec)) { fs::copy_file(sys_k, keys, ec); break; }
		}
	}
	if (fs::is_regular_file(keys, ec)) {
		backup_if_needed(keys);
		std::ifstream kin(keys);
		std::ostringstream kout;
		std::string ln;
		while (std::getline(kin, ln)) {
			std::string low = to_lower(ln);
			if (low.find("mod4 e") != std::string::npos || low.find("mod4 r") != std::string::npos ||
			    low.find("mod4 d") != std::string::npos || low.find("control mod1 d") != std::string::npos || low.find("print") != std::string::npos) {
				kout << "! " << ln << "\n";
			} else {
				kout << ln << "\n";
			}
		}
		atomic_write_file(keys, kout.str());
	}
}

inline std::string active_wm_name() {
	std::string sel = selected_wm_ref();
	if (sel == "openbox" || sel == "icewm" || sel == "fluxbox") return sel;
	std::string det = detect_running_wm();
	return det.empty() ? "openbox" : det;
}

inline bool restore_default_wm_config(const std::string& wm_in) {
	std::string wm = wm_in.empty() ? active_wm_name() : wm_in;
	const char* hm = std::getenv("HOME");
	if (!hm) return false;
	fs::path h(hm);
	std::error_code ec;
	if (wm == "icewm") {
		fs::path dir = h / ".icewm";
		for (const char* fn : {"preferences", "keys", "theme"}) {
			fs::remove(dir / (std::string(fn) + ".thunarcpp"), ec);
			fs::remove(dir / fn, ec);
		}
		for (const char* sp : {"/etc/X11/icewm/preferences", "/etc/icewm/preferences", "/usr/share/icewm/preferences", "/usr/local/share/icewm/preferences", "/etc/xdg/icewm/preferences"}) {
			if (fs::is_regular_file(sp, ec)) { fs::copy_file(sp, dir / "preferences", fs::copy_options::overwrite_existing, ec); break; }
		}
		for (const char* sk : {"/etc/X11/icewm/keys", "/etc/icewm/keys", "/usr/share/icewm/keys", "/usr/local/share/icewm/keys", "/etc/xdg/icewm/keys"}) {
			if (fs::is_regular_file(sk, ec)) { fs::copy_file(sk, dir / "keys", fs::copy_options::overwrite_existing, ec); break; }
		}
		if (selected_wm_ref() == "icewm" || detect_running_wm() == "icewm") prepare_icewm_config();
		if (detect_running_wm() == "icewm") g_spawn_command_line_async("icewm --restart", nullptr);
		return true;
	}
	if (wm == "fluxbox") {
		fs::path dir = h / ".fluxbox";
		for (const char* fn : {"init", "keys"}) {
			fs::remove(dir / (std::string(fn) + ".thunarcpp"), ec);
			fs::remove(dir / fn, ec);
		}
		for (const char* si : {"/usr/share/fluxbox/init", "/usr/local/share/fluxbox/init", "/etc/X11/fluxbox/init", "/etc/xdg/fluxbox/init"}) {
			if (fs::is_regular_file(si, ec)) { fs::copy_file(si, dir / "init", fs::copy_options::overwrite_existing, ec); break; }
		}
		for (const char* sk : {"/usr/share/fluxbox/keys", "/usr/local/share/fluxbox/keys", "/etc/X11/fluxbox/keys", "/etc/xdg/fluxbox/keys"}) {
			if (fs::is_regular_file(sk, ec)) { fs::copy_file(sk, dir / "keys", fs::copy_options::overwrite_existing, ec); break; }
		}
		if (selected_wm_ref() == "fluxbox" || detect_running_wm() == "fluxbox") prepare_fluxbox_config();
		if (detect_running_wm() == "fluxbox") g_spawn_command_line_async("pkill -HUP -x fluxbox", nullptr);
		return true;
	}
	return false;
}

inline void restore_all_wm_backups() {
	const char* hm = std::getenv("HOME");
	if (!hm) return;
	fs::path h(hm);
	restore_backup(h / ".icewm/preferences");
	restore_backup(h / ".icewm/keys");
	restore_backup(h / ".config/openbox/rc.xml");
	restore_backup(h / ".fluxbox/init");
	restore_backup(h / ".fluxbox/keys");
	if (detect_running_wm() == "icewm") {
		g_spawn_command_line_async("icewm --restart", nullptr);
	} else if (detect_running_wm() == "fluxbox") {
		g_spawn_command_line_async("pkill -HUP -x fluxbox", nullptr);
	}
}

inline void update_session_wm_icon(const std::string& target) {
	const char* hm = std::getenv("HOME");
	if (!hm) return;
	std::error_code ec;
	fs::path h(hm);
	std::vector<fs::path> dst_dirs = {
		h / ".local/share/icons/hicolor/48x48/apps",
		h / ".local/share/icons/hicolor/scalable/apps",
		h / ".icons/hicolor/48x48/apps",
		h / ".icons"
	};
	for (const auto& d : dst_dirs) {
		fs::create_directories(d, ec);
		for (const char* ext : {".png", ".svg", ".xpm"}) fs::remove(d / (std::string("thunarcpp-xsession") + ext), ec);
	}
	std::vector<std::string> names = (target == "openbox") ? std::vector<std::string>{"openbox"}
	                               : (target == "icewm")   ? std::vector<std::string>{"icewm"}
	                               : (target == "fluxbox") ? std::vector<std::string>{"fluxbox"}
	                               : std::vector<std::string>{"system-file-manager", "thunar"};
	std::vector<fs::path> search_dirs = {
		"/usr/share/icons/hicolor/48x48/apps", "/usr/share/icons/hicolor/scalable/apps",
		"/usr/share/icons/Adwaita/48x48/apps", "/usr/share/icons/Papirus/48x48/apps",
		"/usr/share/pixmaps", "/usr/local/share/pixmaps"
	};
	fs::path found;
	for (const auto& nm : names) {
		for (const auto& sd : search_dirs) {
			for (const char* ext : {".png", ".svg", ".xpm"}) {
				if (fs::is_regular_file(sd / (nm + ext), ec)) { found = sd / (nm + ext); break; }
			}
			if (!found.empty()) break;
		}
		if (!found.empty()) break;
	}
	if (!found.empty()) {
		std::string ext = found.extension().string();
		for (const auto& d : dst_dirs) fs::copy_file(found, d / ("thunarcpp-xsession" + ext), fs::copy_options::overwrite_existing, ec);
	}
	if (has_program_in_path("gtk-update-icon-cache")) {
		std::string cdir = shell_quote_arg((h / ".local/share/icons/hicolor").string());
		g_spawn_command_line_async(("gtk-update-icon-cache -f -t " + cdir).c_str(), nullptr);
	}
}

inline void switch_to_wm(const std::string& target, bool force_launch = true) {
	selected_wm_ref() = target;
	update_session_wm_icon(target);
	std::error_code r_ec0;
	const char* rdir0 = std::getenv("XDG_RUNTIME_DIR");
	std::string rbase0 = (rdir0 && *rdir0 && fs::is_directory(rdir0, r_ec0)) ? rdir0 : g_get_user_cache_dir();
	std::string st_file0 = rbase0 + "/thunarcpp-active-wm-" + std::to_string(getuid());
	if (target == "auto" || target.empty()) {
		std::error_code ec;
		fs::remove(st_file0, ec);
		restore_all_wm_backups();
		if (std::getenv("TPP_XSESSION") && detect_running_wm() != "openbox" && has_program_in_path("openbox")) {
			switch_to_wm("openbox", true);
			selected_wm_ref() = "auto";
			fs::remove(st_file0, ec);
		}
		return;
	}

	if (target != "icewm") {
		if (const char* hm = std::getenv("HOME")) {
			restore_backup(fs::path(hm) / ".icewm/preferences");
			restore_backup(fs::path(hm) / ".icewm/keys");
		}
	}
	if (target != "fluxbox") {
		if (const char* hm = std::getenv("HOME")) {
			restore_backup(fs::path(hm) / ".fluxbox/init");
			restore_backup(fs::path(hm) / ".fluxbox/keys");
		}
	}

	std::string cur_thm; gint cur_sz = 24; double cur_dpi = 0.0;
	if (GtkSettings* gs = gtk_settings_get_default()) {
		gchar* gt = nullptr; gint xft_d = 0;
		g_object_get(gs, "gtk-cursor-theme-name", &gt, "gtk-cursor-theme-size", &cur_sz, "gtk-xft-dpi", &xft_d, nullptr);
		if (gt && *gt) cur_thm = gt;
		if (xft_d > 0) cur_dpi = static_cast<double>(xft_d) / 1024.0;
		g_free(gt);
	}
	if (std::ifstream din{ThunarConfig::get_ini_path().parent_path() / "desktop.ini"}) {
		std::string ln;
		while (std::getline(din, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if ((cur_thm.empty() || cur_thm == "Default") && ln.rfind("cursor_theme=", 0) == 0) cur_thm = ln.substr(13);
			else if (ln.rfind("display_dpi=", 0) == 0) {
				double dv = std::atof(ln.substr(12).c_str());
				if (dv >= 48.0 && dv <= 480.0) cur_dpi = dv;
			}
		}
	}
	char dpi_xrdb[64] = "";
	if (cur_dpi >= 48.0 && cur_dpi <= 480.0)
		std::snprintf(dpi_xrdb, sizeof(dpi_xrdb), "Xft.dpi: %.2f\\n", cur_dpi);
	if (cur_thm.empty() || cur_thm == "Default") {
		std::error_code cec;
		for (const char* cand : {"Adwaita", "DMZ-White", "breeze_cursors", "Bibata-Modern-Classic", "Oxygen_White"}) {
			if (fs::is_directory(fs::path("/usr/share/icons") / cand / "cursors", cec)) { cur_thm = cand; break; }
		}
	}
	gchar* qc = g_shell_quote(cur_thm.c_str());
	std::string qth = qc ? qc : "''";
	g_free(qc);
	std::string sz_s = std::to_string(cur_sz > 0 ? cur_sz : 24);
	const char* disp_e = std::getenv("DISPLAY");
	const char* xauth_e = std::getenv("XAUTHORITY");
	const char* dbus_e = std::getenv("DBUS_SESSION_BUS_ADDRESS");
	gchar* qdisp = g_shell_quote(disp_e ? disp_e : ":0");
	gchar* qxauth = g_shell_quote(xauth_e ? xauth_e : "");
	gchar* qdbus = g_shell_quote(dbus_e ? dbus_e : "");
	std::string disp_exports = std::string("export DISPLAY=") + qdisp +
		(xauth_e && *xauth_e ? (std::string(" XAUTHORITY=") + qxauth) : "") +
		(dbus_e && *dbus_e ? (std::string(" DBUS_SESSION_BUS_ADDRESS=") + qdbus) : "") + "; ";
	g_free(qdisp); g_free(qxauth); g_free(qdbus);
	std::string cur_env = disp_exports +
		"export XCURSOR_SIZE=" + sz_s + "; "
		"if [ -n " + qth + " ]; then "
		"export XCURSOR_THEME=" + qth + "; "
		"mkdir -p \"$HOME/.icons/default\" && printf '[Icon Theme]\nInherits=%s\n' " + qth + " > \"$HOME/.icons/default/index.theme\"; "
		"(command -v xrdb >/dev/null 2>&1 && printf 'Xcursor.theme: %s\nXcursor.size: " + sz_s + "\n' " + qth + " | xrdb -merge >/dev/null 2>&1 || true); "
		+ (dpi_xrdb[0] ? (std::string("(command -v xrdb >/dev/null 2>&1 && printf '") + dpi_xrdb + "' | xrdb -merge >/dev/null 2>&1 || true); ") : std::string()) +
		"else unset XCURSOR_THEME; rm -f \"$HOME/.icons/default/index.theme\" 2>/dev/null || true; fi; "
		"if command -v dbus-update-activation-environment >/dev/null 2>&1; then "
		"dbus-update-activation-environment XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1 || true; "
		"[ -d /run/systemd/system ] && dbus-update-activation-environment --systemd XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1 || true; fi; "
		"command -v xsetroot >/dev/null 2>&1 && xsetroot -cursor_name left_ptr >/dev/null 2>&1 || true; ";

	std::error_code r_ec;
	const char* rdir = std::getenv("XDG_RUNTIME_DIR");
	std::string rbase = (rdir && *rdir && fs::is_directory(rdir, r_ec)) ? rdir : g_get_user_cache_dir();
	std::string st_file = rbase + "/thunarcpp-active-wm-" + std::to_string(getuid());
	std::string lock_path = st_file + ".switching";
	atomic_write_file(lock_path, std::to_string(getpid()));
	atomic_write_file(st_file, target);
	std::string lock_f = shell_quote_arg(lock_path);
	std::string stop_others =
		"if [ -f " + lock_f + " ]; then "
		"lpid=$(cat " + lock_f + " 2>/dev/null); "
		"[ -n \"$lpid\" ] && kill -0 \"$lpid\" 2>/dev/null && exit 0; "
		"rm -f " + lock_f + "; fi; "
		"printf '%s' \"$$\" > " + lock_f + "; trap 'rm -f " + lock_f + "' EXIT; "
		"UID_N=$(id -u); "
		"for w in openbox-session icewm-session startfluxbox; do pkill -u \"$UID_N\" -TERM -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 || true; done; "
		"command -v openbox >/dev/null 2>&1 && pgrep -u \"$UID_N\" -x openbox >/dev/null 2>&1 && openbox --exit >/dev/null 2>&1 || true; "
		"command -v fluxbox-remote >/dev/null 2>&1 && pgrep -u \"$UID_N\" -x fluxbox >/dev/null 2>&1 && fluxbox-remote exit >/dev/null 2>&1 || true; "
		"for w in openbox icewm icewmtray icewmbg fluxbox; do pkill -u \"$UID_N\" -TERM -x \"$w\" >/dev/null 2>&1 || true; done; "
		"i=0; while [ $i -lt 24 ]; do "
		"alive=0; for w in openbox-session icewm-session startfluxbox; do pgrep -u \"$UID_N\" -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 && alive=1; done; "
		"for w in openbox icewm icewmtray icewmbg fluxbox; do pgrep -u \"$UID_N\" -x \"$w\" >/dev/null 2>&1 && alive=1; done; "
		"[ \"$alive\" -eq 0 ] && break; sleep 0.05; i=$((i+1)); done; "
		"for w in openbox-session icewm-session startfluxbox; do pkill -u \"$UID_N\" -KILL -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 || true; done; "
		"for w in openbox icewm icewmtray icewmbg fluxbox; do pkill -u \"$UID_N\" -KILL -x \"$w\" >/dev/null 2>&1 || true; done; ";
	std::string cmd;
	if (target == "icewm" && has_program_in_path("icewm")) {
		prepare_icewm_config();
		const char* ic_bin = "icewm";
		if (!force_launch && detect_running_wm() == "icewm") cmd = cur_env + "icewm --restart >/dev/null 2>&1 || pkill -HUP -x icewm";
		else cmd = cur_env + stop_others + "nohup " + ic_bin + " >/dev/null 2>&1 & j=0; while [ $j -lt 30 ] && ! pgrep -x icewm >/dev/null 2>&1; do sleep 0.05; j=$((j+1)); done; ";
	} else if (target == "fluxbox" && has_program_in_path("fluxbox")) {
		prepare_fluxbox_config();
		const char* fb_bin = "fluxbox";
		if (!force_launch && detect_running_wm() == "fluxbox") cmd = cur_env + "pkill -HUP -x fluxbox >/dev/null 2>&1 || true";
		else cmd = cur_env + stop_others + "nohup " + fb_bin + " >/dev/null 2>&1 & j=0; while [ $j -lt 30 ] && ! pgrep -x fluxbox >/dev/null 2>&1; do sleep 0.05; j=$((j+1)); done; ";
	} else if (target == "openbox" && has_program_in_path("openbox")) {
		if (const char* hm = std::getenv("HOME")) {
			std::error_code ec;
			fs::path ob_rc = fs::path(hm) / ".config/openbox/rc.xml";
			if (!fs::is_regular_file(ob_rc, ec)) {
				fs::create_directories(ob_rc.parent_path(), ec);
				for (const char* src : {"/etc/xdg/openbox/rc.xml", "/usr/etc/xdg/openbox/rc.xml", "/usr/share/openbox/rc.xml", "/usr/local/etc/xdg/openbox/rc.xml"}) {
					if (fs::is_regular_file(src, ec)) { fs::copy_file(src, ob_rc, ec); break; }
				}
			}
		}
		if (!force_launch && detect_running_wm() == "openbox") return;
		const char* ob_bin = (!std::getenv("TPP_XSESSION") && has_program_in_path("openbox-session")) ? "openbox-session" : "openbox";
		cmd = cur_env + stop_others + "nohup " + ob_bin + " >/dev/null 2>&1 & j=0; while [ $j -lt 30 ] && ! pgrep -x openbox >/dev/null 2>&1; do sleep 0.05; j=$((j+1)); done; ";
	} else {
		return;
	}

	gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
	g_timeout_add(450, +[](gpointer) -> gboolean {
		if (on_wm_switched_ref()) on_wm_switched_ref()();
		return G_SOURCE_REMOVE;
	}, nullptr);
}

} // namespace wm_switcher_service

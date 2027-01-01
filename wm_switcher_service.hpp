#pragma once
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <functional>
#include "xfce_integration.hpp"


namespace wm_switcher_service {

inline std::string& selected_wm_ref() { static std::string wm = "auto"; return wm; }
inline std::function<void()>& on_wm_switched_ref() { static std::function<void()> cb; return cb; }

inline fs::path wm_cfg_root() { return ThunarConfig::get_ini_path().parent_path() / "wm"; }
inline fs::path openbox_isolated_rc() { return wm_cfg_root() / "openbox/rc.xml"; }
inline fs::path icewm_isolated_dir() { return wm_cfg_root() / "icewm"; }
inline fs::path fluxbox_isolated_dir() { return wm_cfg_root() / "fluxbox"; }

inline std::string detect_running_wm() {
	auto procs = scan_running_proc_comms();
	if (procs.count("icewm")) return "icewm";
	if (procs.count("fluxbox")) return "fluxbox";
	if (procs.count("openbox")) return "openbox";
	return "";
}

inline fs::path prepare_openbox_config() {
	fs::path rc = openbox_isolated_rc();
	std::error_code ec;
	if (!fs::is_regular_file(rc, ec)) {
		fs::create_directories(rc.parent_path(), ec);
		fs::path user_rc = fs::path(g_get_user_config_dir()) / "openbox/rc.xml";
		for (const fs::path& src : {user_rc, fs::path("/etc/xdg/xdg-ubuntu/openbox/rc.xml"), fs::path("/etc/xdg/xdg-xubuntu/openbox/rc.xml"), fs::path("/etc/xdg/openbox/rc.xml"), fs::path("/usr/etc/xdg/openbox/rc.xml"), fs::path("/usr/share/openbox/rc.xml"), fs::path("/usr/local/share/openbox/rc.xml"), fs::path("/usr/local/etc/xdg/openbox/rc.xml"), fs::path("/etc/openbox/rc.xml"), fs::path("/usr/share/doc/openbox/rc.xml"), fs::path("/run/current-system/sw/etc/xdg/openbox/rc.xml")}) {
			if (fs::is_regular_file(src, ec)) { fs::copy_file(src, rc, ec); break; }
		}
	}
	return rc;
}

inline fs::path prepare_icewm_config() {
	const char* hm = std::getenv("HOME");
	fs::path dir = icewm_isolated_dir();
	std::error_code ec;
	fs::create_directories(dir, ec);
	fs::path pref = dir / "preferences";
	if (!fs::is_regular_file(pref, ec)) {
		fs::path up = hm ? (fs::path(hm) / ".icewm/preferences") : fs::path();
		for (const fs::path& sp : {up, fs::path("/etc/X11/icewm/preferences"), fs::path("/etc/icewm/preferences"), fs::path("/usr/share/icewm/preferences"), fs::path("/usr/local/share/icewm/preferences"), fs::path("/etc/xdg/icewm/preferences")}) {
			if (!sp.empty() && fs::is_regular_file(sp, ec)) { fs::copy_file(sp, pref, ec); break; }
		}
	}
	std::vector<std::string> lines;
	if (std::ifstream in{pref}) {
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.rfind("ShowTaskBar=", 0) == 0 || ln.rfind("TaskBarShowWindows=", 0) == 0 ||
			    ln.rfind("EdgeSwitch=", 0) == 0 || ln.rfind("DesktopBackgroundImage=", 0) == 0 ||
			    ln.rfind("DesktopBackgroundColor=", 0) == 0 || ln.rfind("Win95Keys=", 0) == 0 ||
			    ln.rfind("KeySysWinMenu", 0) == 0 || ln.rfind("KeySysMenu", 0) == 0 || ln.rfind("UseThemeCursors=", 0) == 0 || ln.rfind("Theme=", 0) == 0) continue;
			lines.push_back(ln);
		}
	}
	for (const char* kv : {"ShowTaskBar=0", "TaskBarShowWindows=0", "EdgeSwitch=0", "Win95Keys=0", "KeySysWinMenu=\"\"", "KeySysMenu=\"\"", "DesktopBackgroundImage=\"\"", "DesktopBackgroundColor=\"rgb:00/00/00\"", "UseThemeCursors=0"})
		lines.push_back(kv);
	std::ostringstream out;
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(pref, out.str());
	atomic_write_file(dir / "prefoverride", "ShowTaskBar=0\nTaskBarShowWindows=0\nEdgeSwitch=0\nWin95Keys=0\nKeySysWinMenu=\"\"\nKeySysMenu=\"\"\nUseThemeCursors=0\n");

	fs::path keys = dir / "keys";
	if (!fs::is_regular_file(keys, ec)) {
		fs::path uk = hm ? (fs::path(hm) / ".icewm/keys") : fs::path();
		for (const fs::path& sk : {uk, fs::path("/etc/X11/icewm/keys"), fs::path("/usr/share/icewm/keys"), fs::path("/usr/local/share/icewm/keys"), fs::path("/etc/xdg/icewm/keys")}) {
			if (!sk.empty() && fs::is_regular_file(sk, ec)) { fs::copy_file(sk, keys, ec); break; }
		}
	}
	if (fs::is_regular_file(keys, ec)) {
		std::ifstream kin(keys);
		std::ostringstream kout;
		std::string ln;
		while (std::getline(kin, ln)) {
			std::string low = to_lower(ln);
			if (low.find("super+e") != std::string::npos || low.find("super+r") != std::string::npos ||
			    low.find("super+d") != std::string::npos || low.find("ctrl+alt+d") != std::string::npos || low.find("print") != std::string::npos) kout << "# " << ln << "\n";
			else kout << ln << "\n";
		}
		atomic_write_file(keys, kout.str());
	}
	return dir;
}

inline fs::path prepare_fluxbox_config() {
	const char* hm = std::getenv("HOME");
	fs::path dir = fluxbox_isolated_dir();
	std::error_code ec;
	fs::create_directories(dir, ec);
	fs::path init = dir / "init";
	if (!fs::is_regular_file(init, ec)) {
		fs::path ui = hm ? (fs::path(hm) / ".fluxbox/init") : fs::path();
		for (const fs::path& si : {ui, fs::path("/usr/share/fluxbox/init"), fs::path("/usr/local/share/fluxbox/init"), fs::path("/etc/X11/fluxbox/init"), fs::path("/etc/xdg/fluxbox/init")}) {
			if (!si.empty() && fs::is_regular_file(si, ec)) { fs::copy_file(si, init, ec); break; }
		}
	}
	std::vector<std::string> lines;
	if (std::ifstream in{init}) {
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.rfind("session.screen0.toolbar.visible:", 0) == 0 || ln.rfind("session.screen0.edgeSnapThreshold:", 0) == 0 ||
			    ln.rfind("session.screen0.workspacewarping:", 0) == 0 || ln.rfind("session.screen0.rootCommand:", 0) == 0 ||
			    ln.rfind("session.keyFile:", 0) == 0) continue;
			lines.push_back(ln);
		}
	}
	lines.push_back("session.screen0.toolbar.visible:\tfalse");
	lines.push_back("session.screen0.edgeSnapThreshold:\t0");
	lines.push_back("session.screen0.workspacewarping:\tfalse");
	lines.push_back("session.screen0.rootCommand:\txsetroot -solid '#000000'");
	lines.push_back("session.keyFile:\t" + (dir / "keys").string());
	std::ostringstream out;
	for (const auto& l : lines) out << l << "\n";
	atomic_write_file(init, out.str());

	fs::path keys = dir / "keys";
	if (!fs::is_regular_file(keys, ec)) {
		fs::path uk = hm ? (fs::path(hm) / ".fluxbox/keys") : fs::path();
		for (const fs::path& sys_k : {uk, fs::path("/usr/share/fluxbox/keys"), fs::path("/usr/local/share/fluxbox/keys"), fs::path("/etc/X11/fluxbox/keys"), fs::path("/etc/xdg/fluxbox/keys")}) {
			if (!sys_k.empty() && fs::is_regular_file(sys_k, ec)) { fs::copy_file(sys_k, keys, ec); break; }
		}
	}
	if (fs::is_regular_file(keys, ec)) {
		std::ifstream kin(keys);
		std::ostringstream kout;
		std::string ln;
		while (std::getline(kin, ln)) {
			std::string low = to_lower(ln);
			if (low.find("mod4 e") != std::string::npos || low.find("mod4 r") != std::string::npos ||
			    low.find("mod4 d") != std::string::npos || low.find("control mod1 d") != std::string::npos || low.find("print") != std::string::npos) kout << "! " << ln << "\n";
			else kout << ln << "\n";
		}
		atomic_write_file(keys, kout.str());
	}
	return init;
}

inline void update_session_wm_icon(const std::string& target) {
	static std::string last_wm_ico;
	if (last_wm_ico == target) return;
	last_wm_ico = target;
	const char* hm = std::getenv("HOME");
	if (!hm) return;
	std::error_code ec;
	fs::path h(hm);
	std::vector<fs::path> dst_dirs = {h / ".local/share/icons/hicolor/48x48/apps", h / ".local/share/icons/hicolor/scalable/apps", h / ".icons/hicolor/48x48/apps", h / ".icons"};
	for (const auto& d : dst_dirs) { fs::create_directories(d, ec); for (const char* ext : {".png", ".svg", ".xpm"}) fs::remove(d / (std::string("thunarcpp-xsession") + ext), ec); }
	std::vector<std::string> names = (target == "openbox") ? std::vector<std::string>{"openbox"} : (target == "icewm") ? std::vector<std::string>{"icewm"} : (target == "fluxbox") ? std::vector<std::string>{"fluxbox"} : std::vector<std::string>{"system-file-manager", "thunar"};
	std::vector<fs::path> search_dirs = {"/usr/share/icons/hicolor/48x48/apps", "/usr/share/icons/hicolor/scalable/apps", "/usr/share/icons/Adwaita/48x48/apps", "/usr/share/icons/Papirus/48x48/apps", "/usr/share/pixmaps", "/usr/local/share/pixmaps"};
	fs::path found;
	for (const auto& nm : names) { for (const auto& sd : search_dirs) { for (const char* ext : {".png", ".svg", ".xpm"}) if (fs::is_regular_file(sd / (nm + ext), ec)) { found = sd / (nm + ext); break; } if (!found.empty()) break; } if (!found.empty()) break; }
	if (!found.empty()) for (const auto& d : dst_dirs) fs::copy_file(found, d / ("thunarcpp-xsession" + found.extension().string()), fs::copy_options::overwrite_existing, ec);
	if (has_program_in_path("gtk-update-icon-cache")) g_spawn_command_line_async(("gtk-update-icon-cache -f -t " + shell_quote_arg((h / ".local/share/icons/hicolor").string())).c_str(), nullptr);
}

inline void notify_wm_randr_changed() {
	std::string wm = detect_running_wm();
	std::string uid_s = std::to_string(getuid());
	if (wm == "openbox") {
		reconfigure_openbox();
	} else if (wm == "icewm") {
		std::string qic = shell_quote_arg(prepare_icewm_config().string());
		std::string cmd = "ICEWM_PRIVCFG=" + qic + " pkill -u " + uid_s + " -HUP -x icewm >/dev/null 2>&1 || true";
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	} else if (wm == "fluxbox") {
		std::string cmd = "pkill -u " + uid_s + " -USR1 -x fluxbox >/dev/null 2>&1 || true";
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

inline void switch_to_wm(const std::string& target, bool force_launch = true) {
	selected_wm_ref() = target;
	update_session_wm_icon(target);
	std::error_code r_ec;
	const char* rdir = std::getenv("XDG_RUNTIME_DIR");
	std::string rbase = (rdir && *rdir && fs::is_directory(rdir, r_ec)) ? rdir : g_get_user_cache_dir();
	std::string st_file = rbase + "/thunarcpp-active-wm-" + std::to_string(getuid());
	if (target == "auto" || target.empty()) {
		fs::remove(st_file, r_ec);
		if (std::getenv("TPP_XSESSION") && detect_running_wm() != "openbox" && has_program_in_path("openbox")) {
			switch_to_wm("openbox", true); selected_wm_ref() = "auto"; fs::remove(st_file, r_ec);
		}
		return;
	}
	std::string lock_f = shell_quote_arg(st_file + ".switching");
	atomic_write_file(st_file, target);
	std::string stop_others =
		"if [ -f " + lock_f + " ]; then lpid=$(cat " + lock_f + " 2>/dev/null); [ -n \"$lpid\" ] && kill -0 \"$lpid\" 2>/dev/null && exit 0; rm -f " + lock_f + "; fi; "
		"printf '%s' \"$$\" > " + lock_f + "; trap 'rm -f " + lock_f + "' EXIT; UID_N=$(id -u); "
		"for w in openbox-session icewm-session startfluxbox; do pkill -u \"$UID_N\" -TERM -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 || true; done; "
		"command -v openbox >/dev/null 2>&1 && pgrep -u \"$UID_N\" -x openbox >/dev/null 2>&1 && openbox --exit >/dev/null 2>&1 || true; "
		"command -v fluxbox-remote >/dev/null 2>&1 && pgrep -u \"$UID_N\" -x fluxbox >/dev/null 2>&1 && fluxbox-remote exit >/dev/null 2>&1 || true; "
		"for w in openbox icewm icewmtray icewmbg fluxbox oxygenkwm; do pkill -u \"$UID_N\" -TERM -x \"$w\" >/dev/null 2>&1 || true; done; "
		"i=0; while [ $i -lt 24 ]; do alive=0; for w in openbox-session icewm-session startfluxbox; do pgrep -u \"$UID_N\" -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 && alive=1; done; "
		"for w in openbox icewm icewmtray icewmbg fluxbox oxygenkwm; do pgrep -u \"$UID_N\" -x \"$w\" >/dev/null 2>&1 && alive=1; done; [ \"$alive\" -eq 0 ] && break; sleep 0.05; i=$((i+1)); done; "
		"for w in openbox-session icewm-session startfluxbox; do pkill -u \"$UID_N\" -KILL -f \"(^|/)$w($|[[:space:]])\" >/dev/null 2>&1 || true; done; "
		"for w in openbox icewm icewmtray icewmbg fluxbox oxygenkwm; do pkill -u \"$UID_N\" -KILL -x \"$w\" >/dev/null 2>&1 || true; done; ";
	std::string uid_s = std::to_string(getuid());
	std::string cmd;
	if (target == "icewm" && has_program_in_path("icewm")) {
		std::string qic = shell_quote_arg(prepare_icewm_config().string());
		if (!force_launch && detect_running_wm() == "icewm") cmd = "ICEWM_PRIVCFG=" + qic + " pkill -u " + uid_s + " -HUP -x icewm >/dev/null 2>&1 || true";
		else cmd = stop_others + "ICEWM_PRIVCFG=" + qic + " setsid icewm >/dev/null 2>&1 </dev/null &";
	} else if (target == "fluxbox" && has_program_in_path("fluxbox")) {
		std::string qfb = shell_quote_arg(prepare_fluxbox_config().string());
		if (!force_launch && detect_running_wm() == "fluxbox") cmd = "pkill -u " + uid_s + " -USR1 -x fluxbox >/dev/null 2>&1 || pkill -u " + uid_s + " -HUP -x fluxbox >/dev/null 2>&1 || true";
		else cmd = stop_others + "setsid fluxbox -rc " + qfb + " >/dev/null 2>&1 </dev/null &";
	} else if (target == "openbox" && has_program_in_path("openbox")) {
		std::string qob = shell_quote_arg(prepare_openbox_config().string());
		if (!force_launch && detect_running_wm() == "openbox") { reconfigure_openbox(); return; }
		cmd = stop_others + "unset TPP_XSESSION; setsid /bin/sh -c 'openbox --replace --config-file \"$1\" || exec openbox --config-file \"$1\"' _ " + qob + " >/dev/null 2>&1 </dev/null &";
	} else return;
	gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
	for (guint delay : {450U, 1100U}) g_timeout_add(delay, +[](gpointer) -> gboolean { if (on_wm_switched_ref()) on_wm_switched_ref()(); return G_SOURCE_REMOVE; }, nullptr);
}
} // namespace wm_switcher_service

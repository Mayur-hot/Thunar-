#include "network_service.hpp"
#include "app_state.hpp"
#include "x11_utils.hpp"
#include "session_dialogs.hpp"
#include "desktop_panel.hpp"
#include "i18n.hpp"
#include "unity_service.hpp"
#include "window_snap_service.hpp"
#include "clipboard_service.hpp"
#include "eq_dsp_service.hpp"
#include "task_manager_service.hpp"
#include "wm_switcher_service.hpp"
#include "disk_monitor.hpp"
#include "archive_ui.hpp"
#include "net_monitor.hpp"
#include "startmenu_service.hpp"
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <cairo-xlib.h>
#include <gtk/gtkx.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <sys/prctl.h>

namespace fs = std::filesystem;

std::string to_lower(std::string s);
void open_new_window_for_path(const std::string& target_dir);
void open_new_window_select_file(const std::string& file_path);
void show_desktop_osd(AppState* app, const std::string& msg);
void show_desktop_properties_dialog(AppState* app);
static void show_run_command_dialog();
static void show_start_icon_chooser_dialog(GtkWindow* parent);
static GtkWidget* build_start_icon_widget(const DesktopPanelConfig& cfg, int sz);
static void show_edit_quick_app_dialog(const std::string& old_spec, const std::string& desktop_id = "", bool create_new = false);

static std::string g_cached_root_pw;
static guint64 g_cached_root_ts = 0;

static void clear_cached_root_pw() {
	if (!g_cached_root_pw.empty()) {
		secure_wipe_string(g_cached_root_pw);
		g_cached_root_pw.clear();
	}
	g_cached_root_ts = 0;
}

static bool sudo_verify_and_launch(const std::string& pass, const std::string& target_cmd) {
	if (!pass.empty() && !verify_linux_user_password(pass)) return false;

	int pfd[2];
	if (pipe(pfd) == 0) {
		pid_t pid = fork();
		if (pid == 0) {
			setsid();
			pid_t pid2 = fork();
			if (pid2 > 0) _exit(0);
			dup2(pfd[0], STDIN_FILENO);
			close(pfd[0]); close(pfd[1]);
			const char* disp = std::getenv("DISPLAY");
			const char* xauth = std::getenv("XAUTHORITY");
			gchar* qd = g_shell_quote(disp ? disp : ":0");
			gchar* qx = g_shell_quote(xauth ? xauth : "");
			std::string full = std::string("unset DBUS_SESSION_BUS_ADDRESS XDG_RUNTIME_DIR XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME; ") +
			                   "export DISPLAY=" + qd + " XAUTHORITY=" + qx +
			                   " USER=root LOGNAME=root HOME=/root NO_AT_BRIDGE=1; " +
			                   "xhost +SI:localuser:root >/dev/null 2>&1 || true; " +
			                   "if command -v dbus-run-session >/dev/null 2>&1; then exec dbus-run-session -- " + target_cmd + "; else exec " + target_cmd + "; fi";
			g_free(qd); g_free(qx);
			if (pass.empty()) execlp("sudo", "sudo", "-n", "-u", "root", "/bin/sh", "-c", full.c_str(), nullptr);
			else execlp("sudo", "sudo", "-u", "root", "-S", "-p", "", "/bin/sh", "-c", full.c_str(), nullptr);
			_exit(127);
		}
		close(pfd[0]);
		std::string rline = pass + "\n";
		ssize_t wr2 = write(pfd[1], rline.data(), rline.size());
		(void)wr2;
		secure_wipe_string(rline);
		close(pfd[1]);
		if (pid > 0) { int wst = 0; while (waitpid(pid, &wst, 0) < 0 && errno == EINTR) {} }
	}
	return true;
}

bool prompt_root_auth_password(GtkWindow* parent, const std::string& command_desc, std::string& out_pass) {
	guint64 now = g_get_monotonic_time();
	if (!g_cached_root_pw.empty() && (now - g_cached_root_ts) < 900000000ULL) {
		if (verify_linux_user_password(g_cached_root_pw)) {
			g_cached_root_ts = now;
			out_pass = g_cached_root_pw;
			return true;
		}
		clear_cached_root_pw();
	archive_vfs::clear_all_archive_passwords();
	}
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Authentication Required", parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Authenticate", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_style_context_add_class(gtk_widget_get_style_context(gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT)), "suggested-action");

	GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(hb), 14);
	GtkWidget* ico = gtk_image_new_from_icon_name("dialog-password", GTK_ICON_SIZE_DIALOG);
	gtk_image_set_pixel_size(GTK_IMAGE(ico), 48);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(hdr), "<b>Authentication is required to run this application as root</b>");
	gtk_widget_set_halign(hdr, GTK_ALIGN_START);
	GtkWidget* cmd_lbl = gtk_label_new(("Command: " + command_desc).c_str());
	gtk_label_set_ellipsize(GTK_LABEL(cmd_lbl), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(cmd_lbl), 44);
	gtk_widget_set_halign(cmd_lbl, GTK_ALIGN_START);
	GtkWidget* pw = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(pw), TRUE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(pw), "Enter password for administrator...");
	gtk_entry_set_icon_from_icon_name(GTK_ENTRY(pw), GTK_ENTRY_ICON_SECONDARY, "view-reveal-symbolic");
	g_signal_connect(pw, "icon-press", G_CALLBACK((+[](GtkEntry* e, GtkEntryIconPosition pos, GdkEvent*, gpointer) {
		if (pos == GTK_ENTRY_ICON_SECONDARY) {
			bool v = !gtk_entry_get_visibility(e);
			gtk_entry_set_visibility(e, v);
			gtk_entry_set_icon_from_icon_name(e, GTK_ENTRY_ICON_SECONDARY, v ? "view-conceal-symbolic" : "view-reveal-symbolic");
		}
	})), nullptr);
	GtkWidget* err_lbl = gtk_label_new("");
	gtk_widget_set_halign(err_lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(vb), hdr, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), cmd_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), pw, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(vb), err_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), ico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), hb, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	gtk_widget_grab_focus(pw);

	bool verified = false;
	while (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string pass = gtk_entry_get_text(GTK_ENTRY(pw));
		if (!verify_linux_user_password(pass)) {
			secure_wipe_string(pass);
			gtk_entry_set_text(GTK_ENTRY(pw), "");
			gtk_widget_grab_focus(pw);
			gtk_label_set_markup(GTK_LABEL(err_lbl), "<span foreground='#ef4444'>Incorrect password. Please try again.</span>");
			continue;
		}
		clear_cached_root_pw();
		g_cached_root_pw = pass;
		g_cached_root_ts = g_get_monotonic_time();
		out_pass = std::move(pass);
		verified = true;
		break;
	}
	gtk_widget_destroy(dlg);
	return verified;
}

void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent, const std::string& display_desc) {
	std::string target_cmd = raw_target;
	while (!target_cmd.empty() && target_cmd[0] == '-') {
		size_t sp = target_cmd.find(' ');
		if (sp == std::string::npos) break;
		target_cmd = target_cmd.substr(sp + 1);
		while (!target_cmd.empty() && target_cmd[0] == ' ') target_cmd.erase(0, 1);
	}
	std::string pass;
	if (prompt_root_auth_password(parent, display_desc.empty() ? target_cmd : display_desc, pass)) {
		(void)sudo_verify_and_launch(pass, target_cmd);
		secure_wipe_string(pass);
	}
}

void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent) {
	show_root_auth_and_run(raw_target, parent, "");
}

static void pulse_panel_launch_cursor(guint ms = 700);

static void spawn_detached_cmd(const std::string& raw_cmd) {
	if (raw_cmd.empty()) return;
	std::string cmd = raw_cmd;
	for (const char* leg : {"pkexec ", "gksudo ", "gksu ", "kdesudo ", "kdesu ", "sudo "}) {
		size_t l = std::strlen(leg);
		if (cmd.rfind(leg, 0) == 0) { show_root_auth_and_run(cmd.substr(l), nullptr); return; }
	}
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	int sflags = G_SPAWN_SEARCH_PATH;
	if (!unity_service::debug_log_ref()) sflags |= (G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
	if (g_spawn_async(nullptr, argv, nullptr, static_cast<GSpawnFlags>(sflags),
	                  +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr))
		pulse_panel_launch_cursor(650);
}

std::vector<PanelPluginItem> DesktopPanelConfig::default_plugins() {
	return {
		{"whisker", "Start Menu (Applications)", true},
		{"places", "Places Menu", false},
		{"quicklaunch", "Quick Launch Apps", true},
		{"window_buttons", "Window Buttons", true},
		{"separator", "Separator (Spacer)", true},
		{"systray", "System Tray", true},
		{"volume", "Volume Controller", true},
		{"sysmon", "System Monitor", false},
		{"network", "Wi-Fi & Network Manager", true},
		{"battery", "Power / Battery Manager", true},
		{"workspace", "Workspace Switcher", true},
		{"screenshot", "Screenshot Tool", true},
		{"clock", "LCD Clock & Calendar", true},
		{"show_desktop", "Show Desktop (Windows Edge Strip)", true}
	};
}

static fs::path panel_ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "panel.ini";
}

static const std::string& default_web_browser_spec() {
	static const std::string s = "Web Browser;web-browser;/bin/sh -c 'b=$(xdg-settings get default-web-browser 2>/dev/null); if [ -n \"$b\" ] && command -v gtk-launch >/dev/null 2>&1; then exec gtk-launch \"$b\"; fi; for w in firefox chromium chromium-browser google-chrome brave-browser vivaldi opera epiphany; do command -v $w >/dev/null 2>&1 && exec $w; done; exec xdg-open about:blank'";
	return s;
}

void DesktopPanelConfig::load() {
	plugins = default_plugins();
	std::ifstream in(panel_ini_path());
	if (!in) return;
	std::string line, order_str;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		if (line.rfind("mode=", 0) == 0) mode = line.substr(5);
		else if (line.rfind("position=", 0) == 0) position = line.substr(9);
		else if (line.rfind("monitor_index=", 0) == 0) monitor_index = std::atoi(line.substr(14).c_str());
		else if (line.rfind("size=", 0) == 0) size = std::clamp(std::atoi(line.substr(5).c_str()), 24, 64);
		else if (line.rfind("clock_24h=", 0) == 0) clock_24h = (line.substr(10) == "1");
		else if (line.rfind("autohide=", 0) == 0) autohide = (line.substr(9) == "1");
		else if (line.rfind("peek_desktop_hover=", 0) == 0) peek_desktop_hover = (line.substr(19) == "1");
		else if (line.rfind("show_date=", 0) == 0) show_date = (line.substr(10) == "1");
		else if (line.rfind("show_battery_pct=", 0) == 0) show_battery_pct = (line.substr(17) == "1");
		else if (line.rfind("hide_battery_pct_when_full=", 0) == 0) hide_battery_pct_when_full = (line.substr(27) == "1");
		else if (line.rfind("led_font=", 0) == 0) led_font = (line.substr(9) != "0");
		else if (line.rfind("sysmon_cpu=", 0) == 0) sysmon_cpu = (line.substr(11) != "0");
		else if (line.rfind("sysmon_ram=", 0) == 0) sysmon_ram = (line.substr(11) != "0");
		else if (line.rfind("sysmon_disk=", 0) == 0) sysmon_disk = (line.substr(12) != "0");
		else if (line.rfind("sysmon_net=", 0) == 0) sysmon_net = (line.substr(11) != "0");
		else if (line.rfind("sysmon_gpu=", 0) == 0) sysmon_gpu = (line.substr(11) != "0");
		else if (line.rfind("sysmon_graph=", 0) == 0) sysmon_graph = (line.substr(13) == "1");
		else if (line.rfind("win11_style=", 0) == 0) win11_style = (line.substr(12) == "1");
		else if (line.rfind("hide_window_titles=", 0) == 0) hide_window_titles = (line.substr(19) == "1");
		else if (line.rfind("window_grouping=", 0) == 0) { std::string wg = line.substr(16); if (wg == "none" || wg == "full" || wg == "always") window_grouping = wg; }
		else if (line.rfind("wheel_switch_windows=", 0) == 0) wheel_switch_windows = (line.substr(21) != "0");
		else if (line.rfind("show_hidden_apps=", 0) == 0) show_hidden_apps = (line.substr(17) == "1");
		else if (line.rfind("hidden_apps=", 0) == 0) {
			std::stringstream hs(line.substr(12)); std::string h;
			while (std::getline(hs, h, '|')) if (!h.empty()) {
				if (gchar* u = g_uri_unescape_string(h.c_str(), nullptr)) { hidden_apps.insert(u); g_free(u); }
				else hidden_apps.insert(h);
			}
		}
		else if (line.rfind("brightness_pct=", 0) == 0) { int bv = std::atoi(line.substr(15).c_str()); if (bv >= 5 && bv <= 100) brightness_pct = bv; }
		else if (line.rfind("night_light_pct=", 0) == 0) { int nv = std::atoi(line.substr(16).c_str()); if (nv >= 30 && nv <= 100) night_light_pct = nv; }
		else if (line.rfind("volume_pct=", 0) == 0) { int vv = std::atoi(line.substr(11).c_str()); if (vv >= 0 && vv <= 100) volume_pct = vv; }
		else if (line.rfind("volume_muted=", 0) == 0) volume_muted = (line.substr(13) == "1");
		else if (line.rfind("volume_hp_pct=", 0) == 0) { int vv = std::atoi(line.substr(14).c_str()); if (vv >= 0 && vv <= 100) volume_hp_pct = vv; }
		else if (line.rfind("volume_hp_muted=", 0) == 0) volume_hp_muted = (line.substr(16) == "1");
		else if (line.rfind("volume_spk_pct=", 0) == 0) { int vv = std::atoi(line.substr(15).c_str()); if (vv >= 0 && vv <= 100) volume_spk_pct = vv; }
		else if (line.rfind("volume_spk_muted=", 0) == 0) volume_spk_muted = (line.substr(17) == "1");
		else if (line.rfind("bt_preferred_codec=", 0) == 0) { std::string bc = line.substr(19); if (!bc.empty() && bc != "headset") bt_preferred_codec = bc; }
		else if (line.rfind("touchpad_enabled=", 0) == 0) touchpad_enabled = (line.substr(17) != "0");
		else if (line.rfind("auto_sleep_enabled=", 0) == 0) auto_sleep_enabled = (line.substr(19) == "1");
		else if (line.rfind("auto_sleep_mins=", 0) == 0) auto_sleep_mins = std::clamp(std::atoi(line.substr(16).c_str()), 5, 60);
		else if (line.rfind("power_mode=", 0) == 0) { std::string pm = line.substr(11); if (pm == "power-saver" || pm == "balanced") power_mode = pm; else if (pm == "performance") power_mode = "balanced"; }
		else if (line.rfind("start_style=", 0) == 0) { std::string ss = line.substr(12); if (ss == "icon_text" || ss == "icon" || ss == "text") start_style = ss; }
		else if (line.rfind("start_icon=", 0) == 0) start_icon = line.substr(11);
		else if (line.rfind("start_icon_round=", 0) == 0) start_icon_round = (line.substr(17) == "1");
		else if (line.rfind("quick_apps=", 0) == 0) { std::stringstream qs(line.substr(11)); std::string q; while (std::getline(qs, q, '|')) if (!q.empty()) { if (gchar* u = g_uri_unescape_string(q.c_str(), nullptr)) { quick_apps.emplace_back(u); g_free(u); } else quick_apps.push_back(q); } }
		else if (line.rfind("favorite_apps=", 0) == 0) {
			favorites_init = true;
			std::stringstream fs_in(line.substr(14));
			std::string q;
			while (std::getline(fs_in, q, '|')) {
				if (q.empty()) continue;
				std::string item = q;
				if (gchar* u = g_uri_unescape_string(q.c_str(), nullptr)) { item = u; g_free(u); }
				if (item.find("thunarcpp") != std::string::npos || item.find("thunar-cpp") != std::string::npos) {
					size_t t2 = item.rfind(';');
					if (t2 != std::string::npos) item = item.substr(0, t2 + 1) + ((item.find("-driveview") != std::string::npos) ? "thunarcpp -driveview" : "thunarcpp");
				}
				favorite_apps.push_back(std::move(item));
			}
		}
		else if (line.rfind("favorites_init=", 0) == 0) favorites_init = (line.substr(15) == "1");
		else if (line.rfind("plugins=", 0) == 0) order_str = line.substr(8);
	}
	if (!order_str.empty()) {
		std::vector<PanelPluginItem> ordered;
		std::unordered_set<std::string> seen;
		auto defs = default_plugins();
		std::stringstream ss(order_str);
		std::string tok;
		while (std::getline(ss, tok, ',')) {
			size_t c = tok.find(':');
			std::string id = (c == std::string::npos) ? tok : tok.substr(0, c);
			bool en = (c == std::string::npos) ? true : (tok.substr(c + 1) != "0");
			for (const auto& d : defs) {
				if (d.id == id && seen.insert(id).second) {
					ordered.push_back({d.id, d.label, en});
				}
			}
		}
		for (const auto& d : defs) if (seen.insert(d.id).second) ordered.push_back(d);
		plugins = std::move(ordered);
	}
	if (quick_apps.empty()) {
		quick_apps = {
			"Computer;computer;thunarcpp -driveview",
			"Thunar++;system-file-manager;thunarcpp",
			"Terminal;utilities-terminal;" + detect_default_terminal_cmd(),
			default_web_browser_spec()
		};
	} else {
		std::vector<std::string> dedup;
		std::unordered_set<std::string> seen_q;
		std::string home_bn = fs::path(g_get_home_dir()).filename().string();
		if (home_bn.empty()) home_bn = "Home";
		for (auto qa : quick_apps) {
			if (qa.find("htop") != std::string::npos && (qa.find("terminal") != std::string::npos || qa.find("konsole") != std::string::npos || qa.find("kitty") != std::string::npos || qa.find("alacritty") != std::string::npos || qa.find("wezterm") != std::string::npos || qa.find("xterm") != std::string::npos)) {
				qa = "Terminal;utilities-terminal;" + detect_default_terminal_cmd();
			} else if (qa.rfind("Terminal;", 0) == 0) {
				size_t c2 = qa.rfind(';');
				std::string cur_tbin = (c2 != std::string::npos) ? qa.substr(c2 + 1) : "";
				std::string bin_only = cur_tbin.substr(0, cur_tbin.find(' '));
				if (cur_tbin.rfind("xfce4-terminal", 0) == 0) {
					qa = "Terminal;utilities-terminal;" + detect_default_terminal_cmd();
				}
				else if (cur_tbin.rfind("exo-open", 0) == 0 || (!bin_only.empty() && !has_program_in_path(bin_only.c_str())))
					qa = "Terminal;utilities-terminal;" + detect_default_terminal_cmd();
			}
			if (qa == "Web Browser;web-browser;xdg-open https://") qa = default_web_browser_spec();
			if (qa.find("-driveview") != std::string::npos) qa = "Computer;computer;thunarcpp -driveview";
			else if ((qa.find("thunarcpp") != std::string::npos || qa.find("thunar++") != std::string::npos || qa.find("thunar-cpp") != std::string::npos) && qa.find(' ') == std::string::npos) qa = home_bn + ";system-file-manager;thunarcpp";
			size_t t1 = qa.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : qa.find(';', t1 + 1);
			std::string key = (t2 != std::string::npos) ? (to_lower(qa.substr(0, t1)) + "|" + to_lower(qa.substr(t2 + 1))) : to_lower(qa);
			if (seen_q.insert(key).second) dedup.push_back(qa);
		}
		quick_apps = std::move(dedup);
	}
}

void DesktopPanelConfig::save() const {
	if (safe_mode) return;
	std::ostringstream out;
	out << "mode=" << mode << "\n";
	out << "sysmon_cpu=" << (sysmon_cpu ? 1 : 0) << "\n";
	out << "sysmon_ram=" << (sysmon_ram ? 1 : 0) << "\n";
	out << "sysmon_disk=" << (sysmon_disk ? 1 : 0) << "\n";
	out << "sysmon_net=" << (sysmon_net ? 1 : 0) << "\n";
	out << "sysmon_gpu=" << (sysmon_gpu ? 1 : 0) << "\n";
	out << "sysmon_graph=" << (sysmon_graph ? 1 : 0) << "\n";
	out << "position=" << position << "\n";
	out << "monitor_index=" << monitor_index << "\n";
	out << "size=" << size << "\n";
	out << "clock_24h=" << (clock_24h ? "1" : "0") << "\n";
	out << "autohide=" << (autohide ? "1" : "0") << "\n";
	out << "peek_desktop_hover=" << (peek_desktop_hover ? "1" : "0") << "\n";
	out << "show_date=" << (show_date ? "1" : "0") << "\n";
	out << "show_battery_pct=" << (show_battery_pct ? "1" : "0") << "\n";
	out << "hide_battery_pct_when_full=" << (hide_battery_pct_when_full ? "1" : "0") << "\n";
	out << "led_font=" << (led_font ? "1" : "0") << "\n";
	out << "win11_style=" << (win11_style ? "1" : "0") << "\n";
	out << "hide_window_titles=" << (hide_window_titles ? "1" : "0") << "\n";
	out << "window_grouping=" << window_grouping << "\n";
	out << "wheel_switch_windows=" << (wheel_switch_windows ? "1" : "0") << "\n";
	out << "show_hidden_apps=" << (show_hidden_apps ? "1" : "0") << "\n";
	if (!hidden_apps.empty()) {
		out << "hidden_apps="; bool first_h = true;
		for (const auto& h : hidden_apps) {
			if (!first_h) out << "|";
			first_h = false;
			gchar* esc = g_uri_escape_string(h.c_str(), nullptr, TRUE);
			out << (esc ? esc : h); g_free(esc);
		}
		out << "\n";
	}
	if (brightness_pct >= 5 && brightness_pct <= 100) out << "brightness_pct=" << brightness_pct << "\n";
	out << "night_light_pct=" << std::clamp(night_light_pct, 30, 100) << "\n";
	if (volume_pct >= 0 && volume_pct <= 100) out << "volume_pct=" << volume_pct << "\n";
	out << "volume_muted=" << (volume_muted ? "1" : "0") << "\n";
	if (volume_hp_pct >= 0 && volume_hp_pct <= 100) out << "volume_hp_pct=" << volume_hp_pct << "\n";
	out << "volume_hp_muted=" << (volume_hp_muted ? "1" : "0") << "\n";
	if (volume_spk_pct >= 0 && volume_spk_pct <= 100) out << "volume_spk_pct=" << volume_spk_pct << "\n";
	out << "volume_spk_muted=" << (volume_spk_muted ? "1" : "0") << "\n";
	out << "bt_preferred_codec=" << (bt_preferred_codec == "headset" ? "aac" : bt_preferred_codec) << "\n";
	out << "touchpad_enabled=" << (touchpad_enabled ? "1" : "0") << "\n";
	out << "auto_sleep_enabled=" << (auto_sleep_enabled ? "1" : "0") << "\n";
	out << "auto_sleep_mins=" << std::clamp(auto_sleep_mins, 5, 60) << "\n";
	out << "power_mode=" << (power_mode == "performance" ? "balanced" : power_mode) << "\n";
	out << "start_style=" << start_style << "\n";
	out << "start_icon=" << start_icon << "\n";
	out << "start_icon_round=" << (start_icon_round ? "1" : "0") << "\n";
	out << "quick_apps="; for (size_t i=0;i<quick_apps.size();++i){ if(i) out<<"|"; gchar* e = g_uri_escape_string(quick_apps[i].c_str(), ";/", TRUE); out << (e ? e : quick_apps[i]); g_free(e); } out << "\n";
	out << "favorites_init=" << (favorites_init ? "1" : "0") << "\n";
	out << "favorite_apps="; for (size_t i=0;i<favorite_apps.size();++i){ if(i) out<<"|"; gchar* e = g_uri_escape_string(favorite_apps[i].c_str(), ";/", TRUE); out << (e ? e : favorite_apps[i]); g_free(e); } out << "\n";
	out << "plugins=";
	for (size_t i = 0; i < plugins.size(); ++i) {
		if (i > 0) out << ",";
		out << plugins[i].id << ":" << (plugins[i].enabled ? "1" : "0");
	}
	out << "\n";
	static DebouncedDiskFile p_file;
	p_file.queue(panel_ini_path(), out.str());
}
void DesktopPanelConfig::flush_now() { DebouncedDiskFile::flush_all(); }

static void stop_external_panels() {
	if (!is_external_panel_running()) return;
	spawn_detached_cmd("for p in xfce4-panel lxpanel tint2 polybar fbpanel mate-panel plank cairo-dock wingpanel; do pkill -TERM -x \"$p\" >/dev/null 2>&1 || true; done");
}

bool is_external_panel_running() {
	static const std::unordered_set<std::string> known = {
		"xfce4-panel", "lxpanel", "tint2", "polybar", "fbpanel", "mate-panel", "plank", "cairo-dock", "wingpanel"
	};
	for (const auto& c : scan_running_proc_comms()) if (known.count(c)) return true;
	return false;
}

struct AppDesktopItem {
	std::string desktop_id;
	std::string name;
	std::string exec;
	std::string new_win_exec;
	std::string icon;
	std::string comment;
	std::string category;
	std::string wm_class;
	std::vector<std::pair<std::string, std::string>> extra_actions;
};

static std::mutex g_apps_mtx;
static std::vector<AppDesktopItem> g_apps_cache;
static bool g_apps_loaded = false;

static void scan_installed_apps_into(std::vector<AppDesktopItem>& cache) {
	cache.clear();
	const char* hm = std::getenv("HOME");
	std::vector<fs::path> dirs;
	if (hm) dirs.push_back(fs::path(hm) / ".local/share/applications");
	dirs.push_back("/usr/share/applications");
	dirs.push_back("/usr/local/share/applications");
	if (const char* xdg_dirs = std::getenv("XDG_DATA_DIRS")) {
		std::stringstream xs(xdg_dirs); std::string xd;
		while (std::getline(xs, xd, ':')) if (!xd.empty()) dirs.push_back(fs::path(xd) / "applications");
	}
	auto strip_codes = [](const std::string& raw) {
		std::string out;
		for (size_t i = 0; i < raw.size(); ++i) {
			if (raw[i] == '%' && i + 1 < raw.size()) { if (raw[i + 1] == '%') out += '%'; ++i; continue; }
			out += raw[i];
		}
		size_t a = out.find_first_not_of(" \t\r\n");
		return (a == std::string::npos) ? std::string() : out.substr(a, out.find_last_not_of(" \t\r\n") - a + 1);
	};
	auto kf_str = [](GKeyFile* kf, const char* grp, const char* key, bool loc = false) -> std::string {
		gchar* v = loc ? g_key_file_get_locale_string(kf, grp, key, nullptr, nullptr) : g_key_file_get_string(kf, grp, key, nullptr);
		std::string s = v ? v : ""; g_free(v); return s;
	};
	std::unordered_set<std::string> seen;
	std::error_code ec;
	for (const auto& d : dirs) {
		if (!fs::exists(d, ec)) continue;
		auto it = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec);
		for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (ec) { ec.clear(); continue; }
			if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
			if (it->path().extension() != ".desktop") continue;
			std::string id = it->path().filename().string();
			if (!seen.insert(id).second) continue;
			GKeyFile* kf = g_key_file_new();
			if (!g_key_file_load_from_file(kf, it->path().c_str(), G_KEY_FILE_NONE, nullptr) ||
			    !g_key_file_has_group(kf, "Desktop Entry") ||
			    g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", nullptr) ||
			    g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", nullptr) ||
			    kf_str(kf, "Desktop Entry", "Type") != "Application") { g_key_file_free(kf); continue; }
			std::string name = kf_str(kf, "Desktop Entry", "Name", true);
			std::string clean_exec = strip_codes(kf_str(kf, "Desktop Entry", "Exec"));
			if (clean_exec.find("exo-open") != std::string::npos && clean_exec.find("TerminalEmulator") != std::string::npos && !has_program_in_path("exo-open"))
				clean_exec = detect_default_terminal_cmd();
			std::string try_exec = kf_str(kf, "Desktop Entry", "TryExec");
			if (name.empty() || clean_exec.empty() || (!try_exec.empty() && !has_program_in_path(try_exec.c_str()))) { g_key_file_free(kf); continue; }
			if (g_key_file_get_boolean(kf, "Desktop Entry", "X-KDE-SubstituteUID", nullptr) && clean_exec.rfind("pkexec", 0) != 0)
				clean_exec = "pkexec " + clean_exec;
			if (g_key_file_get_boolean(kf, "Desktop Entry", "Terminal", nullptr)) {
				clean_exec = build_terminal_exec_cmd(clean_exec, false);
			}
			std::string cats = kf_str(kf, "Desktop Entry", "Categories"), norm_cat = "Accessories";
			for (const auto& kv : std::vector<std::pair<const char*, const char*>>{{"Development","Development"},{"Graphics","Graphics"},{"Network","Internet"},{"WebBrowser","Internet"},{"Audio","Multimedia"},{"Video","Multimedia"},{"Office","Office"},{"Settings","Settings"},{"System","System"}})
				if (cats.find(kv.first) != std::string::npos) { norm_cat = kv.second; break; }
			std::string nw_exec;
			std::vector<std::pair<std::string, std::string>> extra_acts;
			gsize n_grp = 0;
			gchar** grps = g_key_file_get_groups(kf, &n_grp);
			for (gsize gi = 0; grps && gi < n_grp; ++gi) {
				std::string gname = grps[gi];
				if (gname.rfind("Desktop Action ", 0) != 0) continue;
				std::string an = kf_str(kf, grps[gi], "Name", true), ae = strip_codes(kf_str(kf, grps[gi], "Exec"));
				if (!ae.empty() && (to_lower(gname) == "desktop action new-window" || to_lower(gname) == "desktop action newwindow")) nw_exec = ae;
				if (!an.empty() && !ae.empty()) extra_acts.emplace_back(std::move(an), std::move(ae));
			}
			g_strfreev(grps);
			cache.push_back({id, std::move(name), std::move(clean_exec), std::move(nw_exec), kf_str(kf, "Desktop Entry", "Icon"), kf_str(kf, "Desktop Entry", "Comment", true), std::move(norm_cat), kf_str(kf, "Desktop Entry", "StartupWMClass"), std::move(extra_acts)});
			g_key_file_free(kf);
		}
	}
	std::sort(cache.begin(), cache.end(), [](const AppDesktopItem& a, const AppDesktopItem& b) {
		return g_ascii_strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
	});
}

static fs::path recent_apps_path() {
	return ThunarConfig::get_ini_path().parent_path() / "recent_apps.ini";
}

static std::vector<AppDesktopItem> load_recent_apps() {
	std::vector<std::pair<int, std::string>> rows;
	std::ifstream in(recent_apps_path());
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		size_t tab = ln.find('\t');
		if (tab == std::string::npos || tab == 0) continue;
		int cnt = std::max(1, std::atoi(ln.substr(0, tab).c_str()));
		std::string spec = ln.substr(tab + 1);
		if (!spec.empty()) rows.emplace_back(cnt, std::move(spec));
	}
	std::vector<AppDesktopItem> out;
	for (const auto& r : rows) {
		size_t t1 = r.second.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : r.second.find(';', t1 + 1);
		if (t2 != std::string::npos)
			out.push_back({"", r.second.substr(0, t1), r.second.substr(t2 + 1), "", r.second.substr(t1 + 1, t2 - t1 - 1), "", "Recent", "", {}});
	}
	return out;
}

static void record_recent_app(const std::string& raw_spec) {
	if (raw_spec.empty()) return;
	std::string spec = raw_spec;
	for (char& ch : spec) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
	std::vector<std::pair<int, std::string>> rows;
	std::ifstream in(recent_apps_path());
	std::string ln;
	int new_cnt = 1;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		size_t tab = ln.find('\t');
		if (tab == std::string::npos || tab == 0) continue;
		int cnt = std::max(1, std::atoi(ln.substr(0, tab).c_str()));
		std::string sp = ln.substr(tab + 1);
		if (sp == spec) new_cnt = cnt + 1;
		else if (!sp.empty()) rows.emplace_back(cnt, std::move(sp));
	}
	rows.insert(rows.begin(), {new_cnt, spec});
	std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	if (rows.size() > 8) rows.resize(8);
	std::ostringstream out;
	for (const auto& r : rows) out << r.first << "\t" << r.second << "\n";
	atomic_write_file(recent_apps_path(), out.str());
}

static uint64_t compute_apps_dir_sig() {
	uint64_t sig = 0; std::error_code ec;
	const char* hm = std::getenv("HOME");
	for (const fs::path& d : {hm ? (fs::path(hm) / ".local/share/applications") : fs::path(), fs::path("/usr/share/applications"), fs::path("/usr/local/share/applications")}) {
		if (!d.empty() && fs::exists(d, ec)) {
			auto mt = fs::last_write_time(d, ec);
			if (!ec) sig ^= static_cast<uint64_t>(mt.time_since_epoch().count()) + 0x9e3779b97f4a7c15ULL;
		}
	}
	return sig;
}

static void clear_installed_apps_cache() {
	static uint64_t last_sig = 0;
	uint64_t cur_sig = compute_apps_dir_sig();
	if (cur_sig == last_sig && cur_sig != 0) return;
	last_sig = cur_sig;
	{
		std::lock_guard<std::mutex> lk(g_apps_mtx);
		g_apps_cache.clear();
		g_apps_cache.shrink_to_fit();
		g_apps_loaded = false;
	}
	malloc_trim(0);
}

static std::vector<AppDesktopItem> load_installed_apps(bool force_reload = false) {
	std::lock_guard<std::mutex> lk(g_apps_mtx);
	if (force_reload || !g_apps_loaded) {
		scan_installed_apps_into(g_apps_cache);
		g_apps_loaded = true;
	}
	return g_apps_cache;
}

static size_t remove_invalid_recent_apps() {
	std::ifstream in(recent_apps_path());
	if (!in) return 0;
	std::unordered_set<std::string> valid_execs;
	for (const auto& ap : load_installed_apps()) {
		if (!ap.exec.empty()) valid_execs.insert(ap.exec);
	}
	auto is_cmd_valid = [&](const std::string& raw_cmd) -> bool {
		if (raw_cmd.empty()) return false;
		if (valid_execs.count(raw_cmd)) return true;
		gchar** argv = nullptr;
		if (!g_shell_parse_argv(raw_cmd.c_str(), nullptr, &argv, nullptr) || !argv) return false;
		std::string bin;
		for (int i = 0; argv[i]; ++i) {
			std::string tok = argv[i];
			if (tok == "env" || tok == "pkexec" || tok == "sudo" || tok == "/bin/sh" || tok == "sh" || tok == "-c") continue;
			if (tok.find('=') != std::string::npos && tok[0] != '/') continue;
			bin = std::move(tok);
			break;
		}
		g_strfreev(argv);
		if (bin.empty()) return false;
		if (bin[0] == '/') return access(bin.c_str(), X_OK) == 0;
		return has_program_in_path(bin.c_str());
	};
	std::vector<std::string> kept;
	size_t removed = 0;
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		size_t tab = ln.find('\t');
		if (tab == std::string::npos || tab == 0) continue;
		std::string spec = ln.substr(tab + 1);
		size_t t1 = spec.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : spec.find(';', t1 + 1);
		std::string cmd = (t2 != std::string::npos) ? spec.substr(t2 + 1) : "";
		if (is_cmd_valid(cmd)) kept.push_back(ln);
		else ++removed;
	}
	if (removed > 0) {
		std::error_code ec;
		if (kept.empty()) fs::remove(recent_apps_path(), ec);
		else {
			std::ostringstream out;
			for (const auto& k : kept) out << k << "\n";
			atomic_write_file(recent_apps_path(), out.str());
		}
	}
	return removed;
}

struct PanelRuntime {
	AppState* app = nullptr;
	DesktopPanelConfig cfg;
	GtkWidget* win = nullptr;
	GtkWidget* box = nullptr;
	GtkWidget* quick_box = nullptr;
	GtkWidget* task_box = nullptr;
	GtkWidget* tray_box = nullptr;
	GtkWidget* clock_btn = nullptr;
	GtkWidget* clock_lbl = nullptr;
	GtkWidget* vol_btn = nullptr;
	GtkWidget* bat_btn = nullptr;
	GtkWidget* net_btn = nullptr;
	GtkWidget* ws_box = nullptr;
	GtkWidget* sysmon_btn = nullptr;
	GtkWidget* sysmon_lbl = nullptr;
	GtkWidget* sysmon_graph_win = nullptr;
	GtkWidget* sysmon_graph_da = nullptr;
	std::vector<double> hist_cpu, hist_ram, hist_dsk, hist_net, hist_gpu;
	uint64_t prev_cpu_tot = 0, prev_cpu_idle = 0;
	bool hidden_now = false;
	guint hide_timer = 0;
	guint tick_timer = 0;
	int last_clock_min = -1;
	GtkWidget* start_btn = nullptr;
	GtkWidget* start_pop = nullptr;
	bool super_armed = false;
	guint64 start_last_hidden_us = 0;
	Window tray_owner = None;
	struct TrackedWin { Window w; std::string title; std::string wm_class; };
	std::vector<TrackedWin> all_tracked_wins;
	Window last_active_win = None;
	std::string last_task_sig;
	std::vector<Window> task_order;
	std::unordered_map<Window, std::string> wcls_cache;
	std::unordered_set<Window> prop_watched_wins;
	GDBusConnection* dbus_conn = nullptr;
	guint inh_reg[2] = {0, 0}, inh_own[2] = {0, 0}, inh_sub = 0;

};
static PanelRuntime* g_panel = nullptr;

static void pulse_panel_launch_cursor(guint ms) {
	if (!g_panel) return;
	if (g_panel->win && GTK_IS_WIDGET(g_panel->win)) pulse_window_launch_cursor(g_panel->win, ms);
	if (g_panel->app && g_panel->app->window && GTK_IS_WIDGET(g_panel->app->window))
		pulse_window_launch_cursor(g_panel->app->window, ms);
}

static GtkWidget* g_shot_toast = nullptr;
static guint g_shot_toast_tid = 0;
static guint g_shot_cd_tid = 0;

static void dismiss_screenshot_toast() {
	if (g_shot_toast_tid != 0) { g_source_remove(g_shot_toast_tid); g_shot_toast_tid = 0; }
	if (g_shot_toast && GTK_IS_WIDGET(g_shot_toast)) { gtk_widget_destroy(g_shot_toast); g_shot_toast = nullptr; }
}

static void show_screenshot_toast(GdkPixbuf* pb, const fs::path& saved_path) {
	dismiss_screenshot_toast();
	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	g_shot_toast = win;
	g_signal_connect(win, "destroy", G_CALLBACK((+[](GtkWidget* w, gpointer) {
		if (g_shot_toast == w) g_shot_toast = nullptr;
		if (g_shot_toast_tid != 0) { g_source_remove(g_shot_toast_tid); g_shot_toast_tid = 0; }
	})), nullptr);
	gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_UTILITY);
	gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
	gtk_window_set_accept_focus(GTK_WINDOW(win), FALSE);
	g_signal_connect(win, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_set_override_redirect(gw, TRUE);
	}), nullptr);
	gtk_widget_set_app_paintable(win, TRUE);
	if (GdkScreen* s = gtk_widget_get_screen(win))
		if (GdkVisual* v = gdk_screen_get_rgba_visual(s)) gtk_widget_set_visual(win, v);
	g_signal_connect(win, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
		double bw = gtk_widget_get_allocated_width(w);
		double bh = gtk_widget_get_allocated_height(w);
		bool comp = gdk_screen_is_composited(gtk_widget_get_screen(w));
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0.09, 0.12, 0.18, comp ? 0.94 : 1.0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_rectangle(cr, 0.5, 0.5, bw - 1.0, bh - 1.0);
		cairo_set_source_rgba(cr, 0.42, 0.70, 1.0, 0.85);
		cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
		return FALSE;
	})), nullptr);
	GtkWidget* frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(hbox), 10);
	if (pb) {
		if (GdkPixbuf* th = gdk_pixbuf_scale_simple(pb, 112, 68, GDK_INTERP_BILINEAR)) {
			GtkWidget* th_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(th_btn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(th_btn, "Click to open screenshot");
			gtk_container_add(GTK_CONTAINER(th_btn), gtk_image_new_from_pixbuf(th));
			auto* p_th = new std::string(saved_path.string());
			g_signal_connect_data(th_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				std::string fp = *static_cast<std::string*>(d);
				dismiss_screenshot_toast();
				if (gchar* uri = g_filename_to_uri(fp.c_str(), nullptr, nullptr)) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
			})), p_th, [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(hbox), th_btn, FALSE, FALSE, 0);
			g_object_unref(th);
		}
	}
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	GtkWidget* hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(hdr), "<b>Screenshot Captured</b>");
	gtk_widget_set_halign(hdr, GTK_ALIGN_START);
	std::string disp_p = saved_path.string();
	if (const char* hm = std::getenv("HOME"); hm && disp_p.rfind(hm, 0) == 0) disp_p = "~" + disp_p.substr(std::strlen(hm));
	GtkWidget* sub = gtk_label_new(("Saved: " + disp_p + "\nCopied to clipboard").c_str());
	gtk_label_set_line_wrap(GTK_LABEL(sub), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(sub), 36);
	gtk_widget_set_halign(sub, GTK_ALIGN_START);
	GtkWidget* brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* open_img_b = gtk_button_new_with_label("Open Image");
	GtkWidget* open_dir_b = gtk_button_new_with_label("Open Folder");
	GtkWidget* close_b = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
	gtk_button_set_relief(GTK_BUTTON(close_b), GTK_RELIEF_NONE);
	auto* p_copy1 = new std::string(saved_path.string());
	g_signal_connect_data(open_img_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		std::string fp = *static_cast<std::string*>(d);
		dismiss_screenshot_toast();
		if (gchar* uri = g_filename_to_uri(fp.c_str(), nullptr, nullptr)) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
	})), p_copy1, [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
	auto* p_copy2 = new std::string(saved_path.string());
	g_signal_connect_data(open_dir_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		std::string fp = *static_cast<std::string*>(d);
		dismiss_screenshot_toast();
		open_new_window_select_file(fp);
	})), p_copy2, [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
	g_signal_connect(close_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
		dismiss_screenshot_toast();
	})), nullptr);
	gtk_box_pack_start(GTK_BOX(brow), open_img_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(brow), open_dir_b, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(brow), close_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), hdr, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sub, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), brow, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(hbox), vb, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(frame), hbox);
	gtk_container_add(GTK_CONTAINER(win), frame);
	animate_window_fade_in(win);
	gtk_widget_show_all(win);
	GdkRectangle mg = get_primary_monitor_rect(false);
	int tw = 0, th = 0;
	gtk_window_get_size(GTK_WINDOW(win), &tw, &th);
	int psz = g_panel ? g_panel->cfg.size : 36;
	int tx = mg.x + mg.width - std::max(tw, 340) - 14;
	int ty = (g_panel && g_panel->cfg.position == "top") ? (mg.y + psz + 14) : (mg.y + mg.height - psz - std::max(th, 105) - 14);
	gtk_window_move(GTK_WINDOW(win), tx, ty);
	g_shot_toast_tid = g_timeout_add(4500, +[](gpointer) -> gboolean {
		g_shot_toast_tid = 0;
		if (g_shot_toast && GTK_IS_WIDGET(g_shot_toast)) { gtk_widget_destroy(g_shot_toast); g_shot_toast = nullptr; }
		return G_SOURCE_REMOVE;
	}, nullptr);
}

static std::pair<int, int> get_live_root_size(GdkDisplay* gd, GdkWindow* root) {
	if (gd && GDK_IS_X11_DISPLAY(gd)) {
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		XWindowAttributes ra{};
		if (XGetWindowAttributes(dpy, DefaultRootWindow(dpy), &ra) && ra.width > 0 && ra.height > 0)
			return {ra.width, ra.height};
	}
	return {gdk_window_get_width(root), gdk_window_get_height(root)};
}

static GdkPixbuf* capture_x11_pixbuf(GdkDisplay* gd, GdkWindow* root, int x, int y, int w, int h) {
	if (w <= 0 || h <= 0) return nullptr;
	if (gd && GDK_IS_X11_DISPLAY(gd)) {
		gdk_x11_display_error_trap_push(gd);
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		XImage* img = XGetImage(dpy, DefaultRootWindow(dpy), x, y, w, h, AllPlanes, ZPixmap);
		gdk_x11_display_error_trap_pop_ignored(gd);
		if (img) {
			GdkPixbuf* pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, w, h);
			if (pb) {
				guchar* dst = gdk_pixbuf_get_pixels(pb);
				int rs = gdk_pixbuf_get_rowstride(pb);
				int max_r = std::min(h, img->height);
				int max_c = std::min(w, img->width);
				for (int row = 0; row < max_r; ++row) {
					guchar* p = dst + row * rs;
					for (int col = 0; col < max_c; ++col) {
						unsigned long px = XGetPixel(img, col, row);
						p[col * 3 + 0] = (px >> 16) & 0xFF;
						p[col * 3 + 1] = (px >> 8) & 0xFF;
						p[col * 3 + 2] = px & 0xFF;
					}
				}
			}
			XDestroyImage(img);
			if (pb) return pb;
		}
	}
	return gdk_pixbuf_get_from_window(root, x, y, w, h);
}

static void save_and_notify_screenshot(GdkPixbuf* pb) {
	if (!pb) return;
	const char* pic_dir = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
	const char* hm = std::getenv("HOME");
	fs::path out_dir = (pic_dir && *pic_dir) ? (fs::path(pic_dir) / "Screenshot") : (fs::path(hm ? hm : "/tmp") / "Pictures/Screenshot");
	std::error_code ec;
	fs::create_directories(out_dir, ec);
	time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
	char fname[96]; std::strftime(fname, sizeof(fname), "Screenshot_%Y-%m-%d_%H-%M-%S.png", &tb);
	fs::path out_file = make_unique_renamed_path(out_dir / fname);
	if (gdk_pixbuf_save(pb, out_file.c_str(), "png", nullptr, nullptr)) {
		GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
		gtk_clipboard_set_image(cb, pb);
		gtk_clipboard_store(cb);
		show_screenshot_toast(pb, out_file);
	}
}

static void take_desktop_screenshot(bool active_win_only = false) {
	if (g_shot_cd_tid != 0) { g_source_remove(g_shot_cd_tid); g_shot_cd_tid = 0; }
	dismiss_screenshot_toast();
	GdkDisplay* gd = gdk_display_get_default();
	GdkScreen* scr = gdk_screen_get_default();
	GdkWindow* root = scr ? gdk_screen_get_root_window(scr) : nullptr;
	if (!gd || !root) return;
	auto [root_w, root_h] = get_live_root_size(gd, root);
	GdkRectangle crop{0, 0, root_w, root_h};
	if (active_win_only && GDK_IS_X11_DISPLAY(gd)) {
		gdk_x11_display_error_trap_push(gd);
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Window aw = x11_get_active_window(dpy);
		XWindowAttributes wa{};
		bool has_crop = false;
		if (aw != None && XGetWindowAttributes(dpy, aw, &wa) && wa.map_state == IsViewable) {
			int rx = 0, ry = 0; Window ch = None;
			XTranslateCoordinates(dpy, aw, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &ch);
			long fl = 0, fr = 0, ft = 0, fb = 0;
			x11_get_frame_extents(dpy, aw, "_NET_FRAME_EXTENTS", fl, fr, ft, fb);
			GdkRectangle wr{rx - (int)fl, ry - (int)ft, wa.width + (int)(fl + fr), wa.height + (int)(ft + fb)};
			has_crop = gdk_rectangle_intersect(&crop, &wr, &crop);
		}
		gdk_x11_display_error_trap_pop_ignored(gd);
		if (!has_crop) return;
	}
	if (crop.width <= 0 || crop.height <= 0) return;
	GdkPixbuf* pb = capture_x11_pixbuf(gd, root, crop.x, crop.y, crop.width, crop.height);
	if (!pb) return;
	save_and_notify_screenshot(pb);
	g_object_unref(pb);
}

static void take_region_screenshot() {
	if (g_shot_cd_tid != 0) { g_source_remove(g_shot_cd_tid); g_shot_cd_tid = 0; }
	dismiss_screenshot_toast();
	GdkDisplay* gd = gdk_display_get_default();
	GdkScreen* scr = gdk_screen_get_default();
	GdkWindow* root = scr ? gdk_screen_get_root_window(scr) : nullptr;
	if (!root) return;
	auto [rw, rh] = get_live_root_size(gd, root);
	GdkPixbuf* snap = capture_x11_pixbuf(gd, root, 0, 0, rw, rh);
	if (!snap) return;

	struct RegSel {
		GdkPixbuf* snap; int rw, rh;
		bool dragging = false; double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	};
	auto* rs = new RegSel{snap, rw, rh};
	GtkWidget* ov = gtk_window_new(GTK_WINDOW_POPUP);
	gtk_window_set_decorated(GTK_WINDOW(ov), FALSE);
	gtk_window_set_keep_above(GTK_WINDOW(ov), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(ov), rw, rh);
	gtk_window_move(GTK_WINDOW(ov), 0, 0);
	gtk_widget_set_app_paintable(ov, TRUE);
	gtk_widget_add_events(ov, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK);

	g_signal_connect(ov, "draw", G_CALLBACK((+[](GtkWidget*, cairo_t* cr, gpointer d) -> gboolean {
		auto* s = static_cast<RegSel*>(d);
		gdk_cairo_set_source_pixbuf(cr, s->snap, 0, 0);
		cairo_paint(cr);
		cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.45);
		cairo_paint(cr);
		double rx = std::min(s->x0, s->x1), ry = std::min(s->y0, s->y1);
		double w = std::abs(s->x1 - s->x0), h = std::abs(s->y1 - s->y0);
		if (s->dragging && w >= 2 && h >= 2) {
			cairo_save(cr);
			cairo_rectangle(cr, rx, ry, w, h);
			cairo_clip(cr);
			gdk_cairo_set_source_pixbuf(cr, s->snap, 0, 0);
			cairo_paint(cr);
			cairo_restore(cr);
			cairo_rectangle(cr, rx + 0.5, ry + 0.5, w, h);
			cairo_set_source_rgba(cr, 0.30, 0.72, 1.0, 0.95);
			cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
			char dim[48]; std::snprintf(dim, sizeof(dim), "%d x %d", (int)w, (int)h);
			cairo_set_source_rgba(cr, 0.06, 0.09, 0.14, 0.88);
			cairo_rectangle(cr, rx, std::max(4.0, ry - 24.0), 86, 20); cairo_fill(cr);
			cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
			cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
			cairo_set_font_size(cr, 11.5);
			cairo_move_to(cr, rx + 6.0, std::max(18.0, ry - 9.0)); cairo_show_text(cr, dim);
		}
		return TRUE;
	})), rs);

	g_signal_connect(ov, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		auto* s = static_cast<RegSel*>(d);
		if (ev->button == 3) { gtk_widget_destroy(w); return TRUE; }
		if (ev->button == 1) { s->dragging = true; s->x0 = s->x1 = ev->x; s->y0 = s->y1 = ev->y; gtk_widget_queue_draw(w); }
		return TRUE;
	})), rs);
	g_signal_connect(ov, "motion-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
		auto* s = static_cast<RegSel*>(d);
		if (s->dragging) { s->x1 = ev->x; s->y1 = ev->y; gtk_widget_queue_draw(w); }
		return TRUE;
	})), rs);
	g_signal_connect(ov, "button-release-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		auto* s = static_cast<RegSel*>(d);
		if (ev->button != 1 || !s->dragging) return TRUE;
		int x = std::clamp((int)std::min(s->x0, ev->x), 0, s->rw - 1);
		int y = std::clamp((int)std::min(s->y0, ev->y), 0, s->rh - 1);
		int cw = std::min(s->rw - x, (int)std::abs(ev->x - s->x0));
		int ch = std::min(s->rh - y, (int)std::abs(ev->y - s->y0));
		GdkPixbuf* sub = (cw >= 4 && ch >= 4) ? gdk_pixbuf_new_subpixbuf(s->snap, x, y, cw, ch) : nullptr;
		GdkPixbuf* copy = sub ? gdk_pixbuf_copy(sub) : nullptr;
		if (sub) g_object_unref(sub);
		gtk_widget_destroy(w);
		if (copy) {
			save_and_notify_screenshot(copy);
			g_object_unref(copy);
		}
		return TRUE;
	})), rs);
	g_signal_connect(ov, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
		return FALSE;
	})), nullptr);
	g_signal_connect_data(ov, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer) {
		if (GdkDisplay* gd = gdk_display_get_default())
			if (GdkSeat* st = gdk_display_get_default_seat(gd)) gdk_seat_ungrab(st);
	})), rs, [](gpointer d, GClosure*) { auto* s = static_cast<RegSel*>(d); if (s->snap) g_object_unref(s->snap); delete s; }, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(ov);
	if (GdkWindow* gw = gtk_widget_get_window(ov)) {
		if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "crosshair")) { gdk_window_set_cursor(gw, cur); g_object_unref(cur); }
		if (GdkSeat* st = gdk_display_get_default_seat(gdk_window_get_display(gw)))
			gdk_seat_grab(st, gw, GDK_SEAT_CAPABILITY_ALL, TRUE, nullptr, nullptr, nullptr, nullptr);
	}
}

static GtkWidget* make_panel_mnem_item(GtkWidget* menu, const char* raw_lbl) {
	std::string raw = raw_lbl ? raw_lbl : "";
	while (!raw.empty() && raw.front() == ' ') raw.erase(0, 1);
	std::string s;
	for (char c : raw) { if (c == '_') s += "__"; else s += c; }
	if (!s.empty() && menu) {
		auto* used = static_cast<std::unordered_set<char>*>(g_object_get_data(G_OBJECT(menu), "used_mnem"));
		if (!used) {
			used = new std::unordered_set<char>();
			g_object_set_data_full(G_OBJECT(menu), "used_mnem", used, [](gpointer d) { delete static_cast<std::unordered_set<char>*>(d); });
		}
		bool placed = false;
		for (size_t i = 0; i < s.size() && !placed; ++i) {
			if ((i == 0 || s[i - 1] == ' ') && g_ascii_isalnum(s[i])) {
				char k = static_cast<char>(g_ascii_tolower(s[i]));
				if (!used->count(k)) { used->insert(k); s.insert(i, 1, '_'); placed = true; }
			}
		}
		for (size_t i = 0; i < s.size() && !placed; ++i) {
			if (g_ascii_isalnum(s[i])) {
				char k = static_cast<char>(g_ascii_tolower(s[i]));
				if (!used->count(k)) { used->insert(k); s.insert(i, 1, '_'); placed = true; }
			}
		}
	}
	GtkWidget* item = gtk_menu_item_new_with_mnemonic(s.c_str());
	if (GtkWidget* lbl = gtk_bin_get_child(GTK_BIN(item)); GTK_IS_LABEL(lbl)) {
		gchar* mk = g_markup_escape_text(s.c_str(), -1);
		gtk_label_set_markup_with_mnemonic(GTK_LABEL(lbl), mk);
		g_free(mk);
	}
	return item;
}

static GtkWidget* g_active_panel_popup = nullptr;
static void rebuild_panel_widgets(PanelRuntime* pr);

static std::string norm_app_token(std::string s) {
	s = to_lower(std::move(s));
	for (char& c : s) if (c == '-' || c == '_') c = ' ';
	return s;
}

static bool pin_matches_wm_class(const char* qcmd, const char* qname, const char* qicon, const std::string& raw_wcls) {
	std::string wcls = norm_app_token(raw_wcls);
	if (wcls.empty()) return false;
	std::string raw_c = qcmd ? qcmd : "";
	if (size_t amp = raw_c.find("||"); amp != std::string::npos) raw_c.resize(amp);
	while (!raw_c.empty() && raw_c.front() == ' ') raw_c.erase(0, 1);
	if (size_t sp = raw_c.find(' '); sp != std::string::npos) raw_c.resize(sp);
	if (size_t sl = raw_c.rfind('/'); sl != std::string::npos) raw_c = raw_c.substr(sl + 1);
	std::string cmd_k = norm_app_token(raw_c);
	std::string name_k = norm_app_token(qname ? qname : "");
	std::string icon_k = norm_app_token(qicon ? qicon : "");
	auto hit_cls = [&](const std::string& k) {
		return k.size() >= 4 && (wcls.find(k) != std::string::npos || (wcls.size() >= 4 && k.find(wcls) != std::string::npos));
	};
	bool is_tpp = (cmd_k.find("thunar") != std::string::npos &&
		(wcls.find("thunarcpp") != std::string::npos || wcls.find("thunar cpp") != std::string::npos || wcls == "thunar"));
	bool is_web = (cmd_k == "x www browser" || cmd_k == "www browser" || cmd_k == "web browser" || name_k == "web browser") &&
		(wcls.find("firefox") != std::string::npos || wcls.find("chrom") != std::string::npos ||
		 wcls.find("brave") != std::string::npos || wcls.find("edge") != std::string::npos ||
		 wcls.find("opera") != std::string::npos || wcls.find("vivaldi") != std::string::npos);
	bool is_term = (cmd_k.find("terminal") != std::string::npos || cmd_k == "konsole" || name_k == "terminal") &&
		(wcls.find("terminal") != std::string::npos || wcls == "konsole" || wcls == "qterminal" ||
		 wcls == "alacritty" || wcls == "kitty" || wcls == "wezterm" || wcls == "tilix" ||
		 wcls == "terminator" || wcls == "kgx" || wcls == "foot" || wcls == "xterm" || wcls == "urxvt" ||
		 wcls == "ptyxis" || wcls == "sakura" || wcls == "lxterminal");
	return is_tpp || is_web || is_term || hit_cls(cmd_k) || (!name_k.empty() && wcls == name_k) || hit_cls(icon_k);
}

static std::vector<PanelRuntime::TrackedWin> find_running_windows_for_pin(PanelRuntime* pr, const char* qcmd, const char* qname, const char* qicon) {
	std::vector<PanelRuntime::TrackedWin> out;
	if (!pr) return out;
	bool want_dv = (qcmd && std::strstr(qcmd, "-driveview") != nullptr);
	bool want_trash = (qcmd && std::strstr(qcmd, "trash:///") != nullptr);
	for (const auto& tw : pr->all_tracked_wins) {
		if (!pin_matches_wm_class(qcmd, qname, qicon, tw.wm_class)) continue;
		if (tw.wm_class.find("thunar") != std::string::npos) {
			bool is_comp = (tw.title == "Computer" || tw.title.rfind("Computer - ", 0) == 0);
			bool is_tr = (tw.title == "Trash" || tw.title.rfind("Trash - ", 0) == 0);
			if (want_dv != is_comp) continue;
			if (want_trash != is_tr) continue;
		}
		out.push_back(tw);
	}
	return out;
}

static void show_hidden_wifi_dialog(GtkWindow* parent) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Connect to Hidden Wi-Fi", parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Connect", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget* gr = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(gr), 8); gtk_grid_set_column_spacing(GTK_GRID(gr), 10);
	gtk_container_set_border_width(GTK_CONTAINER(gr), 12);
	GtkWidget* ssid_e = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(ssid_e), "Network Name (SSID)");
	gtk_entry_set_activates_default(GTK_ENTRY(ssid_e), TRUE);
	GtkWidget* sec_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sec_cb), "WPA / WPA2 / WPA3 Personal");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sec_cb), "None (Open Network)");
	gtk_combo_box_set_active(GTK_COMBO_BOX(sec_cb), 0);
	GtkWidget* pw_e = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw_e), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(pw_e), TRUE);
	g_signal_connect(sec_cb, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer e) {
		gtk_widget_set_sensitive(GTK_WIDGET(e), gtk_combo_box_get_active(cb) == 0);
	}), pw_e);
	gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Network SSID:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(gr), ssid_e, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Security:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gr), sec_cb, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(gr), gtk_label_new("Password:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(gr), pw_e, 1, 2, 1, 1);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), gr, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string ss = gtk_entry_get_text(GTK_ENTRY(ssid_e));
		std::string pw = gtk_entry_get_text(GTK_ENTRY(pw_e));
		bool open_net = (gtk_combo_box_get_active(GTK_COMBO_BOX(sec_cb)) == 1);
		if (!ss.empty()) {
			gchar *qs = g_shell_quote(ss.c_str()), *qp = g_shell_quote(pw.c_str());
			std::string cmd = (open_net || pw.empty())
				? (std::string("nmcli dev wifi connect ") + qs + " hidden yes")
				: (std::string("nmcli dev wifi connect ") + qs + " password " + qp + " hidden yes");
			g_free(qs); g_free(qp);
			spawn_detached_cmd(cmd);
			if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "Connecting to hidden network " + ss + "...");
		}
	}
	gtk_widget_destroy(dlg);
}

static void show_wifi_connection_editor(GtkWindow*, const std::string& ssid, bool is_saved) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		("Edit Wi-Fi Connection: " + ssid).c_str(), nullptr,
		static_cast<GtkDialogFlags>(0),
		"_Cancel", GTK_RESPONSE_CANCEL, "_Save & Connect", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget* forget_btn = is_saved ? gtk_dialog_add_button(GTK_DIALOG(dlg), "_Forget", 2) : nullptr;
	if (forget_btn) gtk_style_context_add_class(gtk_widget_get_style_context(forget_btn), "destructive-action");

	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

	GtkWidget* pw_ent = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw_ent), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(pw_ent), TRUE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(pw_ent), is_saved ? "(Unchanged if blank)" : "Enter Wi-Fi Password");
	GtkWidget* show_pw = gtk_check_button_new_with_label("Show password");
	g_signal_connect(show_pw, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer e) {
		gtk_entry_set_visibility(GTK_ENTRY(e), gtk_toggle_button_get_active(b));
	}), pw_ent);
	GtkWidget* qr_btn = gtk_button_new_with_label("Show QR Code");
	auto* qr_ctx = new std::pair<std::string, GtkWidget*>(ssid, pw_ent);
	g_object_set_data_full(G_OBJECT(dlg), "qr_ctx", qr_ctx, [](gpointer d) { delete static_cast<std::pair<std::string, GtkWidget*>*>(d); });
	g_signal_connect(qr_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* x = static_cast<std::pair<std::string, GtkWidget*>*>(d);
		if (!([]() { gchar* p = g_find_program_in_path("qrencode"); bool ok = (p != nullptr); g_free(p); return ok; })()) {
			GtkWidget* md = gtk_message_dialog_new(nullptr, static_cast<GtkDialogFlags>(0),
				GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "Install 'qrencode' (e.g. sudo apt install qrencode) to generate Wi-Fi QR codes.");
			gtk_window_set_position(GTK_WINDOW(md), GTK_WIN_POS_CENTER);
	g_signal_connect(md, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	gtk_widget_show_all(md); return;
		}
		auto esc_qr = [](const std::string& s) {
			std::string o;
			for (char c : s) { if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') o += '\\'; o += c; }
			return o;
		};
		std::string pw = gtk_entry_get_text(GTK_ENTRY(x->second));
		std::string payload = pw.empty() ? ("WIFI:T:nopass;S:" + esc_qr(x->first) + ";;")
		                                 : ("WIFI:T:WPA;S:" + esc_qr(x->first) + ";P:" + esc_qr(pw) + ";;");
		std::string tmp = std::string(g_get_tmp_dir()) + "/tpp_wifi_qr_" + std::to_string(getpid()) + ".png";
		gchar *qp = g_shell_quote(payload.c_str()), *qt = g_shell_quote(tmp.c_str());
		std::string cmd = std::string("qrencode -s 7 -m 2 -o ") + qt + " -- " + qp;
		g_free(qp); g_free(qt);
		g_spawn_command_line_sync(cmd.c_str(), nullptr, nullptr, nullptr, nullptr);
		GdkPixbuf* pb = gdk_pixbuf_new_from_file(tmp.c_str(), nullptr);
		unlink(tmp.c_str());
		if (!pb) return;
		GtkWidget* qd = gtk_dialog_new_with_buttons(("Wi-Fi QR: " + x->first).c_str(), nullptr,
		static_cast<GtkDialogFlags>(0), "_Close", GTK_RESPONSE_CLOSE, nullptr);
		GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
		gtk_container_set_border_width(GTK_CONTAINER(vb), 14);
		gtk_box_pack_start(GTK_BOX(vb), gtk_image_new_from_pixbuf(pb), FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vb), gtk_label_new(("Scan with your phone to join \"" + x->first + "\"").c_str()), FALSE, FALSE, 0);
		g_object_unref(pb);
		gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(qd))), vb, TRUE, TRUE, 0);
		gtk_widget_show_all(qd); gtk_window_set_position(GTK_WINDOW(qd), GTK_WIN_POS_CENTER);
	g_signal_connect(qd, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	gtk_widget_show_all(qd);
	})), qr_ctx);

	GtkWidget* auto_chk = gtk_check_button_new_with_label("Connect automatically with priority");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_chk), TRUE);

	GtkWidget* ip_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ip_cb), "Automatic (DHCP)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ip_cb), "Manual (Static IP)");
	gtk_combo_box_set_active(GTK_COMBO_BOX(ip_cb), 0);

	GtkWidget* addr_ent = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(addr_ent), "e.g. 192.168.1.50/24");
	GtkWidget* gw_ent = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(gw_ent), "e.g. 192.168.1.1");
	GtkWidget* dns_ent = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(dns_ent), "e.g. 1.1.1.1, 8.8.8.8");

	struct WifiLoadCtx {
		std::atomic<bool> alive{true};
		GtkWidget *auto_chk, *ip_cb, *addr_ent, *gw_ent, *dns_ent, *pw_ent;
		std::string raw_out;
	};
	auto wctx = std::make_shared<WifiLoadCtx>();
	wctx->auto_chk = auto_chk; wctx->ip_cb = ip_cb; wctx->addr_ent = addr_ent;
	wctx->gw_ent = gw_ent; wctx->dns_ent = dns_ent; wctx->pw_ent = pw_ent;
	if (is_saved) {
		gchar* qs = g_shell_quote(ssid.c_str());
		std::string qcmd = std::string("if command -v timeout >/dev/null 2>&1; then timeout 0.8 nmcli; else nmcli; fi -t -f connection.autoconnect,ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns,802-11-wireless-security.psk connection show --show-secrets ") + qs;
		g_free(qs);
		std::thread([wctx, qcmd]() {
			gchar* out = nullptr;
			if (g_spawn_command_line_sync(qcmd.c_str(), &out, nullptr, nullptr, nullptr) && out) wctx->raw_out = out;
			g_free(out);
			auto* holder = new std::shared_ptr<WifiLoadCtx>(wctx);
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				std::unique_ptr<std::shared_ptr<WifiLoadCtx>> h(static_cast<std::shared_ptr<WifiLoadCtx>*>(d));
				auto& c = *h;
				if (!c->alive.load() || c->raw_out.empty()) return G_SOURCE_REMOVE;
				std::istringstream iss(c->raw_out); std::string ln;
				while (std::getline(iss, ln)) {
					size_t col = ln.find(':'); if (col == std::string::npos) continue;
					std::string k = ln.substr(0, col), v;
					for (size_t idx = col + 1; idx < ln.size(); ++idx) {
						if (ln[idx] == '\\' && idx + 1 < ln.size()) v += ln[++idx];
						else if (ln[idx] != '\r' && ln[idx] != '\n') v += ln[idx];
					}
					if (k == "connection.autoconnect") gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->auto_chk), v == "yes");
					else if (k == "ipv4.method") gtk_combo_box_set_active(GTK_COMBO_BOX(c->ip_cb), v == "manual" ? 1 : 0);
					else if (k == "ipv4.addresses" && !v.empty()) gtk_entry_set_text(GTK_ENTRY(c->addr_ent), v.c_str());
					else if (k == "ipv4.gateway" && !v.empty()) gtk_entry_set_text(GTK_ENTRY(c->gw_ent), v.c_str());
					else if (k == "ipv4.dns" && !v.empty()) gtk_entry_set_text(GTK_ENTRY(c->dns_ent), v.c_str());
					else if (k == "802-11-wireless-security.psk" && !v.empty()) gtk_entry_set_text(GTK_ENTRY(c->pw_ent), v.c_str());
				}
				return G_SOURCE_REMOVE;
			}, holder);
		}).detach();
	}

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Wi-Fi Password:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), pw_ent, 1, 0, 1, 1);
	GtkWidget* pw_opt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(pw_opt_row), show_pw, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(pw_opt_row), qr_btn, FALSE, FALSE, 0);
	gtk_grid_attach(GTK_GRID(grid), pw_opt_row, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), auto_chk, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("IPv4 Method:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ip_cb, 1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("IPv4 Address/CIDR:"), 0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), addr_ent, 1, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Gateway:"), 0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gw_ent, 1, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("DNS Servers:"), 0, 6, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), dns_ent, 1, 6, 1, 1);

	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
	gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_widget_show_all(dlg);
	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	wctx->alive.store(false);
	gchar* qs = g_shell_quote(ssid.c_str());
	if (resp == 2 && is_saved) {
		spawn_detached_cmd(std::string("nmcli connection delete ") + qs);
	} else if (resp == GTK_RESPONSE_ACCEPT) {
		std::string pw = gtk_entry_get_text(GTK_ENTRY(pw_ent));
		std::string addr = gtk_entry_get_text(GTK_ENTRY(addr_ent));
		std::string gw = gtk_entry_get_text(GTK_ENTRY(gw_ent));
		std::string dns = gtk_entry_get_text(GTK_ENTRY(dns_ent));
		bool is_man = (gtk_combo_box_get_active(GTK_COMBO_BOX(ip_cb)) == 1);
		bool is_auto = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(auto_chk));
		gchar *qpw = g_shell_quote(pw.c_str()), *qad = g_shell_quote(addr.c_str()), *qgw = g_shell_quote(gw.c_str()), *qdn = g_shell_quote(dns.c_str());
		std::string cmd;
		if (!is_saved) {
			cmd = pw.empty() ? (std::string("nmcli dev wifi connect ") + qs + "; ") : (std::string("nmcli dev wifi connect ") + qs + " password " + qpw + "; ");
		}
		cmd += std::string("nmcli connection modify ") + qs + " connection.autoconnect " + (is_auto ? "yes" : "no");
		if (!pw.empty() && is_saved) cmd += std::string(" 802-11-wireless-security.key-mgmt wpa-psk 802-11-wireless-security.psk ") + qpw;
		if (is_man && !addr.empty()) {
			cmd += std::string(" ipv4.method manual ipv4.addresses ") + qad;
			if (!gw.empty()) cmd += std::string(" ipv4.gateway ") + qgw;
		} else {
			cmd += " ipv4.method auto ipv4.addresses '' ipv4.gateway ''";
		}
		if (!dns.empty()) cmd += std::string(" ipv4.dns ") + qdn + " ipv4.ignore-auto-dns yes";
		else cmd += " ipv4.dns '' ipv4.ignore-auto-dns no";
		cmd += std::string(" && nmcli connection up ") + qs;
		g_free(qpw); g_free(qad); g_free(qgw); g_free(qdn);
		spawn_detached_cmd(cmd);
	}
	g_free(qs);
	gtk_widget_destroy(dlg);
}

static void update_task_icon_geometry(GtkWidget* bw, GtkWidget* tp, int wx, int wy, int w, int h) {
	Window tw = static_cast<Window>(reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(bw), "x11_win")));
	GdkDisplay* g = gdk_display_get_default();
	if (!tw || !GTK_IS_WINDOW(tp) || !gtk_widget_get_realized(tp) || !g || !GDK_IS_X11_DISPLAY(g)) return;
	int bx = 0, by = 0;
	gtk_widget_translate_coordinates(bw, tp, 0, 0, &bx, &by);
	long geom[4] = { wx + bx, wy + by, std::max(1, w), std::max(1, h) };
	uint64_t sig = (static_cast<uint64_t>(static_cast<uint16_t>(geom[0])) << 48)
	             | (static_cast<uint64_t>(static_cast<uint16_t>(geom[1])) << 32)
	             | (static_cast<uint64_t>(static_cast<uint16_t>(geom[2])) << 16)
	             | static_cast<uint64_t>(static_cast<uint16_t>(geom[3]));
	if (reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(bw), "geom_sig")) == static_cast<uintptr_t>(sig)) return;
	g_object_set_data(G_OBJECT(bw), "geom_sig", reinterpret_cast<gpointer>(static_cast<uintptr_t>(sig)));
	gdk_x11_display_error_trap_push(g);
	Display* dp = gdk_x11_display_get_xdisplay(g);
	static Display* g_dpy = nullptr; static Atom a_geom = None;
	if (g_dpy != dp) { g_dpy = dp; a_geom = XInternAtom(dp, "_NET_WM_ICON_GEOMETRY", False); }
	XChangeProperty(dp, tw, a_geom, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(geom), 4);
	gdk_x11_display_error_trap_pop_ignored(g);
}

static gboolean handle_taskbar_wheel_scroll(GdkEventScroll* ev, const std::vector<Window>* group_subset = nullptr) {
	if (!g_panel || !g_panel->cfg.wheel_switch_windows || g_panel->all_tracked_wins.empty()) return FALSE;
	int step = 0;
	if (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) step = -1;
	else if (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) step = 1;
	else if (ev->direction == GDK_SCROLL_SMOOTH) {
		double d = (std::abs(ev->delta_y) >= std::abs(ev->delta_x)) ? ev->delta_y : ev->delta_x;
		if (d <= -0.25) step = -1;
		else if (d >= 0.25) step = 1;
	}
	if (step == 0) return FALSE;
	static guint64 last_wheel_us = 0;
	guint64 now_us = g_get_monotonic_time();
	if (now_us - last_wheel_us < 130000ULL) return TRUE;
	last_wheel_us = now_us;
	std::vector<Window> wins;
	if (group_subset && group_subset->size() > 1) {
		wins = *group_subset;
	} else {
		for (Window ow : g_panel->task_order)
			for (const auto& tw : g_panel->all_tracked_wins) if (tw.w == ow) { wins.push_back(ow); break; }
		for (const auto& tw : g_panel->all_tracked_wins)
			if (std::find(wins.begin(), wins.end(), tw.w) == wins.end()) wins.push_back(tw.w);
	}
	if (wins.empty()) return FALSE;
	size_t cur = 0;
	for (size_t i = 0; i < wins.size(); ++i) if (wins[i] == g_panel->last_active_win) { cur = i; break; }
	Window target = wins[(cur + wins.size() + step) % wins.size()];
	if (target != g_panel->last_active_win || wins.size() == 1) x11_activate_or_min_window(target);
	return TRUE;
}

static void close_active_panel_popup();
static void refresh_window_buttons(PanelRuntime* pr, bool force = false) {
	if (!pr || !pr->task_box) return;
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	static Display* cached_dpy = nullptr;
	static Atom a_list = None, a_act = None, a_name = None, a_utf8 = None, a_type = None, a_desk = None, a_dock = None, a_state = None, a_skip = None, a_cur_d = None, a_wm_d = None;
	if (cached_dpy != dpy) {
		cached_dpy = dpy;
		a_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
		a_act = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
		a_name = XInternAtom(dpy, "_NET_WM_NAME", False);
		a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
		a_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
		a_desk = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
		a_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
		a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
		a_skip = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
		a_cur_d = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
		a_wm_d = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
	}

	Window active_w = None;
	unsigned long cur_desk = 0;
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	if (XGetWindowProperty(dpy, root, a_act, 0, 1, False, XA_WINDOW, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) active_w = *reinterpret_cast<Window*>(data);
	}
	if (data) { XFree(data); data = nullptr; }
	if (XGetWindowProperty(dpy, root, a_cur_d, 0, 1, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) cur_desk = *reinterpret_cast<unsigned long*>(data);
	}
	if (data) { XFree(data); data = nullptr; }
	if (XGetWindowProperty(dpy, root, a_list, 0, 256, False, XA_WINDOW, &actual, &fmt, &n, &after, &data) == Success && data) {
		pr->all_tracked_wins.clear();
		Window* wins = reinterpret_cast<Window*>(data);
		struct TaskEntry { Window w; std::string title; std::string wm_class; bool urgent; };
		std::vector<TaskEntry> items;
		auto& wcls_cache = pr->wcls_cache;
		for (unsigned long i = 0; i < n; ++i) {
			Window w = wins[i];
			unsigned char* tdata = nullptr; unsigned long tn = 0; bool skip = false;
			if (XGetWindowProperty(dpy, w, a_type, 0, 8, False, XA_ATOM, &actual, &fmt, &tn, &after, &tdata) == Success && tdata) {
				Atom* ats = reinterpret_cast<Atom*>(tdata);
				for (unsigned long k = 0; k < tn; ++k) if (ats[k] == a_desk || ats[k] == a_dock) skip = true;
				XFree(tdata);
			}
			if (!skip && XGetWindowProperty(dpy, w, a_state, 0, 16, False, XA_ATOM, &actual, &fmt, &tn, &after, &tdata) == Success && tdata) {
				Atom* sts = reinterpret_cast<Atom*>(tdata);
				for (unsigned long k = 0; k < tn; ++k) if (sts[k] == a_skip) skip = true;
				XFree(tdata);
			}
			bool other_desk = false;
			if (!skip && XGetWindowProperty(dpy, w, a_wm_d, 0, 1, False, XA_CARDINAL, &actual, &fmt, &tn, &after, &tdata) == Success && tdata) {
				if (tn > 0) {
					unsigned long wd = *reinterpret_cast<unsigned long*>(tdata);
					if (wd != 0xFFFFFFFFUL && wd != cur_desk) other_desk = true;
				}
				XFree(tdata);
			}
			if (skip) continue;
			std::string title = "Window";
			unsigned char* ndata = nullptr;
			if (XGetWindowProperty(dpy, w, a_name, 0, 128, False, a_utf8, &actual, &fmt, &tn, &after, &ndata) == Success && ndata) {
				if (tn > 0) title = reinterpret_cast<char*>(ndata);
				XFree(ndata);
			}
			std::string wcls;
			if (auto wit = wcls_cache.find(w); wit != wcls_cache.end()) {
				wcls = wit->second;
			} else {
				unsigned char* cdata = nullptr;
				if (XGetWindowProperty(dpy, w, XA_WM_CLASS, 0, 64, False, XA_STRING, &actual, &fmt, &tn, &after, &cdata) == Success && cdata) {
					if (tn > 0) {
						const char* s0 = reinterpret_cast<const char*>(cdata);
						size_t l0 = strnlen(s0, tn);
						wcls = to_lower((l0 + 1 < tn && s0[l0 + 1]) ? std::string(s0 + l0 + 1, strnlen(s0 + l0 + 1, tn - l0 - 1)) : std::string(s0, l0));
					}
					XFree(cdata);
				}
				if (wcls_cache.size() > 256) wcls_cache.clear();
				if (!wcls.empty()) wcls_cache[w] = wcls;
			}
			bool is_urg = false;
			if (XWMHints* wmh = XGetWMHints(dpy, w)) {
				is_urg = (wmh->flags & XUrgencyHint) != 0;
				XFree(wmh);
			}
			if (!pr->prop_watched_wins.count(w)) {
				pr->prop_watched_wins.insert(w);
				XWindowAttributes wattr{};
				if (XGetWindowAttributes(dpy, w, &wattr))
					XSelectInput(dpy, w, wattr.your_event_mask | PropertyChangeMask);
			}
			pr->all_tracked_wins.push_back({w, title, wcls});
			if (!other_desk) items.push_back({w, std::move(title), std::move(wcls), is_urg});
		}
		XFree(data);
		pr->last_active_win = active_w;
		std::unordered_set<Window> alive_wins;
		for (const auto& it : pr->all_tracked_wins) alive_wins.insert(it.w);
		pr->task_order.erase(std::remove_if(pr->task_order.begin(), pr->task_order.end(), [&](Window w) { return !alive_wins.count(w); }), pr->task_order.end());
		auto& icache = x11_win_icon_cache();
		for (auto it = icache.begin(); it != icache.end(); ) {
			if (!alive_wins.count(static_cast<Window>(it->first >> 16))) {
				if (it->second) g_object_unref(it->second);
				it = icache.erase(it);
			} else ++it;
		}
		for (auto it = wcls_cache.begin(); it != wcls_cache.end(); ) {
			if (!alive_wins.count(it->first)) it = wcls_cache.erase(it);
			else ++it;
		}
		for (auto it = pr->prop_watched_wins.begin(); it != pr->prop_watched_wins.end(); ) {
			if (!alive_wins.count(*it)) it = pr->prop_watched_wins.erase(it);
			else ++it;
		}
		if (pr->prop_watched_wins.size() > 512) pr->prop_watched_wins.clear();
		if (wcls_cache.size() > 512) { wcls_cache.clear(); wcls_cache.rehash(0); }
		for (const auto& it : items) {
			if (std::find(pr->task_order.begin(), pr->task_order.end(), it.w) == pr->task_order.end()) pr->task_order.push_back(it.w);
		}
		std::sort(items.begin(), items.end(), [&](const TaskEntry& a, const TaskEntry& b) {
			auto ia = std::find(pr->task_order.begin(), pr->task_order.end(), a.w);
			auto ib = std::find(pr->task_order.begin(), pr->task_order.end(), b.w);
			return ia < ib;
		});
		bool do_group = (pr->cfg.window_grouping == "always");
		GdkRectangle live_wa = get_primary_monitor_rect(false);
		bool vert_p = (pr->cfg.position == "left" || pr->cfg.position == "right");
		int pan_span = vert_p ? live_wa.height : live_wa.width;
		int used_other = 0;
		GtkWidget* task_sc = pr->task_box ? gtk_widget_get_parent(pr->task_box) : nullptr;
		if (pr->box && GTK_IS_BOX(pr->box)) {
			GList* bch = gtk_container_get_children(GTK_CONTAINER(pr->box));
			for (GList* l = bch; l; l = l->next) {
				GtkWidget* cw = GTK_WIDGET(l->data);
				if (cw == task_sc || !gtk_widget_get_visible(cw)) continue;
				gboolean exp = FALSE, fill = FALSE; guint pad = 0; GtkPackType pt = GTK_PACK_START;
				gtk_box_query_child_packing(GTK_BOX(pr->box), cw, &exp, &fill, &pad, &pt);
				if (exp) continue;
				int mw = 0, nw = 0;
				if (vert_p) gtk_widget_get_preferred_height(cw, &mw, &nw);
				else gtk_widget_get_preferred_width(cw, &mw, &nw);
				int item_s = std::max(mw, nw);
				if (item_s <= 0) item_s = vert_p ? gtk_widget_get_allocated_height(cw) : gtk_widget_get_allocated_width(cw);
				used_other += std::max(0, item_s) + 4 + static_cast<int>(pad) * 2;
			}
			g_list_free(bch);
		}
		int real_rem = std::max(48, pan_span - used_other - 8);
		int avail = pr->cfg.win11_style ? std::min(real_rem, std::clamp(live_wa.width / 2, 220, std::max(460, live_wa.width / 2))) : real_rem;
		bool icon_only_tasks = vert_p || pr->cfg.hide_window_titles;
		if (pr->cfg.window_grouping == "full" && items.size() > 1) {
			std::unordered_set<std::string> uniq_cls;
			for (const auto& it : items) uniq_cls.insert(it.wm_class.empty() ? ("win:" + std::to_string(it.w)) : it.wm_class);
			bool can_reduce = (uniq_cls.size() < items.size());
			int per_btn = vert_p ? (pr->cfg.size + 4) : (icon_only_tasks ? (pr->cfg.size + 10) : 84);
			do_group = can_reduce && (static_cast<int>(items.size()) * per_btn > avail);
		}
		struct GroupMeta { std::vector<PanelRuntime::TrackedWin> wins; std::string app_name; };
		std::unordered_map<Window, GroupMeta> grp_map;
		if (do_group) {
			std::vector<TaskEntry> grouped;
			std::unordered_map<std::string, size_t> gidx;
			for (const auto& it : items) {
				std::string gk = it.wm_class.empty() ? ("win:" + std::to_string(it.w)) : it.wm_class;
				auto fit = gidx.find(gk);
				if (fit == gidx.end()) {
					size_t idx = grouped.size();
					gidx[gk] = idx;
					grouped.push_back(it);
					std::string an = it.wm_class;
					if (an.find("thunar") != std::string::npos) an = "Thunar++";
					else if (!an.empty()) an[0] = static_cast<char>(g_ascii_toupper(an[0]));
					else an = it.title;
					grp_map[it.w] = {{{it.w, it.title, it.wm_class}}, std::move(an)};
				} else {
					TaskEntry& rep = grouped[fit->second];
					Window old_rep = rep.w;
					auto& gm = grp_map[old_rep];
					if (it.w == active_w) rep.w = it.w;
					if (it.urgent) rep.urgent = true;
					gm.wins.push_back({it.w, it.title, it.wm_class});
					if (rep.w != old_rep) {
						GroupMeta moved = std::move(gm);
						grp_map.erase(old_rep);
						grp_map[rep.w] = std::move(moved);
					}
				}
			}
			for (auto& rep : grouped) {
				const auto& gm = grp_map[rep.w];
				if (gm.wins.size() > 1) rep.title = gm.app_name + " (" + std::to_string(gm.wins.size()) + ")";
			}
			items = std::move(grouped);
		}
		std::unordered_map<std::string, int> cls_totals, cls_idx;
		for (const auto& it : items) if (!it.wm_class.empty()) cls_totals[it.wm_class]++;
		std::vector<int> inst_num(items.size(), 0);
		for (size_t i = 0; i < items.size(); ++i) {
			if (!items[i].wm_class.empty() && cls_totals[items[i].wm_class] > 1)
				inst_num[i] = ++cls_idx[items[i].wm_class];
		}
		std::string list_sig = do_group ? "G|" : "U|";
		for (size_t i = 0; i < items.size(); ++i) {
			size_t gcnt = (do_group && grp_map.count(items[i].w)) ? grp_map[items[i].w].wins.size() : 1;
			list_sig += std::to_string(items[i].w) + ":" + std::to_string(inst_num[i]) + ":" + std::to_string(gcnt) + (items[i].urgent ? "!" : "") + ";";
		}
		if (!force && list_sig == pr->last_task_sig) {
			GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->task_box));
			size_t idx = 0;
			for (GList* l = ch; l && idx < items.size(); l = l->next, ++idx) {
				if (!GTK_IS_BUTTON(l->data)) continue;
				GtkWidget* b = GTK_WIDGET(l->data);
				bool want = (items[idx].w == active_w);
				GtkStyleContext* sc = gtk_widget_get_style_context(b);
				if (want) {
					gtk_style_context_add_class(sc, "tpp-task-active");
					gtk_style_context_remove_class(sc, "tpp-task-urgent");
				} else {
					gtk_style_context_remove_class(sc, "tpp-task-active");
					if (items[idx].urgent) gtk_style_context_add_class(sc, "tpp-task-urgent");
					else gtk_style_context_remove_class(sc, "tpp-task-urgent");
				}
				std::string dt = (inst_num[idx] > 0) ? ("#" + std::to_string(inst_num[idx]) + " " + items[idx].title) : items[idx].title;
				g_object_set_data_full(G_OBJECT(b), "win_title", g_strdup(items[idx].title.c_str()), g_free);
				g_object_set_data(G_OBJECT(b), "inst_num", GINT_TO_POINTER(inst_num[idx]));
				struct TaskData { Window w; std::string wm_class; std::vector<PanelRuntime::TrackedWin> group_wins; };
				auto* td_ptr = static_cast<TaskData*>(g_object_get_data(G_OBJECT(b), "task_data"));
				if (auto git = grp_map.find(items[idx].w); git != grp_map.end() && git->second.wins.size() > 1) {
					if (td_ptr) { td_ptr->w = items[idx].w; td_ptr->group_wins = git->second.wins; }
					auto* gxids = new std::vector<uintptr_t>();
					gxids->reserve(git->second.wins.size());
					for (const auto& gw : git->second.wins) gxids->push_back(static_cast<uintptr_t>(gw.w));
					g_object_set_data_full(G_OBJECT(b), "group_xids", gxids, +[](gpointer d) { delete static_cast<std::vector<uintptr_t>*>(d); });
				} else {
					if (td_ptr) { td_ptr->w = items[idx].w; td_ptr->group_wins.clear(); }
					g_object_set_data(G_OBJECT(b), "group_xids", nullptr);
				}
				if (!unity_service::has_button_progress(b)) gtk_widget_set_tooltip_text(b, dt.c_str());
				if (GtkWidget* bh = gtk_bin_get_child(GTK_BIN(b)); bh && GTK_IS_CONTAINER(bh)) {
					GList* bc = gtk_container_get_children(GTK_CONTAINER(bh));
					for (GList* c = bc; c; c = c->next)
						if (GTK_IS_LABEL(c->data) && g_object_get_data(G_OBJECT(c->data), "is_title_lbl")) gtk_label_set_text(GTK_LABEL(c->data), dt.c_str());
					g_list_free(bc);
				}
			}
			g_list_free(ch);
			if (pr->quick_box && GTK_IS_CONTAINER(pr->quick_box)) {
				GList* qch = gtk_container_get_children(GTK_CONTAINER(pr->quick_box));
				for (GList* l = qch; l; l = l->next) {
					GtkWidget* qb = GTK_WIDGET(l->data);
					auto wins = find_running_windows_for_pin(pr,
						static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qcmd")),
						static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qname")),
						static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qicon")));
					gtk_widget_set_visible(qb, wins.empty());
				}
				g_list_free(qch);
			}
			gdk_x11_display_error_trap_pop_ignored(gd);
			return;
		}
		pr->last_task_sig = std::move(list_sig);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->task_box));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		GtkIconTheme* itheme = gtk_icon_theme_get_default();
		for (const auto& kv : items) {
			Window w = kv.w; const std::string& title = kv.title;
			bool is_act = (w == active_w);
			GtkWidget* btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
			GtkStyleContext* bsc = gtk_widget_get_style_context(btn);
			gtk_style_context_add_class(bsc, "tpp-task-btn");
			if (is_act) gtk_style_context_add_class(bsc, "tpp-task-active");
			if (kv.urgent && !is_act) gtk_style_context_add_class(bsc, "tpp-task-urgent");
			GtkWidget* bh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
			GtkWidget* wico = nullptr;
			int tico_sz = std::clamp(pr->cfg.size - ((pr->cfg.win11_style && pr->cfg.hide_window_titles) ? 12 : 14), 16, 44);
			if (GdkPixbuf* xpb = x11_get_window_icon(dpy, w, tico_sz)) { wico = gtk_image_new_from_pixbuf(xpb); g_object_unref(xpb); }
			else {
				static std::unordered_map<std::string, std::string> cls_ico_cache;
				auto cit = cls_ico_cache.find(kv.wm_class);
				if (cit == cls_ico_cache.end()) {
					std::string resolved = "application-x-executable";
					if (kv.wm_class.find("thunar") != std::string::npos)
						resolved = gtk_icon_theme_has_icon(itheme, "system-file-manager") ? "system-file-manager" : "folder";
					else if (!kv.wm_class.empty() && gtk_icon_theme_has_icon(itheme, kv.wm_class.c_str()))
						resolved = kv.wm_class;
					if (cls_ico_cache.size() > 128) { cls_ico_cache.clear(); cls_ico_cache.rehash(0); }
					cit = cls_ico_cache.emplace(kv.wm_class, std::move(resolved)).first;
				}
				wico = gtk_image_new_from_icon_name(cit->second.c_str(), GTK_ICON_SIZE_MENU);
				gtk_image_set_pixel_size(GTK_IMAGE(wico), tico_sz);
			}
			gtk_box_pack_start(GTK_BOX(bh), wico, FALSE, FALSE, 0);
			int inum = inst_num[&kv - items.data()];
			gtk_widget_set_tooltip_text(btn, (inum > 0 ? ("#" + std::to_string(inum) + " " + title) : title).c_str());
			g_object_set_data(G_OBJECT(btn), "inst_num", GINT_TO_POINTER(inum));
			int slot_w = std::clamp(avail / std::max<int>(1, static_cast<int>(items.size())) - 4, 34, std::clamp(live_wa.width / 8, 96, 180));
			bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right") || pr->cfg.hide_window_titles || (slot_w < 54);
			if (!vert) {
				std::string disp_t = (inst_num[&kv - items.data()] > 0) ? ("#" + std::to_string(inst_num[&kv - items.data()]) + " " + title) : title;
				GtkWidget* lbl = gtk_label_new(disp_t.c_str());
				gtk_label_set_max_width_chars(GTK_LABEL(lbl), std::clamp((slot_w - tico_sz - 14) / 7, 4, 24));
				gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
				g_object_set_data(G_OBJECT(lbl), "is_title_lbl", GINT_TO_POINTER(1));
				gtk_box_pack_start(GTK_BOX(bh), lbl, TRUE, TRUE, 0);
			}
			gtk_container_add(GTK_CONTAINER(btn), bh);
			g_object_set_data(G_OBJECT(btn), "x11_win", reinterpret_cast<gpointer>(static_cast<uintptr_t>(w)));
			g_object_set_data_full(G_OBJECT(btn), "wm_cls", g_strdup(kv.wm_class.c_str()), g_free);
			g_object_set_data_full(G_OBJECT(btn), "win_title", g_strdup(kv.title.c_str()), g_free);
			unity_service::attach_task_button(btn);
			struct TaskData { Window w; std::string wm_class; std::vector<PanelRuntime::TrackedWin> group_wins; };
			std::vector<PanelRuntime::TrackedWin> gwins;
			if (auto git = grp_map.find(w); git != grp_map.end() && git->second.wins.size() > 1) {
				gwins = git->second.wins;
				auto* gxids = new std::vector<uintptr_t>();
				gxids->reserve(gwins.size());
				for (const auto& gw : gwins) gxids->push_back(static_cast<uintptr_t>(gw.w));
				g_object_set_data_full(G_OBJECT(btn), "group_xids", gxids, +[](gpointer d) { delete static_cast<std::vector<uintptr_t>*>(d); });
				if (vert) {
					GtkWidget* bl = gtk_label_new(std::to_string(gwins.size()).c_str());
					gtk_box_pack_start(GTK_BOX(bh), bl, FALSE, FALSE, 1);
				}
			}
			auto* td = new TaskData{w, kv.wm_class, std::move(gwins)};
			g_object_set_data_full(G_OBJECT(btn), "task_data", td, [](gpointer d) { delete static_cast<TaskData*>(d); });
			g_signal_connect(btn, "button-press-event", G_CALLBACK((+[](GtkWidget* bw, GdkEventButton* ev, gpointer d) -> gboolean {
				auto* t = static_cast<TaskData*>(d);
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
					GdkDisplay* gd = gdk_display_get_default();
					if (gd && GDK_IS_X11_DISPLAY(gd)) {
						gdk_x11_display_error_trap_push(gd);
						Display* dpy = gdk_x11_display_get_xdisplay(gd);
						XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = t->w;
						xev.xclient.message_type = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
						xev.xclient.format = 32; xev.xclient.data.l[0] = CurrentTime; xev.xclient.data.l[1] = 2;
						XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
						XFlush(dpy);
						gdk_x11_display_error_trap_pop_ignored(gd);
					}
					g_timeout_add(180, +[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
					return TRUE;
				}
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
					GtkWidget* m = create_self_unreffing_menu();
					auto add_w = [&](const char* lbl, int op) {
						GtkWidget* it = make_panel_mnem_item(m, lbl);
						auto* ctx = new std::pair<Window, int>(t->w, op);
						g_signal_connect_data(it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							auto* c = static_cast<std::pair<Window, int>*>(p);
							GdkDisplay* gd = gdk_display_get_default();
							if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
							gdk_x11_display_error_trap_push(gd);
							Display* dpy = gdk_x11_display_get_xdisplay(gd);
							auto wm = [&](const char* a, long l0, long l1=0, long l2=0) {
								XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = c->first;
								xev.xclient.message_type = XInternAtom(dpy, a, False);
								xev.xclient.format = 32; xev.xclient.data.l[0] = l0; xev.xclient.data.l[1] = l1; xev.xclient.data.l[2] = l2;
								XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev); XFlush(dpy);
							};
							if (c->second == 1) XIconifyWindow(dpy, c->first, DefaultScreen(dpy));
							else if (c->second == 2) wm("_NET_WM_STATE", 2, XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False), XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False));
							else if (c->second == 3) wm("_NET_WM_STATE", 2, XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False));
							else if (c->second == 4) {
								Window target_w = c->first;
								g_idle_add(+[](gpointer wp) -> gboolean {
									Window tw = static_cast<Window>(reinterpret_cast<uintptr_t>(wp));
									if (GdkDisplay* g = gdk_display_get_default(); g && GDK_IS_X11_DISPLAY(g)) {
										gdk_x11_display_error_trap_push(g);
										Display* dp = gdk_x11_display_get_xdisplay(g);
										XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = tw;
										xev.xclient.message_type = XInternAtom(dp, "_NET_CLOSE_WINDOW", False);
										xev.xclient.format = 32; xev.xclient.data.l[0] = CurrentTime; xev.xclient.data.l[1] = 2;
										XSendEvent(dp, DefaultRootWindow(dp), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
										XFlush(dp);
										gdk_x11_display_error_trap_pop_ignored(g);
									}
									g_timeout_add(180, +[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
									return G_SOURCE_REMOVE;
								}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(target_w)));
							}
							XFlush(dpy);
							gdk_x11_display_error_trap_pop_ignored(gd);
							if (c->second != 4) g_timeout_add(180, +[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
						})), ctx, [](gpointer p, GClosure*) { delete static_cast<std::pair<Window, int>*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
					};
					add_w(tr("Minimize"), 1); add_w("Maximize / Restore", 2); add_w(tr("Always on Top"), 3);
					if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
						Display* dp = gdk_x11_display_get_xdisplay(gd);
						Window rt = DefaultRootWindow(dp);
						Atom act; int fmt; unsigned long nn, af; unsigned char* dt = nullptr;
						long ndesk = 4; unsigned long cur_wd = 0xFFFFFFFFUL;
						if (XGetWindowProperty(dp, rt, XInternAtom(dp, "_NET_NUMBER_OF_DESKTOPS", False), 0, 1, False, XA_CARDINAL, &act, &fmt, &nn, &af, &dt) == Success && dt) {
							if (nn > 0) ndesk = std::clamp(*reinterpret_cast<long*>(dt), 1L, 16L);
							XFree(dt); dt = nullptr;
						}
						if (XGetWindowProperty(dp, t->w, XInternAtom(dp, "_NET_WM_DESKTOP", False), 0, 1, False, XA_CARDINAL, &act, &fmt, &nn, &af, &dt) == Success && dt) {
							if (nn > 0) cur_wd = *reinterpret_cast<unsigned long*>(dt);
							XFree(dt); dt = nullptr;
						}
						std::vector<std::string> dnames;
						if (XGetWindowProperty(dp, rt, XInternAtom(dp, "_NET_DESKTOP_NAMES", False), 0, 512, False, XInternAtom(dp, "UTF8_STRING", False), &act, &fmt, &nn, &af, &dt) == Success && dt) {
							const char* p0 = reinterpret_cast<const char*>(dt);
							for (unsigned long off = 0; off < nn; ) {
								size_t len = strnlen(p0 + off, nn - off);
								dnames.emplace_back(p0 + off, len);
								off += len + 1;
							}
							XFree(dt);
						}
						GtkWidget* sub = gtk_menu_new();
						auto add_desk_dest = [&](const std::string& lbl, long target_d) {
							GtkWidget* di = gtk_menu_item_new_with_label(lbl.c_str());
							auto* ctx = new std::pair<Window, long>(t->w, target_d);
							g_signal_connect_data(di, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
								auto* c = static_cast<std::pair<Window, long>*>(p);
								if (GdkDisplay* g = gdk_display_get_default(); g && GDK_IS_X11_DISPLAY(g)) {
									gdk_x11_display_error_trap_push(g);
									Display* d = gdk_x11_display_get_xdisplay(g);
									XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = c->first;
									ev.xclient.message_type = XInternAtom(d, "_NET_WM_DESKTOP", False);
									ev.xclient.format = 32; ev.xclient.data.l[0] = c->second; ev.xclient.data.l[1] = 2;
									XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
									XFlush(d); gdk_x11_display_error_trap_pop_ignored(g);
								}
								g_timeout_add(90, +[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
							})), ctx, [](gpointer p, GClosure*){ delete static_cast<std::pair<Window, long>*>(p); }, static_cast<GConnectFlags>(0));
							gtk_menu_shell_append(GTK_MENU_SHELL(sub), di);
						};
						for (long di = 0; di < ndesk; ++di) {
							std::string dn = (static_cast<size_t>(di) < dnames.size() && !dnames[di].empty()) ? dnames[di] : ("Desktop " + std::to_string(di + 1));
							add_desk_dest((cur_wd == static_cast<unsigned long>(di) ? "✓ " : "    ") + dn, di);
						}
						gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
						add_desk_dest(std::string(cur_wd == 0xFFFFFFFFUL ? "✓ " : "    ") + "All Desktops", static_cast<long>(0xFFFFFFFFUL));
						GtkWidget* send_it = make_panel_mnem_item(m, "Send to");
						gtk_menu_item_set_submenu(GTK_MENU_ITEM(send_it), sub);
						gtk_menu_shell_append(GTK_MENU_SHELL(m), send_it);
					}
					if (g_panel && !t->wm_class.empty()) {
						std::string spec;
						auto installed_win = load_installed_apps();
						const AppDesktopItem* best_ap = nullptr;
						std::string raw_uri;
						if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
							Display* dp = gdk_x11_display_get_xdisplay(gd);
							raw_uri = x11_utils::get_string_prop(dp, t->w, XInternAtom(dp, "_TPP_LAUNCH_URI", False));
						}
						bool is_comp_win = (raw_uri.rfind("computer:///", 0) == 0);
						if (t->wm_class.find("thunar") != std::string::npos) {
							const char* wt = static_cast<const char*>(g_object_get_data(G_OBJECT(bw), "win_title"));
							std::string ttl = wt ? wt : "";
							if (size_t suf = ttl.rfind(" - Thunar++"); suf != std::string::npos) ttl.resize(suf);
							if (is_comp_win) spec = "Computer;computer;thunarcpp -driveview";
							else if (!raw_uri.empty() && raw_uri != g_get_home_dir()) {
								std::string clean_u = raw_uri;
								while (clean_u.size() > 1 && clean_u.back() == '/') clean_u.pop_back();
								std::string lbl = (raw_uri == "trash:///") ? "Trash"
								                : (clean_u == "/" ? "File System" : fs::path(clean_u).filename().string());
								if (lbl.empty()) lbl = ttl.empty() ? raw_uri : ttl;
								const char* ico = "folder";
								if (raw_uri == "trash:///") ico = "user-trash";
								else if (clean_u == "/") ico = "drive-harddisk";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP)) ico = "user-desktop";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD)) ico = "folder-download";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS)) ico = "folder-documents";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_PICTURES)) ico = "folder-pictures";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_MUSIC)) ico = "folder-music";
								else if (clean_u == g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS)) ico = "folder-videos";
								gchar* qu = g_shell_quote(raw_uri.c_str());
								spec = lbl + ";" + ico + ";thunarcpp " + (qu ? qu : raw_uri);
								g_free(qu);
							} else {
								std::string hbn = fs::path(g_get_home_dir()).filename().string();
								spec = (hbn.empty() ? "Home" : hbn) + ";system-file-manager;thunarcpp";
							}
						} else {
							const char* matched_term = nullptr;
							for (const char* tb : {"xfce4-terminal","ptyxis","konsole","gnome-terminal","kgx","mate-terminal","qterminal","sakura","kitty","alacritty","wezterm","lxterminal","tilix","terminator","foot","urxvt","xterm"}) {
								if (t->wm_class.find(tb) != std::string::npos) { matched_term = tb; break; }
							}
							std::string proc_bin;
							if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
								Display* dp = gdk_x11_display_get_xdisplay(gd);
								unsigned long pid = 0;
								if (x11_utils::get_cardinal_prop(dp, t->w, XInternAtom(dp, "_NET_WM_PID", False), pid) && pid > 0) {
									std::ifstream cf("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
									std::getline(cf, proc_bin, '\0');
								}
							}
							std::string pbase = to_lower(fs::path(proc_bin).filename().string());
							for (const auto& ap : installed_win) {
								std::string elow = to_lower(ap.exec);
								if (elow.find(" -e ") != std::string::npos || elow.find(" -x ") != std::string::npos) continue;
								std::string ebin = to_lower(fs::path(elow.substr(0, elow.find(' '))).filename().string());
								if ((!pbase.empty() && ebin == pbase) || (!t->wm_class.empty() && ebin == to_lower(t->wm_class))) { best_ap = &ap; break; }
								if (!best_ap && ((!ap.wm_class.empty() && norm_app_token(ap.wm_class) == norm_app_token(t->wm_class)) ||
								    norm_app_token(ap.name) == norm_app_token(t->wm_class))) best_ap = &ap;
							}
							if (matched_term) {
								const AppDesktopItem* term_ap = nullptr;
								for (const auto& ap : installed_win) {
									std::string elow = to_lower(ap.exec);
									if (elow.find(" -e ") != std::string::npos || elow.find(" -x ") != std::string::npos) continue;
									if (elow.find(matched_term) == std::string::npos && to_lower(ap.name) != "terminal") continue;
									bool has_nw = false;
									for (const auto& ea : ap.extra_actions) if (to_lower(ea.first).find("new") != std::string::npos) has_nw = true;
									if (!term_ap || has_nw) term_ap = &ap;
									if (has_nw) break;
								}
								if (term_ap) best_ap = term_ap;
								spec = best_ap ? (best_ap->name + ";" + best_ap->icon + ";" + best_ap->exec)
								               : (std::string("Terminal;utilities-terminal;") + matched_term);
							} else if (best_ap) spec = best_ap->name + ";" + best_ap->icon + ";" + best_ap->exec;
							if (spec.empty()) {
								bool use_bin = (!proc_bin.empty() && proc_bin.rfind("/snap/", 0) != 0 && proc_bin.rfind("/tmp/.mount_", 0) != 0);
								std::string run_cmd = use_bin ? ("\"" + proc_bin + "\"") : t->wm_class;
								spec = t->wm_class + ";" + t->wm_class + ";" + run_cmd;
							}
						}
						auto& qa = g_panel->cfg.quick_apps;
						bool pinned = (std::find(qa.begin(), qa.end(), spec) != qa.end());
						std::string launch_cmd = (best_ap && !best_ap->new_win_exec.empty()) ? best_ap->new_win_exec : "";
						for (const char* tb : {"xfce4-terminal","ptyxis","konsole","gnome-terminal","kgx","mate-terminal","qterminal","sakura","kitty","alacritty","wezterm","lxterminal","tilix","terminator","foot","urxvt","xterm"}) {
							if (t->wm_class.find(tb) != std::string::npos) {
								if (std::strcmp(tb, "xfce4-terminal") == 0 && has_program_in_path("xfce4-terminal")) {
									launch_cmd = xfce4_terminal_launch_prefix();
								}
								else
									launch_cmd = has_program_in_path(tb) ? std::string(tb) : detect_default_terminal_cmd();
								break;
							}
						}
						if (launch_cmd.empty()) {
							if (size_t s1 = spec.find(';'); s1 != std::string::npos) {
								if (size_t s2 = spec.find(';', s1 + 1); s2 != std::string::npos) launch_cmd = spec.substr(s2 + 1);
							}
							std::string clow = to_lower(launch_cmd);
							if (clow.find("--new-window") == std::string::npos && clow.find(" -n") == std::string::npos && clow.find("--window") == std::string::npos) {
								for (const char* b : {"chrome","chromium","brave","vivaldi","edge","opera","firefox","librewolf","waterfox","code","codium"})
									if (clow.find(b) != std::string::npos) { launch_cmd += " --new-window"; break; }
								if (clow.find("mate-terminal") != std::string::npos)
									launch_cmd += " --window";
								else if (clow.find("thunar") != std::string::npos && clow.find("thunarcpp") == std::string::npos && clow.find("thunar-cpp") == std::string::npos)
									launch_cmd += " -n";
							}
						}
						GtkWidget* pit = make_panel_mnem_item(m, pinned ? "Unpin from Panel" : "Pin to Panel");
						auto* sp_copy = new std::string(std::move(spec));
						g_signal_connect_data(pit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							std::string sp = *static_cast<std::string*>(p);
							if (!g_panel) return;
							auto& q = g_panel->cfg.quick_apps;
							auto it = std::find(q.begin(), q.end(), sp);
							bool added = (it == q.end());
							if (!added) q.erase(it); else q.push_back(sp);
							g_panel->cfg.save(); g_active_panel_popup = nullptr;
							std::string aname = sp.substr(0, sp.find(';'));
							if (g_panel->app) show_desktop_osd(g_panel->app,
								(added ? "Pinned " : "Unpinned ") + aname +
								(added ? " to Panel (shows when closed)" : " from Panel"));
							g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
						})), sp_copy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), pit);
						bool has_new_action = false;
						if (best_ap && !best_ap->extra_actions.empty()) {
							for (const auto& act : best_ap->extra_actions) {
								if (to_lower(act.first).find("new") != std::string::npos) has_new_action = true;
								GtkWidget* ait = gtk_menu_item_new_with_label(act.first.c_str());
								std::string fixed_act = act.second;
									if (fixed_act == "xfce4-terminal" || fixed_act == "/usr/bin/xfce4-terminal") {
										fixed_act = xfce4_terminal_launch_prefix();
									}
									auto* acmd = new std::string(std::move(fixed_act));
								g_signal_connect_data(ait, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
									spawn_detached_cmd(*static_cast<std::string*>(p));
								})), acmd, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
								gtk_menu_shell_append(GTK_MENU_SHELL(m), ait);
							}
						}
						if (!has_new_action && !launch_cmd.empty()) {
							GtkWidget* nit = make_panel_mnem_item(m, "New Window");
							auto* cmd_copy = new std::string(std::move(launch_cmd));
							g_signal_connect_data(nit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
								spawn_detached_cmd(*static_cast<std::string*>(p));
							})), cmd_copy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
							gtk_menu_shell_append(GTK_MENU_SHELL(m), nit);
						}
					}
					gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
					if (t->group_wins.size() > 1) {
						std::string ca_lbl = "Close All Windows (" + std::to_string(t->group_wins.size()) + ")";
						GtkWidget* ca_it = gtk_menu_item_new_with_label(ca_lbl.c_str());
						auto* gwins_copy = new std::vector<PanelRuntime::TrackedWin>(t->group_wins);
						g_signal_connect_data(ca_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							auto* vec = static_cast<std::vector<PanelRuntime::TrackedWin>*>(p);
							if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
								gdk_x11_display_error_trap_push(gd);
								Display* dpy = gdk_x11_display_get_xdisplay(gd);
								Atom a_cl = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
								for (const auto& gw : *vec) {
									XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = gw.w;
									xev.xclient.message_type = a_cl; xev.xclient.format = 32; xev.xclient.data.l[0] = CurrentTime; xev.xclient.data.l[1] = 2;
									XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
								}
								XFlush(dpy);
								gdk_x11_display_error_trap_pop_ignored(gd);
							}
							g_timeout_add(180, +[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
						})), gwins_copy, [](gpointer p, GClosure*){ delete static_cast<std::vector<PanelRuntime::TrackedWin>*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), ca_it);
					}
					add_w("Close", 4);
					gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev);
					return TRUE;
				}
				return FALSE;
			})), td);
			gtk_widget_add_events(btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(btn, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
				auto* t = static_cast<TaskData*>(d);
				if (t->group_wins.size() > 1) {
					std::vector<Window> gw;
					for (const auto& item : t->group_wins) gw.push_back(item.w);
					return handle_taskbar_wheel_scroll(ev, &gw);
				}
				return handle_taskbar_wheel_scroll(ev, nullptr);
			})), td);
			g_signal_connect(btn, "clicked", G_CALLBACK((+[](GtkButton* bw, gpointer d) {
				static guint64 last_task_click_us = 0;
				guint64 now_us = g_get_monotonic_time();
				if (now_us - last_task_click_us < 160000ULL) return;
				last_task_click_us = now_us;
				close_active_panel_popup();
				auto* t = static_cast<TaskData*>(d);
				if (t->group_wins.size() <= 1) { x11_activate_or_min_window(t->w); return; }
				GtkWidget* menu = create_self_unreffing_menu();
				for (size_t i = 0; i < t->group_wins.size(); ++i) {
					const auto& gw = t->group_wins[i];
					std::string lbl = (g_panel && gw.w == g_panel->last_active_win ? "✓ " : "    ") + gw.title;
					GtkWidget* it = gtk_menu_item_new_with_label(lbl.c_str());
					g_signal_connect(it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer wp) {
						x11_activate_or_min_window(static_cast<Window>(reinterpret_cast<uintptr_t>(wp)));
					})), reinterpret_cast<gpointer>(static_cast<uintptr_t>(gw.w)));
					gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
				}
				gtk_widget_show_all(menu);
				bool is_top = (g_panel && g_panel->cfg.position == "top");
				if (GTK_IS_WIDGET(bw) && gtk_widget_get_mapped(GTK_WIDGET(bw)) && gtk_widget_get_window(GTK_WIDGET(bw)))
					gtk_menu_popup_at_widget(GTK_MENU(menu), GTK_WIDGET(bw),
						is_top ? GDK_GRAVITY_SOUTH_WEST : GDK_GRAVITY_NORTH_WEST,
						is_top ? GDK_GRAVITY_NORTH_WEST : GDK_GRAVITY_SOUTH_WEST, nullptr);
				else safe_popup_menu_at_pointer(menu, nullptr);
			})), td);
			static const GtkTargetEntry task_dnd[] = {
				{ const_cast<gchar*>("tpp-task-btn"), GTK_TARGET_SAME_APP, 1 },
				{ const_cast<gchar*>("text/uri-list"), 0, 2 }
			};
			gtk_drag_source_set(btn, GDK_BUTTON1_MASK, task_dnd, 1, GDK_ACTION_MOVE);
			gtk_drag_source_set_icon_name(btn, (!kv.wm_class.empty() && gtk_icon_theme_has_icon(itheme, kv.wm_class.c_str())) ? kv.wm_class.c_str() : "application-x-executable");
			gtk_drag_dest_set(btn, GTK_DEST_DEFAULT_DROP, task_dnd, 2, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
			g_signal_connect(btn, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint time, gpointer d) -> gboolean {
				gtk_style_context_add_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
				GdkAtom target = gtk_drag_dest_find_target(w, ctx, nullptr);
				if (target == gdk_atom_intern_static_string("text/uri-list")) {
					if (!g_object_get_data(G_OBJECT(w), "hover_raise_tid")) {
						Window win_id = static_cast<TaskData*>(d)->w;
						struct HoverRaise { GtkWidget* w; Window win; };
						auto* hr = new HoverRaise{w, win_id};
						guint tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 450, +[](gpointer p) -> gboolean {
							auto* h = static_cast<HoverRaise*>(p);
							g_object_steal_data(G_OBJECT(h->w), "hover_raise_tid");
							if (!g_panel || g_panel->last_active_win != h->win) x11_activate_or_min_window(h->win);
							return G_SOURCE_REMOVE;
						}, hr, [](gpointer p){ delete static_cast<HoverRaise*>(p); });
						g_object_set_data_full(G_OBJECT(w), "hover_raise_tid", GUINT_TO_POINTER(tid), [](gpointer p){ if (p) g_source_remove(GPOINTER_TO_UINT(p)); });
					}
					gdk_drag_status(ctx, static_cast<GdkDragAction>(0), time);
					return TRUE;
				}
				gdk_drag_status(ctx, GDK_ACTION_MOVE, time);
				return TRUE;
			})), td);
			g_signal_connect(btn, "drag-leave", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, guint, gpointer) {
				gtk_style_context_remove_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
				g_object_set_data(G_OBJECT(w), "hover_raise_tid", nullptr);
			})), nullptr);
			g_signal_connect(btn, "drag-drop", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint time, gpointer) -> gboolean {
				gtk_drag_get_data(w, ctx, gdk_atom_intern_static_string("tpp-task-btn"), time);
				return TRUE;
			})), nullptr);
			g_signal_connect(btn, "drag-data-get", G_CALLBACK((+[](GtkWidget*, GdkDragContext*, GtkSelectionData* sel, guint, guint, gpointer d) {
				Window src_w = static_cast<TaskData*>(d)->w;
				gtk_selection_data_set(sel, gdk_atom_intern_static_string("tpp-task-btn"), 8, reinterpret_cast<const guchar*>(&src_w), sizeof(Window));
			})), td);
			g_signal_connect(btn, "drag-data-received", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel, guint, guint time, gpointer d) {
				gtk_style_context_remove_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
				if (g_panel && gtk_selection_data_get_length(sel) == sizeof(Window)) {
					Window src_w = *reinterpret_cast<const Window*>(gtk_selection_data_get_data(sel));
					Window dst_w = static_cast<TaskData*>(d)->w;
					auto& ord = g_panel->task_order;
					auto it_s = std::find(ord.begin(), ord.end(), src_w);
					auto it_d = std::find(ord.begin(), ord.end(), dst_w);
					if (it_s != ord.end() && it_d != ord.end() && src_w != dst_w) {
						ord.erase(it_s);
						it_d = std::find(ord.begin(), ord.end(), dst_w);
						ord.insert(it_d, src_w);
						gtk_drag_finish(ctx, TRUE, FALSE, time);
						g_idle_add(+[](gpointer)->gboolean{ if(g_panel) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, nullptr);
						return;
					}
				}
				gtk_drag_finish(ctx, FALSE, FALSE, time);
			})), td);
			g_signal_connect(btn, "drag-end", G_CALLBACK(+[](GtkWidget*, GdkDragContext*, gpointer) {
				if (!g_panel || !g_panel->task_box) return;
				GList* ch = gtk_container_get_children(GTK_CONTAINER(g_panel->task_box));
				for (GList* l = ch; l; l = l->next)
					gtk_style_context_remove_class(gtk_widget_get_style_context(GTK_WIDGET(l->data)), "tpp-dnd-guide");
				g_list_free(ch);
			}), nullptr);
			g_signal_connect(btn, "size-allocate", G_CALLBACK((+[](GtkWidget* bw, GdkRectangle* al, gpointer) {
				GtkWidget* tp = gtk_widget_get_toplevel(bw);
				if (!GTK_IS_WINDOW(tp)) return;
				int wx = 0, wy = 0; gtk_window_get_position(GTK_WINDOW(tp), &wx, &wy);
				update_task_icon_geometry(bw, tp, wx, wy, al->width, al->height);
			})), nullptr);
			bool stretch_btn = false;
			if (!vert) gtk_widget_set_size_request(btn, slot_w, -1);
			gtk_box_pack_start(GTK_BOX(pr->task_box), btn, stretch_btn, stretch_btn, 1);
		}

	}
	if (pr->quick_box && GTK_IS_CONTAINER(pr->quick_box)) {
		GList* qch = gtk_container_get_children(GTK_CONTAINER(pr->quick_box));
		for (GList* l = qch; l; l = l->next) {
			GtkWidget* qb = GTK_WIDGET(l->data);
			auto wins = find_running_windows_for_pin(pr,
				static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qcmd")),
				static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qname")),
				static_cast<const char*>(g_object_get_data(G_OBJECT(qb), "qicon")));
			gtk_widget_set_visible(qb, wins.empty());
		}
		g_list_free(qch);
	}
	GList* tchildren = gtk_container_get_children(GTK_CONTAINER(pr->task_box));
	bool has_tasks = (tchildren != nullptr);
	g_list_free(tchildren);
	gtk_widget_show_all(pr->task_box);
	if (GtkWidget* tsc_p = gtk_widget_get_parent(pr->task_box)) {
		gtk_widget_set_no_show_all(tsc_p, FALSE);
		gtk_widget_show(tsc_p);
		gtk_widget_queue_resize(tsc_p);
	}
	if (pr->box) gtk_widget_queue_resize(pr->box);
	if (has_tasks)
	if (GtkWidget* top = gtk_widget_get_toplevel(pr->task_box); GTK_IS_WINDOW(top) && gtk_widget_get_realized(top)) {
		int wx = 0, wy = 0;
		gtk_window_get_position(GTK_WINDOW(top), &wx, &wy);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->task_box));
		for (GList* l = ch; l; l = l->next) {
			GtkAllocation al{}; gtk_widget_get_allocation(GTK_WIDGET(l->data), &al);
			update_task_icon_geometry(GTK_WIDGET(l->data), top, wx, wy, al.width, al.height);
		}
		g_list_free(ch);
	}
	gdk_x11_display_error_trap_pop_ignored(gd);
}

static void close_active_panel_popup();
static void schedule_panel_autohide_check(PanelRuntime* p);
static void close_active_panel_popup() {
	window_snap_service::popup_busy_ref() = false;
	if (g_active_panel_popup && GTK_IS_WIDGET(g_active_panel_popup)) {
		if (g_panel && g_panel->start_pop == g_active_panel_popup) clear_installed_apps_cache();
		gtk_widget_hide(g_active_panel_popup);
	}
	g_active_panel_popup = nullptr;
	if (g_panel && g_panel->cfg.autohide) schedule_panel_autohide_check(g_panel);
}

static void reposition_panel_popup_window(GtkWidget* popup_win) {
	if (!popup_win || !GTK_IS_WINDOW(popup_win) || !gtk_widget_get_visible(popup_win)) return;
	gtk_window_resize(GTK_WINDOW(popup_win), 1, 1);
	int pw_w = 0, pw_h = 0, nat_w = 0, nat_h = 0;
	gtk_widget_get_preferred_width(popup_win, &pw_w, &nat_w);
	gtk_widget_get_preferred_height(popup_win, &pw_h, &nat_h);
	pw_w = std::max({160, pw_w, nat_w});
	pw_h = std::max({80, pw_h, nat_h});
	GdkRectangle mon_g = get_primary_monitor_rect(false);
	std::string pos = g_panel ? g_panel->cfg.position : "bottom";
	int psz = g_panel ? g_panel->cfg.size : 34;
	int px = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "target_px"));
	int py = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(popup_win), "target_py"));
	px = std::clamp(px, mon_g.x, std::max(mon_g.x, mon_g.x + mon_g.width - pw_w));
	if (pos == "top") py = mon_g.y + psz;
	else if (pos == "left") { px = mon_g.x + psz; py = std::clamp(py, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h)); }
	else if (pos == "right") { px = mon_g.x + mon_g.width - psz - pw_w; py = std::clamp(py, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h)); }
	else py = std::max(mon_g.y, mon_g.y + mon_g.height - psz - pw_h);
	g_object_set_data(G_OBJECT(popup_win), "target_px", GINT_TO_POINTER(px));
	g_object_set_data(G_OBJECT(popup_win), "target_py", GINT_TO_POINTER(py));
	gtk_window_move(GTK_WINDOW(popup_win), px, py);
	if (GdkWindow* gw = gtk_widget_get_window(popup_win)) gdk_window_move(gw, px, py);
}

static void toggle_panel_popup_window(GtkWidget* btn, GtkWidget* popup_win) {
	if (!btn || !popup_win || !GTK_IS_WIDGET(popup_win)) return;
	if (g_active_panel_popup && g_active_panel_popup != popup_win) {
		close_active_panel_popup();
	}
	if (gtk_widget_get_visible(popup_win)) { gtk_widget_hide(popup_win); g_active_panel_popup = nullptr; window_snap_service::popup_busy_ref() = false; return; }
	g_active_panel_popup = popup_win;
	window_snap_service::popup_busy_ref() = true;
	GtkWidget* top = gtk_widget_get_toplevel(btn);
	int wx = 0, wy = 0, bx = 0, by = 0;
	if (GTK_IS_WINDOW(top)) {
		gtk_window_get_position(GTK_WINDOW(top), &wx, &wy);
		gtk_widget_translate_coordinates(btn, top, 0, 0, &bx, &by);
	}
	GtkAllocation ba{};
	gtk_widget_get_allocation(btn, &ba);
	gtk_widget_realize(popup_win);
	int pw_w = 0, pw_h = 0, nat_w = 0, nat_h = 0;
	gtk_widget_get_preferred_width(popup_win, &pw_w, &nat_w);
	gtk_widget_get_preferred_height(popup_win, &pw_h, &nat_h);
	pw_w = std::max({160, pw_w, nat_w}); pw_h = std::max({80, pw_h, nat_h});
	GdkRectangle mon_g = get_primary_monitor_rect(false);
	std::string pos = g_panel ? g_panel->cfg.position : "bottom";
	int psz = g_panel ? g_panel->cfg.size : std::max(24, ba.height);
	bool is_start_pop = gtk_style_context_has_class(gtk_widget_get_style_context(popup_win), "tpp-start-pop");
	bool center_w11 = (g_panel && g_panel->cfg.win11_style && is_start_pop);
	int px = center_w11 ? (mon_g.x + (mon_g.width - pw_w) / 2) : std::clamp(wx + bx, mon_g.x, std::max(mon_g.x, mon_g.x + mon_g.width - pw_w));
	int py = (pos == "top")
		? (mon_g.y + psz)
		: std::max(mon_g.y, mon_g.y + mon_g.height - psz - pw_h);
	if (pos == "left") {
		px = mon_g.x + psz;
		py = center_w11 ? (mon_g.y + (mon_g.height - pw_h) / 2) : std::clamp(wy + by, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h));
	} else if (pos == "right") {
		px = mon_g.x + mon_g.width - psz - pw_w;
		py = center_w11 ? (mon_g.y + (mon_g.height - pw_h) / 2) : std::clamp(wy + by, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h));
	}
	g_object_set_data(G_OBJECT(popup_win), "target_px", GINT_TO_POINTER(px));
	g_object_set_data(G_OBJECT(popup_win), "target_py", GINT_TO_POINTER(py));
	gtk_window_set_gravity(GTK_WINDOW(popup_win), GDK_GRAVITY_STATIC);
	gtk_window_move(GTK_WINDOW(popup_win), px, py);
	if (GdkWindow* gw = gtk_widget_get_window(popup_win)) gdk_window_move(gw, px, py);
	gtk_window_set_keep_above(GTK_WINDOW(popup_win), TRUE);
	gtk_widget_show_all(popup_win);
	gtk_window_present_with_time(GTK_WINDOW(popup_win), GDK_CURRENT_TIME);
}

static GtkWidget* make_panel_popup_window(GtkWidget* child) {
	GtkWidget* pw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_decorated(GTK_WINDOW(pw), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pw), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(pw), TRUE);
	gtk_window_set_type_hint(GTK_WINDOW(pw), GDK_WINDOW_TYPE_HINT_POPUP_MENU);
	gtk_window_set_keep_above(GTK_WINDOW(pw), TRUE);
	g_signal_connect(pw, "realize", G_CALLBACK((+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w)) {
			gdk_window_set_decorations(gw, static_cast<GdkWMDecoration>(0));
		}
	})), nullptr);
	gtk_style_context_add_class(gtk_widget_get_style_context(pw), "tpp-panel");
	GtkWidget* frame = gtk_frame_new(nullptr);
	gtk_container_add(GTK_CONTAINER(frame), child);
	gtk_container_add(GTK_CONTAINER(pw), frame);
	g_signal_connect(pw, "destroy", G_CALLBACK((+[](GtkWidget* w, gpointer) {
		if (g_active_panel_popup == w) g_active_panel_popup = nullptr;
	})), nullptr);
	g_signal_connect(pw, "focus-out-event", G_CALLBACK((+[](GtkWidget* w, GdkEventFocus*, gpointer) -> gboolean {
		if (g_object_get_data(G_OBJECT(w), "ctx_menu_open") != nullptr) return FALSE;
		if (g_active_panel_popup == w) g_active_panel_popup = nullptr;
		if (g_panel && g_panel->start_pop == w) {
			g_panel->start_last_hidden_us = g_get_monotonic_time();
			clear_installed_apps_cache();
		}
		gtk_widget_hide(w);
		if (g_panel && g_panel->cfg.autohide) schedule_panel_autohide_check(g_panel);
		return FALSE;
	})), nullptr);
	g_signal_connect(pw, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) {
			if (GtkWidget* se = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(w), "search_ent")); GTK_IS_ENTRY(se)) {
				const char* txt = gtk_entry_get_text(GTK_ENTRY(se));
				if (txt && *txt) { gtk_entry_set_text(GTK_ENTRY(se), ""); gtk_widget_grab_focus(se); return TRUE; }
			}
		}
		if (ev->keyval == GDK_KEY_Escape || ev->keyval == GDK_KEY_Super_L || ev->keyval == GDK_KEY_Super_R) {
			if (g_active_panel_popup == w) g_active_panel_popup = nullptr;
			if (g_panel && g_panel->start_pop == w) {
				g_panel->super_armed = false;
				g_panel->start_last_hidden_us = g_get_monotonic_time();
			}
			gtk_widget_hide(w);
			return TRUE;
		}
		return FALSE;
	})), nullptr);
	return pw;
}

extern std::atomic<guint64> g_vol_cache_ts;
extern std::atomic<int> g_cached_mic_pct;
extern std::atomic<bool> g_cached_vol_muted;
extern std::atomic<bool> g_cached_mic_muted;
extern std::atomic<guint64> g_mic_cache_ts;
static void update_volume_button(PanelRuntime* pr, bool notify_osd);

struct BtAudioDevice {
	std::string mac;
	std::string name;
	bool connected = false;
};

static bool query_bluetooth_radio_enabled();

static std::vector<BtAudioDevice> query_paired_bt_audio_devices() {
	std::vector<BtAudioDevice> out;
	if (!query_bluetooth_radio_enabled()) return out;
	const gchar* cmd = R"SH(export LC_ALL=C
pactl list cards 2>/dev/null | awk '
function flush_c(){ if(is_bt && mac!=""){ printf "%s\t1\t%s\n",mac,(desc!=""?desc:mac) } is_bt=0; mac=""; desc="" }
/^Card #/{flush_c()}
/^[[:space:]]*Name:[[:space:]]*bluez_card\./{is_bt=1; sub(/^[[:space:]]*Name:[[:space:]]*bluez_card\./,""); gsub(/_/ ,":"); mac=$0}
/device\.description =/{sub(/^.*= "/,""); sub(/"$/,""); desc=$0}
/device\.alias =/{if(desc==""){sub(/^.*= "/,""); sub(/"$/,""); desc=$0}}
END{flush_c()}'
if command -v bluetoothctl >/dev/null 2>&1; then
  BT_CMD="bluetoothctl"; command -v timeout >/dev/null 2>&1 && BT_CMD="timeout 0.6 bluetoothctl"
  devs=$($BT_CMD devices Paired 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g' | grep -E '^[[:space:]]*Device ')
  [ -z "$devs" ] && devs=$($BT_CMD devices 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g' | grep -E '^[[:space:]]*Device ')
  printf '%s\n' "$devs" | while read -r _ mac name; do
    [ -z "$mac" ] && continue
    info=$($BT_CMD info "$mac" 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g')
    printf '%s' "$info" | grep -qiE '0000110b|0000111e|00001108|Audio Sink|Handsfree|Headset|audio-headset|audio-headphones|audio-card' || continue
    conn=$(printf '%s' "$info" | awk '/^[[:space:]]*Connected:/{print ($2=="yes"?1:0); exit}')
    printf '%s\t%s\t%s\n' "$mac" "${conn:-0}" "$name"
  done
fi)SH";
	gchar* raw = nullptr;
	gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
	if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &raw, nullptr, nullptr, nullptr) && raw) {
		std::istringstream iss(raw); std::string ln;
		while (std::getline(iss, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			size_t t1 = ln.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : ln.find('\t', t1 + 1);
			if (t2 == std::string::npos) continue;
			std::string mac = ln.substr(0, t1);
			bool conn = (ln.substr(t1 + 1, t2 - t1 - 1) == "1");
			std::string name = ln.substr(t2 + 1);
			bool merged = false;
			for (auto& ex : out) {
				if (g_ascii_strcasecmp(ex.mac.c_str(), mac.c_str()) == 0) {
					ex.connected = ex.connected || conn;
					if (ex.name.empty() && !name.empty()) ex.name = name;
					merged = true; break;
				}
			}
			if (!merged) out.push_back({std::move(mac), std::move(name), conn});
		}
	}
	g_free(raw);
	return out;
}

static std::atomic<guint64> g_bt_switching_until_us{0};
static void apply_bt_default_and_codec_async(const std::string& mac = "", bool user_initiated = false) {
	if (!has_program_in_path("pactl")) return;
	guint64 now_us = g_get_monotonic_time();
	if (user_initiated) g_bt_switching_until_us.store(now_us + 3000000ULL);
	else if (now_us < g_bt_switching_until_us.load()) return;
	std::string pref = g_panel ? g_panel->cfg.bt_preferred_codec : "aac";
	std::string mac_us = mac;
	for (char& ch : mac_us) if (ch == ':') ch = '_';
	gchar* qp = g_shell_quote(pref.c_str());
	gchar* qm = g_shell_quote(mac_us.c_str());
	std::string cmd = std::string("export LC_ALL=C\npref=") + (qp ? qp : "'aac'") + "; target_mac=" + (qm ? qm : "''") + "\n" +
R"SH(card=$(pactl list cards short 2>/dev/null | awk -v m="$target_mac" 'BEGIN{ml=tolower(m)} tolower($2) ~ /^bluez_card\./ && (ml=="" || index(tolower($2),ml)>0) {print $2; exit}')
[ -z "$card" ] && card=$(pactl list cards short 2>/dev/null | awk 'tolower($2) ~ /^bluez_card\./ {print $2; exit}')
if [ -n "$card" ]; then
  profs=$(pactl list cards 2>/dev/null | awk -v c="$card" '
    /^Card #/{m=0}
    /^[[:space:]]*Name:/{if($2==c)m=1}
    m && /^[[:space:]]*Profiles:/{p=1;next}
    m && /^[[:space:]]*(Active Profile|Ports):/{p=0}
    m && p && !/available: no/{
      sub(/^[[:space:]]+/,"")
      idx=index($0,": ")
      if(idx>0) print substr($0,1,idx-1)
    }')
  chosen=""
  if [ "$pref" = "headset" ]; then
    chosen=$(printf '%s\n' "$profs" | grep -iE 'headset-head-unit-msbc|headset-head-unit|handsfree_head_unit|headset_head_unit|hfp|hsp' | head -n1)
  elif [ "$pref" != "auto" ]; then
    chosen=$(printf '%s\n' "$profs" | grep -iE "a2dp.*$pref" | head -n1)
    [ -z "$chosen" ] && chosen=$(printf '%s\n' "$profs" | grep -i "$pref" | head -n1)
  fi
  if [ "$pref" != "headset" ]; then
    [ -z "$chosen" ] && chosen=$(printf '%s\n' "$profs" | grep -iE 'a2dp.*(aac|aptx|ldac|sbc_xq|sbc)' | head -n1)
    [ -z "$chosen" ] && chosen=$(printf '%s\n' "$profs" | grep -i 'a2dp' | head -n1)
  fi
  [ -n "$chosen" ] && pactl set-card-profile "$card" "$chosen" >/dev/null 2>&1 || true
fi
bsink=""
for _ in $(seq 1 25); do
  bsink=$(pactl list sinks short 2>/dev/null | awk -v m="$target_mac" 'BEGIN{ml=tolower(m)} tolower($2) ~ /^bluez_(sink|output)\./ && (ml=="" || index(tolower($2),ml)>0) {print $2; exit}')
  [ -z "$bsink" ] && bsink=$(pactl list sinks short 2>/dev/null | awk 'tolower($2) ~ /^bluez_(sink|output)\./ {print $2; exit}')
  [ -n "$bsink" ] && break
  sleep 0.15
done
if [ -n "$bsink" ]; then
  if pactl list sinks short 2>/dev/null | awk '{print $2}' | grep -qx "tpp_eq_sink"; then
    pactl set-default-sink tpp_eq_sink >/dev/null 2>&1 || true
  else
    pactl set-default-sink "$bsink" >/dev/null 2>&1 || true
    pactl list sink-inputs short 2>/dev/null | awk '{print $1}' | while read -r sid; do
      [ -n "$sid" ] && pactl move-sink-input "$sid" "$bsink" >/dev/null 2>&1 || true
    done
  fi
fi)SH";
	g_free(qp); g_free(qm);
	spawn_detached_cmd(cmd);
}

static bool query_bluetooth_radio_enabled() {
	bool saw_bt = false, unblocked = false;
	if (DIR* dp = opendir("/sys/class/rfkill")) {
		struct dirent* de = nullptr;
		while ((de = readdir(dp)) != nullptr) {
			if (de->d_name[0] == '.') continue;
			std::string bp = std::string("/sys/class/rfkill/") + de->d_name;
			std::string tp, sb, hb;
			std::getline(std::ifstream(bp + "/type"), tp);
			if (tp != "bluetooth") continue;
			saw_bt = true;
			std::getline(std::ifstream(bp + "/soft"), sb);
			std::getline(std::ifstream(bp + "/hard"), hb);
			if (sb == "0" && hb != "1") unblocked = true;
		}
		closedir(dp);
	}
	if (saw_bt) return unblocked;
	if (has_program_in_path("bluetoothctl")) {
		gchar* out = nullptr;
		const char* cmd = "if command -v timeout >/dev/null 2>&1; then timeout 0.8 bluetoothctl show; else bluetoothctl show; fi 2>/dev/null";
		if (g_spawn_command_line_sync(cmd, &out, nullptr, nullptr, nullptr) && out) {
			bool pwr = (std::strstr(out, "Powered: yes") != nullptr);
			g_free(out);
			return pwr;
		}
		g_free(out);
	}
	return false;
}

static void set_bluetooth_radio_enabled_async(bool enable, std::function<void()> on_done = nullptr) {
	{
		std::error_code bec;
		fs::path bm_auto = fs::path(g_get_user_config_dir()) / "autostart/blueman.desktop";
		if (!enable) atomic_write_file(bm_auto, "[Desktop Entry]\nType=Application\nName=Blueman Applet\nHidden=true\n");
		else fs::remove(bm_auto, bec);
	}
	if (g_panel && g_panel->app) {
		g_panel->app->bluetooth_enabled = enable;
		void save_desktop_prefs_only(AppState*);
		save_desktop_prefs_only(g_panel->app);
		show_desktop_osd(g_panel->app, enable ? tr("Enabling Bluetooth...") : tr("Disabling Bluetooth..."));
	}
	std::string uid_s = std::to_string(getuid());
	std::string cmd = enable
		? ("command -v rfkill >/dev/null 2>&1 && rfkill unblock bluetooth >/dev/null 2>&1 || true; "
		   "if command -v pactl >/dev/null 2>&1 && ! pactl list modules short 2>/dev/null | grep -q bluetooth; then "
		   "pactl load-module module-bluetooth-policy >/dev/null 2>&1 || true; "
		   "pactl load-module module-bluetooth-discover >/dev/null 2>&1 || true; fi; "
		   "command -v bluetoothctl >/dev/null 2>&1 && bluetoothctl power on >/dev/null 2>&1 || true; "
		   "if command -v blueman-applet >/dev/null 2>&1 && ! pgrep -u " + uid_s + " -x blueman-applet >/dev/null 2>&1; then "
		   "nohup blueman-applet >/dev/null 2>&1 & fi")
		: ("pkill -u " + uid_s + " -TERM -x blueman-applet >/dev/null 2>&1 || true; "
		   "command -v bluetoothctl >/dev/null 2>&1 && bluetoothctl power off >/dev/null 2>&1 || true; "
		   "command -v rfkill >/dev/null 2>&1 && rfkill block bluetooth >/dev/null 2>&1 || true");
	struct BtRadioOp { bool en; std::function<void()> cb; };
	auto* op = new BtRadioOp{enable, std::move(on_done)};
	std::thread([cmd, op]() {
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
		g_idle_add(+[](gpointer d) -> gboolean {
			std::unique_ptr<BtRadioOp> h(static_cast<BtRadioOp*>(d));
			g_vol_cache_ts.store(0);
			if (g_panel && g_panel->app)
				show_desktop_osd(g_panel->app, h->en ? "Bluetooth Enabled" : "Bluetooth Disabled");
			if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
			if (h->cb) h->cb();
			return G_SOURCE_REMOVE;
		}, op);
	}).detach();
}

static std::string bt_codec_osd_label(const std::string& id) {
	if (id == "headset") return "Bluetooth: Handsfree / Mic (HFP)";
	if (id == "sbc") return "Bluetooth: SBC / SBC-XQ";
	if (id == "auto") return "Bluetooth: Auto Codec";
	return "Bluetooth: AAC (High Quality)";
}

static void select_bt_preferred_codec(const std::string& id) {
	if (!g_panel || id.empty()) return;
	g_panel->cfg.bt_preferred_codec = id;
	g_panel->cfg.save();
	apply_bt_default_and_codec_async("", true);
	if (g_panel->app) show_desktop_osd(g_panel->app, bt_codec_osd_label(id));
}

static void toggle_bt_audio_device_async(const std::string& mac, const std::string& name, bool connect_dev, std::function<void()> on_done = nullptr) {
	gchar* qm = g_shell_quote(mac.c_str());
	std::string prep = connect_dev
		? "if command -v pactl >/dev/null 2>&1 && ! pactl list modules short 2>/dev/null | grep -q bluetooth; then "
		  "pactl load-module module-bluetooth-policy >/dev/null 2>&1 || true; "
		  "pactl load-module module-bluetooth-discover >/dev/null 2>&1 || true; "
		  "sleep 0.4; fi; "
		: "";
	std::string cmd = prep + "bluetoothctl power on >/dev/null 2>&1; bluetoothctl " + (connect_dev ? "connect " : "disconnect ") + (qm ? qm : mac);
	g_free(qm);
	if (g_panel && g_panel->app)
		show_desktop_osd(g_panel->app, (connect_dev ? "Connecting Bluetooth: " : "Disconnecting Bluetooth: ") + name + "...");
	struct BtOp { std::string name; bool conn; bool ok; std::function<void()> cb; };
	auto* op = new BtOp{name, connect_dev, false, std::move(on_done)};
	std::thread([cmd, op]() {
		gint st = -1;
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		op->ok = g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr, &st, nullptr) && st == 0;
		g_idle_add(+[](gpointer d) -> gboolean {
			std::unique_ptr<BtOp> h(static_cast<BtOp*>(d));
			if (h->conn && h->ok) apply_bt_default_and_codec_async();
			g_vol_cache_ts.store(0);
			if (g_panel && g_panel->app) {
				std::string msg = h->conn ? (h->name + (h->ok ? " Connected" : " Connection Failed")) : (h->name + " Disconnected");
				show_desktop_osd(g_panel->app, msg);
			}
			if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
			if (h->cb) h->cb();
			return G_SOURCE_REMOVE;
		}, op);
	}).detach();
}

static void set_mic_percent(int pct) {
	pct = std::clamp(pct, 0, 100);
	g_cached_mic_pct.store(pct);
	g_mic_cache_ts.store(g_get_monotonic_time());
	char wp_v[16]; std::snprintf(wp_v, sizeof(wp_v), "%.2f", pct / 100.0);
	std::string cmd = std::string("wpctl set-volume @DEFAULT_AUDIO_SOURCE@ ") + wp_v + " >/dev/null 2>&1 || pactl set-source-volume @DEFAULT_SOURCE@ " + std::to_string(pct) + "% >/dev/null 2>&1 || amixer -q sset Capture " + std::to_string(pct) + "% >/dev/null 2>&1";
	spawn_detached_cmd(cmd);
}

static void toggle_mic_mute() {
	bool next_m = !g_cached_mic_muted.load();
	g_cached_mic_muted.store(next_m);
	g_mic_cache_ts.store(g_get_monotonic_time());
	spawn_detached_cmd("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle >/dev/null 2>&1 || pactl set-source-mute @DEFAULT_SOURCE@ toggle >/dev/null 2>&1 || amixer -q sset Capture toggle >/dev/null 2>&1");
}


static GtkWidget* build_docked_mini_player_box(const std::function<void()>& on_close) {
	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	gtk_widget_set_no_show_all(box, TRUE);
	gtk_box_pack_start(GTK_BOX(box), MpvPreviewPlayer::tray_singleton().build_tray_popup_widget(on_close), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	return box;
}

static void sync_docked_mini_player_box(GtkWidget* box) {
	if (!box || !GTK_IS_WIDGET(box)) return;
	bool act = MpvPreviewPlayer::tray_singleton().minimized_to_tray;
	gtk_widget_set_no_show_all(box, !act);
	if (act) { MpvPreviewPlayer::tray_singleton().sync_tray_widgets(); gtk_widget_show_all(box); gtk_widget_show(box); }
	else gtk_widget_hide(box);
}

static void show_audio_mixer_dialog() {
	static GtkWidget* active_mix = nullptr;
	if (active_mix && GTK_IS_WINDOW(active_mix)) { gtk_window_present(GTK_WINDOW(active_mix)); return; }
	GtkWidget* dlg = gtk_dialog_new_with_buttons(tr("Audio Mixer (PulseAudio / PipeWire)"), nullptr,
		static_cast<GtkDialogFlags>(0), "_Refresh", GTK_RESPONSE_APPLY, "_Close", GTK_RESPONSE_CLOSE, nullptr);
	active_mix = dlg;
	g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (active_mix == w) active_mix = nullptr; }), nullptr);
	gtk_window_set_icon_name(GTK_WINDOW(dlg), "multimedia-volume-control");
	gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dlg), FALSE);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 540, 470);
	GtkWidget* nb = gtk_notebook_new();
	gtk_container_set_border_width(GTK_CONTAINER(nb), 8);
	GtkWidget *pb_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *out_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *in_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	for (GtkWidget* b : {pb_box, out_box, in_box}) gtk_container_set_border_width(GTK_CONTAINER(b), 10);
	auto wrap_sc = [](GtkWidget* b) { GtkWidget* s = gtk_scrolled_window_new(nullptr, nullptr); gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC); gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(s), FALSE); gtk_container_add(GTK_CONTAINER(s), b); return s; };
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), wrap_sc(pb_box), gtk_label_new(tr("Playback")));
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), wrap_sc(out_box), gtk_label_new(tr("Output Devices")));
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), wrap_sc(in_box), gtk_label_new(tr("Input Devices")));
	GtkWidget* meter_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(meter_box), 8);
	auto draw_meter = +[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
		double aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
		double frac = std::clamp(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "lvl")) / 100.0, 0.0, 1.0);
		cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.22);
		cairo_rectangle(cr, 0, 0, aw, ah); cairo_fill(cr);
		if (frac > 0.005) {
			cairo_pattern_t* pat = cairo_pattern_create_linear(0, 0, aw, 0);
			cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.18, 0.80, 0.44);
			cairo_pattern_add_color_stop_rgb(pat, 0.72, 0.96, 0.76, 0.12);
			cairo_pattern_add_color_stop_rgb(pat, 0.95, 0.92, 0.25, 0.25);
			cairo_rectangle(cr, 0, 0, aw * frac, ah); cairo_set_source(cr, pat); cairo_fill(cr);
			cairo_pattern_destroy(pat);
		}
		cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.45); cairo_set_line_width(cr, 1.0);
		cairo_rectangle(cr, 0.5, 0.5, aw - 1.0, ah - 1.0); cairo_stroke(cr);
		return FALSE;
	};
	GtkWidget* out_mbar = gtk_drawing_area_new(); gtk_widget_set_size_request(out_mbar, -1, 10); gtk_widget_set_valign(out_mbar, GTK_ALIGN_CENTER);
	GtkWidget* in_mbar = gtk_drawing_area_new(); gtk_widget_set_size_request(in_mbar, -1, 10); gtk_widget_set_valign(in_mbar, GTK_ALIGN_CENTER);
	g_signal_connect(out_mbar, "draw", G_CALLBACK(draw_meter), nullptr);
	g_signal_connect(in_mbar, "draw", G_CALLBACK(draw_meter), nullptr);
	gtk_box_pack_start(GTK_BOX(meter_box), gtk_image_new_from_icon_name("audio-volume-high-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(meter_box), gtk_label_new("Output:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(meter_box), out_mbar, TRUE, TRUE, 0);
	bool has_cap_hw = false;
	{ std::error_code ec; if (fs::exists("/dev/snd", ec)) for (const auto& de : fs::directory_iterator("/dev/snd", ec)) {
		std::string fn = de.path().filename().string();
		if (fn.rfind("pcmC", 0) == 0 && !fn.empty() && fn.back() == 'c') { has_cap_hw = true; break; }
	}}
	if (has_cap_hw) {
		gtk_box_pack_start(GTK_BOX(meter_box), gtk_image_new_from_icon_name("audio-input-microphone-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 4);
		gtk_box_pack_start(GTK_BOX(meter_box), gtk_label_new("Mic:"), FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(meter_box), in_mbar, TRUE, TRUE, 0);
	} else {
		GtkWidget* bios_lbl = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(bios_lbl), "<span foreground='#f59e0b' size='small' weight='bold'>⚠ Mic disabled in BIOS / No capture hardware</span>");
		gtk_box_pack_start(GTK_BOX(meter_box), bios_lbl, FALSE, FALSE, 6);
	}

	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	gtk_box_pack_start(GTK_BOX(content), nb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(content), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(content), meter_box, FALSE, FALSE, 0);

	struct MixCtx { GtkWidget *pb, *out, *in; };
	auto* mctx = new MixCtx{pb_box, out_box, in_box};
	g_object_set_data_full(G_OBJECT(dlg), "mctx", mctx, [](gpointer d){ delete static_cast<MixCtx*>(d); });
	auto populate_mixer = +[](MixCtx* c) {
		double saved_scroll[3] = {0.0, 0.0, 0.0};
		GtkWidget* boxes[3] = {c->pb, c->out, c->in};
		for (int bi = 0; bi < 3; ++bi) {
			GtkWidget* vp = gtk_widget_get_parent(boxes[bi]);
			GtkWidget* sw = vp ? gtk_widget_get_parent(vp) : nullptr;
			if (sw && GTK_IS_SCROLLED_WINDOW(sw))
				if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)))
					saved_scroll[bi] = gtk_adjustment_get_value(va);
			GList* ch = gtk_container_get_children(GTK_CONTAINER(boxes[bi]));
			for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
			g_list_free(ch);
		}
		auto* sc_restore = new std::tuple<GtkWidget*, GtkWidget*, GtkWidget*, double, double, double>(c->pb, c->out, c->in, saved_scroll[0], saved_scroll[1], saved_scroll[2]);
		g_idle_add(+[](gpointer p) -> gboolean {
			std::unique_ptr<std::tuple<GtkWidget*, GtkWidget*, GtkWidget*, double, double, double>> t(
				static_cast<std::tuple<GtkWidget*, GtkWidget*, GtkWidget*, double, double, double>*>(p));
			GtkWidget* bxs[3] = {std::get<0>(*t), std::get<1>(*t), std::get<2>(*t)};
			double vals[3] = {std::get<3>(*t), std::get<4>(*t), std::get<5>(*t)};
			for (int bi = 0; bi < 3; ++bi) {
				if (!GTK_IS_WIDGET(bxs[bi])) continue;
				GtkWidget* vp = gtk_widget_get_parent(bxs[bi]);
				GtkWidget* sw = vp ? gtk_widget_get_parent(vp) : nullptr;
				if (sw && GTK_IS_SCROLLED_WINDOW(sw))
					if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)))
						gtk_adjustment_set_value(va, std::min(vals[bi], std::max(0.0, gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va))));
			}
			return G_SOURCE_REMOVE;
		}, sc_restore);
		if (!has_program_in_path("pactl")) {
			gtk_box_pack_start(GTK_BOX(c->out), gtk_label_new("pactl not found (install pulseaudio-utils or pipewire-pulse)"), FALSE, FALSE, 8);
			gtk_widget_show_all(c->out); return;
		}
		struct MixAsync { GtkWidget *pb, *out, *in; std::string raw, b_out; bool bt_on = false, has_card = false; };
		auto* ma = new MixAsync{c->pb, c->out, c->in, {}, {}, false, false};
		g_object_ref(ma->pb); g_object_ref(ma->out); g_object_ref(ma->in);
		std::thread([ma]() {
		gchar* raw = nullptr;
		const char* sh = R"SH(export LC_ALL=C
def_s=$(pactl get-default-sink 2>/dev/null)
def_src=$(pactl get-default-source 2>/dev/null)
pactl list sinks 2>/dev/null | awk -v def="$def_s" '
function flush_s(){ if(nm!=""){ d=(desc!=""?desc:nm); isd=(nm==def?1:0); printf "SINK\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",id,nm,d,vol,mut,isd,vl,vr; nm="" } }
/^Sink #/{flush_s(); id=$2; sub("#","",id); nm=""; desc=""; vol=50; vl=50; vr=50; mut=0}
/^[[:space:]]*Name:/{nm=$2}
/^[[:space:]]*Description:/{sub(/^[[:space:]]*Description:[[:space:]]*/,""); desc=$0}
/^[[:space:]]*Mute:/{mut=($2=="yes"?1:0)}
/^[[:space:]]*Volume:/{
  s=$0; c=0
  while(match(s,/[0-9]+%/)){
    v=substr(s,RSTART,RLENGTH-1); c++
    if(c==1){vol=v; vl=v; vr=v} else if(c==2){vr=v}
    s=substr(s,RSTART+RLENGTH)
  }
}
END{flush_s()}'
pactl list sources 2>/dev/null | awk -v def="$def_src" '
function flush_r(){ if(nm!="" && nm!~/\.monitor$/){ d=(desc!=""?desc:nm); isd=(nm==def?1:0); printf "SRC\t%s\t%s\t%s\t%s\t%s\t%s\n",id,nm,d,vol,mut,isd; nm="" } }
/^Source #/{flush_r(); id=$2; sub("#","",id); nm=""; desc=""; vol=50; mut=0}
/^[[:space:]]*Name:/{nm=$2}
/^[[:space:]]*Description:/{sub(/^[[:space:]]*Description:[[:space:]]*/,""); desc=$0}
/^[[:space:]]*Mute:/{mut=($2=="yes"?1:0)}
/^[[:space:]]*Volume:/{if(match($0,/[0-9]+%/)) vol=substr($0,RSTART,RLENGTH-1)}
END{flush_r()}'
pactl list sink-inputs 2>/dev/null | awk '
function flush_a(){ if(id!=""){ a=(app!=""?app:(bin!=""?bin:"Audio Stream")); printf "APP\t%s\t%s\t%s\t%s\t%s\t0\n",id,a,media,vol,mut; id="" } }
/^Sink Input #/{flush_a(); id=$3; sub("#","",id); app=""; bin=""; media=""; vol=100; mut=0}
/application\.name =/{sub(/^.*= "/,""); sub(/"$/,""); app=$0}
/application\.process\.binary =/{sub(/^.*= "/,""); sub(/"$/,""); bin=$0}
/media\.name =/{sub(/^.*= "/,""); sub(/"$/,""); media=$0}
/^[[:space:]]*Mute:/{mut=($2=="yes"?1:0)}
/^[[:space:]]*Volume:/{if(match($0,/[0-9]+%/)) vol=substr($0,RSTART,RLENGTH-1)}
END{flush_a()}'
)SH";
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(sh), nullptr };
		if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &raw, nullptr, nullptr, nullptr) && raw) ma->raw = raw;
		g_free(raw);
		ma->bt_on = query_bluetooth_radio_enabled();
		if (ma->bt_on) {
			gchar* bo = nullptr;
			const char* fast_bt = R"SH(pactl list cards 2>/dev/null | awk 'function f(){if(b&&m!=""){printf "%s\t1\t%s\n",m,(d!=""?d:m)}b=0;m="";d=""} /^Card #/{f()} /^[[:space:]]*Name:[[:space:]]*bluez_card\./{b=1;sub(/^[[:space:]]*Name:[[:space:]]*bluez_card\./,"");gsub(/_/,":");m=$0} /device\.description =/{sub(/^.*= "/,"");sub(/"$/,"");d=$0} END{f()}')SH";
			gchar* b_av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(fast_bt), nullptr };
			if (g_spawn_sync(nullptr, b_av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &bo, nullptr, nullptr, nullptr) && bo) ma->b_out = bo;
			g_free(bo);
			gchar* bc_out = nullptr;
			if (g_spawn_command_line_sync("pactl list cards short", &bc_out, nullptr, nullptr, nullptr) && bc_out && std::strstr(bc_out, "bluez_card.")) ma->has_card = true;
			g_free(bc_out);
		}
		g_main_context_invoke(nullptr, +[](gpointer ptr) -> gboolean {
			std::unique_ptr<MixAsync> h(static_cast<MixAsync*>(ptr));
			if (!GTK_IS_BOX(h->pb) || !GTK_IS_BOX(h->out) || !GTK_IS_BOX(h->in) || !GTK_IS_WIDGET(gtk_widget_get_toplevel(h->pb))) {
				g_object_unref(h->pb); g_object_unref(h->out); g_object_unref(h->in);
				return G_SOURCE_REMOVE;
			}
			MixCtx local_c{h->pb, h->out, h->in};
			MixCtx* c = &local_c;
			gchar* raw = !h->raw.empty() ? g_strdup(h->raw.c_str()) : nullptr;
			if (raw) {
			std::istringstream iss(raw); std::string ln; int app_cnt = 0, src_cnt = 0;
			while (std::getline(iss, ln)) {
				std::vector<std::string> f; std::stringstream ss(ln); std::string tok;
				while (std::getline(ss, tok, '\t')) f.push_back(tok);
				if (f.size() < 7) continue;
				GtkWidget* target_box = (f[0] == "SINK") ? c->out : (f[0] == "SRC" ? c->in : c->pb);
				if (f[0] == "APP") ++app_cnt; else if (f[0] == "SRC") ++src_cnt;
				GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
				GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				std::string title = (f[0] == "APP" && !f[3].empty() && f[3] != f[2]) ? (f[2] + " — " + f[3]) : f[3];
				GtkWidget* lbl = gtk_label_new(title.c_str());
				gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END); gtk_widget_set_halign(lbl, GTK_ALIGN_START);
				gtk_box_pack_start(GTK_BOX(top), lbl, TRUE, TRUE, 0);
				if (f[0] == "SINK" || f[0] == "SRC") {
					GtkWidget* def_b = gtk_check_button_new_with_label("Default");
					gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(def_b), f[6] == "1");
					std::string cmd = (f[0] == "SINK" ? "pactl set-default-sink " : "pactl set-default-source ") + shell_quote_arg(f[2]);
					g_object_set_data(G_OBJECT(def_b), "dev_list_box", target_box);
					g_signal_connect_data(def_b, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d){
						if (!gtk_toggle_button_get_active(b) || g_object_get_data(G_OBJECT(b), "syncing")) return;
						spawn_detached_cmd(*static_cast<std::string*>(d));
						if (GtkWidget* bx = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "dev_list_box")); GTK_IS_CONTAINER(bx)) {
							GList* cards = gtk_container_get_children(GTK_CONTAINER(bx));
							for (GList* cl = cards; cl; cl = cl->next) if (GTK_IS_CONTAINER(cl->data)) {
								GList* top_c = gtk_container_get_children(GTK_CONTAINER(cl->data));
								if (top_c && GTK_IS_CONTAINER(top_c->data)) {
									GList* row_w = gtk_container_get_children(GTK_CONTAINER(top_c->data));
									for (GList* rw = row_w; rw; rw = rw->next) if (GTK_IS_CHECK_BUTTON(rw->data) && rw->data != b) {
										g_object_set_data(G_OBJECT(rw->data), "syncing", GINT_TO_POINTER(1));
										gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rw->data), FALSE);
										g_object_set_data(G_OBJECT(rw->data), "syncing", nullptr);
									}
									g_list_free(row_w);
								}
								g_list_free(top_c);
							}
							g_list_free(cards);
						}
						g_vol_cache_ts.store(0);
						g_timeout_add(180, +[](gpointer)->gboolean{ if (g_panel) update_volume_button(g_panel, false); return G_SOURCE_REMOVE; }, nullptr);
					}), new std::string(cmd), [](gpointer d, GClosure*){ delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
					gtk_box_pack_end(GTK_BOX(top), def_b, FALSE, FALSE, 0);
				}
				GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				bool is_src = (f[0] == "SRC");
				bool is_mut = (f[5] == "1");
				const char* ico_on = is_src ? "microphone-sensitivity-muted-symbolic" : "audio-volume-muted-symbolic";
				const char* ico_off = is_src ? "audio-input-microphone-symbolic" : "audio-volume-high-symbolic";
				GtkWidget* mb = gtk_toggle_button_new();
				gtk_button_set_image(GTK_BUTTON(mb), gtk_image_new_from_icon_name(is_mut ? ico_on : ico_off, GTK_ICON_SIZE_MENU));
				gtk_widget_set_tooltip_text(mb, is_mut ? "Muted (Click to Unmute)" : "Mute");
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mb), is_mut);
				g_object_set_data(G_OBJECT(mb), "is_src", GINT_TO_POINTER(is_src ? 1 : 0));
				std::string pfx = (f[0] == "SINK") ? "sink" : (is_src ? "source" : "sink-input");
				std::string tgt = (f[0] == "APP") ? f[1] : shell_quote_arg(f[2]);
				g_signal_connect_data(mb, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d){
					bool m = gtk_toggle_button_get_active(b);
					bool src_dev = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "is_src")) != 0);
					const char* ic = m ? (src_dev ? "microphone-sensitivity-muted-symbolic" : "audio-volume-muted-symbolic")
					                   : (src_dev ? "audio-input-microphone-symbolic" : "audio-volume-high-symbolic");
					gtk_button_set_image(GTK_BUTTON(b), gtk_image_new_from_icon_name(ic, GTK_ICON_SIZE_MENU));
					gtk_widget_set_tooltip_text(GTK_WIDGET(b), m ? "Muted (Click to Unmute)" : "Mute");
					spawn_detached_cmd(*static_cast<std::string*>(d) + (m ? " 1" : " 0"));
					g_vol_cache_ts.store(0); g_mic_cache_ts.store(0);
					g_timeout_add(120, +[](gpointer)->gboolean{ if (g_panel) update_volume_button(g_panel, false); return G_SOURCE_REMOVE; }, nullptr);
				})), new std::string("pactl set-" + pfx + "-mute " + tgt), [](gpointer d, GClosure*){ delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
				GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 5);
				gtk_scale_set_value_pos(GTK_SCALE(sc), GTK_POS_RIGHT);
				gtk_range_set_value(GTK_RANGE(sc), std::clamp(std::atoi(f[4].c_str()), 0, 150));
				g_signal_connect_data(sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer d){
					int pct = static_cast<int>(gtk_range_get_value(r));
					spawn_detached_cmd(*static_cast<std::string*>(d) + " " + std::to_string(pct) + "%");
					g_vol_cache_ts.store(0);
					if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
				})), new std::string("pactl set-" + pfx + "-volume " + tgt), [](gpointer d, GClosure*){ delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(row), mb, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(row), sc, TRUE, TRUE, 0);
				gtk_box_pack_start(GTK_BOX(card), top, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
				if (f[0] == "SINK") {
					int vl = (f.size() >= 9) ? std::clamp(std::atoi(f[7].c_str()), 0, 150) : std::clamp(std::atoi(f[4].c_str()), 0, 150);
					int vr = (f.size() >= 9) ? std::clamp(std::atoi(f[8].c_str()), 0, 150) : vl;
					GtkWidget* lr_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
					gtk_widget_set_margin_start(lr_box, 28);
					gtk_widget_set_no_show_all(lr_box, TRUE);
					auto mk_ch = [&](const char* lbl, int v) {
						GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
						GtkWidget* s_ch = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 5);
						gtk_scale_set_value_pos(GTK_SCALE(s_ch), GTK_POS_RIGHT);
						gtk_range_set_value(GTK_RANGE(s_ch), v);
						gtk_box_pack_start(GTK_BOX(row), gtk_label_new(lbl), FALSE, FALSE, 0);
						gtk_box_pack_start(GTK_BOX(row), s_ch, TRUE, TRUE, 0);
						gtk_box_pack_start(GTK_BOX(lr_box), row, FALSE, FALSE, 0);
						return s_ch;
					};
					GtkWidget* l_sc = mk_ch("L:", vl);
					GtkWidget* r_sc = mk_ch("R:", vr);
					GtkWidget* split_b = gtk_toggle_button_new_with_label("L / R");
					gtk_widget_set_tooltip_text(split_b, "Adjust Left & Right Speaker Balance Separately");
					gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(split_b), vl != vr);
					gtk_box_pack_end(GTK_BOX(top), split_b, FALSE, FALSE, 4);
					gtk_box_pack_start(GTK_BOX(card), lr_box, FALSE, FALSE, 2);
					struct LrCtx { std::string base_cmd; GtkWidget *main_sc, *l_sc, *r_sc, *lr_box; bool syncing = false; };
					auto* lr = new LrCtx{"pactl set-sink-volume " + tgt, sc, l_sc, r_sc, lr_box, false};
					g_object_set_data_full(G_OBJECT(card), "lr_ctx", lr, [](gpointer d){ delete static_cast<LrCtx*>(d); });
					auto on_lr_chg = G_CALLBACK((+[](GtkRange*, gpointer d){ auto* x = static_cast<LrCtx*>(d); if (!x->syncing) { int lv = static_cast<int>(gtk_range_get_value(GTK_RANGE(x->l_sc))); int rv = static_cast<int>(gtk_range_get_value(GTK_RANGE(x->r_sc))); spawn_detached_cmd(x->base_cmd + " " + std::to_string(lv) + "% " + std::to_string(rv) + "%"); x->syncing = true; gtk_range_set_value(GTK_RANGE(x->main_sc), std::max(lv, rv)); x->syncing = false; } }));
					g_signal_connect(l_sc, "value-changed", on_lr_chg, lr);
					g_signal_connect(r_sc, "value-changed", on_lr_chg, lr);
					g_signal_connect(sc, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d){ auto* x = static_cast<LrCtx*>(d); if (x->syncing) return; x->syncing = true; int v = static_cast<int>(gtk_range_get_value(r)); gtk_range_set_value(GTK_RANGE(x->l_sc), v); gtk_range_set_value(GTK_RANGE(x->r_sc), v); x->syncing = false; }), lr);
					g_signal_connect(split_b, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d){ auto* x = static_cast<LrCtx*>(d); bool on = gtk_toggle_button_get_active(b); gtk_widget_set_no_show_all(x->lr_box, !on); if (on) gtk_widget_show_all(x->lr_box); else gtk_widget_hide(x->lr_box); }), lr);
					if (vl != vr) { gtk_widget_set_no_show_all(lr_box, FALSE); gtk_widget_show_all(lr_box); }
				}
				gtk_box_pack_start(GTK_BOX(target_box), card, FALSE, FALSE, 4);
				gtk_box_pack_start(GTK_BOX(target_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			}
			bool bt_radio_on = h->bt_on;
			std::vector<BtAudioDevice> bt_list;
			if (bt_radio_on && !h->b_out.empty()) {
				std::istringstream bss(h->b_out); std::string bln;
				while (std::getline(bss, bln)) {
					size_t t1 = bln.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : bln.find('\t', t1 + 1);
					if (t2 != std::string::npos) bt_list.push_back({bln.substr(0, t1), bln.substr(t2 + 1), true});
				}
			}
			bool has_bt_card = h->has_card;
			if (bt_radio_on && (!bt_list.empty() || has_bt_card)) {
				GtkWidget* c_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
				gtk_box_pack_start(GTK_BOX(c_row), gtk_label_new("Preferred Bluetooth Codec:"), FALSE, FALSE, 0);
				GtkWidget* c_cb = gtk_combo_box_text_new();
				const char* c_ids[4] = {"aac", "auto", "sbc", "headset"};
				const char* c_lbls[4] = {"AAC (High Quality)", "Auto (Best Available)", "SBC / SBC-XQ", "Handsfree / Mic (HFP)"};
				int act_c = 0;
				std::string cur_c = g_panel ? g_panel->cfg.bt_preferred_codec : "aac";
				for (int k = 0; k < 4; ++k) {
					gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c_cb), c_ids[k], c_lbls[k]);
					if (cur_c == c_ids[k]) act_c = k;
				}
				gtk_combo_box_set_active(GTK_COMBO_BOX(c_cb), act_c);
				g_signal_connect(c_cb, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer) {
					const char* id = gtk_combo_box_get_active_id(cb);
					if (!g_panel || !id) return;
					gtk_widget_set_sensitive(GTK_WIDGET(cb), FALSE);
					select_bt_preferred_codec(id);
					GtkWidget* dlg_w = gtk_widget_get_toplevel(GTK_WIDGET(cb));
					if (GTK_IS_DIALOG(dlg_w)) {
						g_timeout_add_full(G_PRIORITY_DEFAULT, 650, +[](gpointer p) -> gboolean {
							GtkWidget* dw = GTK_WIDGET(p);
							if (GTK_IS_DIALOG(dw)) gtk_dialog_response(GTK_DIALOG(dw), GTK_RESPONSE_APPLY);
							return G_SOURCE_REMOVE;
						}, g_object_ref(dlg_w), g_object_unref);
					}
				}), nullptr);
				gtk_box_pack_end(GTK_BOX(c_row), c_cb, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(c->out), c_row, FALSE, FALSE, 4);
				gtk_box_pack_start(GTK_BOX(c->out), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			}
			for (const auto& bt : bt_list) {
				GtkWidget* bcard = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
				gtk_box_pack_start(GTK_BOX(bcard), gtk_image_new_from_icon_name("audio-headphones-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				GtkWidget* blbl = gtk_label_new((bt.name + (bt.connected ? " (Connected)" : " (Paired)")).c_str());
				gtk_label_set_ellipsize(GTK_LABEL(blbl), PANGO_ELLIPSIZE_END);
				gtk_widget_set_halign(blbl, GTK_ALIGN_START);
				GtkWidget* bbtn = gtk_button_new_with_label(bt.connected ? "Disconnect" : "Connect");
				struct BtMixClick { std::string mac, name; bool to_conn; MixCtx* mctx; GtkWidget* btn; };
				auto* bc = new BtMixClick{bt.mac, bt.name, !bt.connected, c, bbtn};
				g_signal_connect_data(bbtn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer d) {
					auto* x = static_cast<BtMixClick*>(d);
					gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
					gtk_button_set_label(b, x->to_conn ? "Connecting..." : "Disconnecting...");
					GtkWidget* dlg_w = gtk_widget_get_toplevel(GTK_WIDGET(b));
					if (GTK_IS_WINDOW(dlg_w)) g_object_ref(dlg_w);
					toggle_bt_audio_device_async(x->mac, x->name, x->to_conn, [dlg_w]() {
						if (GTK_IS_DIALOG(dlg_w)) {
							gtk_dialog_response(GTK_DIALOG(dlg_w), GTK_RESPONSE_APPLY);
							g_object_unref(dlg_w);
						}
					});
				}), bc, [](gpointer d, GClosure*) { delete static_cast<BtMixClick*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(bcard), blbl, TRUE, TRUE, 0);
				gtk_box_pack_end(GTK_BOX(bcard), bbtn, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(c->out), bcard, FALSE, FALSE, 4);
				gtk_box_pack_start(GTK_BOX(c->out), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			}
			if (app_cnt == 0) gtk_box_pack_start(GTK_BOX(c->pb), gtk_label_new("No application is currently playing audio."), FALSE, FALSE, 12);
			std::error_code rf_ec;
		bool has_bt_ctl = has_program_in_path("bluetoothctl") || has_program_in_path("rfkill") || fs::exists("/sys/class/rfkill", rf_ec);
			if (has_bt_ctl) {
				GtkWidget* bt_sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
				GtkWidget* bt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
				gtk_box_pack_start(GTK_BOX(bt_row), gtk_image_new_from_icon_name("bluetooth-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				GtkWidget* bt_chk = gtk_check_button_new_with_label("Enable Bluetooth");
				gtk_widget_set_tooltip_text(bt_chk, "Toggle Bluetooth radio & panel tray icon (passwordless)");
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bt_chk), h->bt_on);
				g_signal_connect(bt_chk, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer) {
					if (g_object_get_data(G_OBJECT(b), "syncing")) return;
					bool en = gtk_toggle_button_get_active(b);
					gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
					GtkWidget* dlg_w = gtk_widget_get_toplevel(GTK_WIDGET(b));
					if (GTK_IS_WINDOW(dlg_w)) g_object_ref(dlg_w);
					set_bluetooth_radio_enabled_async(en, [dlg_w]() {
						if (GTK_IS_DIALOG(dlg_w)) {
							gtk_dialog_response(GTK_DIALOG(dlg_w), GTK_RESPONSE_APPLY);
							g_object_unref(dlg_w);
						}
					});
				}), nullptr);
				gtk_box_pack_start(GTK_BOX(bt_row), bt_chk, TRUE, TRUE, 0);
				gtk_box_pack_end(GTK_BOX(c->pb), bt_row, FALSE, FALSE, 4);
				gtk_box_pack_end(GTK_BOX(c->pb), bt_sep, FALSE, FALSE, 4);
			}
			if (src_cnt == 0) {
				GtkWidget* no_mic = gtk_label_new(nullptr);
				gtk_label_set_markup(GTK_LABEL(no_mic), "<span foreground='#f59e0b' weight='bold'>⚠ No microphone detected (Disabled in BIOS / Firmware or unplugged)</span>");
				gtk_label_set_line_wrap(GTK_LABEL(no_mic), TRUE);
				gtk_box_pack_start(GTK_BOX(c->in), no_mic, FALSE, FALSE, 12);
			}
		}
		g_free(raw);
		if (h->raw.empty()) {
			gtk_box_pack_start(GTK_BOX(c->pb), gtk_label_new("No active audio streams."), FALSE, FALSE, 12);
			gtk_box_pack_start(GTK_BOX(c->out), gtk_label_new("No audio output devices found (check PulseAudio / PipeWire)."), FALSE, FALSE, 12);
			gtk_box_pack_start(GTK_BOX(c->in), gtk_label_new("No audio input devices found."), FALSE, FALSE, 12);
		}
		for (GtkWidget* bx : {c->pb, c->out, c->in}) gtk_widget_show_all(bx);
		g_object_unref(h->pb); g_object_unref(h->out); g_object_unref(h->in);
		return G_SOURCE_REMOVE;
		}, ma);
		}).detach();
	};
	populate_mixer(mctx);
	g_object_set_data(G_OBJECT(dlg), "pop_fn", reinterpret_cast<gpointer>(+populate_mixer));
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint resp, gpointer) {
		if (resp == GTK_RESPONSE_APPLY) {
			auto fn = reinterpret_cast<void(*)(MixCtx*)>(g_object_get_data(G_OBJECT(d), "pop_fn"));
			auto* c = static_cast<MixCtx*>(g_object_get_data(G_OBJECT(d), "mctx"));
			if (fn && c) fn(c);
			return;
		}
		gtk_widget_destroy(GTK_WIDGET(d));
	}), nullptr);
	g_signal_connect(dlg, "key-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
		if (ev->keyval == GDK_KEY_F5 || (ctrl && (ev->keyval == GDK_KEY_r || ev->keyval == GDK_KEY_R))) {
			gtk_dialog_response(GTK_DIALOG(w), GTK_RESPONSE_APPLY);
			return TRUE;
		}
		if (ev->keyval == GDK_KEY_Escape) {
			gtk_widget_destroy(w);
			return TRUE;
		}
		return FALSE;
	}), nullptr);
	struct MeterCtx {
		std::atomic<bool> alive{true};
		std::atomic<int> out_lvl{0}, in_lvl{0};
		GPid p_out = 0, p_in = 0;
		guint tid = 0;
		GtkWidget *b_out, *b_in;
	};
	auto mtr = std::make_shared<MeterCtx>();
	mtr->b_out = out_mbar; mtr->b_in = in_mbar;
	std::string hw_eq = eq_dsp_service::target_hw_sink();
	std::string mon_dev = hw_eq.empty() ? "@DEFAULT_MONITOR@" : (hw_eq + ".monitor");
	std::string mic_dev = "@DEFAULT_SOURCE@";
	bool use_parec = has_program_in_path("parec");
	if (use_parec || has_program_in_path("pw-record")) {
		auto start_cap = [use_parec](const std::string& dev, GPid& out_pid, std::atomic<int>& lvl, std::shared_ptr<MeterCtx> guard, int sens = 96) {
			std::string tgt = "--target=" + dev;
			gchar* av_pa[] = { const_cast<gchar*>("parec"), const_cast<gchar*>("--rate=4000"), const_cast<gchar*>("--channels=1"),
			                   const_cast<gchar*>("--format=u8"), const_cast<gchar*>("--latency-msec=40"),
			                   const_cast<gchar*>("-d"), const_cast<gchar*>(dev.c_str()), nullptr };
			gchar* av_pw[] = { const_cast<gchar*>("pw-record"), const_cast<gchar*>("--rate=4000"), const_cast<gchar*>("--channels=1"),
			                   const_cast<gchar*>("--format=u8"), const_cast<gchar*>(tgt.c_str()), const_cast<gchar*>("-"), nullptr };
			gint fd = -1;
			if (g_spawn_async_with_pipes(nullptr, use_parec ? av_pa : av_pw, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_DO_NOT_REAP_CHILD), nullptr, nullptr, &out_pid, nullptr, &fd, nullptr, nullptr)) {
				std::thread([fd, &lvl, guard, sens]() {
					uint8_t buf[160];
					while (guard->alive.load()) {
						ssize_t r = read(fd, buf, sizeof(buf));
						if (r <= 0) break;
						int peak = 0;
						for (ssize_t i = 0; i < r; ++i) peak = std::max(peak, std::abs(static_cast<int>(buf[i]) - 128));
						int pct = std::clamp((peak * 100) / sens, 0, 100);
						lvl.store(std::max(pct, (lvl.load() * 7) / 10));
					}
					close(fd);
				}).detach();
			}
		};
		start_cap(mon_dev, mtr->p_out, mtr->out_lvl, mtr);
		start_cap(mic_dev, mtr->p_in, mtr->in_lvl, mtr, 42);
	}
	auto* mtr_poll = new std::shared_ptr<MeterCtx>(mtr);
	mtr->tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 45, +[](gpointer d) -> gboolean {
		auto& m = *static_cast<std::shared_ptr<MeterCtx>*>(d);
		if (!m->alive.load() || !GTK_IS_WIDGET(m->b_out)) { m->tid = 0; return G_SOURCE_REMOVE; }
		g_object_set_data(G_OBJECT(m->b_out), "lvl", GINT_TO_POINTER(g_cached_vol_muted.load() ? 0 : m->out_lvl.load()));
		g_object_set_data(G_OBJECT(m->b_in), "lvl", GINT_TO_POINTER(g_cached_mic_muted.load() ? 0 : m->in_lvl.load()));
		gtk_widget_queue_draw(m->b_out);
		gtk_widget_queue_draw(m->b_in);
		m->out_lvl.store((m->out_lvl.load() * 8) / 10);
		m->in_lvl.store((m->in_lvl.load() * 8) / 10);
		return G_SOURCE_CONTINUE;
	}, mtr_poll, [](gpointer d) { delete static_cast<std::shared_ptr<MeterCtx>*>(d); });
	auto* mtr_destroy = new std::shared_ptr<MeterCtx>(mtr);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		auto& m = *static_cast<std::shared_ptr<MeterCtx>*>(d);
		m->alive.store(false);
		if (m->tid) { g_source_remove(m->tid); m->tid = 0; }
		for (GPid pid : {m->p_out, m->p_in}) {
			if (pid > 0) {
				kill(pid, SIGTERM);
				g_child_watch_add(pid, +[](GPid p, gint, gpointer) { g_spawn_close_pid(p); }, nullptr);
			}
		}
	})), mtr_destroy, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<MeterCtx>*>(d); }, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(dlg);
	gtk_window_present(GTK_WINDOW(dlg));
}

static void show_datetime_settings_dialog(GtkWindow*) {
	static GtkWidget* active_dt_dlg = nullptr;
	if (active_dt_dlg && GTK_IS_WINDOW(active_dt_dlg)) { gtk_window_present(GTK_WINDOW(active_dt_dlg)); return; }
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Date & Time Settings", nullptr, static_cast<GtkDialogFlags>(0),
		"_Close", GTK_RESPONSE_CLOSE, "_Apply", GTK_RESPONSE_APPLY, nullptr);
	active_dt_dlg = dlg;
	g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (active_dt_dlg == w) active_dt_dlg = nullptr; }), nullptr);
	{
		GtkIconTheme* it = gtk_icon_theme_get_default();
		const char* dt_ico = "preferences-system-time";
		for (const char* cand : {"preferences-system-time", "x-office-calendar", "clock", "appointment-new"}) {
			if (it && gtk_icon_theme_has_icon(it, cand)) { dt_ico = cand; break; }
		}
		gtk_window_set_icon_name(GTK_WINDOW(dlg), dt_ico);
	}
	gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dlg), FALSE);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);

	GtkWidget* ntp_chk = gtk_check_button_new_with_label("Automatic Date & Time (NTP Sync)");
	bool ntp_on = false;
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ntp_chk), FALSE);
	GtkWidget* ntp_hint = gtk_label_new("");
	gtk_widget_set_halign(ntp_hint, GTK_ALIGN_START);
	gtk_widget_set_margin_start(ntp_hint, 22);
	gtk_widget_set_no_show_all(ntp_hint, TRUE);

	GtkWidget* cal = gtk_calendar_new();
	time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
	gtk_calendar_select_month(GTK_CALENDAR(cal), tb.tm_mon, tb.tm_year + 1900);
	gtk_calendar_select_day(GTK_CALENDAR(cal), tb.tm_mday);

	GtkWidget* tbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* h_sp = gtk_spin_button_new_with_range(0, 23, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(h_sp), tb.tm_hour);
	GtkWidget* m_sp = gtk_spin_button_new_with_range(0, 59, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(m_sp), tb.tm_min);
	GtkWidget* s_sp = gtk_spin_button_new_with_range(0, 59, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(s_sp), tb.tm_sec);
	gtk_box_pack_start(GTK_BOX(tbox), gtk_label_new("Time (HH:MM:SS):"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tbox), h_sp, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tbox), m_sp, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tbox), s_sp, FALSE, FALSE, 0);
	GtkWidget* fmt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* date_cb = gtk_combo_box_text_new();
	for (const char* dl : {"YYYY-MM-DD (Default)", "DD/MM/YYYY", "MM/DD/YYYY", "DD Mon YYYY"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(date_cb), dl);
	gtk_combo_box_set_active(GTK_COMBO_BOX(date_cb), user_date_format_ref());
	GtkWidget* clk_cb = gtk_combo_box_text_new();
	for (const char* tl : {"12-Hour (AM/PM)", "24-Hour", "12-Hour + Seconds", "24-Hour + Seconds"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(clk_cb), tl);
	int init_tf = user_time_format_ref();
	if (init_tf == 0 && g_panel && g_panel->cfg.clock_24h) init_tf = 1;
	gtk_combo_box_set_active(GTK_COMBO_BOX(clk_cb), init_tf);
	GtkWidget* dt_chk = gtk_check_button_new_with_label("Show date on panel clock");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dt_chk), g_panel ? g_panel->cfg.show_date : false);
	gtk_box_pack_start(GTK_BOX(fmt_row), gtk_label_new("Clock Format:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(fmt_row), clk_cb, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(fmt_row), dt_chk, FALSE, FALSE, 0);

	GtkWidget* prev_lbl = gtk_label_new("");
	gtk_widget_set_halign(prev_lbl, GTK_ALIGN_START);

	GtkWidget* sync_btn = gtk_button_new_with_label("Sync Now");
	gtk_box_pack_end(GTK_BOX(tbox), sync_btn, FALSE, FALSE, 0);
	gtk_widget_set_sensitive(cal, !ntp_on);
	gtk_widget_set_sensitive(h_sp, !ntp_on);
	gtk_widget_set_sensitive(m_sp, !ntp_on);
	gtk_widget_set_sensitive(s_sp, !ntp_on);
	GtkWidget* aclk = gtk_drawing_area_new();
	gtk_widget_set_app_paintable(aclk, TRUE);
	gtk_widget_set_size_request(aclk, 136, 136);
	gtk_widget_set_valign(aclk, GTK_ALIGN_CENTER);
	GtkWidget* tz_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* tz_combo = gtk_combo_box_text_new_with_entry();
	GtkWidget* tz_ent = gtk_bin_get_child(GTK_BIN(tz_combo));
	gtk_entry_set_placeholder_text(GTK_ENTRY(tz_ent), "e.g. Asia/Kolkata, UTC, America/New_York");
	gtk_widget_set_hexpand(tz_combo, TRUE);
	{
		std::string cur_tz;
		if (std::ifstream tzf{"/etc/timezone"}; std::getline(tzf, cur_tz)) {
			while (!cur_tz.empty() && (cur_tz.back() == '\r' || cur_tz.back() == '\n' || cur_tz.back() == ' ')) cur_tz.pop_back();
		}
		if (cur_tz.empty()) {
			std::error_code tec;
			auto lk = fs::read_symlink("/etc/localtime", tec).string();
			if (size_t zp = lk.find("zoneinfo/"); zp != std::string::npos) cur_tz = lk.substr(zp + 9);
		}
		std::vector<std::string> tzs = {"UTC"};
		for (const char* zf : {"/usr/share/zoneinfo/zone1970.tab", "/usr/share/zoneinfo/zone.tab"}) {
			std::ifstream in(zf); std::string ln;
			while (std::getline(in, ln)) {
				if (ln.empty() || ln[0] == '#') continue;
				size_t t1 = ln.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : ln.find('\t', t1 + 1);
				if (t2 == std::string::npos) continue;
				size_t t3 = ln.find('\t', t2 + 1);
				std::string z = ln.substr(t2 + 1, (t3 == std::string::npos) ? std::string::npos : (t3 - t2 - 1));
				if (!z.empty()) tzs.push_back(std::move(z));
			}
			if (tzs.size() > 1) break;
		}
		if (!cur_tz.empty()) tzs.push_back(cur_tz);
		std::sort(tzs.begin(), tzs.end());
		tzs.erase(std::unique(tzs.begin(), tzs.end()), tzs.end());
		GtkEntryCompletion* comp = gtk_entry_completion_new();
		GtkListStore* cst = gtk_list_store_new(1, G_TYPE_STRING);
		for (const auto& z : tzs) {
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tz_combo), z.c_str());
			GtkTreeIter it; gtk_list_store_insert_with_values(cst, &it, -1, 0, z.c_str(), -1);
		}
		gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(cst));
		gtk_entry_completion_set_text_column(comp, 0);
		gtk_entry_set_completion(GTK_ENTRY(tz_ent), comp);
		g_object_unref(cst); g_object_unref(comp);
		if (!cur_tz.empty()) gtk_entry_set_text(GTK_ENTRY(tz_ent), cur_tz.c_str());
	}
	gtk_box_pack_start(GTK_BOX(tz_row), gtk_label_new("Timezone:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tz_row), tz_combo, TRUE, TRUE, 0);
	struct DtW { GtkWidget *cal, *h, *m, *s, *prev, *ntp, *hint, *cb, *aclk, *tz; void (*upd)(gpointer) = nullptr; std::atomic<bool> alive{true}; guint tick_id = 0; };
	std::shared_ptr<DtW> dtw_sp(new DtW{cal, h_sp, m_sp, s_sp, prev_lbl, ntp_chk, ntp_hint, clk_cb, aclk, tz_ent});
	auto* dtw = dtw_sp.get();
	std::thread([dtw_sp]() {
		gchar *out = nullptr, *td_out = nullptr, *ts_out = nullptr, *act_out = nullptr;
		bool is_yes = (g_spawn_command_line_sync("timedatectl show -p NTP --value", &out, nullptr, nullptr, nullptr) && out && std::strncmp(out, "yes", 3) == 0);
		bool td_masked = (g_spawn_command_line_sync("systemctl is-enabled systemd-timedated.service", &td_out, nullptr, nullptr, nullptr) && td_out && std::strstr(td_out, "masked") != nullptr);
		bool ts_masked = (g_spawn_command_line_sync("systemctl is-enabled systemd-timesyncd.service", &ts_out, nullptr, nullptr, nullptr) && ts_out && std::strstr(ts_out, "masked") != nullptr);
		bool ntp_run = (g_spawn_command_line_sync("systemctl is-active systemd-timesyncd chronyd ntpd openntpd", &act_out, nullptr, nullptr, nullptr) && act_out && std::strstr(act_out, "active") != nullptr);
		g_free(out); g_free(td_out); g_free(ts_out); g_free(act_out);
		int mode = td_masked ? 3 : (ts_masked ? 2 : (!ntp_run ? 1 : 0));
		auto* h = new std::tuple<std::shared_ptr<DtW>, bool, int>(dtw_sp, is_yes, mode);
		g_main_context_invoke(nullptr, +[](gpointer p) -> gboolean {
			std::unique_ptr<std::tuple<std::shared_ptr<DtW>, bool, int>> res(static_cast<std::tuple<std::shared_ptr<DtW>, bool, int>*>(p));
			auto& w = std::get<0>(*res);
			int m = std::get<2>(*res);
			if (w->alive.load() && GTK_IS_TOGGLE_BUTTON(w->ntp)) {
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->ntp), std::get<1>(*res));
				if (m > 0 && GTK_IS_LABEL(w->hint)) {
					const char* msg = (m == 3)
						? "<span foreground='#f59e0b' size='small'>ℹ Hint: systemd-timedated.service is masked — using built-in SNTP sync (pool.ntp.org) &amp; direct clock set</span>"
						: (m == 2)
						? "<span foreground='#f59e0b' size='small'>ℹ Hint: systemd-timesyncd.service is masked — using built-in SNTP sync (pool.ntp.org)</span>"
						: "<span foreground='#f59e0b' size='small'>ℹ Hint: System NTP daemon is not running — using built-in SNTP sync (pool.ntp.org)</span>";
					gtk_label_set_markup(GTK_LABEL(w->hint), msg);
					gtk_widget_set_no_show_all(w->hint, FALSE);
					gtk_widget_show(w->hint);
				}
			}
			return G_SOURCE_REMOVE;
		}, h);
	}).detach();
	auto upd_prev = +[](gpointer d) {
		auto* w = static_cast<DtW*>(d);
		int h24 = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->h));
		int mn = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->m));
		int sc = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->s));
		guint y=0, mo=0, dy=0; gtk_calendar_get_date(GTK_CALENDAR(w->cal), &y, &mo, &dy);
		int tf = gtk_combo_box_get_active(GTK_COMBO_BOX(w->cb));
		bool is24 = (tf == 1 || tf == 3);
		struct tm ptb{}; ptb.tm_year = int(y) - 1900; ptb.tm_mon = int(mo); ptb.tm_mday = int(dy);
		const char* pdfmt = (user_date_format_ref() == 1) ? "%d/%m/%Y" : (user_date_format_ref() == 2) ? "%m/%d/%Y" : (user_date_format_ref() == 3) ? "%d %b %Y" : "%Y-%m-%d";
		char d_out[48], buf[128]; std::strftime(d_out, sizeof(d_out), pdfmt, &ptb);
		if (is24) std::snprintf(buf, sizeof(buf), "<b>Preview:</b> %02d:%02d:%02d  (%s)", h24, mn, sc, d_out);
		else { int h12 = (h24 % 12 == 0) ? 12 : (h24 % 12); std::snprintf(buf, sizeof(buf), "<b>Preview:</b> %02d:%02d:%02d %s  (%s)", h12, mn, sc, h24 >= 12 ? "PM" : "AM", d_out); }
		gtk_label_set_markup(GTK_LABEL(w->prev), buf);
		if (w->aclk && GTK_IS_WIDGET(w->aclk)) gtk_widget_queue_draw(w->aclk);
	};
	dtw->upd = upd_prev;
	g_signal_connect(aclk, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
		auto* dt = static_cast<DtW*>(d);
		double aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
		double cx = aw * 0.5, cy = ah * 0.5, r = std::min(cx, cy) - 5.0;
		GtkStyleContext* sc = gtk_widget_get_style_context(w);
		GdkRGBA fg{0.9, 0.95, 1.0, 1.0}, bg{0.12, 0.16, 0.22, 1.0};
		gtk_style_context_lookup_color(sc, "theme_fg_color", &fg);
		if (!gtk_style_context_lookup_color(sc, "theme_base_color", &bg))
			gtk_style_context_lookup_color(sc, "theme_bg_color", &bg);
		cairo_arc(cr, cx, cy, r, 0, 6.2832);
		cairo_set_source_rgba(cr, bg.red, bg.green, bg.blue, 0.95); cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.45); cairo_set_line_width(cr, 1.6); cairo_stroke(cr);
		for (int i = 0; i < 60; ++i) {
			double a = i * 6.2831853 / 60.0 - 1.5707963;
			bool maj = (i % 5 == 0);
			double r1 = r - (maj ? 9.0 : 4.5), r2 = r - 2.0;
			cairo_set_line_width(cr, maj ? 1.8 : 0.9);
			cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, maj ? 0.85 : 0.35);
			cairo_move_to(cr, cx + std::cos(a) * r1, cy + std::sin(a) * r1);
			cairo_line_to(cr, cx + std::cos(a) * r2, cy + std::sin(a) * r2);
			cairo_stroke(cr);
		}
		int hv = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->h)) % 12;
		int mv = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->m));
		int sv = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->s));
		auto hand = [&](double ang, double len, double lw, double red, double grn, double blu, double alp) {
			cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
			cairo_set_line_width(cr, lw);
			cairo_set_source_rgba(cr, red, grn, blu, alp);
			cairo_move_to(cr, cx - std::cos(ang) * 6.0, cy - std::sin(ang) * 6.0);
			cairo_line_to(cr, cx + std::cos(ang) * len, cy + std::sin(ang) * len);
			cairo_stroke(cr);
		};
		double pi2 = 6.2831853, q = 1.5707963;
		hand(((hv + mv / 60.0) / 12.0) * pi2 - q, r * 0.52, 3.0, fg.red, fg.green, fg.blue, 0.95);
		hand(((mv + sv / 60.0) / 60.0) * pi2 - q, r * 0.74, 2.0, fg.red, fg.green, fg.blue, 0.90);
		hand((sv / 60.0) * pi2 - q, r * 0.82, 1.2, 0.92, 0.25, 0.25, 0.95);
		cairo_arc(cr, cx, cy, 3.0, 0, pi2);
		cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95); cairo_fill(cr);
		return FALSE;
	})), dtw);
	dtw->tick_id = g_timeout_add_seconds(1, +[](gpointer d) -> gboolean {
		auto* dt = static_cast<DtW*>(d);
		if (!dt->alive.load() || !GTK_IS_TOGGLE_BUTTON(dt->ntp)) return G_SOURCE_REMOVE;
		if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(dt->ntp))) {
			time_t t = time(nullptr); struct tm cur{}; localtime_r(&t, &cur);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->h), cur.tm_hour);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->m), cur.tm_min);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->s), cur.tm_sec);
		} else if (!gtk_widget_has_focus(dt->h) && !gtk_widget_has_focus(dt->m) && !gtk_widget_has_focus(dt->s)) {
			int h = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->h));
			int m = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->m));
			int s = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(dt->s)) + 1;
			if (s >= 60) { s = 0; if (++m >= 60) { m = 0; h = (h + 1) % 24; } }
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->h), h);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->m), m);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(dt->s), s);
		}
		return G_SOURCE_CONTINUE;
	}, dtw);
	upd_prev(dtw);
	g_signal_connect(date_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* w = static_cast<DtW*>(d);
		user_date_format_ref() = std::clamp(gtk_combo_box_get_active(cb), 0, 3);
		ThunarConfig::set_ini_int("/misc-date-format", user_date_format_ref());
		if (g_panel) { rebuild_panel_widgets(g_panel); if (g_panel->app) { void app_refresh_active_dir(AppState*); app_refresh_active_dir(g_panel->app); } }
		if (w->upd) w->upd(w);
	})), dtw);
	g_signal_connect(clk_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* w = static_cast<DtW*>(d);
		int tf = std::clamp(gtk_combo_box_get_active(cb), 0, 3);
		user_time_format_ref() = tf;
		ThunarConfig::set_ini_int("/misc-time-format", tf);
		if (g_panel) { g_panel->cfg.clock_24h = (tf == 1 || tf == 3); g_panel->cfg.save(); rebuild_panel_widgets(g_panel); if (g_panel->app) { void app_refresh_active_dir(AppState*); app_refresh_active_dir(g_panel->app); } }
		if (w->upd) w->upd(w);
	})), dtw);
	g_signal_connect(dt_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer) {
		if (g_panel) { g_panel->cfg.show_date = gtk_toggle_button_get_active(b); g_panel->cfg.save(); rebuild_panel_widgets(g_panel); }
	})), nullptr);
	g_signal_connect_swapped(h_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(m_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(s_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(cal, "day-selected", G_CALLBACK(upd_prev), dtw);
	g_object_set_data_full(G_OBJECT(dlg), "dtw", new std::shared_ptr<DtW>(dtw_sp), [](gpointer d) { auto* sp = static_cast<std::shared_ptr<DtW>*>(d); (*sp)->alive.store(false); if ((*sp)->tick_id) { g_source_remove((*sp)->tick_id); (*sp)->tick_id = 0; } delete sp; });
	g_signal_connect(ntp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* w = static_cast<DtW*>(d); bool man = !gtk_toggle_button_get_active(b);
		gtk_widget_set_sensitive(w->cal, man); gtk_widget_set_sensitive(w->h, man);
		gtk_widget_set_sensitive(w->m, man); gtk_widget_set_sensitive(w->s, man);
	})), dtw);
	g_signal_connect_data(sync_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		std::string self_q = shell_quote_arg(get_self_exe_path());
		std::string sh =
			"if command -v chronyc >/dev/null 2>&1 && chronyc tracking >/dev/null 2>&1; then "
			"  chronyc -a makestep >/dev/null 2>&1 && hwclock -w >/dev/null 2>&1 || true; "
			"elif command -v timedatectl >/dev/null 2>&1 && systemctl is-enabled systemd-timesyncd.service >/dev/null 2>&1; then "
			"  timedatectl set-ntp false >/dev/null 2>&1 || true; "
			"  " + self_q + " --sntp-sync || ntpdate -u pool.ntp.org >/dev/null 2>&1 || true; "
			"  timedatectl set-ntp true >/dev/null 2>&1 || true; "
			"  systemctl restart systemd-timesyncd >/dev/null 2>&1 || true; "
			"else "
			"  " + self_q + " --sntp-sync || ntpdate -u pool.ntp.org >/dev/null 2>&1 || true; "
			"fi";
		gchar* qsh = g_shell_quote(sh.c_str());
		show_root_auth_and_run(std::string("/bin/sh -c ") + qsh, GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
		g_free(qsh);
		gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
		gtk_button_set_label(b, "Syncing...");
		struct SyncDone { GtkButton* btn; std::shared_ptr<DtW> w; };
		auto* sd = new SyncDone{b, *static_cast<std::shared_ptr<DtW>*>(d)};
		g_object_ref(b);
		g_timeout_add_full(G_PRIORITY_DEFAULT, 1200, +[](gpointer p) -> gboolean {
			auto* c = static_cast<SyncDone*>(p);
			if (GTK_IS_BUTTON(c->btn)) {
				gtk_button_set_label(c->btn, "Sync Now");
				gtk_widget_set_sensitive(GTK_WIDGET(c->btn), TRUE);
			}
			if (c->w && c->w->alive.load() && GTK_IS_SPIN_BUTTON(c->w->h)) {
				time_t t = time(nullptr); struct tm cur{}; localtime_r(&t, &cur);
				gtk_calendar_select_month(GTK_CALENDAR(c->w->cal), cur.tm_mon, cur.tm_year + 1900);
				gtk_calendar_select_day(GTK_CALENDAR(c->w->cal), cur.tm_mday);
				gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->w->h), cur.tm_hour);
				gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->w->m), cur.tm_min);
				gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->w->s), cur.tm_sec);
				if (c->w->upd) c->w->upd(c->w.get());
			}
			if (g_panel && g_panel->clock_lbl) {
				g_panel->last_clock_min = -1;
				gtk_widget_queue_draw(g_panel->clock_lbl);
			}
			if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "Time synchronized with NTP");
			return G_SOURCE_REMOVE;
		}, sd, [](gpointer p) {
			auto* c = static_cast<SyncDone*>(p);
			if (c->btn) g_object_unref(c->btn);
			delete c;
		});
	})), new std::shared_ptr<DtW>(dtw_sp), [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DtW>*>(d); }, static_cast<GConnectFlags>(0));

	GtkWidget* dfmt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(dfmt_row), gtk_label_new("Date Format:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(dfmt_row), date_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), dfmt_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), fmt_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), tz_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(box), ntp_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), ntp_hint, FALSE, FALSE, 0);
	GtkWidget* cal_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_box_pack_start(GTK_BOX(cal_row), cal, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(cal_row), aclk, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(box), cal_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), tbox, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), prev_lbl, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	g_signal_connect(dlg, "response", G_CALLBACK((+[](GtkDialog* d, gint resp, gpointer ptr) {
		auto* w = static_cast<DtW*>(ptr);
		if (resp == GTK_RESPONSE_APPLY && w) {
			std::string new_tz = w->tz ? gtk_entry_get_text(GTK_ENTRY(w->tz)) : "";
			while (!new_tz.empty() && (new_tz.front() == ' ' || new_tz.front() == '\t')) new_tz.erase(0, 1);
			while (!new_tz.empty() && (new_tz.back() == ' ' || new_tz.back() == '\t')) new_tz.pop_back();
			std::string cur_tz;
			if (std::ifstream tzf{"/etc/timezone"}; std::getline(tzf, cur_tz))
				while (!cur_tz.empty() && (cur_tz.back() == '\r' || cur_tz.back() == '\n' || cur_tz.back() == ' ')) cur_tz.pop_back();
			bool tz_changed = (!new_tz.empty() && new_tz != cur_tz && new_tz.find("..") == std::string::npos && fs::exists(fs::path("/usr/share/zoneinfo") / new_tz));
			std::string tz_cmd;
			if (tz_changed) {
				gchar* qtz = g_shell_quote(new_tz.c_str());
				tz_cmd = std::string("((command -v timedatectl >/dev/null 2>&1 && timedatectl set-timezone ") + qtz + ") || (ln -sf /usr/share/zoneinfo/" + new_tz + " /etc/localtime && printf '%s\n' " + qtz + " > /etc/timezone)); ";
				g_free(qtz);
				setenv("TZ", new_tz.c_str(), 1); tzset();
			}
			bool use_ntp = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->ntp));
			bool sys_time_dirty = tz_changed || !use_ntp || gtk_widget_get_sensitive(w->cal);
			if (sys_time_dirty) {
				std::string cmd = tz_cmd + (use_ntp ? "(command -v timedatectl >/dev/null 2>&1 && timedatectl set-ntp true) || rc-service ntpd start 2>/dev/null || sv up ntpd 2>/dev/null || chronyc makestep 2>/dev/null || ntpdate -u pool.ntp.org || " + shell_quote_arg(get_self_exe_path()) + " --sntp-sync" : [&]() {
					guint y=0, mo=0, dy=0; gtk_calendar_get_date(GTK_CALENDAR(w->cal), &y, &mo, &dy);
					char ts[64]; std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02d:%02d:%02d", y, mo+1, dy,
						gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->h)),
						gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->m)),
						gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->s)));
					return std::string("(timedatectl set-ntp false 2>/dev/null || true); timedatectl set-time '") + ts + "' 2>/dev/null || (date -s '" + ts + "' && hwclock -w)";
				}());
				gchar* qcmd = g_shell_quote(cmd.c_str());
				show_root_auth_and_run(std::string("/bin/sh -c ") + qcmd, GTK_WINDOW(d), "Update System Date, Time & Timezone");
				g_free(qcmd);
			}
			ThunarConfig::flush_ini_now();
			g_timeout_add(400, +[](gpointer) -> gboolean { if (g_panel && g_panel->clock_lbl) { g_panel->last_clock_min = -1; gtk_widget_queue_draw(g_panel->clock_lbl); } return G_SOURCE_REMOVE; }, nullptr);
		}
		if (GTK_IS_WIDGET(d)) gtk_widget_destroy(GTK_WIDGET(d));
	})), dtw);
}


static void show_desktop_lock_screen() {
	close_active_panel_popup();
	GdkPixbuf* wp = (g_panel && g_panel->app) ? g_panel->app->desktop_wp_scaled : nullptr;
	bool is24 = (g_panel && g_panel->cfg.clock_24h);
	show_desktop_lock_screen(wp, clear_cached_root_pw, spawn_detached_cmd, is24);
}

static void show_kde_session_dialog(GtkWindow* parent, int default_resp = 1) {
	show_kde_session_dialog(parent, default_resp, static_cast<void(*)()>(show_desktop_lock_screen), spawn_detached_cmd);
}

static void refresh_start_menu_list() {
	if (!g_panel || !g_panel->start_pop) return;
	GObject* sp_obj = G_OBJECT(g_panel->start_pop);
	auto* fn = static_cast<std::function<void(const std::string&)>*>(g_object_get_data(sp_obj, "fill_std_fn"));
	GtkWidget* se = static_cast<GtkWidget*>(g_object_get_data(sp_obj, "search_ent"));
	if (fn && GTK_IS_ENTRY(se)) (*fn)(gtk_entry_get_text(GTK_ENTRY(se)));
}

static GtkWidget* build_whisker_popover(GtkWidget*, AppState* app) {
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* pop = make_panel_popup_window(vbox);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 8);
	bool is11 = (g_panel && g_panel->cfg.win11_style);
	bool is_android_fs = (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu);
	if (is_android_fs) {
		GdkRectangle mg = get_primary_monitor_rect(false);
		int psz = g_panel ? g_panel->cfg.size : 34;
		gtk_widget_set_size_request(vbox, std::max(640, mg.width - psz), std::max(480, mg.height - psz));
		gtk_container_set_border_width(GTK_CONTAINER(vbox), 22);
		gtk_style_context_add_class(gtk_widget_get_style_context(pop), "tpp-android-fs");
		static bool afs_css = false;
		if (!afs_css) {
			afs_css = true;
			GtkCssProvider* ac = gtk_css_provider_new();
			gtk_css_provider_load_from_data(ac,
				"window.tpp-android-fs frame, window.tpp-android-fs scrolledwindow, window.tpp-android-fs viewport, window.tpp-android-fs list, window.tpp-android-fs list > row, window.tpp-android-fs list > row:hover, window.tpp-android-fs flowboxchild, window.tpp-android-fs flowboxchild:hover { background-color: transparent; background-image: none; border: none; box-shadow: none; } "
				"window.tpp-android-fs list > row.tpp-android-row button { color: #f8fafc; border-radius: 10px; padding: 6px; background-color: transparent; background-image: none; border: 1px solid transparent; } "
				"window.tpp-android-fs list > row.tpp-android-row button:hover { background-color: rgba(255, 255, 255, 0.14); border-color: rgba(255, 255, 255, 0.28); }",
				-1, nullptr);
			gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(ac), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
			g_object_unref(ac);
		}
		gtk_widget_set_app_paintable(pop, TRUE);
		if (GdkScreen* scr = gtk_widget_get_screen(pop))
			if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) gtk_widget_set_visual(pop, rgba);
		g_signal_connect(pop, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
			bool comp = gdk_screen_is_composited(gtk_widget_get_screen(w));
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			cairo_set_source_rgba(cr, 0.06, 0.09, 0.15, comp ? 0.88 : 1.0);
			cairo_paint(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			return FALSE;
		})), nullptr);
	} else {
		gtk_widget_set_size_request(vbox, is11 ? 520 : 450, is11 ? 450 : 390);
	}

	GtkWidget* search = gtk_search_entry_new();
	gtk_entry_set_alignment(GTK_ENTRY(search), 0.5f);
	gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Search apps (Right-click: Favorite / Pin)...");
	g_signal_connect(pop, "show", G_CALLBACK((+[](GtkWidget* w, gpointer d) {
		gtk_widget_grab_focus(GTK_WIDGET(d));
		gtk_entry_set_text(GTK_ENTRY(d), "");
		if (auto* fn = static_cast<std::function<void(const std::string&)>*>(g_object_get_data(G_OBJECT(w), "fill_std_fn"))) (*fn)("");
	})), search);

	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* app_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(app_list), GTK_SELECTION_SINGLE);
	gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(app_list), TRUE);
	gtk_widget_add_events(app_list, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
	g_signal_connect(app_list, "motion-notify-event", G_CALLBACK((+[](GtkWidget* lb, GdkEventMotion* ev, gpointer) -> gboolean {
		GtkListBoxRow* rw = gtk_list_box_get_row_at_y(GTK_LIST_BOX(lb), static_cast<gint>(ev->y));
		GtkListBoxRow* prev = static_cast<GtkListBoxRow*>(g_object_get_data(G_OBJECT(lb), "hover_row"));
		if (prev != rw) {
			if (prev && GTK_IS_WIDGET(prev)) gtk_style_context_remove_class(gtk_widget_get_style_context(GTK_WIDGET(prev)), "tpp-row-hover");
			if (rw && GTK_IS_WIDGET(rw) && !gtk_style_context_has_class(gtk_widget_get_style_context(GTK_WIDGET(rw)), "tpp-android-row")) gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(rw)), "tpp-row-hover");
			g_object_set_data(G_OBJECT(lb), "hover_row", rw);
		}
		return FALSE;
	})), nullptr);
	g_signal_connect(app_list, "leave-notify-event", G_CALLBACK((+[](GtkWidget* lb, GdkEventCrossing*, gpointer) -> gboolean {
		GtkListBoxRow* prev = static_cast<GtkListBoxRow*>(g_object_get_data(G_OBJECT(lb), "hover_row"));
		if (prev && GTK_IS_WIDGET(prev)) gtk_style_context_remove_class(gtk_widget_get_style_context(GTK_WIDGET(prev)), "tpp-row-hover");
		g_object_set_data(G_OBJECT(lb), "hover_row", nullptr);
		return FALSE;
	})), nullptr);
	GtkWidget* app_sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(app_sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(app_sc), app_list);
	gtk_widget_set_hexpand(hbox, TRUE);
	gtk_widget_set_hexpand(app_sc, TRUE);
	gtk_box_pack_start(GTK_BOX(hbox), app_sc, TRUE, TRUE, 0);
	if (!(startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu)) gtk_box_pack_start(GTK_BOX(hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);

	GtkWidget* places_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_widget_set_size_request(places_box, 150, -1);
	GtkWidget* pl_hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(pl_hdr), "<b>Places</b>");
	gtk_widget_set_halign(pl_hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(places_box), pl_hdr, FALSE, FALSE, 4);

	std::error_code pec;
	for (const auto& pl : get_standard_places(network_service::enabled_ref())) {
		if (pl.path != "trash:///" && pl.path != "computer:///" && pl.path != "network:///" && !fs::exists(pl.path, pec)) { pec.clear(); continue; }
		GtkWidget* pb = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(pb), GTK_RELIEF_NONE);
		GtkWidget* ph = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_box_pack_start(GTK_BOX(ph), gtk_image_new_from_icon_name(pl.icon, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
		GtkWidget* lbl = gtk_label_new(pl.name.c_str()); gtk_widget_set_halign(lbl, GTK_ALIGN_START);
		gtk_box_pack_start(GTK_BOX(ph), lbl, TRUE, TRUE, 0); gtk_container_add(GTK_CONTAINER(pb), ph);
		auto* pd = new std::pair<GtkWidget*, std::string>(pop, pl.path);
		g_signal_connect_data(pb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* x = static_cast<std::pair<GtkWidget*, std::string>*>(d);
			std::string target = x->second;
			pulse_panel_launch_cursor(750);
			close_active_panel_popup();
			g_idle_add(+[](gpointer p) -> gboolean {
				std::unique_ptr<std::string> tp(static_cast<std::string*>(p));
				open_new_window_for_path(*tp);
				return G_SOURCE_REMOVE;
			}, new std::string(std::move(target)));
		})), pd, [](gpointer d, GClosure*) { delete static_cast<std::pair<GtkWidget*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(places_box), pb, FALSE, FALSE, 0);
	}
	gtk_box_pack_start(GTK_BOX(places_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
	auto make_place_btn = [](const char* text, const char* ico) -> GtkWidget* {
		GtkWidget* b = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
		GtkWidget* h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_box_pack_start(GTK_BOX(h), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
		GtkWidget* l = gtk_label_new(text); gtk_widget_set_halign(l, GTK_ALIGN_START);
		gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0); gtk_container_add(GTK_CONTAINER(b), h);
		return b;
	};
	GtkWidget* run_btn = make_place_btn(tr("Run..."), "system-run-symbolic");
	g_signal_connect(run_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
		close_active_panel_popup();
		g_idle_add(+[](gpointer) -> gboolean { show_run_command_dialog(); return G_SOURCE_REMOVE; }, nullptr);
	})), nullptr);
	GtkWidget* pref_btn = make_place_btn("Panel Settings...", "preferences-system-symbolic");
	auto* p_pair = new std::pair<GtkWidget*, AppState*>(pop, app);
	g_signal_connect_data(pref_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* x = static_cast<std::pair<GtkWidget*, AppState*>*>(d);
		close_active_panel_popup(); show_panel_preferences_dialog(x->second);
	})), p_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<GtkWidget*, AppState*>*>(d); }, static_cast<GConnectFlags>(0));
	GtkWidget* sm_lk = make_place_btn(tr("Lock Screen"), "system-lock-screen-symbolic");
	g_signal_connect(sm_lk, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		gtk_widget_hide(GTK_WIDGET(d)); g_active_panel_popup = nullptr; show_desktop_lock_screen();
	})), pop);
	GtkWidget* lo_btn = make_place_btn(tr("Log Out..."), "system-log-out-symbolic");
	g_signal_connect(lo_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		gtk_widget_hide(GTK_WIDGET(d)); g_active_panel_popup = nullptr;
		show_kde_session_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr, 1);
	})), pop);
	gtk_box_pack_end(GTK_BOX(places_box), lo_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(places_box), sm_lk, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(places_box), pref_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(places_box), run_btn, FALSE, FALSE, 0);
	bool hide_places = (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu);
	if (!hide_places) gtk_box_pack_start(GTK_BOX(hbox), places_box, FALSE, FALSE, 0);
	else {
		gtk_widget_destroy(places_box);
		GtkWidget* fbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
		auto mk_fbtn = [&](const char* ico, const char* tip, GCallback cb, gpointer d) {
			GtkWidget* b = gtk_button_new_from_icon_name(ico, GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(b, tip);
			g_signal_connect(b, "clicked", cb, d);
			gtk_box_pack_start(GTK_BOX(fbar), b, FALSE, FALSE, 0);
		};
		mk_fbtn("system-run-symbolic", tr("Run..."), G_CALLBACK((+[](GtkButton*, gpointer){ close_active_panel_popup(); g_idle_add(+[](gpointer)->gboolean{ show_run_command_dialog(); return G_SOURCE_REMOVE; }, nullptr); })), nullptr);
		mk_fbtn("preferences-system-symbolic", "Panel Settings...", G_CALLBACK((+[](GtkButton*, gpointer d){ close_active_panel_popup(); show_panel_preferences_dialog(static_cast<AppState*>(d)); })), app);
		mk_fbtn("system-lock-screen-symbolic", tr("Lock Screen"), G_CALLBACK((+[](GtkButton*, gpointer){ close_active_panel_popup(); show_desktop_lock_screen(); })), nullptr);
		mk_fbtn("system-log-out-symbolic", tr("Log Out..."), G_CALLBACK((+[](GtkButton*, gpointer){ close_active_panel_popup(); show_kde_session_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr, 1); })), nullptr);
		g_object_set_data(G_OBJECT(vbox), "android_fbar", fbar);
	}

	GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	if (GtkWidget* fb_w = static_cast<GtkWidget*>(g_object_steal_data(G_OBJECT(vbox), "android_fbar")))
		gtk_box_pack_end(GTK_BOX(srow), fb_w, FALSE, FALSE, 2);
	GtkWidget* ref_btn = gtk_button_new_from_icon_name("view-refresh-symbolic", GTK_ICON_SIZE_MENU);
	gtk_widget_set_valign(ref_btn, GTK_ALIGN_CENTER);
	gtk_button_set_relief(GTK_BUTTON(ref_btn), GTK_RELIEF_NONE);
	gtk_widget_set_tooltip_text(ref_btn, "Reload Installed Applications");
	GtkWidget* add_app_btn = gtk_button_new_from_icon_name("list-add-symbolic", GTK_ICON_SIZE_MENU);
	gtk_widget_set_valign(add_app_btn, GTK_ALIGN_CENTER);
	gtk_button_set_relief(GTK_BUTTON(add_app_btn), GTK_RELIEF_NONE);
	gtk_widget_set_tooltip_text(add_app_btn, "Add Custom App to Start Menu...");
	g_signal_connect(add_app_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
		close_active_panel_popup();
		g_idle_add(+[](gpointer) -> gboolean {
			show_edit_quick_app_dialog("", "", true);
			return G_SOURCE_REMOVE;
		}, nullptr);
	})), nullptr);
	GtkWidget* exp_all_btn = gtk_button_new_from_icon_name("format-indent-more-symbolic", GTK_ICON_SIZE_MENU);
	gtk_widget_set_valign(exp_all_btn, GTK_ALIGN_CENTER);
	gtk_button_set_relief(GTK_BUTTON(exp_all_btn), GTK_RELIEF_NONE);
	gtk_widget_set_tooltip_text(exp_all_btn, "Expand All Categories");
	gtk_box_pack_start(GTK_BOX(srow), search, TRUE, TRUE, 0);
	if (g_panel && g_panel->cfg.safe_mode) {
		GtkWidget* sm_safe = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(sm_safe), "<span foreground='#f59e0b' weight='bold' size='small'>[Safe Mode]</span>");
		gtk_widget_set_tooltip_text(sm_safe, "Safe Mode: Clean defaults active (changes will not overwrite user configs)");
		gtk_box_pack_start(GTK_BOX(srow), sm_safe, FALSE, FALSE, 4);
	}
	gtk_box_pack_end(GTK_BOX(srow), ref_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(srow), exp_all_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(srow), add_app_btn, FALSE, FALSE, 0);
	if (is_android_fs) {
		gtk_widget_set_size_request(search, 460, 36);
		GtkWidget* cls_b = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
		gtk_button_set_relief(GTK_BUTTON(cls_b), GTK_RELIEF_NONE);
		gtk_widget_set_tooltip_text(cls_b, "Close Launcher (Esc)");
		g_signal_connect(cls_b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer){ close_active_panel_popup(); }), nullptr);
		gtk_box_pack_end(GTK_BOX(srow), cls_b, FALSE, FALSE, 4);
		gtk_box_pack_start(GTK_BOX(vbox), srow, FALSE, FALSE, 6);
		if (startmenu_service::cfg().enabled)
			if (GtkWidget* ubar = startmenu_service::build_utility_bar())
				gtk_box_pack_start(GTK_BOX(vbox), ubar, FALSE, FALSE, 4);
		gtk_box_pack_start(GTK_BOX(vbox), hbox, TRUE, TRUE, 6);
	} else {
		if (startmenu_service::cfg().enabled)
			if (GtkWidget* ubar = startmenu_service::build_utility_bar())
				gtk_box_pack_start(GTK_BOX(vbox), ubar, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), hbox, TRUE, TRUE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), srow, FALSE, FALSE, 0);
	}

	auto* expanded_cats = new std::unordered_set<std::string>{"Favorites", "Recent"};
	g_object_set_data_full(G_OBJECT(pop), "exp_cats", expanded_cats, [](gpointer d) { delete static_cast<std::unordered_set<std::string>*>(d); });

	auto app_list_weak = std::make_shared<GtkWidget*>(app_list);
	g_object_add_weak_pointer(G_OBJECT(app_list), reinterpret_cast<gpointer*>(app_list_weak.get()));
	auto fill_apps = [app_list_weak, expanded_cats](const std::string& q_raw) {
		GtkWidget* app_list = *app_list_weak;
		if (!app_list || !GTK_IS_LIST_BOX(app_list)) return;
		g_object_set_data(G_OBJECT(app_list), "hover_row", nullptr);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(app_list));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		std::string q = to_lower(q_raw);
		GtkListBoxRow* only_row = nullptr;
		int match_cnt = 0;

		auto add_hdr = [&](const std::string& cat_name, const char* ico_name, size_t cnt) {
			bool open = (expanded_cats->count(cat_name) > 0);
			GtkWidget* hrow = gtk_list_box_row_new();
			GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			gtk_container_set_border_width(GTK_CONTAINER(hb), 4);
			gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name(ico_name, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			GtkWidget* hl = gtk_label_new(nullptr);
			gchar* esc = g_markup_escape_text(cat_name.c_str(), -1);
			gchar* mk = g_strdup_printf("<b>%s %s</b> <span alpha='65%%'>(%zu)</span>", open ? "▾" : "▸", esc, cnt);
			gtk_label_set_markup(GTK_LABEL(hl), mk);
			g_free(esc); g_free(mk);
			gtk_widget_set_halign(hl, GTK_ALIGN_START);
			gtk_box_pack_start(GTK_BOX(hb), hl, TRUE, TRUE, 0);
			gtk_container_add(GTK_CONTAINER(hrow), hb);
			g_object_set_data_full(G_OBJECT(hrow), "toggle_cat", g_strdup(cat_name.c_str()), g_free);
			gtk_list_box_insert(GTK_LIST_BOX(app_list), hrow, -1);
		};
		auto add_app_row = [&](const AppDesktopItem& item, bool indent) {
			GtkWidget* row = gtk_list_box_row_new();
			only_row = GTK_LIST_BOX_ROW(row);
			++match_cnt;
			GtkWidget* rh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
			gtk_container_set_border_width(GTK_CONTAINER(rh), 4);
			if (indent) gtk_widget_set_margin_start(rh, 14);
			GtkWidget* ico = nullptr;
			if (!item.icon.empty() && item.icon[0] == '/' && g_file_test(item.icon.c_str(), G_FILE_TEST_EXISTS)) {
				if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(item.icon.c_str(), 22, 22, TRUE, nullptr)) {
					ico = gtk_image_new_from_pixbuf(pb); g_object_unref(pb);
				}
			}
			if (!ico) {
				ico = item.icon.empty() ? gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_LARGE_TOOLBAR)
					: gtk_image_new_from_icon_name(item.icon.c_str(), GTK_ICON_SIZE_LARGE_TOOLBAR);
				gtk_image_set_pixel_size(GTK_IMAGE(ico), 22);
			}
			std::string tip = item.comment.empty() ? item.exec : (item.comment + "\n" + item.exec);
			if (!tip.empty()) gtk_widget_set_tooltip_text(row, tip.c_str());
			GtkWidget* lbl = gtk_label_new(item.name.c_str());
			gtk_widget_set_halign(lbl, GTK_ALIGN_START);
			gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
			gtk_box_pack_start(GTK_BOX(rh), ico, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(rh), lbl, TRUE, TRUE, 0);
			gtk_container_add(GTK_CONTAINER(row), rh);
			g_object_set_data_full(G_OBJECT(row), "exec_cmd", g_strdup(item.exec.c_str()), g_free);
			std::string spec = item.name + ";" + item.icon + ";" + item.exec;
			g_object_set_data_full(G_OBJECT(row), "pin_spec", g_strdup(spec.c_str()), g_free);
			if (!item.desktop_id.empty()) g_object_set_data_full(G_OBJECT(row), "desktop_id", g_strdup(item.desktop_id.c_str()), g_free);

			gtk_list_box_insert(GTK_LIST_BOX(app_list), row, -1);
		};
		const auto& all_apps = load_installed_apps();
		if (!q.empty() && !(startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu)) {
			std::unordered_map<std::string, int> freq_map;
			{
				std::ifstream rin(recent_apps_path());
				std::string rln;
				while (std::getline(rin, rln)) {
					size_t tab = rln.find('\t');
					if (tab != std::string::npos && tab > 0)
						freq_map[rln.substr(tab + 1)] = std::atoi(rln.substr(0, tab).c_str());
				}
			}
			struct ScoredApp { int score; const AppDesktopItem* item; };
			std::vector<ScoredApp> hits;
			for (const auto& item : all_apps) {
				if (g_panel && !g_panel->cfg.show_hidden_apps && g_panel->cfg.hidden_apps.count(item.exec)) continue;
				std::string nl = to_lower(item.name), cl = to_lower(item.comment), el = to_lower(item.exec);
				int sc = 0;
				if (nl == q) sc = 1000;
				else if (nl.rfind(q, 0) == 0) sc = 600;
				else if (nl.find(" " + q) != std::string::npos || nl.find("-" + q) != std::string::npos) sc = 400;
				else if (nl.find(q) != std::string::npos) sc = 250;
				else if (el.find(q) != std::string::npos) sc = 120;
				else if (cl.find(q) != std::string::npos) sc = 60;
				else continue;
				std::string sp = item.name + ";" + item.icon + ";" + item.exec;
				if (auto fit = freq_map.find(sp); fit != freq_map.end()) sc += std::min(500, fit->second * 60);
				hits.push_back({sc, &item});
			}
			std::stable_sort(hits.begin(), hits.end(), [](const ScoredApp& a, const ScoredApp& b) { return a.score > b.score; });
			for (size_t hi = 0; hi < hits.size(); ++hi) {
				add_app_row(*hits[hi].item, false);
				if (hi == 0 && only_row) gtk_list_box_select_row(GTK_LIST_BOX(app_list), only_row);
			}
		} else if (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu) {
			auto make_icon_tile = [](const AppDesktopItem& it, int isz) -> GtkWidget* {
				GtkWidget* btn = gtk_button_new();
				gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
				gtk_widget_set_tooltip_text(btn, it.name.c_str());
				GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
				gtk_widget_set_size_request(vb, 108, 86);
				GtkWidget* im = nullptr;
				if (!it.icon.empty() && it.icon[0] == '/' && g_file_test(it.icon.c_str(), G_FILE_TEST_EXISTS)) {
					if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(it.icon.c_str(), isz, isz, TRUE, nullptr)) {
						im = gtk_image_new_from_pixbuf(pb); g_object_unref(pb);
					}
				}
				if (!im) {
					im = gtk_image_new_from_icon_name(it.icon.empty() ? "application-x-executable" : it.icon.c_str(), GTK_ICON_SIZE_DIALOG);
					gtk_image_set_pixel_size(GTK_IMAGE(im), isz);
				}
				int pr_val = startmenu_service::app_priorities()[it.exec];
				std::string disp_n = (pr_val > 0 ? "★ " : "") + it.name;
				GtkWidget* lb = gtk_label_new(disp_n.c_str());
				gtk_label_set_max_width_chars(GTK_LABEL(lb), 14);
				gtk_label_set_ellipsize(GTK_LABEL(lb), PANGO_ELLIPSIZE_END);
				gtk_box_pack_start(GTK_BOX(vb), im, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(vb), lb, FALSE, FALSE, 0);
				gtk_container_add(GTK_CONTAINER(btn), vb);
				std::string spec = it.name + ";" + it.icon + ";" + it.exec;
				gtk_widget_add_events(btn, GDK_BUTTON_PRESS_MASK);
				auto* rdata = new std::pair<std::string, std::string>(it.exec, spec);
				g_signal_connect_data(btn, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
					if (ev->type != GDK_BUTTON_PRESS || ev->button != 3 || !g_panel) return FALSE;
					auto* pr = static_cast<std::pair<std::string, std::string>*>(d);
					GtkWidget* m = create_self_unreffing_menu();
					GtkWidget* up_p = make_panel_mnem_item(m, "Boost App Priority");
					g_signal_connect_data(up_p, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
						startmenu_service::app_priorities()[*static_cast<std::string*>(p)] += 10;
						startmenu_service::save_priorities(); refresh_start_menu_list();
					})), new std::string(pr->first), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), up_p);
					if (startmenu_service::app_priorities()[pr->first] != 0) {
						GtkWidget* rst_p = make_panel_mnem_item(m, "Reset App Priority");
						g_signal_connect_data(rst_p, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							startmenu_service::app_priorities().erase(*static_cast<std::string*>(p));
							startmenu_service::save_priorities(); refresh_start_menu_list();
						})), new std::string(pr->first), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), rst_p);
					}
					GtkWidget* pit = make_panel_mnem_item(m, "Pin / Unpin Panel");
					g_signal_connect_data(pit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
						if (!g_panel) return;
						std::string s = *static_cast<std::string*>(p); auto& q = g_panel->cfg.quick_apps;
						auto it = std::find(q.begin(), q.end(), s); if (it != q.end()) q.erase(it); else q.push_back(s);
						g_panel->cfg.save(); close_active_panel_popup();
						g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
					})), new std::string(pr->second), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), pit);
					gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev); return TRUE;
				})), rdata, [](gpointer d, GClosure*){ delete static_cast<std::pair<std::string, std::string>*>(d); }, static_cast<GConnectFlags>(0));
				auto* ldata = new std::pair<std::string, std::string>(it.exec, spec);
				g_signal_connect_data(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
					auto* pr = static_cast<std::pair<std::string, std::string>*>(d);
					record_recent_app(pr->second);
					close_active_panel_popup();
					spawn_detached_cmd(pr->first);
				})), ldata, [](gpointer d, GClosure*){ delete static_cast<std::pair<std::string, std::string>*>(d); }, static_cast<GConnectFlags>(0));
				return btn;
			};
			auto rec_items = load_recent_apps();
			if (q.empty() && !rec_items.empty()) {
				GtkWidget* rrow = gtk_list_box_row_new();
				gtk_style_context_add_class(gtk_widget_get_style_context(rrow), "tpp-android-row");
				gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(rrow), FALSE);
				gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(rrow), FALSE);
				GtkWidget* rvb_wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
				GtkWidget* rtitle = gtk_label_new(nullptr);
				gtk_label_set_markup(GTK_LABEL(rtitle), "<small><b>Recent</b></small>");
				gtk_widget_set_halign(rtitle, GTK_ALIGN_START);
				gtk_widget_set_opacity(rtitle, 0.72);
				gtk_box_pack_start(GTK_BOX(rvb_wrap), rtitle, FALSE, FALSE, 0);
				GtkWidget* rhb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
				int mon_w_now = get_primary_monitor_rect(false).width;
				size_t max_rec = static_cast<size_t>(std::clamp((mon_w_now - 64) / 128, 4, 12));
				for (size_t ri = 0; ri < std::min<size_t>(max_rec, rec_items.size()); ++ri)
					gtk_box_pack_start(GTK_BOX(rhb), make_icon_tile(rec_items[ri], 44), FALSE, FALSE, 6);
				gtk_box_pack_start(GTK_BOX(rvb_wrap), rhb, FALSE, FALSE, 0);
				gtk_container_add(GTK_CONTAINER(rrow), rvb_wrap);
				gtk_list_box_insert(GTK_LIST_BOX(app_list), rrow, -1);
			}
			std::vector<const AppDesktopItem*> sorted_apps;
			for (const auto& it : all_apps) {
				if (g_panel && !g_panel->cfg.show_hidden_apps && g_panel->cfg.hidden_apps.count(it.exec)) continue;
				if (!q.empty() && to_lower(it.name).find(q) == std::string::npos && to_lower(it.exec).find(q) == std::string::npos) continue;
				sorted_apps.push_back(&it);
			}
			std::stable_sort(sorted_apps.begin(), sorted_apps.end(), [](const AppDesktopItem* a, const AppDesktopItem* b) {
				int pa = startmenu_service::app_priorities()[a->exec], pb = startmenu_service::app_priorities()[b->exec];
				return pa != pb ? (pa > pb) : (g_ascii_strcasecmp(a->name.c_str(), b->name.c_str()) < 0);
			});
			GtkWidget* grow = gtk_list_box_row_new();
			gtk_style_context_add_class(gtk_widget_get_style_context(grow), "tpp-android-row");
			gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(grow), FALSE);
			gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(grow), FALSE);
			gtk_widget_set_hexpand(grow, TRUE);
			gtk_widget_set_halign(grow, GTK_ALIGN_FILL);
			GtkWidget* fb = gtk_flow_box_new();
			gtk_widget_set_hexpand(fb, TRUE);
			gtk_widget_set_halign(fb, GTK_ALIGN_FILL);
			gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(fb), GTK_SELECTION_NONE);
			int dyn_cols = std::clamp((get_primary_monitor_rect(false).width - 64) / 128, 4, 14);
			gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(fb), dyn_cols);
			gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(fb), std::min(4, dyn_cols));
			gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(fb), 12);
			gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(fb), 12);
			gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(fb), TRUE);
			gtk_widget_set_valign(fb, GTK_ALIGN_START);
			for (const auto* it : sorted_apps)
				gtk_flow_box_insert(GTK_FLOW_BOX(fb), make_icon_tile(*it, 48), -1);
			gtk_container_add(GTK_CONTAINER(grow), fb);
			gtk_list_box_insert(GTK_LIST_BOX(app_list), grow, -1);
		} else {
			std::vector<AppDesktopItem> fav_items;
			const auto& favs = (g_panel && g_panel->cfg.favorites_init) ? g_panel->cfg.favorite_apps
			                 : (g_panel ? g_panel->cfg.quick_apps : std::vector<std::string>{});
			for (const auto& sp : favs) {
				size_t t1 = sp.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : sp.find(';', t1 + 1);
				if (t2 != std::string::npos) fav_items.push_back({"", sp.substr(0, t1), sp.substr(t2 + 1), "", sp.substr(t1 + 1, t2 - t1 - 1), "", "Favorites", "", {}});
			}
			if (!fav_items.empty()) {
				add_hdr("Favorites", "emblem-favorite-symbolic", fav_items.size());
				if (expanded_cats->count("Favorites")) for (const auto& it : fav_items) add_app_row(it, true);
			}
			auto rec_items = load_recent_apps();
			if (!rec_items.empty()) {
				add_hdr("Recent", "document-open-recent-symbolic", rec_items.size());
				if (expanded_cats->count("Recent")) for (const auto& it : rec_items) add_app_row(it, true);
			}
			const std::vector<std::pair<const char*, const char*>> cats = {
				{"Accessories", "applications-accessories-symbolic"}, {"Development", "applications-development-symbolic"},
				{"Graphics", "applications-graphics-symbolic"}, {"Internet", "applications-internet-symbolic"},
				{"Multimedia", "applications-multimedia-symbolic"}, {"Office", "applications-office-symbolic"},
				{"Settings", "preferences-system-symbolic"}, {"System", "applications-system-symbolic"}
			};
			for (const auto& c : cats) {
				std::vector<const AppDesktopItem*> grp;
				for (const auto& it : all_apps) if (it.category == c.first && (!g_panel || g_panel->cfg.show_hidden_apps || !g_panel->cfg.hidden_apps.count(it.exec))) grp.push_back(&it);
				if (grp.empty()) continue;
				add_hdr(c.first, c.second, grp.size());
				if (expanded_cats->count(c.first)) for (const auto* it : grp) add_app_row(*it, true);
			}
		}
		if (!q_raw.empty() && startmenu_service::cfg().enabled && startmenu_service::cfg().web_search) {
			auto add_web_row = [&](const std::string& term, bool is_sugg) {
				GtkWidget* wrow = gtk_list_box_row_new();
				if (match_cnt == 0 && !is_sugg) only_row = GTK_LIST_BOX_ROW(wrow);
				GtkWidget* wh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
				gtk_container_set_border_width(GTK_CONTAINER(wh), 5);
				gtk_box_pack_start(GTK_BOX(wh), gtk_image_new_from_icon_name(is_sugg ? "edit-find-symbolic" : "web-browser-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				std::string eng = startmenu_service::web_engine_label(startmenu_service::cfg().web_engine);
				std::string lbl_txt = is_sugg ? (term + "  —  Search " + eng) : ("Search " + eng + " for \"" + term + "\"");
				GtkWidget* wl = gtk_label_new(lbl_txt.c_str());
				gtk_widget_set_halign(wl, GTK_ALIGN_START);
				gtk_label_set_ellipsize(GTK_LABEL(wl), PANGO_ELLIPSIZE_END);
				gtk_box_pack_start(GTK_BOX(wh), wl, TRUE, TRUE, 0);
				gtk_container_add(GTK_CONTAINER(wrow), wh);
				g_object_set_data_full(G_OBJECT(wrow), "web_query", g_strdup(term.c_str()), g_free);
				gtk_list_box_insert(GTK_LIST_BOX(app_list), wrow, -1);
			};
			add_web_row(q_raw, false);
			static std::atomic<uint64_t> web_gen{0};
			uint64_t my_g = ++web_gen;
			std::string qcopy = q_raw;
			GtkWidget* lb_ref = GTK_WIDGET(g_object_ref(app_list));
			std::thread([lb_ref, my_g, qcopy]() {
				usleep(220000);
				if (web_gen.load() != my_g) { g_idle_add(+[](gpointer x)->gboolean{ g_object_unref(x); return G_SOURCE_REMOVE; }, lb_ref); return; }
				auto sugs = startmenu_service::fetch_web_suggestions(qcopy);
				struct WebRes { GtkWidget* lb; uint64_t g; std::vector<std::string> list; };
				auto* wr = new WebRes{lb_ref, my_g, std::move(sugs)};
				g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
					std::unique_ptr<WebRes> h(static_cast<WebRes*>(d));
					if (web_gen.load() == h->g && GTK_IS_LIST_BOX(h->lb) && gtk_widget_get_visible(h->lb)) {
						std::string eng = startmenu_service::web_engine_label(startmenu_service::cfg().web_engine);
						for (const auto& s : h->list) {
							GtkWidget* r = gtk_list_box_row_new();
							GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
							gtk_container_set_border_width(GTK_CONTAINER(hb), 4);
							gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name("edit-find-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
							GtkWidget* l = gtk_label_new((s + "  —  " + eng).c_str());
							gtk_widget_set_halign(l, GTK_ALIGN_START);
							gtk_box_pack_start(GTK_BOX(hb), l, TRUE, TRUE, 0);
							gtk_container_add(GTK_CONTAINER(r), hb);
							g_object_set_data_full(G_OBJECT(r), "web_query", g_strdup(s.c_str()), g_free);
							gtk_list_box_insert(GTK_LIST_BOX(h->lb), r, -1);
						}
						gtk_widget_show_all(h->lb);
					}
					g_object_unref(h->lb);
					return G_SOURCE_REMOVE;
				}, wr);
			}).detach();
		}
		gtk_widget_show_all(app_list);
		if (only_row) gtk_list_box_select_row(GTK_LIST_BOX(app_list), only_row);
	};

	fill_apps("");
	auto* f_fn = new decltype(fill_apps)(fill_apps);
	g_object_set_data_full(G_OBJECT(pop), "fill_fn", f_fn, [](gpointer d) { delete static_cast<decltype(fill_apps)*>(d); });
	auto* f_std = new std::function<void(const std::string&)>(fill_apps);
	g_object_set_data_full(G_OBJECT(pop), "fill_std_fn", f_std, [](gpointer d) { delete static_cast<std::function<void(const std::string&)>*>(d); });
	g_object_set_data(G_OBJECT(pop), "search_ent", search);
	g_signal_connect(ref_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		GObject* p = G_OBJECT(d);
		auto* fn = static_cast<decltype(fill_apps)*>(g_object_get_data(p, "fill_fn"));
		GtkWidget* se = static_cast<GtkWidget*>(g_object_get_data(p, "search_ent"));
		if (fn && GTK_IS_ENTRY(se)) { (void)load_installed_apps(true); (*fn)(gtk_entry_get_text(GTK_ENTRY(se))); }
	})), pop);
	g_object_set_data(G_OBJECT(pop), "exp_all_btn", exp_all_btn);
	g_signal_connect(exp_all_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		GObject* p = G_OBJECT(d);
		auto* ec = static_cast<std::unordered_set<std::string>*>(g_object_get_data(p, "exp_cats"));
		auto* fn = static_cast<decltype(fill_apps)*>(g_object_get_data(p, "fill_fn"));
		GtkWidget* se = static_cast<GtkWidget*>(g_object_get_data(p, "search_ent"));
		if (!ec || !fn || !GTK_IS_ENTRY(se)) return;
		static const char* kAllCats[] = {"Favorites", "Recent", "Accessories", "Development", "Graphics", "Internet", "Multimedia", "Office", "Settings", "System"};
		bool all_open = true;
		for (const char* c : kAllCats) if (!ec->count(c)) { all_open = false; break; }
		ec->clear();
		if (!all_open) {
			for (const char* c : kAllCats) ec->insert(c);
			gtk_button_set_image(b, gtk_image_new_from_icon_name("format-indent-less-symbolic", GTK_ICON_SIZE_MENU));
			gtk_widget_set_tooltip_text(GTK_WIDGET(b), "Collapse All Categories");
		} else {
			ec->insert("Favorites");
			gtk_button_set_image(b, gtk_image_new_from_icon_name("format-indent-more-symbolic", GTK_ICON_SIZE_MENU));
			gtk_widget_set_tooltip_text(GTK_WIDGET(b), "Expand All Categories");
		}
		gtk_entry_set_text(GTK_ENTRY(se), "");
		(*fn)("");
	})), pop);
	g_signal_connect(search, "search-changed", G_CALLBACK((+[](GtkSearchEntry* se, gpointer d) {
		(*static_cast<decltype(fill_apps)*>(d))(gtk_entry_get_text(GTK_ENTRY(se)));
	})), f_fn);
	gtk_widget_add_events(app_list, GDK_BUTTON_PRESS_MASK);
	g_signal_connect(app_list, "button-press-event", G_CALLBACK((+[](GtkWidget* lb, GdkEventButton* ev, gpointer d) -> gboolean {
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 1 && startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu) {
			if (!gtk_list_box_get_row_at_y(GTK_LIST_BOX(lb), static_cast<gint>(ev->y))) {
				close_active_panel_popup();
			}
			return TRUE;
		}
		if (ev->type != GDK_BUTTON_PRESS || ev->button != 3 || !g_panel) return FALSE;
		GtkListBoxRow* rw = gtk_list_box_get_row_at_y(GTK_LIST_BOX(lb), static_cast<gint>(ev->y));
		const char* sp = rw ? static_cast<const char*>(g_object_get_data(G_OBJECT(rw), "pin_spec")) : nullptr;
		if (!sp) return TRUE;
		const char* did = static_cast<const char*>(g_object_get_data(G_OBJECT(rw), "desktop_id"));
		std::string spec_s(sp), desk_id(did ? did : "");
		GtkWidget* pop_w = GTK_WIDGET(d);
		g_object_set_data(G_OBJECT(pop_w), "ctx_menu_open", GINT_TO_POINTER(1));
		GtkWidget* m = gtk_menu_new(); g_object_ref_sink(m);
		g_signal_connect(m, "deactivate", G_CALLBACK((+[](GtkMenuShell* ms, gpointer pw) {
			if (GTK_IS_WIDGET(pw)) g_object_set_data(G_OBJECT(pw), "ctx_menu_open", nullptr);
			g_idle_add(+[](gpointer x)->gboolean{ g_object_unref(x); return G_SOURCE_REMOVE; }, ms);
		})), pop_w);
		std::string sm_cmd;
		if (size_t s1 = spec_s.find(';'); s1 != std::string::npos) {
			if (size_t s2 = spec_s.find(';', s1 + 1); s2 != std::string::npos) sm_cmd = spec_s.substr(s2 + 1);
		}
		bool added_acts = false;
		for (const auto& ap : load_installed_apps()) {
			if (!sm_cmd.empty() && ap.exec == sm_cmd && !ap.extra_actions.empty()) {
				for (const auto& act : ap.extra_actions) {
					GtkWidget* ai = gtk_menu_item_new_with_label(act.first.c_str());
					auto* acmd = new std::string(act.second);
					g_signal_connect_data(ai, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
						std::string c = *static_cast<std::string*>(p);
						if (g_active_panel_popup) { gtk_widget_destroy(g_active_panel_popup); g_active_panel_popup = nullptr; }
						spawn_detached_cmd(c);
					})), acmd, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), ai);
					added_acts = true;
				}
				break;
			}
		}
		if (added_acts) gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
		const auto& favs = g_panel->cfg.favorites_init ? g_panel->cfg.favorite_apps : g_panel->cfg.quick_apps;
		bool is_fav = (std::find(favs.begin(), favs.end(), spec_s) != favs.end());
		GtkWidget* fit = make_panel_mnem_item(m, is_fav ? "Remove from Favorites" : "Add to Favorites");
		auto* fcopy = new std::string(spec_s);
		g_signal_connect_data(fit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
			std::string s = *static_cast<std::string*>(p);
			if (!g_panel) return;
			auto& fv = g_panel->cfg.favorite_apps;
			if (!g_panel->cfg.favorites_init) { fv = g_panel->cfg.quick_apps; g_panel->cfg.favorites_init = true; }
			auto it = std::find(fv.begin(), fv.end(), s);
			if (it != fv.end()) fv.erase(it); else fv.push_back(s);
			g_panel->cfg.save();
			refresh_start_menu_list();
		})), fcopy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
		gtk_menu_shell_append(GTK_MENU_SHELL(m), fit);
		if (!sm_cmd.empty()) {
			bool is_hid = (g_panel->cfg.hidden_apps.count(sm_cmd) > 0);
			GtkWidget* hit = make_panel_mnem_item(m, is_hid ? "Unhide in Menu" : "Hide from Menu");
			auto* hcopy = new std::string(sm_cmd);
			g_signal_connect_data(hit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
				std::string c = *static_cast<std::string*>(p);
				if (!g_panel) return;
				if (g_panel->cfg.hidden_apps.count(c)) g_panel->cfg.hidden_apps.erase(c);
				else g_panel->cfg.hidden_apps.insert(c);
				g_panel->cfg.save();
				refresh_start_menu_list();
			})), hcopy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(m), hit);
			if (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu) {
				GtkWidget* up_p = make_panel_mnem_item(m, "Boost App Priority");
				g_signal_connect_data(up_p, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
					std::string c = *static_cast<std::string*>(p);
					startmenu_service::app_priorities()[c] += 10;
					startmenu_service::save_priorities();
					refresh_start_menu_list();
				})), new std::string(sm_cmd), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
				gtk_menu_shell_append(GTK_MENU_SHELL(m), up_p);
				if (startmenu_service::app_priorities()[sm_cmd] != 0) {
					GtkWidget* rst_p = make_panel_mnem_item(m, "Reset App Priority");
					g_signal_connect_data(rst_p, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
						std::string c = *static_cast<std::string*>(p);
						startmenu_service::app_priorities().erase(c);
						startmenu_service::save_priorities();
						refresh_start_menu_list();
					})), new std::string(sm_cmd), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), rst_p);
				}
			}
		}
		auto& qa = g_panel->cfg.quick_apps;
		bool is_pin = (std::find(qa.begin(), qa.end(), spec_s) != qa.end());
		GtkWidget* pit = make_panel_mnem_item(m, is_pin ? "Unpin from Panel" : "Pin to Panel");
		auto* pcopy = new std::string(spec_s);
		g_signal_connect_data(pit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
			std::string s = *static_cast<std::string*>(p);
			if (!g_panel) return;
			auto& q = g_panel->cfg.quick_apps;
			auto it = std::find(q.begin(), q.end(), s);
			bool added = (it == q.end());
			if (!added) q.erase(it); else q.push_back(s);
			g_panel->cfg.save(); close_active_panel_popup();
			std::string aname = s.substr(0, s.find(';'));
			if (g_panel->app) show_desktop_osd(g_panel->app,
				(added ? "Pinned " : "Unpinned ") + aname +
				(added ? " to Panel" : " from Panel"));
			g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
		})), pcopy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
		gtk_menu_shell_append(GTK_MENU_SHELL(m), pit);
		gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
		GtkWidget* eit = make_panel_mnem_item(m, "Edit Shortcut...");
		auto* ecopy = new std::pair<std::string, std::string>(spec_s, desk_id);
		g_signal_connect_data(eit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
			auto* pr = static_cast<std::pair<std::string, std::string>*>(p);
			std::string sp_c = pr->first, id_c = pr->second;
			close_active_panel_popup();
			g_idle_add(+[](gpointer d) -> gboolean {
				std::unique_ptr<std::pair<std::string, std::string>> h(static_cast<std::pair<std::string, std::string>*>(d));
				show_edit_quick_app_dialog(h->first, h->second);
				return G_SOURCE_REMOVE;
			}, new std::pair<std::string, std::string>(std::move(sp_c), std::move(id_c)));
		})), ecopy, [](gpointer p, GClosure*){ delete static_cast<std::pair<std::string, std::string>*>(p); }, static_cast<GConnectFlags>(0));
		gtk_menu_shell_append(GTK_MENU_SHELL(m), eit);
		if (!desk_id.empty()) {
			const char* hm = std::getenv("HOME");
			fs::path user_f = fs::path(hm ? hm : "/tmp") / ".local/share/applications" / desk_id;
			std::error_code uec;
			if (fs::is_regular_file(user_f, uec)) {
				bool is_custom = (desk_id.rfind("thunarcpp-custom-", 0) == 0);
				GtkWidget* rit = make_panel_mnem_item(m, is_custom ? "Delete Custom App" : "Reset Override");
				auto* rcopy = new std::pair<std::string, std::string>(spec_s, user_f.string());
				g_signal_connect_data(rit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
					auto* pr = static_cast<std::pair<std::string, std::string>*>(p);
					std::error_code rec;
					fs::remove(pr->second, rec);
					if (g_panel) {
						auto& fv = g_panel->cfg.favorite_apps;
						fv.erase(std::remove(fv.begin(), fv.end(), pr->first), fv.end());
						auto& qa = g_panel->cfg.quick_apps;
						qa.erase(std::remove(qa.begin(), qa.end(), pr->first), qa.end());
						g_panel->cfg.save();
					}
					(void)load_installed_apps(true);
					close_active_panel_popup();
					g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
				})), rcopy, [](gpointer p, GClosure*){ delete static_cast<std::pair<std::string, std::string>*>(p); }, static_cast<GConnectFlags>(0));
				gtk_menu_shell_append(GTK_MENU_SHELL(m), rit);
			}
		}
		std::error_code rec_ec; if (fs::is_regular_file(recent_apps_path(), rec_ec)) {
			gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
			GtkWidget* inv_it = make_panel_mnem_item(m, tr("Remove Invalid Recent"));
			g_signal_connect(inv_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
				size_t n = remove_invalid_recent_apps();
				refresh_start_menu_list();
				if (g_panel && g_panel->app) {
					show_desktop_osd(g_panel->app, n > 0
						? ("Removed " + std::to_string(n) + " invalid recent app(s)")
						: "All recent apps are valid");
				}
			})), nullptr);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), inv_it);
			GtkWidget* cl_it = make_panel_mnem_item(m, tr("Clear Recent Apps"));
			g_signal_connect(cl_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
				std::error_code ec; fs::remove(recent_apps_path(), ec);
				refresh_start_menu_list();
			})), nullptr);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), cl_it);
		}
		gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev);
		return TRUE;
	})), pop);
	g_signal_connect(app_list, "row-activated", G_CALLBACK((+[](GtkListBox*, GtkListBoxRow* r, gpointer d) {
		GObject* p = G_OBJECT(d);
		if (const char* wq = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "web_query"))) {
			std::string qstr(wq);
			close_active_panel_popup();
			startmenu_service::open_web_search(qstr);
			return;
		}
		if (const char* tc = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "toggle_cat"))) {
			auto* ec = static_cast<std::unordered_set<std::string>*>(g_object_get_data(p, "exp_cats"));
			auto* fn = static_cast<decltype(fill_apps)*>(g_object_get_data(p, "fill_fn"));
			GtkWidget* se = static_cast<GtkWidget*>(g_object_get_data(p, "search_ent"));
			if (ec) { if (ec->count(tc)) ec->erase(tc); else ec->insert(tc); }
			if (fn && GTK_IS_ENTRY(se)) (*fn)(gtk_entry_get_text(GTK_ENTRY(se)));
			return;
		}
		const char* cmd = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "exec_cmd"));
		const char* pspec = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "pin_spec"));
		if (pspec && *pspec) record_recent_app(pspec);
		pulse_panel_launch_cursor(750);
		close_active_panel_popup();
		if (cmd && *cmd) {
			std::string cstr(cmd);
			if (cstr.find("thunarcpp") != std::string::npos || cstr.find("thunar-cpp") != std::string::npos) {
				bool is_dv = (cstr.find("-driveview") != std::string::npos);
				const char* hm = std::getenv("HOME");
				open_new_window_for_path(is_dv ? "computer:///" : (hm && *hm ? hm : "/"));
			} else {
				spawn_detached_cmd(cstr);
			}
		}
	})), pop);
	g_signal_connect(search, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
		if (ev->keyval != GDK_KEY_Down && ev->keyval != GDK_KEY_Up &&
		    ev->keyval != GDK_KEY_KP_Down && ev->keyval != GDK_KEY_KP_Up) return FALSE;
		GtkListBox* lb = GTK_LIST_BOX(d);
		int dir = (ev->keyval == GDK_KEY_Down || ev->keyval == GDK_KEY_KP_Down) ? 1 : -1;
		GtkListBoxRow* cur = gtk_list_box_get_selected_row(lb);
		int idx = cur ? (gtk_list_box_row_get_index(cur) + dir) : (dir > 0 ? 0 : 0);
		GtkListBoxRow* target = gtk_list_box_get_row_at_index(lb, idx);
		if (target) {
			gtk_list_box_select_row(lb, target);
			if (GtkWidget* sc = gtk_widget_get_ancestor(GTK_WIDGET(lb), GTK_TYPE_SCROLLED_WINDOW)) {
				GtkAllocation al{}; gtk_widget_get_allocation(GTK_WIDGET(target), &al);
				GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc));
				double cur_v = gtk_adjustment_get_value(va), pg = gtk_adjustment_get_page_size(va);
				if (al.y < cur_v) gtk_adjustment_set_value(va, al.y);
				else if (al.y + al.height > cur_v + pg) gtk_adjustment_set_value(va, al.y + al.height - pg);
			}
		}
		return TRUE;
	})), app_list);
	g_signal_connect(search, "activate", G_CALLBACK((+[](GtkEntry* se, gpointer d) {
		GtkListBox* lb = GTK_LIST_BOX(d);
		if (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu) {
			if (GtkListBoxRow* r0 = gtk_list_box_get_row_at_index(lb, 0)) {
				if (GtkWidget* fb = gtk_bin_get_child(GTK_BIN(r0)); fb && GTK_IS_FLOW_BOX(fb)) {
					if (GtkFlowBoxChild* fc = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(fb), 0)) {
						if (GtkWidget* b = gtk_bin_get_child(GTK_BIN(fc)); b && GTK_IS_BUTTON(b)) { gtk_button_clicked(GTK_BUTTON(b)); return; }
					}
				}
			}
			if (GtkListBoxRow* r1 = gtk_list_box_get_row_at_index(lb, 1)) { gtk_widget_activate(GTK_WIDGET(r1)); return; }
		}
		GtkListBoxRow* sel = gtk_list_box_get_selected_row(lb);
		const char* q = gtk_entry_get_text(se);
		if (!sel && q && *q) sel = gtk_list_box_get_row_at_index(lb, 0);
		if (sel) gtk_widget_activate(GTK_WIDGET(sel));
	})), app_list);
	gtk_style_context_add_class(gtk_widget_get_style_context(pop), "tpp-start-pop");
	if (is11) gtk_style_context_add_class(gtk_widget_get_style_context(pop), "w11-start-pop");
	g_signal_connect(pop, "map-event", G_CALLBACK((+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
		GdkRectangle mg = get_primary_monitor_rect(false);
		int psz = g_panel ? g_panel->cfg.size : 34;
		std::string pos = g_panel ? g_panel->cfg.position : "bottom";
		if (startmenu_service::cfg().enabled && startmenu_service::cfg().android_menu) {
			int fx = mg.x + (pos == "left" ? psz : 0);
			int fy = mg.y + (pos == "top" ? psz : 0);
			int fw = mg.width - ((pos == "left" || pos == "right") ? psz : 0);
			int fh = mg.height - ((pos == "top" || pos == "bottom") ? psz : 0);
			gtk_window_resize(GTK_WINDOW(w), std::max(320, fw), std::max(240, fh));
			gtk_window_move(GTK_WINDOW(w), fx, fy);
			if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_move_resize(gw, fx, fy, std::max(320, fw), std::max(240, fh));
			return FALSE;
		}
		int tx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "target_px"));
		int ty = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "target_py"));
		int aw = 0, ah = 0; gtk_window_get_size(GTK_WINDOW(w), &aw, &ah);
		if (pos == "bottom" && ah > 0) ty = std::max(mg.y, mg.y + mg.height - psz - ah - 1);
		else if (pos == "top") ty = mg.y + psz + 1;
		if (aw > 0) tx = std::clamp(tx, mg.x, std::max(mg.x, mg.x + mg.width - aw));
		gtk_window_move(GTK_WINDOW(w), tx, ty);
		if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_move(gw, tx, ty);
		return FALSE;
	})), nullptr);
	return pop;
}

static std::atomic<int> g_cached_vol_pct{50};
std::atomic<bool> g_cached_vol_muted{false};
static std::atomic<int> g_cached_hp_mode{-1};
std::atomic<guint64> g_vol_cache_ts{0};
static std::atomic<bool> g_pactl_sub_active{false};
static GPid g_pactl_sub_pid = 0;
static void update_volume_button(PanelRuntime* pr, bool notify_osd = false);
static void set_volume_percent(int pct, bool persist);
static void apply_volume_mute_cmd(int state);

static void stop_audio_event_watcher() {
	g_pactl_sub_active.store(false);
	if (g_pactl_sub_pid > 0) {
		kill(g_pactl_sub_pid, SIGTERM);
		int st = 0;
		if (waitpid(g_pactl_sub_pid, &st, WNOHANG) == 0)
			g_child_watch_add(g_pactl_sub_pid, +[](GPid p, gint, gpointer) { g_spawn_close_pid(p); }, nullptr);
		else
			g_spawn_close_pid(g_pactl_sub_pid);
		g_pactl_sub_pid = 0;
	}
}

static void start_audio_event_watcher() {
	if (g_pactl_sub_active.load() && g_pactl_sub_pid > 0 && kill(g_pactl_sub_pid, 0) == 0) return;
	stop_audio_event_watcher();
	if (!has_program_in_path("pactl")) return;
	gchar* av[] = { const_cast<gchar*>("pactl"), const_cast<gchar*>("subscribe"), nullptr };
	GPid pid = 0;
	gint out_fd = -1;
	if (!g_spawn_async_with_pipes(nullptr, av, nullptr,
	    static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_DO_NOT_REAP_CHILD),
	    +[](gpointer) { prctl(PR_SET_PDEATHSIG, SIGTERM); }, nullptr, &pid, nullptr, &out_fd, nullptr, nullptr)) return;
	g_pactl_sub_pid = pid;
	g_pactl_sub_active.store(true);
	std::thread([out_fd, pid]() {
		FILE* fp = fdopen(out_fd, "r");
		char line[256];
		while (fp && std::fgets(line, sizeof(line), fp)) {
			if (!g_pactl_sub_active.load()) break;
			if (std::strstr(line, "'new' on card")) {
				g_idle_add(+[](gpointer) -> gboolean { apply_bt_default_and_codec_async(); return G_SOURCE_REMOVE; }, nullptr);
			}
			if (std::strstr(line, "'new' on sink")) {
				g_timeout_add(350, +[](gpointer) -> gboolean {
					apply_bt_default_and_codec_async();
					eq_dsp_service::on_hw_sink_changed();
					return G_SOURCE_REMOVE;
				}, nullptr);
			} else if (std::strstr(line, "'remove' on sink")) {
				g_timeout_add(500, +[](gpointer) -> gboolean {
					eq_dsp_service::on_hw_sink_changed();
					g_vol_cache_ts.store(0);
					if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
					return G_SOURCE_REMOVE;
				}, nullptr);
			}
			if (std::strstr(line, " on sink") || std::strstr(line, " on card") || std::strstr(line, " on server")) {
				g_vol_cache_ts.store(0);
				g_idle_add(+[](gpointer) -> gboolean {
					if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
					return G_SOURCE_REMOVE;
				}, nullptr);
			}
		}
		if (fp) std::fclose(fp);
		else close(out_fd);
		g_pactl_sub_active.store(false);
		g_idle_add(+[](gpointer d) -> gboolean {
			GPid p = static_cast<GPid>(GPOINTER_TO_INT(d));
			if (g_pactl_sub_pid == p) g_pactl_sub_pid = 0;
			g_child_watch_add(p, +[](GPid cp, gint, gpointer) { g_spawn_close_pid(cp); }, nullptr);
			return G_SOURCE_REMOVE;
		}, GINT_TO_POINTER(pid));
	}).detach();
}

static void on_audio_route_changed(int new_hp) {
	if (!g_panel || static_cast<guint64>(g_get_monotonic_time()) < g_bt_switching_until_us.load()) return;
	auto& c = g_panel->cfg;
	bool is_hp = (new_hp == 1);
	int target_pct = is_hp ? (c.volume_hp_pct >= 0 ? c.volume_hp_pct : 40)
	                       : (c.volume_spk_pct >= 0 ? c.volume_spk_pct : (c.volume_pct >= 0 ? c.volume_pct : g_cached_vol_pct.load()));
	bool target_mut = is_hp ? c.volume_hp_muted : (c.volume_spk_pct >= 0 ? c.volume_spk_muted : c.volume_muted);
	if (is_hp && c.volume_hp_pct < 0) { c.volume_hp_pct = target_pct; c.volume_hp_muted = target_mut; }
	if (!is_hp && c.volume_spk_pct < 0) { c.volume_spk_pct = target_pct; c.volume_spk_muted = target_mut; }
	g_cached_vol_muted.store(target_mut);
	set_volume_percent(target_pct, true);
	apply_volume_mute_cmd(target_mut ? 1 : 0);
	update_volume_button(g_panel, true);
}

static int query_volume_percent(bool* out_muted = nullptr) {
	if (out_muted) *out_muted = g_cached_vol_muted.load();
	guint64 now = g_get_monotonic_time();
	guint64 prev_ts = g_vol_cache_ts.load();
	static std::atomic<bool> probing{false};
	if ((prev_ts == 0 || (now - prev_ts) >= 1500000ULL) && !probing.exchange(true)) {
		g_vol_cache_ts.store(now);
		std::thread([]() {
			gchar* out = nullptr;
			const gchar* cmd = R"SH(export LC_ALL=C
hp=0
if command -v pactl >/dev/null 2>&1; then
  ds=$(pactl get-default-sink 2>/dev/null)
  if [ "$ds" = "tpp_eq_sink" ]; then
    ds=$(pactl list sinks short 2>/dev/null | awk '$2 ~ /^bluez_(sink|output)\./ {print $2; exit}')
    [ -z "$ds" ] && ds=$(pactl list sinks short 2>/dev/null | awk '$2 != "tpp_eq_sink" {print $2; exit}')
  fi
  ap=$(pactl list sinks 2>/dev/null | awk -v d="$ds" '/^Sink #/{m=0} /^[[:space:]]*Name:/{if($2==d)m=1} m && /^[[:space:]]*Active Port:/{print tolower($3); exit}')
  case "$ds $ap" in *headphone*|*headset*|*bluez*) hp=1 ;; esac
elif command -v amixer >/dev/null 2>&1; then
  amixer contents 2>/dev/null | awk '/Headphone Jack/{f=1;next} f && /: values=on/{print 1; exit}' | grep -q 1 && hp=1
fi
if [ -n "$ds" ] && v=$(pactl get-sink-volume "$ds" 2>/dev/null | grep -o '[0-9]\+%' | head -n1 | tr -d '%') && [ -n "$v" ]; then
  m=$(pactl get-sink-mute "$ds" 2>/dev/null | grep -q yes && echo 1 || echo 0)
  echo "$v $m $hp"
elif command -v wpctl >/dev/null 2>&1 && wp=$(wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null) && [ -n "$wp" ]; then
  echo "$wp" | awk -v h="$hp" '{v=int($2*100+0.5); m=($0~/MUTED/?1:0); print v, m, h}' 
else
  amixer sget Master 2>/dev/null | awk -F'[][]' -v h="$hp" '/%/ {gsub(/%/,"",$2); m=($4=="off"?1:0); print $2, m, h; exit}'
fi)SH";
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
			int route_flipped = -1;
			if (g_spawn_sync(nullptr, argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
				int v = 50, m = 0, hp = 0;
				if (std::sscanf(out, "%d %d %d", &v, &m, &hp) >= 2) {
					int prev_hp = g_cached_hp_mode.exchange(hp);
					if (prev_hp != -1 && prev_hp != hp) {
						route_flipped = hp;
					} else {
						if (v >= 0 && v <= 150) g_cached_vol_pct.store(std::clamp(v, 0, 100));
						g_cached_vol_muted.store(m == 1);
					}
				}
			}
			g_free(out);
			probing.store(false);
			g_idle_add(+[](gpointer d) -> gboolean {
				int rf = GPOINTER_TO_INT(d);
				if (rf >= 0) on_audio_route_changed(rf);
				else if (g_panel && g_panel->vol_btn) update_volume_button(g_panel);
				return G_SOURCE_REMOVE;
			}, GINT_TO_POINTER(route_flipped));
		}).detach();
	}
	return g_cached_vol_pct.load();
}

static void queue_panel_volume_save(int pct, bool muted) {
	if (!g_panel) return;
	g_panel->cfg.volume_pct = pct;
	g_panel->cfg.volume_muted = muted;
	if (g_cached_hp_mode.load() == 1) {
		g_panel->cfg.volume_hp_pct = pct;
		g_panel->cfg.volume_hp_muted = muted;
	} else if (g_cached_hp_mode.load() == 0) {
		g_panel->cfg.volume_spk_pct = pct;
		g_panel->cfg.volume_spk_muted = muted;
	}
	static guint vol_save_tid = 0;
	if (vol_save_tid != 0) g_source_remove(vol_save_tid);
	vol_save_tid = g_timeout_add(300, +[](gpointer) -> gboolean {
		vol_save_tid = 0;
		if (g_panel) g_panel->cfg.save();
		return G_SOURCE_REMOVE;
	}, nullptr);
}

static void set_volume_percent(int pct, bool persist = true) {
	pct = std::clamp(pct, 0, 100);
	g_cached_vol_pct.store(pct);
	g_vol_cache_ts.store(g_get_monotonic_time());
	if (persist) queue_panel_volume_save(pct, g_cached_vol_muted.load());
	std::string hw_s = eq_dsp_service::target_hw_sink();
	if (has_program_in_path("pactl")) {
		std::string sink = hw_s.empty() ? "@DEFAULT_SINK@" : hw_s;
		std::string pct_s = std::to_string(pct) + "%";
		gchar* argv[] = { const_cast<gchar*>("pactl"), const_cast<gchar*>("set-sink-volume"), const_cast<gchar*>(sink.c_str()), const_cast<gchar*>(pct_s.c_str()), nullptr };
		g_spawn_async(nullptr, argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);
	} else {
		char wp_vol[16]; std::snprintf(wp_vol, sizeof(wp_vol), "%.2f", pct / 100.0);
		std::string cmd = std::string("wpctl set-volume @DEFAULT_AUDIO_SINK@ ") + wp_vol + " >/dev/null 2>&1 || amixer -q sset Master " + std::to_string(pct) + "% >/dev/null 2>&1";
		gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

static void apply_volume_mute_cmd(int state) {
	const char* wp_a = (state < 0) ? "toggle" : (state ? "1" : "0");
	const char* pa_a = (state < 0) ? "toggle" : (state ? "1" : "0");
	const char* am_a = (state < 0) ? "toggle" : (state ? "mute" : "unmute");
	std::string hw_s = eq_dsp_service::target_hw_sink();
	if (has_program_in_path("pactl")) {
		std::string sink = hw_s.empty() ? "@DEFAULT_SINK@" : hw_s;
		gchar* argv[] = { const_cast<gchar*>("pactl"), const_cast<gchar*>("set-sink-mute"), const_cast<gchar*>(sink.c_str()), const_cast<gchar*>(pa_a), nullptr };
		g_spawn_async(nullptr, argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);
	} else {
		std::string cmd = std::string("wpctl set-mute @DEFAULT_AUDIO_SINK@ ") + wp_a + " >/dev/null 2>&1 || amixer -q sset Master " + am_a + " >/dev/null 2>&1";
		gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

static void toggle_volume_mute() {
	bool next_m = !g_cached_vol_muted.load();
	g_cached_vol_muted.store(next_m);
	g_vol_cache_ts.store(g_get_monotonic_time());
	queue_panel_volume_save(g_cached_vol_pct.load(), next_m);
	apply_volume_mute_cmd(-1);
}

std::atomic<int> g_cached_mic_pct{50};
std::atomic<bool> g_cached_mic_muted{false};
std::atomic<guint64> g_mic_cache_ts{0};

static int query_mic_percent(bool* out_muted = nullptr) {
	if (out_muted) *out_muted = g_cached_mic_muted.load();
	guint64 now = g_get_monotonic_time();
	static std::atomic<bool> mic_probing{false};
	if ((g_mic_cache_ts.load() == 0 || (now - g_mic_cache_ts.load()) >= 3000000ULL) && !mic_probing.exchange(true)) {
		g_mic_cache_ts.store(now);
		std::thread([]() {
			gchar* out = nullptr;
			const gchar* cmd = R"SH(export LC_ALL=C; if command -v wpctl >/dev/null 2>&1 && wp=$(wpctl get-volume @DEFAULT_AUDIO_SOURCE@ 2>/dev/null) && [ -n "$wp" ]; then echo "$wp" | awk '{v=int($2*100+0.5); m=($0~/MUTED/?1:0); print v, m}'; elif v=$(pactl get-source-volume @DEFAULT_SOURCE@ 2>/dev/null | grep -o '[0-9]\+%' | head -n1 | tr -d '%') && [ -n "$v" ]; then m=$(pactl get-source-mute @DEFAULT_SOURCE@ 2>/dev/null | grep -q yes && echo 1 || echo 0); echo "$v $m"; else amixer sget Capture 2>/dev/null | awk -F'[][]' '/%/ {gsub(/%/,"",$2); m=($4=="off"?1:0); print $2, m; exit}'; fi)SH";
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
			if (g_spawn_sync(nullptr, argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
				int v = 50, m = 0;
				if (std::sscanf(out, "%d %d", &v, &m) >= 1) { g_cached_mic_pct.store(std::clamp(v, 0, 100)); g_cached_mic_muted.store(m == 1); }
			}
			g_free(out);
			mic_probing.store(false);
		}).detach();
	}
	return g_cached_mic_pct.load();
}

static void show_audio_mixer_dialog();

static void update_volume_button(PanelRuntime* pr, bool notify_osd) {
	if (!pr || !pr->vol_btn) return;
	bool muted = false;
	int pct = query_volume_percent(&muted);
	bool is_hp = (g_cached_hp_mode.load() == 1);
	const char* ico = muted || pct == 0 ? "audio-volume-muted-symbolic"
		: (is_hp ? "audio-headphones-symbolic"
		         : (pct < 35 ? "audio-volume-low-symbolic" : (pct < 70 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic")));
	const char* prev = static_cast<const char*>(g_object_get_data(G_OBJECT(pr->vol_btn), "last_ico"));
	if (g_strcmp0(prev, ico) != 0) {
		g_object_set_data(G_OBJECT(pr->vol_btn), "last_ico", const_cast<char*>(ico));
		GtkWidget* img = gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(img), std::clamp(pr->cfg.size - 14, 16, 40));
		gtk_button_set_image(GTK_BUTTON(pr->vol_btn), img);
	}
	if (GtkWidget* vp = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pr->vol_btn), "vpop")); vp && gtk_widget_get_visible(vp)) {
		if (GtkWidget* scw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(vp), "vol_scale"))) {
			g_signal_handlers_block_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pr);
			gtk_range_set_value(GTK_RANGE(scw), pct);
			g_signal_handlers_unblock_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, pr);
		}
		if (GtkWidget* mb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(vp), "vol_mbtn")))
			gtk_button_set_image(GTK_BUTTON(mb), gtk_image_new_from_icon_name(muted ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic", GTK_ICON_SIZE_MENU));
	}
	std::string prefix = is_hp ? "Headphones: " : "Speakers: ";
	std::string tip = muted ? (prefix + "Muted") : (prefix + std::to_string(pct) + "%");
	gtk_widget_set_tooltip_text(pr->vol_btn, tip.c_str());
	if (notify_osd && pr->app) show_desktop_osd(pr->app, tip);
}

static void position_sysmon_graph_win(PanelRuntime* pr) {
	if (!pr || !pr->sysmon_graph_win || !pr->sysmon_btn || !pr->win) return;
	GtkWidget* gw = pr->sysmon_graph_win;
	int gw_w = 240, gw_h = 118;
	gtk_window_get_size(GTK_WINDOW(gw), &gw_w, &gw_h);
	gw_w = std::max(gw_w, 240); gw_h = std::max(gw_h, 118);
	int wx = 0, wy = 0, bx = 0, by = 0;
	gtk_window_get_position(GTK_WINDOW(pr->win), &wx, &wy);
	gtk_widget_translate_coordinates(pr->sysmon_btn, pr->win, 0, 0, &bx, &by);
	GtkAllocation ba{}; gtk_widget_get_allocation(pr->sysmon_btn, &ba);
	GdkRectangle mg = get_primary_monitor_rect(false);
	int psz = pr->cfg.size;
	int px = std::clamp(wx + bx + (ba.width - gw_w) / 2, mg.x + 4, std::max(mg.x + 4, mg.x + mg.width - gw_w - 4));
	int py = std::max(mg.y + 4, mg.y + mg.height - psz - gw_h - 4);
	if (pr->cfg.position == "top") py = mg.y + psz + 4;
	else if (pr->cfg.position == "left") { px = mg.x + psz + 4; py = std::clamp(wy + by, mg.y + 4, std::max(mg.y + 4, mg.y + mg.height - gw_h - 4)); }
	else if (pr->cfg.position == "right") { px = mg.x + mg.width - psz - gw_w - 4; py = std::clamp(wy + by, mg.y + 4, std::max(mg.y + 4, mg.y + mg.height - gw_h - 4)); }
	gtk_window_move(GTK_WINDOW(gw), px, py);
}

static void toggle_sysmon_graph_window(PanelRuntime* pr, bool show) {
	if (!pr) return;
	pr->cfg.sysmon_graph = show;
	if (!show) {
		if (pr->sysmon_graph_win && GTK_IS_WIDGET(pr->sysmon_graph_win)) gtk_widget_destroy(pr->sysmon_graph_win);
		pr->sysmon_graph_win = nullptr; pr->sysmon_graph_da = nullptr;
		pr->hist_cpu.clear(); pr->hist_cpu.shrink_to_fit();
		pr->hist_ram.clear(); pr->hist_ram.shrink_to_fit();
		pr->hist_dsk.clear(); pr->hist_dsk.shrink_to_fit();
		pr->hist_net.clear(); pr->hist_net.shrink_to_fit();
		pr->hist_gpu.clear(); pr->hist_gpu.shrink_to_fit();
		return;
	}
	if (!pr->sysmon_btn) return;
	if (pr->sysmon_graph_win && GTK_IS_WIDGET(pr->sysmon_graph_win)) {
		position_sysmon_graph_win(pr);
		gtk_window_present(GTK_WINDOW(pr->sysmon_graph_win));
		return;
	}
	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	pr->sysmon_graph_win = win;
	gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_UTILITY);
	gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
	gtk_window_set_accept_focus(GTK_WINDOW(win), FALSE);
	g_signal_connect(win, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_set_override_redirect(gw, TRUE);
	}), nullptr);
	gtk_window_stick(GTK_WINDOW(win));
	gtk_window_set_default_size(GTK_WINDOW(win), 240, 118);
	gtk_style_context_add_class(gtk_widget_get_style_context(win), "tpp-panel");
	GtkWidget* frame = gtk_frame_new(nullptr);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 6);
	GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	GtkWidget* title = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(title), "<small><b>System Activity</b></small>");
	gtk_widget_set_halign(title, GTK_ALIGN_START);
	GtkWidget* cls = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
	gtk_button_set_relief(GTK_BUTTON(cls), GTK_RELIEF_NONE);
	g_signal_connect(cls, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
		auto* rt = static_cast<PanelRuntime*>(d);
		toggle_sysmon_graph_window(rt, false);
		rt->cfg.save();
	}), pr);
	gtk_box_pack_start(GTK_BOX(hdr), title, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(hdr), cls, FALSE, FALSE, 0);
	GtkWidget* da = gtk_drawing_area_new();
	pr->sysmon_graph_da = da;
	gtk_widget_set_size_request(da, 226, 86);
	g_signal_connect(da, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
		auto* rt = static_cast<PanelRuntime*>(d);
		double aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
		cairo_set_source_rgba(cr, 0.06, 0.09, 0.13, 0.92);
		cairo_rectangle(cr, 0, 0, aw, ah); cairo_fill(cr);
		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.10);
		cairo_set_line_width(cr, 1.0);
		for (int g = 1; g <= 3; ++g) { double gy = ah * g / 4.0; cairo_move_to(cr, 0, gy); cairo_line_to(cr, aw, gy); }
		cairo_stroke(cr);
		auto draw_series = [&](const std::vector<double>& v, double r, double g, double b) {
			if (v.size() < 2) return;
			const size_t cap = 60;
			double dx = aw / static_cast<double>(cap - 1);
			double x0 = aw - (v.size() - 1) * dx;
			cairo_new_path(cr);
			for (size_t i = 0; i < v.size(); ++i) {
				double x = x0 + i * dx;
				double y = ah - 2.0 - std::clamp(v[i], 0.0, 100.0) * (ah - 4.0) / 100.0;
				if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
			}
			cairo_set_source_rgba(cr, r, g, b, 0.95);
			cairo_set_line_width(cr, 1.7);
			cairo_stroke(cr);
		};
		if (rt->cfg.sysmon_cpu) draw_series(rt->hist_cpu, 0.22, 0.72, 1.0);
		if (rt->cfg.sysmon_ram) draw_series(rt->hist_ram, 0.20, 0.85, 0.48);
		if (rt->cfg.sysmon_disk) draw_series(rt->hist_dsk, 0.98, 0.65, 0.16);
		if (rt->cfg.sysmon_net) draw_series(rt->hist_net, 0.78, 0.42, 0.98);
		if (rt->cfg.sysmon_gpu && !rt->hist_gpu.empty()) draw_series(rt->hist_gpu, 0.95, 0.30, 0.55);
		double lx = 6.0;
		cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
		cairo_set_font_size(cr, 9.5);
		auto draw_leg = [&](bool on, const char* lbl, double r, double g, double b) {
			if (!on) return;
			cairo_set_source_rgba(cr, r, g, b, 0.95);
			cairo_rectangle(cr, lx, 5.0, 7.0, 7.0); cairo_fill(cr);
			cairo_move_to(cr, lx + 10.0, 12.0); cairo_show_text(cr, lbl);
			lx += 36.0;
		};
		draw_leg(rt->cfg.sysmon_cpu, "CPU", 0.22, 0.72, 1.0);
		draw_leg(rt->cfg.sysmon_ram, "RAM", 0.20, 0.85, 0.48);
		draw_leg(rt->cfg.sysmon_disk, "DSK", 0.98, 0.65, 0.16);
		draw_leg(rt->cfg.sysmon_net, "NET", 0.78, 0.42, 0.98);
		draw_leg(rt->cfg.sysmon_gpu && !rt->hist_gpu.empty(), "GPU", 0.95, 0.30, 0.55);
		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.24);
		cairo_rectangle(cr, 0.5, 0.5, aw - 1.0, ah - 1.0); cairo_stroke(cr);
		return FALSE;
	})), pr);
	gtk_box_pack_start(GTK_BOX(vb), hdr, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), da, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(frame), vb);
	gtk_container_add(GTK_CONTAINER(win), frame);
	g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) {
		auto* rt = static_cast<PanelRuntime*>(d);
		rt->sysmon_graph_win = nullptr; rt->sysmon_graph_da = nullptr;
	}), pr);
	gtk_widget_show_all(win);
	position_sysmon_graph_win(pr);
}

static int query_gpu_usage_percent(bool* out_available = nullptr) {
	static int mode = -1; // -1=unprobed, 0=none, 1=drm_busy, 2=i915_rc6, 3=i915_freq, 4=nvidia_smi
	static std::string p_act, p_min, p_max;
	static int min_mhz = 0, max_mhz = 0;
	auto read_sys_u64 = [](const std::string& path) -> int64_t {
		int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
		if (fd < 0) return -1;
		char buf[48]{}; ssize_t r = read(fd, buf, sizeof(buf) - 1); close(fd);
		return (r > 0) ? static_cast<int64_t>(std::strtoll(buf, nullptr, 10)) : -1;
	};
	if (mode == -1) {
		mode = 0;
		std::error_code ec;
		fs::path drm("/sys/class/drm");
		if (fs::is_directory(drm, ec)) {
			for (const auto& de : fs::directory_iterator(drm, ec)) {
				std::string fn = de.path().filename().string();
				if (fn.rfind("card", 0) != 0 || fn.find('-') != std::string::npos) continue;
				if (fs::is_regular_file(de.path() / "device/gpu_busy_percent", ec)) {
					p_act = (de.path() / "device/gpu_busy_percent").string(); mode = 1; break;
				}
				for (const char* rc6 : {"gt/gt0/rc6_residency_ms", "power/rc6_residency_ms"}) {
					if (fs::is_regular_file(de.path() / rc6, ec)) { p_act = (de.path() / rc6).string(); mode = 2; break; }
				}
				if (mode != 0) break;
				for (const auto& sub : {std::make_tuple("gt_act_freq_mhz", "gt_RPn_freq_mhz", "gt_RP0_freq_mhz"), std::make_tuple("gt/gt0/rps_act_freq_mhz", "gt/gt0/rps_RPn_freq_mhz", "gt/gt0/rps_RP0_freq_mhz")}) {
					if (fs::is_regular_file(de.path() / std::get<0>(sub), ec)) {
						p_act = (de.path() / std::get<0>(sub)).string();
						p_min = (de.path() / std::get<1>(sub)).string();
						p_max = (de.path() / std::get<2>(sub)).string();
						min_mhz = static_cast<int>(read_sys_u64(p_min));
						max_mhz = static_cast<int>(read_sys_u64(p_max));
						mode = 3; break;
					}
				}
				if (mode != 0) break;
			}
		}
		if (mode == 0 && (fs::exists("/dev/nvidia0", ec) || fs::is_directory("/sys/bus/pci/drivers/nvidia", ec)) && has_program_in_path("nvidia-smi"))
			mode = 4;
	}
	if (out_available) *out_available = (mode != 0);
	if (mode == 1) {
		int64_t v = read_sys_u64(p_act);
		return (v >= 0) ? std::clamp(static_cast<int>(v), 0, 100) : 0;
	} else if (mode == 2) {
		static int64_t prev_rc6 = -1, prev_ms = 0;
		int64_t cur_rc6 = read_sys_u64(p_act);
		int64_t now_ms = g_get_monotonic_time() / 1000;
		int busy = 0;
		if (cur_rc6 >= 0 && prev_rc6 >= 0 && now_ms > prev_ms && cur_rc6 >= prev_rc6) {
			int64_t dt = now_ms - prev_ms, drc6 = cur_rc6 - prev_rc6;
			int raw = std::clamp(static_cast<int>(100 - (drc6 * 100) / dt), 0, 100);
			busy = (raw <= 1) ? 0 : raw; // absorb 1-jiffy RC6 sysfs tick jitter on idle
		}
		if (cur_rc6 >= 0) { prev_rc6 = cur_rc6; prev_ms = now_ms; }
		return busy;
	} else if (mode == 3) {
		int cur = static_cast<int>(read_sys_u64(p_act));
		int lo = std::max(0, min_mhz), hi = (max_mhz > lo) ? max_mhz : static_cast<int>(read_sys_u64(p_max));
		int raw = (cur > lo && hi > lo) ? std::clamp(((cur - lo) * 100) / (hi - lo), 0, 100) : 0;
		return (raw <= 1) ? 0 : raw;
	} else if (mode == 4) {
		static std::atomic<int> nv_pct{0};
		static std::atomic<bool> nv_busy{false};
		if (!nv_busy.exchange(true)) {
			std::thread([]() {
				gchar* out = nullptr;
				gchar* av[] = { const_cast<gchar*>("nvidia-smi"), const_cast<gchar*>("--query-gpu=utilization.gpu"), const_cast<gchar*>("--format=csv,noheader,nounits"), nullptr };
				if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out)
					nv_pct.store(std::clamp(std::atoi(out), 0, 100));
				g_free(out);
				nv_busy.store(false);
			}).detach();
		}
		return nv_pct.load();
	}
	return 0;
}

static void update_sysmon_label(PanelRuntime* pr) {
	if (!pr || !pr->sysmon_lbl) return;
	int cpu_pct = 0, ram_pct = 0;
	char rbuf[1024];
	int sfd = open("/proc/stat", O_RDONLY | O_CLOEXEC);
	if (sfd >= 0) {
		ssize_t nr = read(sfd, rbuf, sizeof(rbuf) - 1); close(sfd);
		if (nr > 0) {
			rbuf[nr] = '\0';
			unsigned long long u=0,n=0,sy=0,id=0,io=0,ir=0,so=0,st=0;
			if (std::sscanf(rbuf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u,&n,&sy,&id,&io,&ir,&so,&st) >= 4) {
				uint64_t idle = id + io, tot = u + n + sy + idle + ir + so + st;
				if (pr->prev_cpu_tot > 0 && tot > pr->prev_cpu_tot)
					cpu_pct = static_cast<int>(((tot - pr->prev_cpu_tot - (idle - pr->prev_cpu_idle)) * 100ULL) / (tot - pr->prev_cpu_tot));
				pr->prev_cpu_tot = tot; pr->prev_cpu_idle = idle;
			}
		}
	}
	bool need_graph = (pr->sysmon_graph_win && pr->sysmon_graph_da && GTK_IS_WIDGET(pr->sysmon_graph_da));
	int mfd = (pr->cfg.sysmon_ram || need_graph) ? open("/proc/meminfo", O_RDONLY | O_CLOEXEC) : -1;
	if (mfd >= 0) {
		ssize_t nr = read(mfd, rbuf, sizeof(rbuf) - 1); close(mfd);
		if (nr > 0) {
			rbuf[nr] = '\0';
			unsigned long long mtot = 0, mavail = 0;
			if (const char* p1 = std::strstr(rbuf, "MemTotal:")) std::sscanf(p1 + 9, "%llu", &mtot);
			if (const char* p2 = std::strstr(rbuf, "MemAvailable:")) std::sscanf(p2 + 13, "%llu", &mavail);
			if (mtot > 0 && mtot >= mavail) ram_pct = static_cast<int>(((mtot - mavail) * 100ULL) / mtot);
		}
	}
	static uint64_t prev_rd_sec = 0, prev_wr_sec = 0, prev_dsk_us = 0;
	double rd_kbps = 0.0, wr_kbps = 0.0;
	int dfd = (pr->cfg.sysmon_disk || need_graph) ? open("/proc/diskstats", O_RDONLY | O_CLOEXEC) : -1;
	if (dfd >= 0) {
		char dbuf[4096];
		ssize_t dnr = read(dfd, dbuf, sizeof(dbuf) - 1); close(dfd);
		if (dnr > 0) {
			dbuf[dnr] = '\0';
			uint64_t rd_sec = 0, wr_sec = 0;
			std::istringstream diss(dbuf); std::string dln;
			while (std::getline(diss, dln)) {
				unsigned int maj = 0, min = 0; char dev[64]{};
				unsigned long long r_ios = 0, r_mrg = 0, r_s = 0, r_ms = 0, w_ios = 0, w_mrg = 0, w_s = 0;
				if (std::sscanf(dln.c_str(), " %u %u %63s %llu %llu %llu %llu %llu %llu %llu",
				                &maj, &min, dev, &r_ios, &r_mrg, &r_s, &r_ms, &w_ios, &w_mrg, &w_s) == 10) {
					std::string ds(dev);
					bool whole = ((ds.rfind("sd", 0) == 0 || ds.rfind("vd", 0) == 0 || ds.rfind("hd", 0) == 0) && ds.size() == 3)
					          || (ds.rfind("nvme", 0) == 0 && ds.find('p') == std::string::npos)
					          || (ds.rfind("mmcblk", 0) == 0 && ds.find('p') == std::string::npos);
					if (whole) { rd_sec += r_s; wr_sec += w_s; }
				}
			}
			uint64_t now_us = g_get_monotonic_time();
			if (prev_dsk_us > 0 && now_us > prev_dsk_us && rd_sec >= prev_rd_sec && wr_sec >= prev_wr_sec) {
				double dt = (now_us - prev_dsk_us) / 1000000.0;
				rd_kbps = ((rd_sec - prev_rd_sec) * 0.5) / dt;
				wr_kbps = ((wr_sec - prev_wr_sec) * 0.5) / dt;
			}
			prev_rd_sec = rd_sec; prev_wr_sec = wr_sec; prev_dsk_us = now_us;
		}
	}
	auto fmt_rate_short = [](double bps) -> std::string {
		char b[24];
		if (bps >= 1073741824.0) std::snprintf(b, sizeof(b), "%.1fG/s", bps / 1073741824.0);
		else if (bps >= 1048576.0) std::snprintf(b, sizeof(b), "%.1fM/s", bps / 1048576.0);
		else if (bps >= 1024.0) std::snprintf(b, sizeof(b), "%.0fK/s", bps / 1024.0);
		else std::snprintf(b, sizeof(b), "%.0fB/s", bps);
		return b;
	};
	double tot_kbps = rd_kbps + wr_kbps;
	std::string dsk_str = fmt_rate_short(tot_kbps * 1024.0);
	static uint64_t prev_rx_b = 0, prev_tx_b = 0, prev_net_us = 0;
	double rx_bps = 0.0, tx_bps = 0.0;
	if (pr->cfg.sysmon_net || need_graph) {
		uint64_t cur_rx = 0, cur_tx = 0;
		for (const auto& kv : read_iface_net_bytes()) { cur_rx += kv.second.first; cur_tx += kv.second.second; }
		uint64_t now_us = g_get_monotonic_time();
		if (prev_net_us > 0 && now_us > prev_net_us && cur_rx >= prev_rx_b && cur_tx >= prev_tx_b) {
			double dt = (now_us - prev_net_us) / 1000000.0;
			rx_bps = (cur_rx - prev_rx_b) / dt;
			tx_bps = (cur_tx - prev_tx_b) / dt;
		}
		prev_rx_b = cur_rx; prev_tx_b = cur_tx; prev_net_us = now_us;
	}
	double net_tot_kbps = (rx_bps + tx_bps) / 1024.0;
	std::string net_str = fmt_rate_short(rx_bps + tx_bps);
	bool has_gpu = false;
	int gpu_pct = (pr->cfg.sysmon_gpu || need_graph) ? query_gpu_usage_percent(&has_gpu) : 0;
	if (!pr->cfg.sysmon_gpu && !need_graph) (void)query_gpu_usage_percent(&has_gpu);
	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right");
	std::vector<std::string> parts;
	if (pr->cfg.sysmon_cpu) parts.push_back("CPU " + std::to_string(cpu_pct) + "%");
	if (pr->cfg.sysmon_ram) parts.push_back("RAM " + std::to_string(ram_pct) + "%");
	if (pr->cfg.sysmon_gpu && has_gpu) parts.push_back("GPU " + std::to_string(gpu_pct) + "%");
	if (pr->cfg.sysmon_disk) parts.push_back(std::string("DSK ") + dsk_str);
	if (pr->cfg.sysmon_net) parts.push_back(std::string("NET ") + net_str);
	if (parts.empty()) parts.push_back("CPU " + std::to_string(cpu_pct) + "%");
	std::string joined;
	for (size_t i = 0; i < parts.size(); ++i) {
		if (i > 0) joined += (vert ? "\n" : "  ");
		joined += parts[i];
	}
	gtk_label_set_text(GTK_LABEL(pr->sysmon_lbl), joined.c_str());
	std::vector<std::string> tip_lines;
	std::string row1;
	if (pr->cfg.sysmon_cpu) row1 += "CPU: " + std::to_string(cpu_pct) + "%";
	if (pr->cfg.sysmon_ram) { if (!row1.empty()) row1 += "   "; row1 += "RAM: " + std::to_string(ram_pct) + "%"; }
	if (pr->cfg.sysmon_gpu && has_gpu) { if (!row1.empty()) row1 += "   "; row1 += "GPU: " + std::to_string(gpu_pct) + "%"; }
	if (!row1.empty()) tip_lines.push_back(std::move(row1));
	auto fmt_rate_long = [](double bps) -> std::string {
		char b[32];
		if (bps >= 1073741824.0) std::snprintf(b, sizeof(b), "%.2f GB/s", bps / 1073741824.0);
		else if (bps >= 1048576.0) std::snprintf(b, sizeof(b), "%.2f MB/s", bps / 1048576.0);
		else if (bps >= 1024.0) std::snprintf(b, sizeof(b), "%.1f KB/s", bps / 1024.0);
		else std::snprintf(b, sizeof(b), "%.0f B/s", bps);
		return b;
	};
	if (pr->cfg.sysmon_disk) {
		tip_lines.emplace_back("Disk Read: " + fmt_rate_long(rd_kbps * 1024.0) + "   Write: " + fmt_rate_long(wr_kbps * 1024.0));
	}
	if (pr->cfg.sysmon_net) {
		tip_lines.emplace_back("Net Download: " + fmt_rate_long(rx_bps) + "   Upload: " + fmt_rate_long(tx_bps));
	}
	tip_lines.push_back("Left-click: Open " + task_manager_service::menu_label() + " • Right-click: Options");
	std::string tip_str;
	for (size_t i = 0; i < tip_lines.size(); ++i) { if (i > 0) tip_str += "\n"; tip_str += tip_lines[i]; }
	if (pr->sysmon_btn) gtk_widget_set_tooltip_text(pr->sysmon_btn, tip_str.c_str());
	if (pr->sysmon_graph_win && pr->sysmon_graph_da && GTK_IS_WIDGET(pr->sysmon_graph_da)) {
		auto push_hist = [](std::vector<double>& v, double val) { if (v.size() >= 60) v.erase(v.begin()); v.push_back(val); };
		push_hist(pr->hist_cpu, static_cast<double>(cpu_pct));
		push_hist(pr->hist_ram, static_cast<double>(ram_pct));
		push_hist(pr->hist_dsk, std::clamp((tot_kbps / 10240.0) * 100.0, 0.0, 100.0));
		push_hist(pr->hist_net, std::clamp((net_tot_kbps / 5120.0) * 100.0, 0.0, 100.0));
		if (has_gpu) push_hist(pr->hist_gpu, static_cast<double>(gpu_pct));
		else pr->hist_gpu.clear();
		gtk_widget_queue_draw(pr->sysmon_graph_da);
	}
}

static GDBusConnection* g_sys_bus = nullptr;
static int g_cached_xr_br = -1;
static bool g_logind_br_ok = true;

static int query_brightness_percent(std::string* out_dev = nullptr, uint64_t* out_max = nullptr) {
	static bool probed = false;
	static fs::path cached_dev;
	static uint64_t cached_max = 0;
	std::error_code br_ec;
	if (!cached_dev.empty() && !fs::exists(cached_dev, br_ec)) { probed = false; cached_dev.clear(); cached_max = 0; }
	if (!probed) {
		probed = true;
		std::error_code ec;
		fs::path bl_dir("/sys/class/backlight");
		int best_prio = -1;
		if (fs::exists(bl_dir, ec)) {
			for (const auto& de : fs::directory_iterator(bl_dir, ec)) {
				uint64_t max_b = 0;
				std::ifstream fm(de.path() / "max_brightness");
				if (!(fm >> max_b) || max_b == 0) continue;
				std::string tp;
				std::ifstream ft(de.path() / "type");
				std::getline(ft, tp);
				int prio = (tp.find("firmware") != std::string::npos) ? 3 : (tp.find("platform") != std::string::npos ? 2 : 1);
				if (prio > best_prio) { best_prio = prio; cached_dev = de.path(); cached_max = max_b; }
			}
		}
	}
	if (!cached_dev.empty() && cached_max > 0) {
		uint64_t cur = 0;
		std::ifstream fc(cached_dev / "brightness");
		if (!(fc >> cur)) { std::ifstream fa(cached_dev / "actual_brightness"); fa >> cur; }
		if (out_dev) *out_dev = cached_dev.string();
		if (out_max) *out_max = cached_max;
		return std::clamp(static_cast<int>((cur * 100ULL + cached_max / 2) / cached_max), 5, 100);
	}
	if (g_cached_xr_br < 0) g_cached_xr_br = 100;
	return g_cached_xr_br;
}

static void apply_touchpad_enabled(bool on) {
	std::string v = on ? "1" : "0", gstr = on ? "enabled" : "disabled";
	std::string cmd =
		"for id in $(xinput list --id-only 2>/dev/null); do "
		"props=$(xinput list-props $id 2>/dev/null); "
		"if printf '%s' \"$props\" | grep -qiE 'Touchpad|Synaptics|ELAN|FocalTech|libinput Tapping Enabled'; then "
		"xinput set-prop $id 'Device Enabled' " + v + " 2>/dev/null || true; fi; done; "
		"for p in $(xfconf-query -c pointers -l 2>/dev/null | grep -E 'TouchPad|Touchpad|Synaptics' | grep 'Device_Enabled$'); do "
		"xfconf-query -c pointers -p \"$p\" -s " + v + " 2>/dev/null || true; done; "
		"gsettings set org.gnome.desktop.peripherals.touchpad send-events " + gstr + " 2>/dev/null || true";
	spawn_detached_cmd(cmd);
}

static void apply_night_light_pct(int pct) {
	static int target_nl = 100;
	static guint nl_tid = 0;
	target_nl = std::clamp(pct, 30, 100);
	if (nl_tid != 0) g_source_remove(nl_tid);
	nl_tid = g_timeout_add(50, +[](gpointer) -> gboolean {
		nl_tid = 0;
		double t = (100 - target_nl) / 70.0;
		char gbuf[48]; std::snprintf(gbuf, sizeof(gbuf), "1.00:%.2f:%.2f", 1.0 - 0.24 * t, 1.0 - 0.52 * t);
		std::string cmd = std::string("for o in $(xrandr --query 2>/dev/null | awk '/ connected/{print $1}'); do xrandr --output \"$o\" --gamma ") + gbuf + "; done";
		spawn_detached_cmd(cmd);
		return G_SOURCE_REMOVE;
	}, nullptr);
}

static void write_sysfs_or_ctl_brightness(const std::string& dev, uint32_t target, int pct) {
	std::ofstream fb(fs::path(dev) / "brightness");
	if (fb << target) return;
	if (has_program_in_path("brightnessctl"))
		spawn_detached_cmd("brightnessctl -q set " + std::to_string(pct) + "%");
}

static void set_brightness_percent(int pct) {
	pct = std::clamp(pct, 5, 100);
	std::string dev;
	uint64_t max_b = 0;
	if (query_brightness_percent(&dev, &max_b) >= 0 && !dev.empty() && max_b > 0) {
		uint32_t target = static_cast<uint32_t>(std::max<uint64_t>(1, (max_b * static_cast<uint64_t>(pct) + 50) / 100ULL));
		std::string subsys = fs::path(dev).filename().string();
		if (g_logind_br_ok) {
			struct BrFb { std::string dev; uint32_t val; int pct; };
			auto call_set_br = [](GDBusConnection* bus, const std::string& sub, BrFb* fb) {
				g_dbus_connection_call(bus,
					"org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
					"org.freedesktop.login1.Session", "SetBrightness",
					g_variant_new("(ssu)", "backlight", sub.c_str(), fb->val),
					nullptr, G_DBUS_CALL_FLAGS_NONE, 500, nullptr,
					+[](GObject* src, GAsyncResult* res, gpointer d) {
						std::unique_ptr<BrFb> h(static_cast<BrFb*>(d));
						GError* err = nullptr;
						if (GVariant* r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err)) g_variant_unref(r);
						else {
							g_logind_br_ok = false;
							if (err) g_error_free(err);
							write_sysfs_or_ctl_brightness(h->dev, h->val, h->pct);
						}
					}, fb);
			};
			auto* fb = new BrFb{dev, target, pct};
			if (g_sys_bus) { call_set_br(g_sys_bus, subsys, fb); return; }
			struct BrReq { std::string sub; BrFb* fb; };
			g_bus_get(G_BUS_TYPE_SYSTEM, nullptr, +[](GObject*, GAsyncResult* res, gpointer d) {
				std::unique_ptr<BrReq> req(static_cast<BrReq*>(d));
				GDBusConnection* c = g_bus_get_finish(res, nullptr);
				if (!c) {
					g_logind_br_ok = false;
					write_sysfs_or_ctl_brightness(req->fb->dev, req->fb->val, req->fb->pct);
					delete req->fb; return;
				}
				if (!g_sys_bus) g_sys_bus = c; else g_object_unref(c);
				g_dbus_connection_call(g_sys_bus,
					"org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
					"org.freedesktop.login1.Session", "SetBrightness",
					g_variant_new("(ssu)", "backlight", req->sub.c_str(), req->fb->val),
					nullptr, G_DBUS_CALL_FLAGS_NONE, 500, nullptr,
					+[](GObject* src, GAsyncResult* r2, gpointer d2) {
						std::unique_ptr<BrFb> h(static_cast<BrFb*>(d2));
						GError* err = nullptr;
						if (GVariant* v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), r2, &err)) g_variant_unref(v);
						else {
							g_logind_br_ok = false;
							if (err) g_error_free(err);
							write_sysfs_or_ctl_brightness(h->dev, h->val, h->pct);
						}
					}, req->fb);
			}, new BrReq{subsys, fb});
			return;
		}
		write_sysfs_or_ctl_brightness(dev, target, pct);
		return;
	}
	g_cached_xr_br = pct;
	static guint xr_br_tid = 0;
	if (xr_br_tid != 0) g_source_remove(xr_br_tid);
	xr_br_tid = g_timeout_add(60, +[](gpointer) -> gboolean {
		xr_br_tid = 0;
		char val[16]; std::snprintf(val, sizeof(val), "%.2f", g_cached_xr_br / 100.0);
		std::string xcmd = std::string("for o in $(xrandr --query 2>/dev/null | awk '/ connected/{print $1}'); do xrandr --output \"$o\" --brightness ") + val + "; done";
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(xcmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
		return G_SOURCE_REMOVE;
	}, nullptr);
}

static std::atomic<int> g_net_sig{-1};
static std::atomic<int> g_net_state{0}; // 0=offline, 1=wifi, 2=wired
static std::mutex g_net_mtx;
static std::string g_net_tip = "Network: Disconnected";

static int probe_fast_net_sysfs(int& out_sig) {
	out_sig = -1;
	int state = 0;
	DIR* dp = opendir("/sys/class/net");
	if (dp) {
		struct dirent* de = nullptr;
		char buf[64];
		while ((de = readdir(dp)) != nullptr) {
			const char* ifn = de->d_name;
			if (ifn[0] == '.' || std::strcmp(ifn, "lo") == 0) continue;
			std::string base = std::string("/sys/class/net/") + ifn;
			int fd = open((base + "/operstate").c_str(), O_RDONLY | O_CLOEXEC);
			if (fd < 0) continue;
			ssize_t r = read(fd, buf, sizeof(buf) - 1); close(fd);
			if (r <= 0 || std::strncmp(buf, "up", 2) != 0) continue;
			struct stat wst{};
			if (stat((base + "/wireless").c_str(), &wst) == 0) { state = 1; break; }
			else if (std::strncmp(ifn, "eth", 3) == 0 || std::strncmp(ifn, "en", 2) == 0) state = 2;
		}
		closedir(dp);
	}
	if (state == 1) {
		int wfd = open("/proc/net/wireless", O_RDONLY | O_CLOEXEC);
		if (wfd >= 0) {
			char wbuf[512]; ssize_t r = read(wfd, wbuf, sizeof(wbuf) - 1); close(wfd);
			if (r > 0) {
				wbuf[r] = '\0';
				const char* ln = std::strchr(wbuf, '\n');
				if (ln) ln = std::strchr(ln + 1, '\n');
				if (ln && ln[1]) {
					if (const char* col = std::strchr(ln + 1, ':')) {
						int st_v = 0; float qual = 0.0f;
						if (std::sscanf(col + 1, "%d %f", &st_v, &qual) == 2 && qual > 0.0f)
							out_sig = std::clamp(static_cast<int>(qual * 100.0f / 70.0f + 0.5f), 5, 100);
					}
				}
			}
		}
		if (out_sig < 0) out_sig = 75;
	}
	return state;
}

static void update_network_button(PanelRuntime* pr) {
	if (!pr || !pr->net_btn || !gtk_widget_get_visible(pr->net_btn)) return;
	static std::atomic<bool> probing{false};
	static std::atomic<guint64> last_ts{0};
	static int last_sys_st = -1;
	int sys_sig = -1;
	int sys_st = probe_fast_net_sysfs(sys_sig);
	if (sys_st != 1) {
		g_net_state.store(sys_st); g_net_sig.store(-1); last_sys_st = sys_st;
		std::lock_guard<std::mutex> lk(g_net_mtx);
		g_net_tip = (sys_st == 2) ? "Wired Ethernet Connected" : "Network: Disconnected";
	} else {
		g_net_state.store(1); g_net_sig.store(sys_sig);
		guint64 now = g_get_monotonic_time();
		if (has_program_in_path("nmcli") && (last_sys_st != 1 || last_ts.load() == 0 || now - last_ts.load() >= 30000000ULL) && !probing.exchange(true)) {
			last_sys_st = 1; last_ts.store(now);
			std::thread([]() {
				gchar* out = nullptr;
				gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"),
				                const_cast<gchar*>("nmcli -t -f IN-USE,SSID dev wifi list --rescan no 2>/dev/null"), nullptr };
				std::string ssid = "Wi-Fi";
				if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
					std::istringstream iss(out); std::string ln;
					while (std::getline(iss, ln)) {
						if (ln.rfind("*:", 0) != 0) continue;
						std::string unesc;
						for (size_t k = 2; k < ln.size(); ++k) {
							if (ln[k] == '\\' && k + 1 < ln.size()) unesc += ln[++k];
							else if (ln[k] != '\r' && ln[k] != '\n') unesc += ln[k];
						}
						if (!unesc.empty()) { ssid = std::move(unesc); break; }
					}
				}
				g_free(out);
				{ std::lock_guard<std::mutex> lk(g_net_mtx);
				  g_net_tip = "Wi-Fi: " + ssid + " (" + std::to_string(g_net_sig.load()) + "%)";
				}				probing.store(false);
				g_idle_add(+[](gpointer) -> gboolean { if (g_panel && g_panel->net_btn) update_network_button(g_panel); return G_SOURCE_REMOVE; }, nullptr);
			}).detach();
		}
	}
	int st = g_net_state.load(), sig = g_net_sig.load();
	const char* ico = (st == 2) ? "network-wired-symbolic"
		: (st == 0) ? "network-wireless-offline-symbolic"
		: (sig >= 75 ? "network-wireless-signal-excellent-symbolic" : (sig >= 50 ? "network-wireless-signal-good-symbolic" : (sig >= 25 ? "network-wireless-signal-ok-symbolic" : "network-wireless-signal-weak-symbolic")));
	if (g_strcmp0(static_cast<const char*>(g_object_get_data(G_OBJECT(pr->net_btn), "last_ico")), ico) != 0) {
		g_object_set_data(G_OBJECT(pr->net_btn), "last_ico", const_cast<char*>(ico));
		GtkWidget* img = gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(img), std::clamp(pr->cfg.size - 14, 16, 40));
		gtk_button_set_image(GTK_BUTTON(pr->net_btn), img);
	}
	std::string tip; { std::lock_guard<std::mutex> lk(g_net_mtx); tip = g_net_tip; }
	gtk_widget_set_tooltip_text(pr->net_btn, tip.c_str());
	static int prev_st = -1;
	static std::string prev_tip;
	if (prev_st == -1) {
		prev_st = st;
		prev_tip = tip;
	} else if (st != prev_st || (st == 1 && tip.substr(0, tip.rfind('(')) != prev_tip.substr(0, prev_tip.rfind('(')))) {
		prev_st = st;
		prev_tip = tip;
		if (pr->app) show_desktop_osd(pr->app, tip);
	} else {
		prev_tip = tip;
	}
}

static guint64 g_last_x11_active_us = 0;
static bool g_presentation_mode = false;
struct InhibitEntry { std::string sender; std::string app; std::string reason; };
static std::unordered_map<uint32_t, InhibitEntry> g_dbus_inhibits;
static uint32_t g_next_inhibit_cookie = 1;

static std::string format_inhibit_app_name(const std::string& raw_a) {
	std::string bn = fs::path(raw_a).filename().string();
	if (bn.empty()) bn = raw_a.empty() ? "Application" : raw_a;
	bn[0] = static_cast<char>(g_ascii_toupper(bn[0]));
	return bn;
}

static bool is_sleep_inhibited() {
	bool game_mode = (g_panel && g_panel->cfg.power_mode == "performance");
	return g_presentation_mode || game_mode || !g_dbus_inhibits.empty();
}

static std::string format_power_status_line() {
	std::string gov, epp, prof;
	std::ifstream fg("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"); std::getline(fg, gov);
	std::ifstream fe("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"); std::getline(fe, epp);
	std::ifstream fp("/sys/firmware/acpi/platform_profile"); std::getline(fp, prof);
	std::string state = (gov == "performance" || epp == "performance") ? "Max Boost"
	                  : (epp == "power" || prof == "low-power") ? "Low Power" : "Dynamic Scaling";
	return state + "  (" + (gov.empty() ? "default" : gov) +
	       (epp.empty() ? "" : (" / " + epp)) +
	       (prof.empty() ? "" : (" / " + prof)) + ")";
}

static bool apply_power_mode(const std::string& mode, bool interactive_auth = true) {
	const char* prof = (mode == "power-saver" || mode == "performance") ? mode.c_str() : "balanced";
	auto set_dbus_prof = [](GDBusConnection* bus, const char* p) {
		if (!bus) return;
		const char* dests[2] = {"org.freedesktop.UPower.PowerProfiles", "net.hadess.PowerProfiles"};
		const char* paths[2] = {"/org/freedesktop/UPower/PowerProfiles", "/net/hadess/PowerProfiles"};
		for (int i = 0; i < 2; ++i) {
			g_dbus_connection_call(bus, dests[i], paths[i], "org.freedesktop.DBus.Properties", "Set",
				g_variant_new("(ssv)", dests[i], "ActiveProfile", g_variant_new_string(p)),
				nullptr, G_DBUS_CALL_FLAGS_NONE, 400, nullptr, nullptr, nullptr);
		}
	};
	if (g_sys_bus) {
		set_dbus_prof(g_sys_bus, prof);
	} else {
		std::string pcopy(prof);
		g_bus_get(G_BUS_TYPE_SYSTEM, nullptr, +[](GObject*, GAsyncResult* res, gpointer d) {
			std::unique_ptr<std::string> pr(static_cast<std::string*>(d));
			GDBusConnection* c = g_bus_get_finish(res, nullptr);
			if (!c) return;
			if (!g_sys_bus) g_sys_bus = c; else g_object_unref(c);
			const char* dests[2] = {"org.freedesktop.UPower.PowerProfiles", "net.hadess.PowerProfiles"};
			const char* paths[2] = {"/org/freedesktop/UPower/PowerProfiles", "/net/hadess/PowerProfiles"};
			for (int i = 0; i < 2; ++i) {
				g_dbus_connection_call(g_sys_bus, dests[i], paths[i], "org.freedesktop.DBus.Properties", "Set",
					g_variant_new("(ssv)", dests[i], "ActiveProfile", g_variant_new_string(pr->c_str())),
					nullptr, G_DBUS_CALL_FLAGS_NONE, 400, nullptr, nullptr, nullptr);
			}
		}, new std::string(std::move(pcopy)));
	}
	const char* acpi_p = (mode == "power-saver") ? "low-power" : (mode == "performance" ? "performance" : "balanced");
	bool sys_ok = false, need_root = false;
	std::error_code pec;
	if (fs::exists("/sys/firmware/acpi/platform_profile", pec)) {
		if (std::ofstream fa{"/sys/firmware/acpi/platform_profile"}; fa << acpi_p) sys_ok = true;
		else need_root = true;
	}
	const char* epp = (mode == "power-saver") ? "power" : (mode == "performance" ? "performance" : "balance_performance");
	const char* gov = (mode == "power-saver") ? "powersave" : (mode == "performance" ? "performance" : "schedutil");
	std::error_code ec;
	fs::path cpu_dir("/sys/devices/system/cpu");
	if (fs::is_directory(cpu_dir, ec)) {
		for (const auto& de : fs::directory_iterator(cpu_dir, ec)) {
			std::string fn = de.path().filename().string();
			if (fn.rfind("cpu", 0) != 0 || fn.size() < 4 || !g_ascii_isdigit(fn[3])) continue;
			fs::path cpuf = de.path() / "cpufreq";
			if (fs::exists(cpuf / "energy_performance_preference", ec)) {
				if (std::ofstream fe{cpuf / "energy_performance_preference"}; fe << epp) sys_ok = true;
				else need_root = true;
			}
			if (fs::exists(cpuf / "scaling_governor", ec)) {
				std::string avail, target_g = gov;
				{ std::ifstream fav{cpuf / "scaling_available_governors"}; std::getline(fav, avail); }
				if (!avail.empty() && avail.find(target_g) == std::string::npos) {
					target_g = (avail.find("ondemand") != std::string::npos) ? "ondemand" : "powersave";
				}
				if (std::ofstream fg{cpuf / "scaling_governor"}; fg << target_g) sys_ok = true;
				else need_root = true;
			}
		}
	}
	if (!sys_ok && need_root && interactive_auth) {
		std::string inner = std::string("[ -w /sys/firmware/acpi/platform_profile ] && echo ") + acpi_p + " > /sys/firmware/acpi/platform_profile || true; " +
			"for d in /sys/devices/system/cpu/cpu[0-9]*/cpufreq; do " +
			"[ -w \"$d/energy_performance_preference\" ] && echo " + epp + " > \"$d/energy_performance_preference\" || true; " +
			"if [ -w \"$d/scaling_governor\" ]; then " +
			"if grep -qw " + gov + " \"$d/scaling_available_governors\" 2>/dev/null; then echo " + gov + " > \"$d/scaling_governor\"; " +
			"elif grep -qw ondemand \"$d/scaling_available_governors\" 2>/dev/null; then echo ondemand > \"$d/scaling_governor\"; " +
			"else echo powersave > \"$d/scaling_governor\"; fi; fi; done";
		gchar* qi = g_shell_quote(inner.c_str());
		std::string full_cmd = std::string("/bin/sh -c ") + qi;
		g_free(qi);
		if (geteuid() == 0) {
			spawn_detached_cmd(full_cmd);
		} else {
			GtkWindow* par = (g_panel && g_panel->win) ? GTK_WINDOW(g_panel->win) : nullptr;
			std::string pass;
			if (prompt_root_auth_password(par, "Set CPU Power Mode (" + mode + ")", pass)) {
				(void)sudo_verify_and_launch(pass, full_cmd);
				secure_wipe_string(pass);
				return true;
			}
			return false;
		}
	}
	return true;
}

static GPid g_inhibit_pid = 0;
static void apply_auto_sleep_dpms(bool enabled, int sleep_mins) {
	if (g_last_x11_active_us == 0) g_last_x11_active_us = g_get_monotonic_time();
	int mins = std::clamp(sleep_mins, 5, 60);
	int scr_sec = std::max(60, (mins / 2) * 60);
	bool inhibited = is_sleep_inhibited();
	bool active = enabled && !inhibited;
	if (inhibited && g_inhibit_pid == 0) {
		const char* why = g_presentation_mode ? "Presentation Mode" : "Game Mode (Performance)";
		gchar* av[] = { const_cast<gchar*>("systemd-inhibit"), const_cast<gchar*>("--what=idle:sleep"),
		                 const_cast<gchar*>("--who=Thunar++"), const_cast<gchar*>(why),
		                 const_cast<gchar*>("--mode=block"), const_cast<gchar*>("sleep"), const_cast<gchar*>("infinity"), nullptr };
		g_spawn_async(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
		              +[](gpointer) { prctl(PR_SET_PDEATHSIG, SIGTERM); }, nullptr, &g_inhibit_pid, nullptr);
	} else if (!inhibited && g_inhibit_pid != 0) {
		GPid ipid = g_inhibit_pid;
		g_inhibit_pid = 0;
		kill(ipid, SIGTERM);
		int wst = 0;
		if (waitpid(ipid, &wst, WNOHANG) == 0)
			g_child_watch_add(ipid, +[](GPid pid, gint, gpointer) { g_spawn_close_pid(pid); }, nullptr);
		else
			g_spawn_close_pid(ipid);
	}
	std::string cmd = active
		? ("xset s " + std::to_string(scr_sec) + " " + std::to_string(scr_sec) + " +dpms dpms " + std::to_string(scr_sec) + " " + std::to_string(scr_sec) + " " + std::to_string(scr_sec) + " 2>/dev/null || true")
		: "xset s off s noblank -dpms 2>/dev/null || true";
	spawn_detached_cmd(cmd);
}

static void update_battery_button(PanelRuntime* pr) {
	if (!pr || !pr->bat_btn) return;
	static bool bat_probed = false;
	static fs::path bat_path;
	std::error_code bat_ec;
	if (!bat_path.empty() && !fs::exists(bat_path, bat_ec)) { bat_probed = false; bat_path.clear(); }
	if (!bat_probed) {
		bat_probed = true;
		std::error_code ec;
		fs::path ps_dir("/sys/class/power_supply");
		if (fs::exists(ps_dir, ec)) {
			for (const auto& de : fs::directory_iterator(ps_dir, ec)) {
				if (de.path().filename().string().rfind("BAT", 0) == 0) { bat_path = de.path(); break; }
			}
		}
	}
	int cap = -1; bool charging = false, full_ac = false;
	if (!bat_path.empty()) {
		auto read_sys_ll = [&](const char* name, long long& out) -> bool {
			char b[64]; int fd = open((bat_path / name).c_str(), O_RDONLY | O_CLOEXEC);
			if (fd < 0) return false;
			ssize_t nr = read(fd, b, sizeof(b) - 1); close(fd);
			if (nr <= 0) return false;
			b[nr] = '\0'; out = std::atoll(b); return true;
		};
		long long raw_cap = -1, now_v = 0, full_v = 0;
		if (read_sys_ll("capacity", raw_cap) && raw_cap >= 0) {
			cap = std::clamp(static_cast<int>(raw_cap), 0, 100);
		} else if ((read_sys_ll("energy_now", now_v) && read_sys_ll("energy_full", full_v) && full_v > 0) ||
		           (read_sys_ll("charge_now", now_v) && read_sys_ll("charge_full", full_v) && full_v > 0)) {
			cap = std::clamp(static_cast<int>((now_v * 100LL + full_v / 2) / full_v), 0, 100);
		}
		char sbuf[64];
		int sfd = open((bat_path / "status").c_str(), O_RDONLY | O_CLOEXEC);
		if (sfd >= 0) {
			ssize_t nr = read(sfd, sbuf, sizeof(sbuf) - 1); close(sfd);
			if (nr > 0) {
				sbuf[nr] = '\0';
				if (std::strncmp(sbuf, "Charging", 8) == 0) charging = true;
				else if (std::strncmp(sbuf, "Full", 4) == 0 || std::strncmp(sbuf, "Not charging", 12) == 0) full_ac = true;
			}
		}
	}
	GtkWidget* bimg = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pr->bat_btn), "bat_img"));
	GtkWidget* bled = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pr->bat_btn), "bat_led"));
	if (!bimg || !bled) return;
	int isz = std::clamp(pr->cfg.size - 14, 16, 40);
	std::string ico_str = "ac-adapter-symbolic";
	if (cap >= 0) {
		GtkIconTheme* th = gtk_icon_theme_get_default();
		int step = std::clamp(((cap + 5) / 10) * 10, 0, 100);
		std::string lvl = (step == 0)
			? (charging ? "battery-empty-charging-symbolic" : "battery-empty-symbolic")
			: ("battery-level-" + std::to_string(step) + (charging ? "-charging-symbolic" : (full_ac && step == 100 ? "-charged-symbolic" : "-symbolic")));
		if (!charging && !full_ac && cap < 30) {
			ico_str = (cap <= 5 && th && gtk_icon_theme_has_icon(th, "battery-empty-symbolic")) ? "battery-empty-symbolic" : "battery-caution-symbolic";
		} else if (!charging && !full_ac && cap < 40) {
			ico_str = "battery-low-symbolic";
		} else if (th && gtk_icon_theme_has_icon(th, lvl.c_str())) {
			ico_str = std::move(lvl);
		} else if (charging) {
			ico_str = (cap >= 80) ? "battery-full-charging-symbolic" : (cap >= 40 ? "battery-good-charging-symbolic" : (cap >= 30 ? "battery-low-charging-symbolic" : "battery-caution-charging-symbolic"));
		} else if (full_ac && cap >= 95) {
			ico_str = (th && gtk_icon_theme_has_icon(th, "battery-full-charged-symbolic")) ? "battery-full-charged-symbolic" : "battery-full-symbolic";
		} else {
			ico_str = (cap >= 80) ? "battery-full-symbolic" : (cap >= 40 ? "battery-good-symbolic" : (cap >= 30 ? "battery-low-symbolic" : "battery-caution-symbolic"));
		}
	}
	const char* last_ico = static_cast<const char*>(g_object_get_data(G_OBJECT(bimg), "last_ico"));
	if (!last_ico || ico_str != last_ico) {
		g_object_set_data_full(G_OBJECT(bimg), "last_ico", g_strdup(ico_str.c_str()), g_free);
		gtk_image_set_from_icon_name(GTK_IMAGE(bimg), ico_str.c_str(), GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(bimg), isz);
	}
	bool is_full = (full_ac || cap >= 99);
	bool show_led = pr->cfg.show_battery_pct && cap >= 0 && !(pr->cfg.hide_battery_pct_when_full && is_full);
	gtk_widget_set_visible(bled, show_led);
	if (show_led) {
		double dh = std::clamp((pr->cfg.size - 10) * 0.62, 13.0, 30.0);
		double dw = std::max(7.0, static_cast<double>(static_cast<int>(dh * 0.54 + 0.5))), gap = std::max(2.5, dw * 0.28);
		int digs = (cap >= 100) ? 3 : ((cap >= 10) ? 2 : 1);
		int need_w = pr->cfg.led_font
			? static_cast<int>(4.0 + digs * (dw + gap) + dh * 0.52)
			: static_cast<int>(10.0 + (digs + 1) * std::max(7.5, dh * 0.46));
		gtk_widget_set_size_request(bled, need_w, std::max(16, pr->cfg.size - 6));
		g_object_set_data(G_OBJECT(bled), "bat_cap", GINT_TO_POINTER(cap));
		gtk_widget_queue_draw(bled);
	}
	g_object_set_data(G_OBJECT(bled), "bat_chg", GINT_TO_POINTER((charging || full_ac) ? 1 : 0));
	static int warned_lvl = 100;
	if (cap < 0 || charging || full_ac) warned_lvl = 100;
	else if (cap < 30 && warned_lvl >= 30) { warned_lvl = 29; if (pr->app) show_desktop_osd(pr->app, "⚠ Critical Battery (" + std::to_string(cap) + "%) — Plug in charger"); }
	else if (cap < 40 && warned_lvl >= 40) { warned_lvl = 39; if (pr->app) show_desktop_osd(pr->app, "⚠ Battery Low (" + std::to_string(cap) + "%) — Charge recommended"); }
	std::string state_txt = charging ? " (Charging)" : (full_ac ? " (Plugged In)" : (cap < 30 ? " (Critical — Plug in charger)" : (cap < 40 ? " (Low — Charge recommended)" : "")));
	bool gm_on = (pr->cfg.power_mode == "performance");
	if (GtkWidget* gml = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pr->bat_btn), "bat_gm_lbl")))
		gtk_widget_set_visible(gml, gm_on);
	if (GtkWidget* prl = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pr->bat_btn), "bat_pres_lbl")))
		gtk_widget_set_visible(prl, g_presentation_mode);
	std::string tip = (cap < 0) ? "Power: AC / Desktop" : ("Battery: " + std::to_string(cap) + "%" + state_txt);
	if (gm_on) tip += "  •  ⚡ Game Mode";
	if (g_presentation_mode) tip += "  •  🖥 Presentation Mode";
	gtk_widget_set_tooltip_text(pr->bat_btn, tip.c_str());
}

static void configure_tray_socket(GtkWidget* sock, int tsz) {
	gtk_widget_set_size_request(sock, tsz, tsz);
	gtk_widget_set_valign(sock, GTK_ALIGN_CENTER);
	gtk_widget_set_halign(sock, GTK_ALIGN_CENTER);

	gtk_widget_set_app_paintable(sock, TRUE);
	auto sync_tray_bg = +[](GtkWidget* w, gpointer) {
		GdkDisplay* gd = gdk_display_get_default();
		if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
		GdkWindow* gw = gtk_widget_get_window(w);
		GtkWidget* top = gtk_widget_get_toplevel(w);
		if (!gw || !GDK_IS_X11_WINDOW(gw) || !top) return;
		int sw = std::max(1, gtk_widget_get_allocated_width(w));
		int sh = std::max(1, gtk_widget_get_allocated_height(w));
		int th = std::max(sh, gtk_widget_get_allocated_height(top));
		int wx = 0, wy = 0;
		gtk_widget_translate_coordinates(w, top, 0, 0, &wx, &wy);
		uint64_t geom_sig = (static_cast<uint64_t>(wx) << 48) ^ (static_cast<uint64_t>(wy) << 32) ^ (static_cast<uint64_t>(sw) << 16) ^ static_cast<uint64_t>(sh);
		if (reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(w), "last_bg_sig")) == static_cast<uintptr_t>(geom_sig)) return;
		g_object_set_data(G_OBJECT(w), "last_bg_sig", reinterpret_cast<gpointer>(static_cast<uintptr_t>(geom_sig)));
		gdk_x11_display_error_trap_push(gd);
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Window xw = GDK_WINDOW_XID(gw);
		GdkVisual* gvis = gdk_window_get_visual(gw);
		int depth = gvis ? gdk_visual_get_depth(gvis) : DefaultDepth(dpy, DefaultScreen(dpy));
		Visual* xvis = gvis ? gdk_x11_visual_get_xvisual(gvis) : DefaultVisual(dpy, DefaultScreen(dpy));
		Pixmap pm = XCreatePixmap(dpy, xw, sw, sh, depth);
		cairo_surface_t* surf = cairo_xlib_surface_create(dpy, pm, xvis, sw, sh);
		cairo_t* cr = cairo_create(surf);
		gtk_render_background(gtk_widget_get_style_context(top), cr, -wx, -wy, std::max(sw, gtk_widget_get_allocated_width(top)), th);
		cairo_destroy(cr);
		cairo_surface_destroy(surf);
		XSetWindowBackgroundPixmap(dpy, xw, pm);
		XFreePixmap(dpy, pm);
		XClearArea(dpy, xw, 0, 0, 0, 0, True);
		XFlush(dpy);
		gdk_x11_display_error_trap_pop_ignored(gd);
	};
	g_signal_connect(sock, "realize", G_CALLBACK(sync_tray_bg), nullptr);
	g_signal_connect_swapped(sock, "size-allocate", G_CALLBACK(sync_tray_bg), sock);
	g_signal_connect(sock, "style-updated", G_CALLBACK((+[](GtkWidget* w, gpointer d) { g_object_set_data(G_OBJECT(w), "last_bg_sig", nullptr); reinterpret_cast<void(*)(GtkWidget*, gpointer)>(d)(w, nullptr); })), reinterpret_cast<gpointer>(+sync_tray_bg));
	g_signal_connect_swapped(sock, "map", G_CALLBACK(sync_tray_bg), sock);
	g_signal_connect(sock, "plug-removed", G_CALLBACK((+[](GtkSocket* w, gpointer) -> gboolean {
		g_idle_add(+[](gpointer ptr) -> gboolean {
			if (GTK_IS_WIDGET(ptr)) gtk_widget_destroy(GTK_WIDGET(ptr));
			if (g_panel && g_panel->cfg.window_grouping == "full") refresh_window_buttons(g_panel);
			return G_SOURCE_REMOVE;
		}, g_object_ref(w));
		return TRUE;
	})), nullptr);
}

static void update_tray_colors_for_panel(PanelRuntime* pr) {
	if (!pr || !pr->win || pr->tray_owner == None) return;
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
	GdkRGBA fg{0.9, 0.95, 1.0, 1.0};
	gtk_style_context_lookup_color(gtk_widget_get_style_context(pr->win), "theme_fg_color", &fg);
	unsigned long r = static_cast<unsigned long>(std::clamp(fg.red, 0.0, 1.0) * 65535.0);
	unsigned long g = static_cast<unsigned long>(std::clamp(fg.green, 0.0, 1.0) * 65535.0);
	unsigned long b = static_cast<unsigned long>(std::clamp(fg.blue, 0.0, 1.0) * 65535.0);
	unsigned long colors[12] = {r, g, b, 65535, 0, 0, 0, 65535, 0, 65535, 65535, 0};
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_COLORS", False),
	                XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(colors), 12);
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

static void apply_panel_geometry(PanelRuntime* pr);
static void show_display_mode_switcher_popup() {
	static GtkWidget* disp_pop = nullptr;
	if (disp_pop && GTK_IS_WIDGET(disp_pop)) {
		auto* lb = static_cast<GtkListBox*>(g_object_get_data(G_OBJECT(disp_pop), "mode_list"));
		if (lb) {
			GtkListBoxRow* cur = gtk_list_box_get_selected_row(lb);
			int nxt = cur ? ((gtk_list_box_row_get_index(cur) + 1) % 4) : 0;
			if (GtkListBoxRow* r = gtk_list_box_get_row_at_index(lb, nxt))
				gtk_list_box_select_row(lb, r);
		}
		gtk_window_present(GTK_WINDOW(disp_pop));
		return;
	}

	std::vector<std::string> outs;
	gchar* xout = nullptr;
	if (g_spawn_command_line_sync("timeout 1.5 xrandr --query", &xout, nullptr, nullptr, nullptr) && xout) {
		std::istringstream iss(xout);
		std::string ln;
		while (std::getline(iss, ln)) {
			size_t sp = ln.find(' ');
			if (sp != std::string::npos && ln.find(" connected", sp) != std::string::npos)
				outs.push_back(ln.substr(0, sp));
		}
	}
	g_free(xout);

	std::string pri = outs.empty() ? "" : outs[0];
	std::string ext;
	for (const auto& o : outs) {
		std::string lo = to_lower(o);
		if (lo.rfind("edp", 0) == 0 || lo.rfind("lvds", 0) == 0 || lo.rfind("dsi", 0) == 0) pri = o;
		else if (ext.empty()) ext = o;
	}
	if (ext.empty() && outs.size() > 1) ext = (outs[0] == pri) ? outs[1] : outs[0];

	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	disp_pop = win;
	gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_DIALOG);
	gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	gtk_window_set_default_size(GTK_WINDOW(win), 340, -1);
	gtk_style_context_add_class(gtk_widget_get_style_context(win), "tpp-panel");

	GtkWidget* frame = gtk_frame_new(nullptr);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 14);

	GtkWidget* hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(hdr), "<span size='large' weight='bold'>Project / Display Mode</span>");
	gtk_widget_set_halign(hdr, GTK_ALIGN_START);

	std::string det_txt = outs.empty() ? "No connected outputs detected"
		: (ext.empty() ? ("Connected: " + pri + " (No external monitor)")
		               : ("Primary: " + pri + "  •  External: " + ext));
	GtkWidget* sub = gtk_label_new(det_txt.c_str());
	gtk_widget_set_halign(sub, GTK_ALIGN_START);
	gtk_widget_set_opacity(sub, 0.78);

	GtkWidget* lb = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(lb), GTK_SELECTION_SINGLE);
	gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(lb), TRUE);
	g_object_set_data(G_OBJECT(win), "mode_list", lb);

	struct DispModeOpt { const char* title; const char* ico; int mode; };
	const DispModeOpt opts[4] = {
		{"PC Screen Only", "computer-symbolic", 0},
		{"Duplicate (Mirror)", "view-paged-symbolic", 1},
		{"Extend (Right)", "view-dual-symbolic", 2},
		{"Second Screen Only", "video-display-symbolic", 3}
	};
	for (const auto& op : opts) {
		GtkWidget* row = gtk_list_box_row_new();
		GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
		gtk_container_set_border_width(GTK_CONTAINER(hb), 8);
		GtkWidget* im = gtk_image_new_from_icon_name(op.ico, GTK_ICON_SIZE_DND);
		gtk_image_set_pixel_size(GTK_IMAGE(im), 24);
		GtkWidget* tl = gtk_label_new(op.title);
		gtk_widget_set_halign(tl, GTK_ALIGN_START);
		gtk_box_pack_start(GTK_BOX(hb), im, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(hb), tl, TRUE, TRUE, 0);
		gtk_container_add(GTK_CONTAINER(row), hb);
		g_object_set_data(G_OBJECT(row), "dmode", GINT_TO_POINTER(op.mode));
		if (op.mode > 0 && ext.empty()) gtk_widget_set_sensitive(row, FALSE);
		gtk_list_box_insert(GTK_LIST_BOX(lb), row, -1);
	}
	if (GtkListBoxRow* r0 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(lb), ext.empty() ? 0 : 2))
		gtk_list_box_select_row(GTK_LIST_BOX(lb), r0);

	struct DispPopCtx { std::string pri, ext; };
	auto* dctx = new DispPopCtx{pri, ext};
	g_object_set_data_full(G_OBJECT(win), "dctx", dctx, [](gpointer d){ delete static_cast<DispPopCtx*>(d); });

	g_signal_connect(lb, "row-activated", G_CALLBACK((+[](GtkListBox*, GtkListBoxRow* r, gpointer d) {
		auto* w = GTK_WIDGET(d);
		auto* c = static_cast<DispPopCtx*>(g_object_get_data(G_OBJECT(w), "dctx"));
		int m = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "dmode"));
		std::string pri = c ? c->pri : "", ext = c ? c->ext : "";
		gtk_widget_destroy(w);
		std::string cmd = "xrandr --auto";
		const char* osd = "Display: PC Screen Only";
		if (!pri.empty() && !ext.empty()) {
			gchar* qp = g_shell_quote(pri.c_str());
			gchar* qe = g_shell_quote(ext.c_str());
			if (m == 0) { cmd = std::string("xrandr --output ") + qp + " --auto --output " + qe + " --off"; osd = "Display: PC Screen Only"; }
			else if (m == 1) { cmd = std::string("xrandr --output ") + qp + " --auto --output " + qe + " --auto --same-as " + qp; osd = "Display: Duplicate (Mirror)"; }
			else if (m == 2) { cmd = std::string("xrandr --output ") + qp + " --auto --output " + qe + " --auto --right-of " + qp; osd = "Display: Extend"; }
			else if (m == 3) { cmd = std::string("xrandr --output ") + qe + " --auto --output " + qp + " --off"; osd = "Display: Second Screen Only"; }
			g_free(qp); g_free(qe);
		}
		spawn_detached_cmd(cmd);
		if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, osd);
		g_timeout_add(450, +[](gpointer) -> gboolean {
			if (g_panel && g_panel->win) apply_panel_geometry(g_panel);
			return G_SOURCE_REMOVE;
		}, nullptr);
	})), win);

	g_signal_connect(win, "focus-out-event", G_CALLBACK(+[](GtkWidget* w, GdkEventFocus*, gpointer) -> gboolean {
		gtk_widget_destroy(w); return FALSE;
	}), nullptr);
	g_signal_connect(win, "key-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
		return FALSE;
	}), nullptr);
	g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (disp_pop == w) disp_pop = nullptr;
	}), nullptr);

	gtk_box_pack_start(GTK_BOX(vb), hdr, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sub, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(vb), lb, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(frame), vb);
	gtk_container_add(GTK_CONTAINER(win), frame);
	gtk_widget_show_all(win);
	gtk_window_present(GTK_WINDOW(win));
	gtk_widget_grab_focus(lb);
}

static void show_run_command_dialog() {
	static GtkWidget* run_win = nullptr;
	if (run_win && GTK_IS_WINDOW(run_win)) { gtk_window_present(GTK_WINDOW(run_win)); return; }
	GtkWindow* par = (g_panel && g_panel->win) ? GTK_WINDOW(g_panel->win) : nullptr;
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Run", par, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Run", GTK_RESPONSE_ACCEPT, nullptr);
	run_win = dlg;
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 430, -1);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_style_context_add_class(gtk_widget_get_style_context(
		gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT)), "suggested-action");

	GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(hb), 14);
	GtkWidget* ico = gtk_image_new_from_icon_name("system-run", GTK_ICON_SIZE_DIALOG);
	gtk_image_set_pixel_size(GTK_IMAGE(ico), 44);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget* desc = gtk_label_new("Type the name of a program, folder, document, or URL:");
	gtk_widget_set_halign(desc, GTK_ALIGN_START);

	GtkWidget* combo = gtk_combo_box_text_new_with_entry();
	GtkWidget* ent = gtk_bin_get_child(GTK_BIN(combo));
	gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
	std::string run_ph = "e.g. " + detect_default_terminal_cmd() + ", ~/Downloads, sudo gparted...";
	gtk_entry_set_placeholder_text(GTK_ENTRY(ent), run_ph.c_str());

	fs::path hpath = ThunarConfig::get_ini_path().parent_path() / "run_history.txt";
	std::vector<std::string> hist;
	if (std::ifstream hin{hpath}) {
		std::string ln;
		while (std::getline(hin, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (!ln.empty()) { hist.push_back(ln); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), ln.c_str()); }
		}
	}
	if (!hist.empty()) gtk_entry_set_text(GTK_ENTRY(ent), hist[0].c_str());

	GtkEntryCompletion* comp = gtk_entry_completion_new();
	GtkListStore* cstore = gtk_list_store_new(1, G_TYPE_STRING);
	std::unordered_set<std::string> seen_cmds;
	for (const auto& h : hist) if (seen_cmds.insert(h).second) {
		GtkTreeIter it; gtk_list_store_insert_with_values(cstore, &it, -1, 0, h.c_str(), -1);
	}
	for (const auto& ap : load_installed_apps()) {
		std::string b = ap.exec.substr(0, ap.exec.find(' '));
		std::string bn = fs::path(b).filename().string();
		if (!bn.empty() && bn != "/bin/sh" && seen_cmds.insert(bn).second) {
			GtkTreeIter it; gtk_list_store_insert_with_values(cstore, &it, -1, 0, bn.c_str(), -1);
		}
	}
	gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(cstore));
	gtk_entry_completion_set_text_column(comp, 0);
	gtk_entry_set_completion(GTK_ENTRY(ent), comp);
	g_object_unref(cstore); g_object_unref(comp);

	GtkWidget* opt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* term_chk = gtk_check_button_new_with_label("Run in terminal");
	GtkWidget* br_btn = gtk_button_new_with_label("Browse...");
	g_signal_connect(br_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer e) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		GtkWidget* fc = gtk_file_chooser_dialog_new("Select Program or File", GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
			GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) {
				gchar* q = g_shell_quote(fn);
				gtk_entry_set_text(GTK_ENTRY(e), q ? q : fn);
				g_free(q); g_free(fn);
			}
		}
		gtk_widget_destroy(fc);
	}), ent);
	gtk_box_pack_start(GTK_BOX(opt_row), term_chk, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(opt_row), br_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), desc, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), combo, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), opt_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), ico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), hb, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	gtk_widget_grab_focus(ent);
	gtk_editable_select_region(GTK_EDITABLE(ent), 0, -1);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string cmd = gtk_entry_get_text(GTK_ENTRY(ent));
		bool in_term = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(term_chk));
		size_t a = cmd.find_first_not_of(" \t");
		if (a != std::string::npos) {
			cmd = cmd.substr(a, cmd.find_last_not_of(" \t") - a + 1);
			hist.erase(std::remove(hist.begin(), hist.end(), cmd), hist.end());
			hist.insert(hist.begin(), cmd);
			if (hist.size() > 20) hist.resize(20);
			std::ostringstream hout;
			for (const auto& h : hist) hout << h << "\n";
			atomic_write_file(hpath, hout.str());
			std::string expanded = cmd;
			if (expanded == "~" || expanded.rfind("~/", 0) == 0) {
				if (const char* hm = std::getenv("HOME")) expanded = std::string(hm) + expanded.substr(1);
			}
			std::error_code ec;
			if (!in_term && (expanded == "computer:///" || expanded == "trash:///" || fs::is_directory(expanded, ec))) {
				open_new_window_for_path(expanded);
			} else if (!in_term && (expanded.rfind("http://", 0) == 0 || expanded.rfind("https://", 0) == 0 || expanded.rfind("file://", 0) == 0)) {
				g_app_info_launch_default_for_uri(expanded.c_str(), nullptr, nullptr);
			} else if (in_term) {
				spawn_detached_cmd(build_terminal_exec_cmd(cmd, true));
			} else {
				spawn_detached_cmd(cmd);
			}
		}
	}
	run_win = nullptr;
	gtk_widget_destroy(dlg);
}

static GdkFilterReturn x11_root_super_filter(GdkXEvent* xev, GdkEvent*, gpointer d) {
	auto* pr = static_cast<PanelRuntime*>(d);
	XEvent* ev = static_cast<XEvent*>(xev);
	if (!pr || !pr->start_btn) return GDK_FILTER_CONTINUE;
	if (ev->type == KeyPress) {
		KeySym ks = XLookupKeysym(&ev->xkey, 0);
		unsigned int st = ev->xkey.state & ~(LockMask | Mod2Mask);
		if ((ks == XK_l || ks == XK_L) && (st & ControlMask) && (st & Mod1Mask)) {
			XAllowEvents(ev->xkey.display, AsyncKeyboard, ev->xkey.time);
			g_idle_add(+[](gpointer) -> gboolean { show_desktop_lock_screen(); return G_SOURCE_REMOVE; }, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if (ks == XK_Escape && (st & ControlMask) && !(st & (Mod1Mask | Mod4Mask))) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean {
				std::string warn;
				std::string cmd = task_manager_service::resolve_command(&warn);
				if (!warn.empty() && g_panel && g_panel->app) show_desktop_osd(g_panel->app, warn);
				if (g_panel) {
					std::string base = to_lower(fs::path(cmd.substr(0, cmd.find(' '))).filename().string());
					const std::string& m = task_manager_service::mode_ref();
					std::string needle = (m == "htop" || cmd.find("exec htop") != std::string::npos) ? "htop"
					                   : (cmd.find("exec btop") != std::string::npos ? "btop" : base);
					for (const auto& tw : g_panel->all_tracked_wins) {
						std::string tl = to_lower(tw.title);
						if (!needle.empty() && (tl == needle || tl.find(needle) != std::string::npos || tw.wm_class.find(needle) != std::string::npos)) {
							x11_activate_or_min_window(tw.w);
							return G_SOURCE_REMOVE;
						}
					}
				}
				spawn_detached_cmd(cmd);
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if (media_preview_service::keys_enabled_ref()) {
			if (ks == XF86XK_AudioPlay || ks == XF86XK_AudioPause || ks == XF86XK_AudioStop || ks == XF86XK_AudioNext || ks == XF86XK_AudioPrev) {
				g_idle_add(+[](gpointer d) -> gboolean {
					KeySym k = static_cast<KeySym>(reinterpret_cast<uintptr_t>(d));
					if (auto* ap = MpvPreviewPlayer::active_player()) {
						std::string fn = ap->playlist.empty() ? "Media" : fs::path(ap->playlist[ap->cur_idx]).filename().string();
						if (k == XF86XK_AudioStop) { ap->stop(); if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "⏹ Stopped"); }
						else if (k == XF86XK_AudioNext) { ap->play_track(ap->cur_idx + 1); fn = fs::path(ap->playlist[ap->cur_idx]).filename().string(); if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "⏭ " + fn); }
						else if (k == XF86XK_AudioPrev) { ap->play_track(ap->cur_idx - 1); fn = fs::path(ap->playlist[ap->cur_idx]).filename().string(); if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "⏮ " + fn); }
						else { ap->toggle_pause(); if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, (ap->paused ? "⏸ " : "▶ ") + fn); }
					}
					return G_SOURCE_REMOVE;
				}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
				return GDK_FILTER_REMOVE;
			}
		}
		if (ks == XF86XK_AudioRaiseVolume || ks == XF86XK_AudioLowerVolume || ks == XF86XK_AudioMute) {
			g_idle_add(+[](gpointer d) -> gboolean {
				KeySym k = static_cast<KeySym>(reinterpret_cast<uintptr_t>(d));
				if (k == XF86XK_AudioMute) toggle_volume_mute();
				else set_volume_percent(std::clamp(query_volume_percent() + (k == XF86XK_AudioRaiseVolume ? 5 : -5), 0, 150));
				if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, true);
				if (g_panel && g_panel->app) {
					int vp = query_volume_percent();
					show_desktop_osd(g_panel->app, (k == XF86XK_AudioMute || vp <= 0) ? "Volume: Muted" : ("Volume: " + std::to_string(vp) + "%"));
				}
				return G_SOURCE_REMOVE;
			}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_MonBrightnessUp || ks == XF86XK_MonBrightnessDown) {
			static guint64 last_br_us = 0;
			guint64 now_us = g_get_monotonic_time();
			if (now_us - last_br_us < 45000ULL) return GDK_FILTER_REMOVE;
			last_br_us = now_us;
			g_idle_add(+[](gpointer d) -> gboolean {
				KeySym k = static_cast<KeySym>(reinterpret_cast<uintptr_t>(d));
				int hw = query_brightness_percent();
				int cur = (hw >= 5) ? hw : ((g_panel && g_panel->cfg.brightness_pct >= 5) ? g_panel->cfg.brightness_pct : 100);
				int nxt = std::clamp(cur + (k == XF86XK_MonBrightnessUp ? 5 : -5), 5, 100);
				set_brightness_percent(nxt);
				if (g_panel) {
					g_panel->cfg.brightness_pct = nxt;
					static guint kbr_save_tid = 0;
					if (kbr_save_tid != 0) g_source_remove(kbr_save_tid);
					kbr_save_tid = g_timeout_add(300, +[](gpointer) -> gboolean {
						kbr_save_tid = 0;
						if (g_panel) g_panel->cfg.save();
						return G_SOURCE_REMOVE;
					}, nullptr);
					if (g_panel->app) show_desktop_osd(g_panel->app, "Brightness: " + std::to_string(nxt) + "%");
				}
				return G_SOURCE_REMOVE;
			}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_TouchpadToggle || ks == XF86XK_TouchpadOn || ks == XF86XK_TouchpadOff) {
			g_idle_add(+[](gpointer d) -> gboolean {
				KeySym k = static_cast<KeySym>(reinterpret_cast<uintptr_t>(d));
				bool on = (k == XF86XK_TouchpadOn) ? true
					: (k == XF86XK_TouchpadOff ? false : (g_panel ? !g_panel->cfg.touchpad_enabled : true));
				if (g_panel) { g_panel->cfg.touchpad_enabled = on; g_panel->cfg.save(); }
				apply_touchpad_enabled(on);
				if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, on ? "Touchpad: Enabled" : "Touchpad: Disabled");
				return G_SOURCE_REMOVE;
			}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_Calculator) {
			g_idle_add(+[](gpointer) -> gboolean {
				for (const char* c : {"galculator", "gnome-calculator", "kcalc", "mate-calc", "qalculate-gtk", "speedcrunch", "xcalc"}) {
					if (has_program_in_path(c)) { spawn_detached_cmd(c); return G_SOURCE_REMOVE; }
				}
				if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "No calculator app installed");
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_Sleep || ks == XF86XK_Suspend) {
			g_idle_add(+[](gpointer) -> gboolean {
				show_desktop_lock_screen();
				g_timeout_add(300, +[](gpointer) -> gboolean {
					spawn_detached_cmd("pkill -u \"${UID:-$(id -u)}\" -TERM -x xfce4-screensaver light-locker xscreensaver mate-screensaver cinnamon-screensaver 2>/dev/null || true; systemctl suspend -i 2>/dev/null || loginctl suspend -i 2>/dev/null || zzz 2>/dev/null || pm-suspend");
					return G_SOURCE_REMOVE;
				}, nullptr);
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_KbdBrightnessUp || ks == XF86XK_KbdBrightnessDown) {
			g_idle_add(+[](gpointer d) -> gboolean {
				bool up = (static_cast<KeySym>(reinterpret_cast<uintptr_t>(d)) == XF86XK_KbdBrightnessUp);
				std::string cmd = up
					? "brightnessctl -q --device='*kbd_backlight*' set +25% 2>/dev/null || true"
					: "brightnessctl -q --device='*kbd_backlight*' set 25%- 2>/dev/null || true";
				spawn_detached_cmd(cmd);
				if (g_panel && g_panel->app)
					show_desktop_osd(g_panel->app, up ? "Keyboard Backlight +" : "Keyboard Backlight -");
				return G_SOURCE_REMOVE;
			}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_WLAN || ks == XF86XK_RFKill) {
			g_idle_add(+[](gpointer d) -> gboolean {
				bool is_rfkill = (static_cast<KeySym>(reinterpret_cast<uintptr_t>(d)) == XF86XK_RFKill);
				bool soft_blocked = false;
				if (DIR* dp = opendir("/sys/class/rfkill")) {
					struct dirent* de = nullptr;
					while ((de = readdir(dp)) != nullptr) {
						if (de->d_name[0] == '.') continue;
						std::string bp = std::string("/sys/class/rfkill/") + de->d_name;
						std::string tp, sb;
						std::getline(std::ifstream(bp + "/type"), tp);
						std::getline(std::ifstream(bp + "/soft"), sb);
						if (tp == "wlan" && sb == "1") soft_blocked = true;
					}
					closedir(dp);
				}
				bool turn_on = soft_blocked;
				if (has_program_in_path("nmcli")) {
					std::string cmd = std::string("nmcli radio wifi ") + (turn_on ? "on" : "off");
					if (is_rfkill) cmd += std::string("; rfkill ") + (turn_on ? "unblock bluetooth" : "block bluetooth") + " 2>/dev/null || true";
					spawn_detached_cmd(cmd);
				} else if (has_program_in_path("rfkill")) {
					spawn_detached_cmd(std::string("rfkill ") + (turn_on ? "unblock " : "block ") + (is_rfkill ? "all" : "wifi"));
				}
				if (g_panel && g_panel->app) {
					const char* msg = is_rfkill ? (turn_on ? "Airplane Mode: OFF" : "Airplane Mode: ON")
					                            : (turn_on ? "Wi-Fi: Enabled" : "Wi-Fi: Disabled");
					show_desktop_osd(g_panel->app, msg);
				}
				return G_SOURCE_REMOVE;
			}, reinterpret_cast<gpointer>(static_cast<uintptr_t>(ks)));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XF86XK_Display || ((ks == XK_p || ks == XK_P) && (st & Mod4Mask) && !(st & (ControlMask | Mod1Mask)))) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean {
				show_display_mode_switcher_popup();
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if ((ks == XK_e || ks == XK_E) && (st & Mod4Mask) && !(st & (ControlMask | Mod1Mask))) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean {
				const char* hm = std::getenv("HOME");
				open_new_window_for_path((hm && *hm) ? hm : "/");
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if ((ks == XK_r || ks == XK_R) && (st & Mod4Mask) && !(st & (ControlMask | Mod1Mask))) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean { show_run_command_dialog(); return G_SOURCE_REMOVE; }, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if ((st & Mod4Mask) && !(st & (ControlMask | Mod1Mask)) && window_snap_service::key_enabled_ref() &&
		    (ks == XK_Left || ks == XK_Right || ks == XK_Up || ks == XK_Down)) {
			pr->super_armed = false;
			int dir = (ks == XK_Left) ? 0 : (ks == XK_Right ? 1 : (ks == XK_Up ? 2 : 3));
			g_idle_add(+[](gpointer d) -> gboolean { window_snap_service::snap_active_window_key(GPOINTER_TO_INT(d)); return G_SOURCE_REMOVE; }, GINT_TO_POINTER(dir));
			return GDK_FILTER_REMOVE;
		}
		if ((ks == XK_d || ks == XK_D) && (((st & Mod4Mask) && !(st & (ControlMask | Mod1Mask))) || ((st & ControlMask) && (st & Mod1Mask) && !(st & Mod4Mask)))) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean {
				if (g_panel && g_panel->win) {
					struct PanelEdgePeek { guint tid = 0; guint watch_tid = 0; bool peeking = false; };
					if (auto* ep = static_cast<PanelEdgePeek*>(g_object_get_data(G_OBJECT(g_panel->win), "edge_peek"))) {
						if (ep->tid != 0) { g_source_remove(ep->tid); ep->tid = 0; }
						ep->peeking = false;
					}
				}
				x11_toggle_show_desktop();
				if (g_panel) refresh_window_buttons(g_panel, true);
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		if (ks == XK_Print || ks == XK_Sys_Req) {
			bool alt_held = (ks == XK_Sys_Req) || ((st & Mod1Mask) != 0);
			XAllowEvents(ev->xkey.display, AsyncKeyboard, ev->xkey.time);
			g_idle_add(+[](gpointer d) -> gboolean {
				take_desktop_screenshot(GPOINTER_TO_INT(d) != 0);
				return G_SOURCE_REMOVE;
			}, GINT_TO_POINTER(alt_held ? 1 : 0));
			return GDK_FILTER_REMOVE;
		}
		if (ks == XK_Super_L || ks == XK_Super_R) {
			bool other_mod = (st & (ControlMask | Mod1Mask | ShiftMask)) != 0;
			pr->super_armed = !other_mod;
			return GDK_FILTER_REMOVE;
		} else {
			pr->super_armed = false;
		}
	} else if (ev->type == PropertyNotify) {
		static Display* p_dpy = nullptr;
		static Atom a_cur = None, a_act = None, a_list = None, a_num = None, a_wname = None, a_wicon = None;
		if (p_dpy != ev->xproperty.display) {
			p_dpy = ev->xproperty.display;
			a_cur = XInternAtom(p_dpy, "_NET_CURRENT_DESKTOP", False);
			a_act = XInternAtom(p_dpy, "_NET_ACTIVE_WINDOW", False);
			a_list = XInternAtom(p_dpy, "_NET_CLIENT_LIST", False);
			a_num = XInternAtom(p_dpy, "_NET_NUMBER_OF_DESKTOPS", False);
			a_wname = XInternAtom(p_dpy, "_NET_WM_NAME", False);
			a_wicon = XInternAtom(p_dpy, "_NET_WM_ICON", False);
		}
		if (ev->xproperty.atom == a_wicon && pr->task_box) {
			Window iw = ev->xproperty.window;
			auto& ic = x11_win_icon_cache();
			for (auto it = ic.begin(); it != ic.end(); ) {
				if (static_cast<Window>(it->first >> 16) == iw) {
					if (it->second) g_object_unref(it->second);
					it = ic.erase(it);
				} else ++it;
			}
			pr->last_task_sig.clear();
		}
		if (ev->xproperty.atom == a_num && pr->ws_box) {
			g_idle_add(+[](gpointer)->gboolean{ if(g_panel && g_panel->win) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
		}
		if ((ev->xproperty.atom == a_act || ev->xproperty.atom == a_list || ev->xproperty.atom == a_cur ||
		     ev->xproperty.atom == a_wname || ev->xproperty.atom == XA_WM_NAME ||
		     ev->xproperty.atom == a_wicon || ev->xproperty.atom == XA_WM_HINTS) && pr->task_box) {
			static guint task_deb_id = 0;
			if (task_deb_id == 0) task_deb_id = g_timeout_add(45, +[](gpointer) -> gboolean {
				task_deb_id = 0;
				if (g_panel && g_panel->task_box) refresh_window_buttons(g_panel);
				return G_SOURCE_REMOVE;
			}, nullptr);
		}
		if (pr->ws_box && GTK_IS_CONTAINER(pr->ws_box) && ev->xproperty.atom == a_cur) {
			g_idle_add(+[](gpointer) -> gboolean {
				GdkDisplay* gd = gdk_display_get_default();
				if (!g_panel || !g_panel->ws_box || !GTK_IS_CONTAINER(g_panel->ws_box) || !gd || !GDK_IS_X11_DISPLAY(gd)) return G_SOURCE_REMOVE;
				gdk_x11_display_error_trap_push(gd);
				Display* dpy = gdk_x11_display_get_xdisplay(gd);
				Atom a_c = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
				Atom act; int fmt; unsigned long n = 0, af = 0; unsigned char* dt = nullptr;
				if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), a_c, 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) {
					long cur = n ? *reinterpret_cast<long*>(dt) : 0; XFree(dt);
					GList* wch = gtk_container_get_children(GTK_CONTAINER(g_panel->ws_box));
					for (GList* l = wch; l; l = l->next) {
						long widx = static_cast<long>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "ws_idx")));
						GtkStyleContext* sc = gtk_widget_get_style_context(GTK_WIDGET(l->data));
						if (widx == cur) gtk_style_context_add_class(sc, "tpp-ws-active");
						else gtk_style_context_remove_class(sc, "tpp-ws-active");
					}
					g_list_free(wch);
				}
				gdk_x11_display_error_trap_pop_ignored(gd);
				return G_SOURCE_REMOVE;
			}, nullptr);
		}

	} else if (ev->type == KeyRelease) {
		KeySym ks = XLookupKeysym(&ev->xkey, 0);
		if ((ks == XK_Super_L || ks == XK_Super_R) && pr->super_armed) {
			pr->super_armed = false;
			g_idle_add(+[](gpointer) -> gboolean {
				if (!g_panel || !g_panel->start_btn || !GTK_IS_BUTTON(g_panel->start_btn)) return G_SOURCE_REMOVE;
				guint64 now_us = g_get_monotonic_time();
				if (g_panel->start_pop && GTK_IS_WINDOW(g_panel->start_pop) && gtk_widget_get_visible(g_panel->start_pop)) {
					g_panel->start_last_hidden_us = now_us;
					close_active_panel_popup();
				} else if (now_us - g_panel->start_last_hidden_us > 120000ULL) {
					if (!g_panel->start_pop || !GTK_IS_WINDOW(g_panel->start_pop)) {
						g_panel->start_pop = build_whisker_popover(g_panel->start_btn, g_panel->app);
						g_signal_connect(g_panel->start_pop, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
							auto* r = static_cast<PanelRuntime*>(d);
							if (r && r->start_pop == w) r->start_pop = nullptr;
						}), g_panel);
					}
					toggle_panel_popup_window(g_panel->start_btn, g_panel->start_pop);
				}
				return G_SOURCE_REMOVE;
			}, nullptr);
			return GDK_FILTER_REMOVE;
		}
		pr->super_armed = false;
		XAllowEvents(ev->xkey.display, AsyncKeyboard, ev->xkey.time);
	}
	return GDK_FILTER_CONTINUE;
}

static void setup_super_keygrab(PanelRuntime* pr, bool enable) {
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	gdk_x11_display_error_trap_push(gd);
	KeyCode kc_l = XKeysymToKeycode(dpy, XK_Super_L);
	KeyCode kc_r = XKeysymToKeycode(dpy, XK_Super_R);
	KeyCode kc_pr = XKeysymToKeycode(dpy, XK_Print);
	KeyCode kc_sysrq = XKeysymToKeycode(dpy, XK_Sys_Req);
	KeyCode kc_lk = XKeysymToKeycode(dpy, XK_l);
	KeyCode kc_e = XKeysymToKeycode(dpy, XK_e);
	KeyCode kc_run = XKeysymToKeycode(dpy, XK_r);
	KeyCode kc_proj = XKeysymToKeycode(dpy, XK_p);
	KeyCode kc_d = XKeysymToKeycode(dpy, XK_d);
	KeyCode kc_esc = XKeysymToKeycode(dpy, XK_Escape);
	KeyCode kc_arr[4] = {XKeysymToKeycode(dpy, XK_Left), XKeysymToKeycode(dpy, XK_Right), XKeysymToKeycode(dpy, XK_Up), XKeysymToKeycode(dpy, XK_Down)};
	KeyCode kc_aud[21] = {
		XKeysymToKeycode(dpy, XF86XK_KbdBrightnessUp), XKeysymToKeycode(dpy, XF86XK_KbdBrightnessDown),
		XKeysymToKeycode(dpy, XF86XK_WLAN), XKeysymToKeycode(dpy, XF86XK_RFKill), XKeysymToKeycode(dpy, XF86XK_Display),
		XKeysymToKeycode(dpy, XF86XK_TouchpadToggle), XKeysymToKeycode(dpy, XF86XK_TouchpadOn), XKeysymToKeycode(dpy, XF86XK_TouchpadOff),
		XKeysymToKeycode(dpy, XF86XK_Calculator), XKeysymToKeycode(dpy, XF86XK_Sleep), XKeysymToKeycode(dpy, XF86XK_Suspend),
		XKeysymToKeycode(dpy, XF86XK_MonBrightnessUp), XKeysymToKeycode(dpy, XF86XK_MonBrightnessDown),
		XKeysymToKeycode(dpy, XF86XK_AudioPlay), XKeysymToKeycode(dpy, XF86XK_AudioPause), XKeysymToKeycode(dpy, XF86XK_AudioStop),
		XKeysymToKeycode(dpy, XF86XK_AudioNext), XKeysymToKeycode(dpy, XF86XK_AudioPrev),
		XKeysymToKeycode(dpy, XF86XK_AudioRaiseVolume), XKeysymToKeycode(dpy, XF86XK_AudioLowerVolume), XKeysymToKeycode(dpy, XF86XK_AudioMute)
	};
	unsigned int masks[8] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask, Mod1Mask, Mod1Mask | LockMask, Mod1Mask | Mod2Mask, Mod1Mask | LockMask | Mod2Mask};
	unsigned int sup_masks[8] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask, Mod4Mask, Mod4Mask | LockMask, Mod4Mask | Mod2Mask, Mod4Mask | LockMask | Mod2Mask};
	if (enable) {
		if (std::string xml = read_openbox_rc(); !xml.empty()) {
			bool dirty = false;
			std::vector<const char*> ob_kbs = {"<keybind key=\"W-e\">", "<keybind key=\"W-r\">", "<keybind key=\"W-d\">", "<keybind key=\"C-A-d\">", "<keybind key=\"C-Escape\">", "<keybind key=\"Print\">", "<keybind key=\"A-Print\">"};
			for (const char* kb : ob_kbs) {
				size_t p1 = 0;
				while ((p1 = xml.find(kb, p1)) != std::string::npos) {
					int depth = 1;
					size_t cur = p1 + std::strlen(kb), end_tag = std::string::npos;
					while (depth > 0 && cur < xml.size()) {
						size_t no = xml.find("<keybind", cur);
						size_t nc = xml.find("</keybind>", cur);
						if (nc == std::string::npos) break;
						if (no != std::string::npos && no < nc) { ++depth; cur = no + 8; }
						else { if (--depth == 0) end_tag = nc + 10; cur = nc + 10; }
					}
					if (end_tag == std::string::npos) break;
					xml.erase(p1, end_tag - p1);
					dirty = true;
				}
			}
			if (dirty) write_openbox_rc(xml, true);
		}
		XSelectInput(dpy, root, KeyPressMask | KeyReleaseMask | PropertyChangeMask);
		for (unsigned int sm : sup_masks) {
			if (kc_l) XGrabKey(dpy, kc_l, sm, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_r) XGrabKey(dpy, kc_r, sm, root, False, GrabModeAsync, GrabModeAsync);
		}
		for (unsigned int m : masks) {
			if (kc_pr) XGrabKey(dpy, kc_pr, m, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_sysrq && kc_sysrq != kc_pr) XGrabKey(dpy, kc_sysrq, m, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_lk) XGrabKey(dpy, kc_lk, m | ControlMask | Mod1Mask, root, False, GrabModeSync, GrabModeAsync);
			if (kc_esc && !(m & Mod1Mask)) XGrabKey(dpy, kc_esc, m | ControlMask, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_e && !(m & Mod1Mask)) XGrabKey(dpy, kc_e, m | Mod4Mask, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_run && !(m & Mod1Mask)) XGrabKey(dpy, kc_run, m | Mod4Mask, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_proj && !(m & Mod1Mask)) XGrabKey(dpy, kc_proj, m | Mod4Mask, root, False, GrabModeAsync, GrabModeAsync);
			if (kc_d && !(m & Mod1Mask)) {
				XGrabKey(dpy, kc_d, m | Mod4Mask, root, False, GrabModeAsync, GrabModeAsync);
				XGrabKey(dpy, kc_d, m | ControlMask | Mod1Mask, root, False, GrabModeAsync, GrabModeAsync);
			}
			if (!(m & Mod1Mask)) {
				for (KeyCode ka : kc_arr) if (ka) XGrabKey(dpy, ka, m | Mod4Mask, root, False, GrabModeAsync, GrabModeAsync);
				for (KeyCode km : kc_aud) if (km) XGrabKey(dpy, km, m, root, False, GrabModeAsync, GrabModeAsync);
			}
		}
		gdk_window_add_filter(nullptr, x11_root_super_filter, pr);
	} else {
		gdk_window_remove_filter(nullptr, x11_root_super_filter, pr);
		for (unsigned int sm : sup_masks) {
			if (kc_l) XUngrabKey(dpy, kc_l, sm, root);
			if (kc_r) XUngrabKey(dpy, kc_r, sm, root);
		}
		for (unsigned int m : masks) {
			if (kc_pr) XUngrabKey(dpy, kc_pr, m, root);
			if (kc_sysrq && kc_sysrq != kc_pr) XUngrabKey(dpy, kc_sysrq, m, root);
			if (kc_lk) XUngrabKey(dpy, kc_lk, m | ControlMask | Mod1Mask, root);
			if (kc_esc && !(m & Mod1Mask)) XUngrabKey(dpy, kc_esc, m | ControlMask, root);
			if (kc_e && !(m & Mod1Mask)) XUngrabKey(dpy, kc_e, m | Mod4Mask, root);
			if (kc_run && !(m & Mod1Mask)) XUngrabKey(dpy, kc_run, m | Mod4Mask, root);
			if (kc_proj && !(m & Mod1Mask)) XUngrabKey(dpy, kc_proj, m | Mod4Mask, root);
			if (kc_d && !(m & Mod1Mask)) {
				XUngrabKey(dpy, kc_d, m | Mod4Mask, root);
				XUngrabKey(dpy, kc_d, m | ControlMask | Mod1Mask, root);
			}
			if (!(m & Mod1Mask)) {
				for (KeyCode ka : kc_arr) if (ka) XUngrabKey(dpy, ka, m | Mod4Mask, root);
				for (KeyCode km : kc_aud) if (km) XUngrabKey(dpy, km, m, root);
			}
		}
	}
	XSync(dpy, False);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

static GdkFilterReturn x11_tray_filter(GdkXEvent* xev, GdkEvent*, gpointer d) {
	auto* pr = static_cast<PanelRuntime*>(d);
	XEvent* ev = static_cast<XEvent*>(xev);
	if (!pr || !pr->tray_box || !GTK_IS_CONTAINER(pr->tray_box)) return GDK_FILTER_CONTINUE;
	if (ev->type == ClientMessage) {
		GdkDisplay* gd = gdk_display_get_default();
		if (!gd || !GDK_IS_X11_DISPLAY(gd)) return GDK_FILTER_CONTINUE;
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Atom a_op = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
		if (ev->xclient.message_type == a_op && (ev->xclient.data.l[1] == 1 || ev->xclient.data.l[1] == 2)) return GDK_FILTER_REMOVE;
		if (ev->xclient.message_type == a_op && ev->xclient.data.l[1] == 0) {
			Window icon_win = static_cast<Window>(ev->xclient.data.l[2]);
			bool dup = false;
			GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->tray_box));
			for (GList* l = ch; l; l = l->next) {
				if (GTK_IS_SOCKET(l->data)) {
					GdkWindow* pw = gtk_socket_get_plug_window(GTK_SOCKET(l->data));
					if (pw && GDK_IS_X11_WINDOW(pw) && gdk_x11_window_get_xid(pw) == icon_win) dup = true;
				}
			}
			g_list_free(ch);
			if (dup) return GDK_FILTER_REMOVE;
			if (gd) gdk_x11_display_error_trap_push(gd);
			GtkWidget* sock = gtk_socket_new();
			int tsz = std::clamp(pr->cfg.size - 12, 16, 40);
			configure_tray_socket(sock, tsz);
			gtk_box_pack_start(GTK_BOX(pr->tray_box), sock, FALSE, FALSE, 2);
			gtk_widget_show_all(pr->tray_box);
			gtk_widget_realize(sock);
			if (GTK_IS_SOCKET(sock)) gtk_socket_add_id(GTK_SOCKET(sock), icon_win);
			if (gd) { gdk_display_sync(gd); gdk_x11_display_error_trap_pop_ignored(gd); }
			else XSync(dpy, False);
			if (pr->cfg.window_grouping == "full") g_idle_add(+[](gpointer d)->gboolean{ if(g_panel && g_panel == d) refresh_window_buttons(g_panel); return G_SOURCE_REMOVE; }, pr);
			return GDK_FILTER_REMOVE;
		}
	}
	return GDK_FILTER_CONTINUE;
}


void get_desktop_panel_visible_insets(int* top, int* bottom, int* left, int* right) {
	if (top) *top = 0;
	if (bottom) *bottom = 0;
	if (left) *left = 0;
	if (right) *right = 0;
	if (!g_panel || !g_panel->win) return;
	if (g_panel->cfg.autohide && g_panel->hidden_now) return;
	int sz = g_panel->cfg.size;
	if (g_panel->cfg.position == "top" && top) *top = sz;
	else if (g_panel->cfg.position == "left" && left) *left = sz;
	else if (g_panel->cfg.position == "right" && right) *right = sz;
	else if (bottom) *bottom = sz;
}

void get_desktop_panel_insets(int* top, int* bottom, int* left, int* right) {
	if (top) *top = 0;
	if (bottom) *bottom = 0;
	if (left) *left = 0;
	if (right) *right = 0;
	if (!g_panel || !g_panel->win || g_panel->cfg.autohide) return;
	get_desktop_panel_visible_insets(top, bottom, left, right);
}

static int g_panel_last_hide_state = -1;

static void animate_panel_autohide_opacity(PanelRuntime* pr, bool target_hidden) {
	if (!pr || !pr->win) return;
	GdkScreen* scr = gtk_widget_get_screen(pr->win);
	if (!scr || !gdk_screen_is_composited(scr)) {
		gtk_widget_set_opacity(pr->win, 1.0);
		return;
	}
	static guint fade_tid = 0;
	static double cur_op = 1.0;
	static double goal_op = 1.0;
	int st_i = target_hidden ? 1 : 0;
	if (g_panel_last_hide_state == -1) {
		g_panel_last_hide_state = st_i;
		cur_op = goal_op = target_hidden ? 0.02 : 1.0;
		gtk_widget_set_opacity(pr->win, cur_op);
		return;
	}
	if (g_panel_last_hide_state == st_i) return;
	g_panel_last_hide_state = st_i;
	goal_op = target_hidden ? 0.02 : 1.0;
	if (target_hidden && pr->tray_box && GTK_IS_WIDGET(pr->tray_box)) gtk_widget_hide(pr->tray_box);
	if (fade_tid != 0) return;
	fade_tid = g_timeout_add(16, +[](gpointer) -> gboolean {
		if (!g_panel || !g_panel->win || !GTK_IS_WIDGET(g_panel->win)) { fade_tid = 0; return G_SOURCE_REMOVE; }
		double diff = goal_op - cur_op;
		if (std::abs(diff) <= 0.06) {
			cur_op = goal_op;
			gtk_widget_set_opacity(g_panel->win, cur_op);
			if (goal_op < 0.1 && g_panel->cfg.autohide && g_panel->hidden_now) {
				apply_panel_geometry(g_panel);
			} else if (cur_op >= 0.99 && g_panel->tray_box && GTK_IS_CONTAINER(g_panel->tray_box)) {
				gtk_widget_show(g_panel->tray_box);
				GList* tch = gtk_container_get_children(GTK_CONTAINER(g_panel->tray_box));
				for (GList* l = tch; l; l = l->next) {
					g_object_set_data(G_OBJECT(l->data), "last_bg_sig", nullptr);
					g_signal_emit_by_name(l->data, "style-updated");
				}
				g_list_free(tch);
			}
			fade_tid = 0;
			return G_SOURCE_REMOVE;
		}
		cur_op += (diff > 0 ? 0.14 : -0.14);
		cur_op = std::clamp(cur_op, 0.02, 1.0);
		gtk_widget_set_opacity(g_panel->win, cur_op);
		return G_SOURCE_CONTINUE;
	}, nullptr);
}

static GdkRectangle get_panel_monitor_rect(const DesktopPanelConfig& cfg) {
	GdkDisplay* gd = gdk_display_get_default();
	if (gd && cfg.monitor_index >= 0 && cfg.monitor_index < gdk_display_get_n_monitors(gd)) {
		if (GdkMonitor* m = gdk_display_get_monitor(gd, cfg.monitor_index)) {
			GdkRectangle r{}; gdk_monitor_get_geometry(m, &r);
			if (r.width > 0 && r.height > 0) return r;
		}
	}
	return get_primary_monitor_rect(false);
}

static std::pair<int, int> compute_panel_target_pos(const DesktopPanelConfig& cfg, const GdkRectangle& wa, int w, int h, bool slide_edge) {
	int x = wa.x, y = wa.y;
	if (cfg.position == "bottom") y = slide_edge ? (wa.y + wa.height - 1) : (wa.y + wa.height - h);
	else if (cfg.position == "top") y = slide_edge ? (wa.y - (h - 1)) : wa.y;
	else if (cfg.position == "left") x = slide_edge ? (wa.x - (w - 1)) : wa.x;
	else if (cfg.position == "right") x = slide_edge ? (wa.x + wa.width - 1) : (wa.x + wa.width - w);
	return {x, y};
}

static void apply_panel_geometry(PanelRuntime* pr) {
	if (!pr || !pr->win) return;
	GdkDisplay* gd = gdk_display_get_default();
	GdkRectangle wa = get_panel_monitor_rect(pr->cfg);
	GtkStyleContext* wctx = gtk_widget_get_style_context(pr->win);
	if (wa.width <= 1024 || wa.height <= 768) gtk_style_context_add_class(wctx, "tpp-lowres");
	else gtk_style_context_remove_class(wctx, "tpp-lowres");

	GdkScreen* scr0 = gtk_widget_get_screen(pr->win);
	bool comp0 = (scr0 && gdk_screen_is_composited(scr0));
	bool want_hide = (pr->cfg.autohide && pr->hidden_now);
	animate_panel_autohide_opacity(pr, want_hide);
	bool is_collapsed = want_hide && (!comp0 || gtk_widget_get_opacity(pr->win) <= 0.05);
	bool slide_edge = is_collapsed;
	if (pr->box && !gtk_widget_get_visible(pr->box)) gtk_widget_show(pr->box);
	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right");
	int eff_sz = pr->cfg.size;
	int w = vert ? eff_sz : wa.width;
	int h = vert ? wa.height : eff_sz;
	auto [x, y] = compute_panel_target_pos(pr->cfg, wa, w, h, slide_edge);

	int prev_sig = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pr->win), "tpp_geom_sig"));
	int cur_sig = (w << 16) ^ h;
	if (cur_sig != prev_sig) {
		g_object_set_data(G_OBJECT(pr->win), "tpp_geom_sig", GINT_TO_POINTER(cur_sig));
		GdkGeometry hints{};
		hints.min_width = w; hints.max_width = w;
		hints.min_height = h; hints.max_height = h;
		gtk_window_set_geometry_hints(GTK_WINDOW(pr->win), nullptr, &hints,
			static_cast<GdkWindowHints>(GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE));
		gtk_window_resize(GTK_WINDOW(pr->win), w, h);
	}
	gtk_window_move(GTK_WINDOW(pr->win), x, y);

	GdkWindow* gw = gtk_widget_get_window(pr->win);
	if (gw && GDK_IS_X11_WINDOW(gw)) {
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Window xw = gdk_x11_window_get_xid(gw);
		XSizeHints sh{};
		sh.flags = USPosition | PPosition | USSize | PSize | PMinSize | PMaxSize;
		sh.x = x; sh.y = y;
		sh.width = sh.min_width = sh.max_width = w;
		sh.height = sh.min_height = sh.max_height = h;
		XSetWindowAttributes xwa{};
		xwa.backing_store = Always;
		XChangeWindowAttributes(dpy, xw, CWBackingStore, &xwa);
		int sf = std::max(1, gdk_window_get_scale_factor(gw));
		sh.x = x * sf; sh.y = y * sf;
		sh.width = sh.min_width = sh.max_width = w * sf;
		sh.height = sh.min_height = sh.max_height = h * sf;
		XSetWMNormalHints(dpy, xw, &sh);
		XMoveResizeWindow(dpy, xw, x * sf, y * sf, static_cast<unsigned int>(w * sf), static_cast<unsigned int>(h * sf));
		Atom a_strut = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
		long strut[12] = {0};
		if (!pr->cfg.autohide) {
			if (pr->cfg.position == "left") { strut[0] = w; strut[4] = y; strut[5] = y + h - 1; }
			else if (pr->cfg.position == "right") { strut[1] = w; strut[6] = y; strut[7] = y + h - 1; }
			else if (pr->cfg.position == "top") { strut[2] = h; strut[8] = x; strut[9] = x + w - 1; }
			else { strut[3] = h; strut[10] = x; strut[11] = x + w - 1; }
		}
		XChangeProperty(dpy, xw, a_strut, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(strut), 12);
		Atom a_strut4 = XInternAtom(dpy, "_NET_WM_STRUT", False);
		XChangeProperty(dpy, xw, a_strut4, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(strut), 4);
		unsigned long all_desks = 0xFFFFFFFFUL;
		Atom a_wmd = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
		XChangeProperty(dpy, xw, a_wmd, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&all_desks), 1);
		XEvent dmsg{}; dmsg.xclient.type = ClientMessage; dmsg.xclient.window = xw;
		dmsg.xclient.message_type = a_wmd; dmsg.xclient.format = 32;
		dmsg.xclient.data.l[0] = static_cast<long>(0xFFFFFFFFUL); dmsg.xclient.data.l[1] = 2;
		XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &dmsg);
		XEvent smsg{}; smsg.xclient.type = ClientMessage; smsg.xclient.window = xw;
		smsg.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False); smsg.xclient.format = 32;
		smsg.xclient.data.l[0] = 1; smsg.xclient.data.l[1] = XInternAtom(dpy, "_NET_WM_STATE_STICKY", False); smsg.xclient.data.l[3] = 2;
		XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &smsg);
		gtk_window_stick(GTK_WINDOW(pr->win));
		if (pr->tray_owner != None) {
			long orient = vert ? 1 : 0;
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&orient), 1);
			GdkVisual* gvis = gdk_window_get_visual(gw); VisualID vid = gvis ? XVisualIDFromVisual(gdk_x11_visual_get_xvisual(gvis)) : XVisualIDFromVisual(DefaultVisual(dpy, DefaultScreen(dpy)));
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_VISUAL", False), XA_VISUALID, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&vid), 1);
		}
	}
	update_tray_colors_for_panel(pr);
	if (pr->cfg.win11_style && pr->task_box) { if (GtkWidget* p = gtk_widget_get_parent(pr->task_box); GTK_IS_SCROLLED_WINDOW(p)) gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(p), std::max(220, wa.width / 2)); }
	refresh_window_buttons(pr, true);
	if (pr->app && pr->app->window) gtk_widget_queue_resize(pr->app->window);
}

static int get_x11_desktop_count() {
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return 4;
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Atom act; int fmt; unsigned long n, af; unsigned char* dt = nullptr; int cnt = 4;
	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False), 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) {
		if (n) cnt = std::clamp(static_cast<int>(*reinterpret_cast<long*>(dt)), 1, 8);
		XFree(dt);
	}
	return cnt;
}

static void set_x11_desktop_count(int cnt) {
	cnt = std::clamp(cnt, 1, 8);
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = root;
	ev.xclient.message_type = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
	ev.xclient.format = 32; ev.xclient.data.l[0] = cnt; ev.xclient.data.l[1] = 2;
	XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
	if (std::string xml = read_openbox_rc(); !xml.empty()) {
		size_t dp = xml.find("<desktops>");
		size_t n1 = (dp != std::string::npos) ? xml.find("<number>", dp) : std::string::npos;
		size_t n2 = (n1 != std::string::npos) ? xml.find("</number>", n1) : std::string::npos;
		if (n2 != std::string::npos) {
			xml.replace(n1 + 8, n2 - (n1 + 8), std::to_string(cnt));
			write_openbox_rc(xml, false);
		}
	}
}

void show_panel_preferences_dialog(AppState* app) {
	static GtkWidget* active_pref_dlg = nullptr;
	if (active_pref_dlg && GTK_IS_WINDOW(active_pref_dlg)) { gtk_window_present(GTK_WINDOW(active_pref_dlg)); return; }
	if (!g_panel) return;
	PanelRuntime* pr = g_panel;
	GtkWindow* par = (app && app->window && !app->desktop_mode) ? GTK_WINDOW(app->window) : nullptr;
	GtkWidget* dlg = gtk_dialog_new();
	active_pref_dlg = dlg;
	g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (active_pref_dlg == w) active_pref_dlg = nullptr; }), nullptr);
	gtk_window_set_title(GTK_WINDOW(dlg), "Panel Preferences");
	gtk_window_set_icon_name(GTK_WINDOW(dlg), "preferences-system-windows");
	gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dlg), FALSE);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	if (par) gtk_window_set_transient_for(GTK_WINDOW(dlg), par);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 560, 430);
	g_signal_connect(dlg, "map-event", G_CALLBACK(+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
		gtk_window_present(GTK_WINDOW(w));
		return FALSE;
	}), nullptr);
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);
	GtkWidget* cols_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
	gtk_box_pack_start(GTK_BOX(vbox), cols_hbox, TRUE, TRUE, 0);

	GtkWidget* grid = gtk_grid_new();
	gtk_widget_set_valign(grid, GTK_ALIGN_START);
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);

	GtkWidget* pos_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos_cb), "Bottom");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos_cb), "Top");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos_cb), "Left");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pos_cb), "Right");
	int p_idx = (pr->cfg.position == "top") ? 1 : (pr->cfg.position == "left") ? 2 : (pr->cfg.position == "right") ? 3 : 0;
	gtk_combo_box_set_active(GTK_COMBO_BOX(pos_cb), p_idx);

	GtkWidget* sz_spin = gtk_spin_button_new_with_range(24, 64, 2);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(sz_spin), pr->cfg.size);

	GtkWidget* mon_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mon_cb), "Primary Monitor");
	int n_mons = gdk_display_get_default() ? gdk_display_get_n_monitors(gdk_display_get_default()) : 1;
	for (int mi = 0; mi < n_mons; ++mi)
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mon_cb), ("Monitor " + std::to_string(mi + 1)).c_str());
	gtk_combo_box_set_active(GTK_COMBO_BOX(mon_cb), (pr->cfg.monitor_index >= 0 && pr->cfg.monitor_index < n_mons) ? (pr->cfg.monitor_index + 1) : 0);
	g_signal_connect(mon_cb, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.monitor_index = gtk_combo_box_get_active(cb) - 1;
		p->cfg.save();
		apply_panel_geometry(p);
	}), pr);
	GtkWidget* pos_mon_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(pos_mon_box), pos_cb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(pos_mon_box), mon_cb, FALSE, FALSE, 0);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Panel Position:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), pos_mon_box, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Row Size (px):"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), sz_spin, 1, 1, 1, 1);
	GtkWidget* ah_chk = gtk_check_button_new_with_label("Auto-hide panel when pointer leaves");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ah_chk), pr->cfg.autohide);
	g_signal_connect(ah_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.autohide = gtk_toggle_button_get_active(b);
		p->hidden_now = p->cfg.autohide;
		p->cfg.save();
		apply_panel_geometry(p);
	})), pr);
	GtkWidget* sty_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sty_cb), "Windows 7");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sty_cb), "Windows 11");
	gtk_combo_box_set_active(GTK_COMBO_BOX(sty_cb), pr->cfg.win11_style ? 1 : 0);
	g_signal_connect(sty_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		bool w11 = (gtk_combo_box_get_active(cb) == 1);
		p->cfg.win11_style = w11;
		p->cfg.hide_window_titles = w11;
		if (GtkWidget* chk = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(cb), "hid_ttl_chk")))
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), w11);
		p->cfg.save(); rebuild_panel_widgets(p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Panel Style:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), sty_cb, 1, 2, 1, 1);
	GtkWidget* grp_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(grp_cb), "Never (Separate Buttons)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(grp_cb), "When Panel is Full");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(grp_cb), "Always (Grouped)");
	int g_idx = (pr->cfg.window_grouping == "full") ? 1 : (pr->cfg.window_grouping == "always" ? 2 : 0);
	gtk_combo_box_set_active(GTK_COMBO_BOX(grp_cb), g_idx);
	g_signal_connect(grp_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		int i = gtk_combo_box_get_active(cb);
		p->cfg.window_grouping = (i == 1) ? "full" : (i == 2 ? "always" : "none");
		p->cfg.save(); refresh_window_buttons(p, true);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Window Grouping:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), grp_cb, 1, 3, 1, 1);
	GtkWidget* sbtn_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sbtn_cb), "Icon + Text");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sbtn_cb), "Icon Only");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sbtn_cb), "Text Only");
	int sb_idx = (pr->cfg.start_style == "icon") ? 1 : (pr->cfg.start_style == "text") ? 2 : 0;
	gtk_combo_box_set_active(GTK_COMBO_BOX(sbtn_cb), sb_idx);
	g_signal_connect(sbtn_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		int idx = gtk_combo_box_get_active(cb);
		p->cfg.start_style = (idx == 1) ? "icon" : (idx == 2) ? "text" : "icon_text";
		p->cfg.save(); rebuild_panel_widgets(p);
	})), pr);
	GtkWidget* sico_btn = gtk_button_new_with_label("Choose Icon / Picture...");
	g_signal_connect(sico_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		show_start_icon_chooser_dialog(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
	}), nullptr);
	GtkWidget* sbtn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(sbtn_row), sbtn_cb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(sbtn_row), sico_btn, FALSE, FALSE, 0);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Start Button:"), 0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), sbtn_row, 1, 4, 1, 1);
	GtkWidget* hid_sm_chk = gtk_check_button_new_with_label("Show hidden Start Menu items");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hid_sm_chk), pr->cfg.show_hidden_apps);
	g_signal_connect(hid_sm_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.show_hidden_apps = gtk_toggle_button_get_active(b);
		p->cfg.save();
	})), pr);
	GtkWidget* ws_spin = gtk_spin_button_new_with_range(1, 8, 1);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(ws_spin), get_x11_desktop_count());
	g_signal_connect(ws_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		set_x11_desktop_count(gtk_spin_button_get_value_as_int(sb));
		g_timeout_add(80, +[](gpointer x)->gboolean{ rebuild_panel_widgets(static_cast<PanelRuntime*>(x)); return G_SOURCE_REMOVE; }, p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Workspaces (1–8):"), 0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ws_spin, 1, 5, 1, 1);
	GtkWidget* whl_chk = gtk_check_button_new_with_label("Switch windows with mouse wheel");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(whl_chk), pr->cfg.wheel_switch_windows);
	g_signal_connect(whl_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.wheel_switch_windows = gtk_toggle_button_get_active(b);
		p->cfg.save();
	})), pr);
	GtkWidget* hid_ttl_chk = gtk_check_button_new_with_label(tr("Hide window title (icon only)"));
	gtk_widget_set_tooltip_text(hid_ttl_chk, "Show app icons only on the taskbar (supported in both Windows 7 and Windows 11 styles)");
	g_object_set_data(G_OBJECT(sty_cb), "hid_ttl_chk", hid_ttl_chk);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hid_ttl_chk), pr->cfg.hide_window_titles);
	g_signal_connect(hid_ttl_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.hide_window_titles = gtk_toggle_button_get_active(b);
		p->last_task_sig.clear();
		p->cfg.save(); refresh_window_buttons(p, true);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), ah_chk, 0, 6, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), whl_chk, 0, 7, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), hid_sm_chk, 0, 8, 2, 1);
	GtkWidget* led_chk2 = gtk_check_button_new_with_label("Use LED font for Clock & Battery");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(led_chk2), pr->cfg.led_font);
	g_signal_connect(led_chk2, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.led_font = gtk_toggle_button_get_active(b);
		p->cfg.save();
		rebuild_panel_widgets(p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), hid_ttl_chk, 0, 9, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), led_chk2, 0, 10, 2, 1);
	gtk_box_pack_start(GTK_BOX(cols_hbox), grid, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(cols_hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);

	GtkListStore* st = gtk_list_store_new(3, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING);
	for (const auto& it : pr->cfg.plugins) {
		GtkTreeIter iter; gtk_list_store_append(st, &iter);
		gtk_list_store_set(st, &iter, 0, it.enabled, 1, it.label.c_str(), 2, it.id.c_str(), -1);
	}
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
	if (GtkTreePath* p0 = gtk_tree_path_new_from_indices(0, -1)) {
		gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(tv)), p0);
		gtk_tree_path_free(p0);
	}
	g_object_unref(st);
	GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Show", tog, "active", 0, nullptr);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Plugin", gtk_cell_renderer_text_new(), "text", 1, nullptr);

	auto sync_cfg = [st]() {
		if (!g_panel) return;
		PanelRuntime* pr = g_panel;
		pr->cfg.plugins.clear();
		GtkTreeIter it;
		for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(st), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(st), &it)) {
			gboolean en = TRUE; gchar *lbl = nullptr, *id = nullptr;
			gtk_tree_model_get(GTK_TREE_MODEL(st), &it, 0, &en, 1, &lbl, 2, &id, -1);
			if (id && lbl) pr->cfg.plugins.push_back({id, lbl, en != FALSE});
			g_free(lbl); g_free(id);
		}
		pr->cfg.save();
		static guint reb_id = 0;
		if (reb_id == 0) reb_id = g_idle_add(+[](gpointer)->gboolean{ reb_id = 0; if (g_panel && g_panel->win) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
	};
	auto* scb = new decltype(sync_cfg)(sync_cfg);
	g_object_set_data_full(G_OBJECT(dlg), "scb", scb, [](gpointer d) { delete static_cast<decltype(sync_cfg)*>(d); });

	g_signal_connect(tog, "toggled", G_CALLBACK((+[](GtkCellRendererToggle*, gchar* path_s, gpointer d) {
		GtkListStore* model = GTK_LIST_STORE(d);
		GtkTreeIter it;
		if (gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(model), &it, path_s)) {
			gboolean cur = FALSE; gtk_tree_model_get(GTK_TREE_MODEL(model), &it, 0, &cur, -1);
			gtk_list_store_set(model, &it, 0, !cur, -1);
		}
	})), st);
	g_signal_connect_swapped(st, "row-changed", G_CALLBACK((+[](gpointer d) { (*static_cast<decltype(sync_cfg)*>(d))(); })), scb);
	g_signal_connect(pos_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		int i = gtk_combo_box_get_active(cb);
		p->cfg.position = (i == 1) ? "top" : (i == 2) ? "left" : (i == 3) ? "right" : "bottom";
		p->cfg.save();
		rebuild_panel_widgets(p);
	})), pr);
	g_signal_connect(sz_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.size = gtk_spin_button_get_value_as_int(sb);
		p->cfg.save();
		rebuild_panel_widgets(p);
	})), pr);

	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(sc), FALSE);
	gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sc), GTK_SHADOW_IN);
	gtk_widget_set_margin_bottom(tv, 18);
	gtk_widget_set_vexpand(sc, TRUE);
	gtk_widget_set_hexpand(sc, TRUE);
	gtk_widget_set_vexpand(vbox, TRUE);
	gtk_widget_set_hexpand(vbox, TRUE);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget* ord_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* up_b = gtk_button_new_with_label("Move Up");
	GtkWidget* dn_b = gtk_button_new_with_label("Move Down");
	struct MoveCtx { GtkTreeView* tv; GtkListStore* st; decltype(sync_cfg)* cb; };
	auto* mctx = new MoveCtx{GTK_TREE_VIEW(tv), st, scb};
	g_object_set_data_full(G_OBJECT(dlg), "mctx", mctx, [](gpointer d) { delete static_cast<MoveCtx*>(d); });
	g_signal_connect(up_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = static_cast<MoveCtx*>(d);
		GtkTreeModel* m = nullptr; GtkTreeIter cur, oth;
		if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(c->tv), &m, &cur)) return;
		GtkTreePath* tp = gtk_tree_model_get_path(m, &cur); int dst = gtk_tree_path_get_indices(tp)[0] - 1; gtk_tree_path_free(tp);
		if (dst >= 0 && gtk_tree_model_iter_nth_child(m, &oth, nullptr, dst)) { gtk_list_store_swap(c->st, &cur, &oth); (*c->cb)(); }
	})), mctx);
	g_signal_connect(dn_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = static_cast<MoveCtx*>(d);
		GtkTreeModel* m = nullptr; GtkTreeIter cur, oth;
		if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(c->tv), &m, &cur)) return;
		GtkTreePath* tp = gtk_tree_model_get_path(m, &cur); int dst = gtk_tree_path_get_indices(tp)[0] + 1; gtk_tree_path_free(tp);
		if (dst < gtk_tree_model_iter_n_children(m, nullptr) && gtk_tree_model_iter_nth_child(m, &oth, nullptr, dst)) { gtk_list_store_swap(c->st, &cur, &oth); (*c->cb)(); }
	})), mctx);
	GtkWidget* close_b = gtk_button_new_with_mnemonic("_Close");
	g_signal_connect_swapped(close_b, "clicked", G_CALLBACK((+[](GtkDialog* d) {
		gtk_dialog_response(d, GTK_RESPONSE_CLOSE);
	})), dlg);
	gtk_box_pack_start(GTK_BOX(ord_row), up_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ord_row), dn_b, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(ord_row), close_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(cols_hbox), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), ord_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vbox, TRUE, TRUE, 0);
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
		gtk_widget_destroy(GTK_WIDGET(d));
	}), nullptr);
	gtk_widget_show_all(dlg);
}

static std::string show_system_icon_grid_picker(GtkWindow* parent) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Choose System Icon", parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 540, 420);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);

	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
	GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* sent = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(sent), "Search icons (e.g. terminal, browser, editor, game)...");
	GtkWidget* sym_chk = gtk_check_button_new_with_label("Include symbolic");
	gtk_box_pack_start(GTK_BOX(srow), sent, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(srow), sym_chk, FALSE, FALSE, 0);

	GtkListStore* st = gtk_list_store_new(2, GDK_TYPE_PIXBUF, G_TYPE_STRING);
	GtkWidget* iv = gtk_icon_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(iv), 0);
	gtk_icon_view_set_text_column(GTK_ICON_VIEW(iv), 1);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(iv), 96);
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(iv), GTK_SELECTION_SINGLE);
	g_signal_connect_swapped(iv, "item-activated", G_CALLBACK(+[](GtkDialog* d){ gtk_dialog_response(d, GTK_RESPONSE_ACCEPT); }), dlg);

	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sc), iv);
	gtk_box_pack_start(GTK_BOX(vb), srow, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb, TRUE, TRUE, 0);

	static std::vector<std::string> all_names;
	static std::string cached_theme;
	gchar* cur_thm = nullptr;
	if (GtkSettings* gs = gtk_settings_get_default()) g_object_get(gs, "gtk-icon-theme-name", &cur_thm, nullptr);
	std::string thm_s = cur_thm ? cur_thm : "";
	g_free(cur_thm);
	if (all_names.empty() || cached_theme != thm_s) {
		cached_theme = thm_s;
		all_names.clear();
		GList* lst = gtk_icon_theme_list_icons(gtk_icon_theme_get_default(), nullptr);
		for (GList* l = lst; l; l = l->next) { all_names.emplace_back(static_cast<char*>(l->data)); g_free(l->data); }
		g_list_free(lst);
		std::sort(all_names.begin(), all_names.end());
		all_names.erase(std::unique(all_names.begin(), all_names.end()), all_names.end());
	}

	struct GridCtx { GtkListStore* st; GtkEntry* ent; GtkToggleButton* sym; };
	auto* gctx = new GridCtx{st, GTK_ENTRY(sent), GTK_TOGGLE_BUTTON(sym_chk)};
	auto fill_fn = +[](gpointer d) {
		auto* c = static_cast<GridCtx*>(d);
		std::string q = to_lower(gtk_entry_get_text(c->ent));
		bool inc_sym = gtk_toggle_button_get_active(c->sym);
		gtk_list_store_clear(c->st);
		GtkIconTheme* th = gtk_icon_theme_get_default();
		int shown = 0;
		for (const auto& nm : all_names) {
			if (!inc_sym && nm.size() > 9 && nm.compare(nm.size() - 9, 9, "-symbolic") == 0) continue;
			if (!q.empty() && to_lower(nm).find(q) == std::string::npos) continue;
			if (GdkPixbuf* pb = gtk_icon_theme_load_icon(th, nm.c_str(), 40, GTK_ICON_LOOKUP_FORCE_SIZE, nullptr)) {
				GtkTreeIter it; gtk_list_store_insert_with_values(c->st, &it, -1, 0, pb, 1, nm.c_str(), -1);
				g_object_unref(pb);
				if (++shown >= 240) break;
			}
		}
	};
	fill_fn(gctx);
	g_signal_connect_swapped(sent, "search-changed", G_CALLBACK(fill_fn), gctx);
	g_signal_connect_swapped(sym_chk, "toggled", G_CALLBACK(fill_fn), gctx);

	gtk_widget_show_all(dlg);
	gtk_widget_grab_focus(sent);
	std::string picked;
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		GList* sel = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(iv));
		if (sel) {
			GtkTreeIter it;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(st), &it, static_cast<GtkTreePath*>(sel->data))) {
				gchar* nm = nullptr; gtk_tree_model_get(GTK_TREE_MODEL(st), &it, 1, &nm, -1);
				if (nm) { picked = nm; g_free(nm); }
			}
			g_list_free_full(sel, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
		}
	}
	gtk_widget_destroy(dlg);
	delete gctx;
	all_names.clear();
	all_names.shrink_to_fit();
	cached_theme.clear();
	malloc_trim(0);
	return picked;
}

static void show_start_icon_chooser_dialog(GtkWindow* parent) {
	if (!g_panel) return;
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Start Menu Icon & User Picture", parent, GTK_DIALOG_MODAL,
		"_Reset Default", 2, "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);

	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 14);
	GtkWidget* prev_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget* prev_holder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_size_request(prev_holder, 48, 48);
	GtkWidget* ent = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(ent), g_panel->cfg.start_icon.c_str());
	gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "Theme icon name or image path (e.g. ~/.face)");
	gtk_widget_set_size_request(ent, 280, -1);
	GtkWidget* rnd_chk = gtk_check_button_new_with_label("Circular avatar crop");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rnd_chk), g_panel->cfg.start_icon_round);

	struct SicoPrev { GtkWidget *holder, *ent, *rnd; };
	auto* sp = new SicoPrev{prev_holder, ent, rnd_chk};
	g_object_set_data_full(G_OBJECT(dlg), "sp", sp, [](gpointer d){ delete static_cast<SicoPrev*>(d); });
	auto refresh_prev = +[](gpointer d) {
		auto* x = static_cast<SicoPrev*>(d);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(x->holder));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		DesktopPanelConfig tmp;
		tmp.start_icon = gtk_entry_get_text(GTK_ENTRY(x->ent));
		tmp.start_icon_round = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(x->rnd));
		gtk_box_pack_start(GTK_BOX(x->holder), build_start_icon_widget(tmp, 44), TRUE, TRUE, 0);
		gtk_widget_show_all(x->holder);
	};
	refresh_prev(sp);
	g_signal_connect_swapped(ent, "changed", G_CALLBACK(refresh_prev), sp);
	g_signal_connect_swapped(rnd_chk, "toggled", G_CALLBACK(refresh_prev), sp);
	gtk_box_pack_start(GTK_BOX(prev_box), prev_holder, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(prev_box), ent, TRUE, TRUE, 0);

	GtkWidget* brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* gal_b = gtk_button_new_with_label("Theme Icon Gallery...");
	g_signal_connect(gal_b, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer d) {
		auto* x = static_cast<SicoPrev*>(d);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		std::string picked = show_system_icon_grid_picker(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
		if (!picked.empty()) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(x->rnd), FALSE); gtk_entry_set_text(GTK_ENTRY(x->ent), picked.c_str()); }
	}), sp);

	GtkWidget* pic_b = gtk_button_new_with_label("Browse Picture...");
	g_signal_connect(pic_b, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer d) {
		auto* x = static_cast<SicoPrev*>(d);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		GtkWidget* fc = gtk_file_chooser_dialog_new("Choose Start Menu Picture", GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
			GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
		if (const char* hm = std::getenv("HOME")) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), hm);
		GtkFileFilter* flt = gtk_file_filter_new();
		gtk_file_filter_set_name(flt, "Images (PNG, JPG, SVG, WEBP)");
		gtk_file_filter_add_pixbuf_formats(flt);
		gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) {
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(x->rnd), TRUE);
				gtk_entry_set_text(GTK_ENTRY(x->ent), fn);
				g_free(fn);
			}
		}
		gtk_widget_destroy(fc);
	}), sp);

	GtkWidget* face_b = gtk_button_new_with_label("Use User Face (~/.face)");
	{
		const char* hm = std::getenv("HOME");
		std::string fp = hm ? (std::string(hm) + "/.face") : "";
		bool has_face = (!fp.empty() && g_file_test(fp.c_str(), G_FILE_TEST_EXISTS));
		gtk_widget_set_sensitive(face_b, has_face);
		if (!has_face) gtk_widget_set_tooltip_text(face_b, "No ~/.face image found in your home directory");
	}
	g_signal_connect(face_b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
		auto* x = static_cast<SicoPrev*>(d);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(x->rnd), TRUE);
		gtk_entry_set_text(GTK_ENTRY(x->ent), "~/.face");
	}), sp);

	gtk_box_pack_start(GTK_BOX(brow), gal_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(brow), pic_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(brow), face_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), prev_box, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), brow, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), rnd_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);

	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	if (resp == 2 || resp == GTK_RESPONSE_ACCEPT) {
		g_panel->cfg.start_icon = (resp == 2) ? "" : gtk_entry_get_text(GTK_ENTRY(ent));
		g_panel->cfg.start_icon_round = (resp == 2) ? false : gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(rnd_chk));
		if (g_panel->cfg.start_style == "text") g_panel->cfg.start_style = "icon_text";
		g_panel->cfg.save();
		rebuild_panel_widgets(g_panel);
	}
	gtk_widget_destroy(dlg);
}

static void show_edit_quick_app_dialog(const std::string& old_spec, const std::string& desktop_id, bool create_new) {
	if (!g_panel) return;
	std::string cur_name, cur_icon = "application-x-executable", cur_cmd;
	bool cur_term = false;
	if (!create_new) {
		size_t t1 = old_spec.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : old_spec.find(';', t1 + 1);
		if (t2 == std::string::npos) return;
		cur_name = old_spec.substr(0, t1);
		cur_icon = old_spec.substr(t1 + 1, t2 - t1 - 1);
		cur_cmd = old_spec.substr(t2 + 1);
		if (!desktop_id.empty()) {
			const char* hm = std::getenv("HOME");
			std::vector<fs::path> sdirs = {fs::path(hm ? hm : "/tmp") / ".local/share/applications", "/usr/share/applications", "/usr/local/share/applications"};
			GKeyFile* tkf = g_key_file_new();
			std::error_code tec;
			for (const auto& d : sdirs) {
				if (fs::is_regular_file(d / desktop_id, tec) && g_key_file_load_from_file(tkf, (d / desktop_id).c_str(), G_KEY_FILE_NONE, nullptr)) {
					cur_term = g_key_file_get_boolean(tkf, "Desktop Entry", "Terminal", nullptr);
					break;
				}
			}
			g_key_file_free(tkf);
		}
	}

	GtkWindow* par = g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr;
	GtkWidget* dlg = gtk_dialog_new_with_buttons(create_new ? "Add Custom App" : "Edit Shortcut", par, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, create_new ? "_Create" : "_Save", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);

	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 14);

	GtkWidget* e_name = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_name), cur_name.c_str());
	gtk_widget_set_size_request(e_name, 260, -1);

	GtkWidget* e_icon = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_icon), cur_icon.c_str());
	GtkWidget* prev_img = gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_DND);
	auto sync_prev = +[](GtkEntry* ent, gpointer d) {
		std::string ic = gtk_entry_get_text(ent);
		GtkImage* im = GTK_IMAGE(d);
		if (!ic.empty() && ic[0] == '/' && g_file_test(ic.c_str(), G_FILE_TEST_EXISTS)) {
			if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(ic.c_str(), 32, 32, TRUE, nullptr)) {
				gtk_image_set_from_pixbuf(im, pb); g_object_unref(pb); return;
			}
		}
		GtkIconTheme* th = gtk_icon_theme_get_default();
		gtk_image_set_from_icon_name(im, (!ic.empty() && gtk_icon_theme_has_icon(th, ic.c_str())) ? ic.c_str() : "application-x-executable", GTK_ICON_SIZE_DND);
	};
	sync_prev(GTK_ENTRY(e_icon), prev_img);
	g_signal_connect(e_icon, "changed", G_CALLBACK(sync_prev), prev_img);

	GtkWidget* gal_btn = gtk_button_new_with_label("Icon Gallery...");
	g_signal_connect(gal_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		std::string picked = show_system_icon_grid_picker(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr);
		if (!picked.empty()) gtk_entry_set_text(GTK_ENTRY(d), picked.c_str());
	})), e_icon);

	GtkWidget* br_btn = gtk_button_new_with_label("Browse File...");
	g_signal_connect(br_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(b));
		GtkWidget* fc = gtk_file_chooser_dialog_new("Select Icon File", GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
			GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), "/usr/share/icons");
		GtkFileFilter* flt = gtk_file_filter_new();
		gtk_file_filter_set_name(flt, "Images & Icons (PNG, SVG, XPM, ICO)");
		gtk_file_filter_add_pixbuf_formats(flt);
		gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);
		GtkWidget* fc_prev = gtk_image_new();
		gtk_widget_set_size_request(fc_prev, 112, 112);
		gtk_file_chooser_set_preview_widget(GTK_FILE_CHOOSER(fc), fc_prev);
		g_signal_connect(fc, "update-preview", G_CALLBACK((+[](GtkFileChooser* c, gpointer pd) {
			GtkWidget* im = GTK_WIDGET(pd);
			gchar* fn = gtk_file_chooser_get_preview_filename(c);
			bool ok = false;
			if (fn) {
				if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(fn, 96, 96, TRUE, nullptr)) {
					gtk_image_set_from_pixbuf(GTK_IMAGE(im), pb);
					g_object_unref(pb);
					ok = true;
				}
				g_free(fn);
			}
			gtk_file_chooser_set_preview_widget_active(c, ok);
		})), fc_prev);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) { gtk_entry_set_text(GTK_ENTRY(d), fn); g_free(fn); }
		}
		gtk_widget_destroy(fc);
	})), e_icon);

	GtkWidget* e_cmd = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_cmd), cur_cmd.c_str());

	GtkWidget* ibox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(ibox), prev_img, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ibox), e_icon, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(ibox), gal_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ibox), br_btn, FALSE, FALSE, 0);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Name:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_name, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Icon:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ibox, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Command:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_cmd, 1, 2, 1, 1);
	GtkWidget* cat_cb = gtk_combo_box_text_new();
	for (const char* cn : {"Accessories", "Development", "Graphics", "Internet", "Multimedia", "Office", tr("Settings"), "System"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cat_cb), cn);
	gtk_combo_box_set_active(GTK_COMBO_BOX(cat_cb), 0);
	GtkWidget* term_chk = gtk_check_button_new_with_label("Run in Terminal");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(term_chk), cur_term);
	GtkWidget* fav_chk = gtk_check_button_new_with_label("Add to Favorites");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fav_chk), TRUE);
	if (create_new) {
		gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Category:"), 0, 3, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), cat_cb, 1, 3, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), term_chk, 1, 4, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), fav_chk, 1, 5, 1, 1);
	} else if (!desktop_id.empty()) {
		gtk_grid_attach(GTK_GRID(grid), term_chk, 1, 3, 1, 1);
	}

	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT && g_panel) {
		std::string nn = gtk_entry_get_text(GTK_ENTRY(e_name));
		std::string ni = gtk_entry_get_text(GTK_ENTRY(e_icon));
		std::string nc = gtk_entry_get_text(GTK_ENTRY(e_cmd));
		for (char& ch : nn) if (ch == ';' || ch == '|') ch = ' ';
		for (char& ch : ni) if (ch == ';' || ch == '|') ch = ' ';
		for (char& ch : nc) if (ch == '|') ch = ' ';
		if (!nn.empty() && !nc.empty()) {
			bool run_term = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(term_chk));
			bool already_wrapped = (nc.find(" -e /bin/sh -c ") != std::string::npos || nc.find(" -x /bin/sh -c ") != std::string::npos || nc.find(" -- /bin/sh -c ") != std::string::npos);
			std::string eff_cmd = (run_term && !already_wrapped) ? build_terminal_exec_cmd(nc, false) : nc;
			std::string new_spec = nn + ";" + ni + ";" + eff_cmd;
			bool panel_dirty = false;
			auto& qa = g_panel->cfg.quick_apps;
			if (auto it = std::find(qa.begin(), qa.end(), old_spec); it != qa.end()) { *it = new_spec; panel_dirty = true; }
			auto& fv = g_panel->cfg.favorite_apps;
			if (auto fit = std::find(fv.begin(), fv.end(), old_spec); fit != fv.end()) { *fit = new_spec; panel_dirty = true; }
			std::string target_id = create_new ? ("thunarcpp-custom-" + std::to_string(g_get_monotonic_time()) + ".desktop") : desktop_id;
			if (create_new && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fav_chk))) {
				if (!g_panel->cfg.favorites_init) { g_panel->cfg.favorite_apps = g_panel->cfg.quick_apps; g_panel->cfg.favorites_init = true; }
				g_panel->cfg.favorite_apps.push_back(new_spec);
				panel_dirty = true;
			}
			if (!target_id.empty()) {
				const char* hm = std::getenv("HOME");
				fs::path user_dir = fs::path(hm ? hm : "/tmp") / ".local/share/applications";
				fs::path dst_file = user_dir / target_id;
				std::vector<fs::path> search_dirs = {user_dir, "/usr/share/applications", "/usr/local/share/applications"};
				GKeyFile* kf = g_key_file_new();
				std::error_code ec;
				for (const auto& d : search_dirs) {
					if (fs::is_regular_file(d / desktop_id, ec) && g_key_file_load_from_file(kf, (d / desktop_id).c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr)) break;
				}
				g_key_file_set_string(kf, "Desktop Entry", "Type", "Application");
				g_key_file_set_string(kf, "Desktop Entry", "Name", nn.c_str());
				g_key_file_set_string(kf, "Desktop Entry", "Icon", ni.c_str());
				g_key_file_set_string(kf, "Desktop Entry", "Exec", nc.c_str());
				g_key_file_set_boolean(kf, "Desktop Entry", "Terminal", run_term ? TRUE : FALSE);
				if (create_new) {
					gchar* cat_s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(cat_cb));
					const char* xdg_c = (cat_s && std::strcmp(cat_s, "Internet") == 0) ? "Network;"
					                  : (cat_s && std::strcmp(cat_s, "Multimedia") == 0) ? "AudioVideo;"
					                  : (cat_s && std::strcmp(cat_s, "Accessories") == 0) ? "Utility;"
					                  : (cat_s ? cat_s : "Utility");
					g_key_file_set_string(kf, "Desktop Entry", "Categories", xdg_c);
					g_free(cat_s);
				}
				gsize out_len = 0;
				if (gchar* kdata = g_key_file_to_data(kf, &out_len, nullptr)) {
					atomic_write_file(dst_file, std::string(kdata, out_len));
					g_free(kdata);
				}
				g_key_file_free(kf);
				(void)load_installed_apps(true);
			}
			if (panel_dirty) g_panel->cfg.save();
			g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
		}
	}
	gtk_widget_destroy(dlg);
}

static void draw_7seg_digit(cairo_t* cr, double x, double y, double dw, double dh, int val, const GdkRGBA& fg, bool blank = false) {
	if (blank || val < 0 || val >= 12) return;
	static constexpr uint8_t kSegs[12] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x77, 0x73};
	uint8_t m = kSegs[val];
	double t = std::max(1.6, dh * 0.115), h2 = dh * 0.5;
	double r[7][4] = {
		{x + t, y, dw - 2 * t, t},
		{x + dw - t, y + t, t, h2 - 1.5 * t},
		{x + dw - t, y + h2 + 0.5 * t, t, h2 - 1.5 * t},
		{x + t, y + dh - t, dw - 2 * t, t},
		{x, y + h2 + 0.5 * t, t, h2 - 1.5 * t},
		{x, y + t, t, h2 - 1.5 * t},
		{x + t, y + h2 - 0.5 * t, dw - 2 * t, t}
	};
	for (int k = 0; k < 7; ++k) {
		cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, (m & (1 << k)) ? 0.95 : 0.12);
		cairo_rectangle(cr, r[k][0], r[k][1], r[k][2], r[k][3]);
		cairo_fill(cr);
	}
}

static double draw_7seg_slim_one(cairo_t* cr, double x, double y, double dh, const GdkRGBA& fg) {
	double t1 = std::max(1.8, dh * 0.125);
	cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
	cairo_rectangle(cr, x, y + t1, t1, dh * 0.5 - 1.5 * t1);
	cairo_rectangle(cr, x, y + dh * 0.5 + 0.5 * t1, t1, dh * 0.5 - 1.5 * t1);
	cairo_fill(cr);
	return t1;
}

static void update_clock_tooltip(PanelRuntime* pr, const struct tm& tb) {
	if (!pr || !pr->clock_btn) return;
	char tip_buf[128];
	std::strftime(tip_buf, sizeof(tip_buf), pr->cfg.clock_24h ? "%A, %d %B %Y  •  %H:%M" : "%A, %d %B %Y  •  %I:%M %p", &tb);
	std::string full_ctip(tip_buf);
	if (startmenu_service::cfg().enabled) {
		if (startmenu_service::countdown_run() && startmenu_service::countdown_sec() > 0) {
			int cs = startmenu_service::countdown_sec();
			char cb[48]; std::snprintf(cb, sizeof(cb), "  •  ⏳ %02d:%02d", cs / 60, cs % 60);
			full_ctip += cb;
		}
		for (const auto& a : startmenu_service::alarms()) if (a.enabled) {
			full_ctip += "  •  ⏰ " + startmenu_service::format_alarm_time(a.hh, a.mm); break;
		}
	}
	gtk_widget_set_tooltip_text(pr->clock_btn, full_ctip.c_str());
}

static void draw_7seg_percent(cairo_t* cr, double x, double y, double dh, const GdkRGBA& fg) {
	double pw = std::max(6.0, dh * 0.48), rad = std::max(1.3, dh * 0.08);
	cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
	cairo_arc(cr, x + rad, y + rad + 1.0, rad, 0, 6.283);
	cairo_arc(cr, x + pw - rad, y + dh - rad - 1.0, rad, 0, 6.283);
	cairo_fill(cr);
	cairo_set_line_width(cr, std::max(1.5, dh * 0.10));
	cairo_move_to(cr, x + pw - 1.0, y + 1.0);
	cairo_line_to(cr, x + 1.0, y + dh - 1.0);
	cairo_stroke(cr);
}

static void claim_system_tray(PanelRuntime* pr);
static std::string show_system_icon_grid_picker(GtkWindow* parent);
static void show_start_icon_chooser_dialog(GtkWindow* parent);

static GtkWidget* build_start_icon_widget(const DesktopPanelConfig& cfg, int sz) {
	std::string ic = cfg.start_icon;
	if (ic == "~/.face") {
		const char* hm = std::getenv("HOME");
		ic = hm ? (std::string(hm) + "/.face") : "";
	}
	if (!ic.empty() && ic[0] == '/' && g_file_test(ic.c_str(), G_FILE_TEST_EXISTS)) {
		GdkPixbuf* raw = gdk_pixbuf_new_from_file_at_scale(ic.c_str(), sz, sz, !cfg.start_icon_round, nullptr);
		if (raw) {
			GdkPixbuf* final_pb = cfg.start_icon_round ? make_circular_pixbuf(raw, sz) : raw;
			if (final_pb != raw) g_object_unref(raw);
			if (final_pb) { GtkWidget* im = gtk_image_new_from_pixbuf(final_pb); g_object_unref(final_pb); return im; }
		}
	}
	GtkIconTheme* th = gtk_icon_theme_get_default();
	const char* name = (!ic.empty() && ic[0] != '/' && th && gtk_icon_theme_has_icon(th, ic.c_str())) ? ic.c_str() : "view-app-grid-symbolic";
	if (cfg.start_icon_round && th) {
		if (GdkPixbuf* raw = gtk_icon_theme_load_icon(th, name, sz, GTK_ICON_LOOKUP_FORCE_SIZE, nullptr)) {
			GdkPixbuf* circ = make_circular_pixbuf(raw, sz);
			g_object_unref(raw);
			if (circ) { GtkWidget* im = gtk_image_new_from_pixbuf(circ); g_object_unref(circ); return im; }
		}
	}
	GtkWidget* im = gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_LARGE_TOOLBAR);
	gtk_image_set_pixel_size(GTK_IMAGE(im), sz);
	return im;
}
static void rebuild_panel_widgets(PanelRuntime* pr) {
	if (!pr || !pr->win) return;
	close_active_panel_popup();
	if (pr->start_pop) {
		GtkWidget* old_sp = pr->start_pop;
		pr->start_pop = nullptr;
		if (GTK_IS_WIDGET(old_sp)) gtk_widget_destroy(old_sp);
	}
	GtkWidget* preserved_tray = nullptr;
	if (pr->tray_box && GTK_IS_WIDGET(pr->tray_box)) {
		preserved_tray = GTK_WIDGET(g_object_ref(pr->tray_box));
		if (GtkWidget* par = gtk_widget_get_parent(preserved_tray)) {
			gtk_container_remove(GTK_CONTAINER(par), preserved_tray);
		}
	}
	if (pr->box) { gtk_widget_destroy(pr->box); pr->box = nullptr; }
	pr->ws_box = nullptr;
	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right");
	pr->box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_container_set_border_width(GTK_CONTAINER(pr->box), 0);
	gtk_container_add(GTK_CONTAINER(pr->win), pr->box);
	GtkStyleContext* wsc = gtk_widget_get_style_context(pr->win);
	if (pr->cfg.win11_style) {
		gtk_style_context_add_class(wsc, "w11-panel");
		if (!vert) gtk_box_pack_start(GTK_BOX(pr->box), gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), TRUE, TRUE, 0);
	} else gtk_style_context_remove_class(wsc, "w11-panel");
	if (pr->sysmon_graph_win && GTK_IS_WIDGET(pr->sysmon_graph_win)) { gtk_widget_destroy(pr->sysmon_graph_win); pr->sysmon_graph_win = nullptr; pr->sysmon_graph_da = nullptr; }
	pr->last_clock_min = -1; pr->start_btn = nullptr; pr->start_pop = nullptr; pr->quick_box = nullptr; pr->task_box = nullptr; pr->tray_box = nullptr; pr->clock_btn = nullptr; pr->clock_lbl = nullptr; pr->vol_btn = nullptr; pr->bat_btn = nullptr; pr->net_btn = nullptr; pr->ws_box = nullptr; pr->sysmon_btn = nullptr; pr->sysmon_lbl = nullptr; pr->last_task_sig.clear();

	for (const auto& item : pr->cfg.plugins) {
		if (!item.enabled) continue;
		if (item.id == "whisker") {
			GtkWidget* mb = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(mb), GTK_RELIEF_NONE);
			GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			bool show_ico = (pr->cfg.start_style != "text") || vert;
			bool show_txt = (pr->cfg.start_style != "icon") && !vert;
			if (show_ico) { GtkWidget* simg = build_start_icon_widget(pr->cfg, std::clamp(pr->cfg.size - 10, 18, 36)); gtk_box_pack_start(GTK_BOX(hb), simg, FALSE, FALSE, 0); }
			if (show_txt) { GtkWidget* slbl = gtk_label_new(nullptr); gtk_label_set_markup(GTK_LABEL(slbl), "<b>Start</b>"); gtk_box_pack_start(GTK_BOX(hb), slbl, FALSE, FALSE, 0); }
			gtk_container_add(GTK_CONTAINER(mb), hb);
			pr->start_btn = mb;
			gtk_widget_set_tooltip_text(mb, "Start Menu (Right-click to change icon/picture)");
			gtk_widget_add_events(mb, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(mb, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3 && g_panel) {
					close_active_panel_popup();
					GtkWidget* m = create_self_unreffing_menu();
					GtkWidget* iit = make_panel_mnem_item(m, "Choose Start Icon / Picture...");
					g_signal_connect(iit, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) {
						show_start_icon_chooser_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
					}), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), iit);
					gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev);
					return TRUE;
				}
				return FALSE;
			})), nullptr);
			g_signal_connect(mb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				static guint64 last_st_us = 0;
				guint64 now_us = g_get_monotonic_time();
				if (now_us - last_st_us < 260000ULL) return;
				last_st_us = now_us;
				auto* rt = static_cast<PanelRuntime*>(d);
				if (!rt->start_pop || !GTK_IS_WINDOW(rt->start_pop)) {
					rt->start_pop = build_whisker_popover(GTK_WIDGET(b), rt->app);
					g_signal_connect(rt->start_pop, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
						auto* r = static_cast<PanelRuntime*>(d);
						if (r && r->start_pop == w) r->start_pop = nullptr;
					}), rt);
				}
				toggle_panel_popup_window(GTK_WIDGET(b), rt->start_pop);
			})), pr);
			gtk_box_pack_start(GTK_BOX(pr->box), mb, FALSE, FALSE, 0);
		} else if (item.id == "places") {
			GtkWidget* pb = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(pb), GTK_RELIEF_NONE);
			GtkWidget* ph = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			GtkWidget* pico = gtk_image_new_from_icon_name("folder-symbolic", GTK_ICON_SIZE_MENU);
			gtk_image_set_pixel_size(GTK_IMAGE(pico), std::clamp(pr->cfg.size - 14, 16, 40));
			gtk_box_pack_start(GTK_BOX(ph), pico, FALSE, FALSE, 0);
			if (!vert) gtk_box_pack_start(GTK_BOX(ph), gtk_label_new(tr("Places")), FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(pb), ph);
			GtkWidget* pvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2); gtk_container_set_border_width(GTK_CONTAINER(pvb), 6);
			GtkWidget* ppop = make_panel_popup_window(pvb);
			std::error_code pec;
			for (const auto& it : get_standard_places(network_service::enabled_ref())) {
				if (it.path != "trash:///" && it.path != "computer:///" && it.path != "network:///" && !fs::exists(it.path, pec)) { pec.clear(); continue; }
				GtkWidget* b = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				GtkWidget* bh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				gtk_box_pack_start(GTK_BOX(bh), gtk_image_new_from_icon_name(it.icon, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				GtkWidget* l = gtk_label_new(it.name.c_str()); gtk_widget_set_halign(l, GTK_ALIGN_START);
				gtk_box_pack_start(GTK_BOX(bh), l, TRUE, TRUE, 0); gtk_container_add(GTK_CONTAINER(b), bh);
				auto* pd = new std::pair<GtkWidget*,std::string>(ppop, it.path);
				g_signal_connect_data(b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d){ auto* x=static_cast<std::pair<GtkWidget*,std::string>*>(d); std::string t = x->second; pulse_panel_launch_cursor(750); close_active_panel_popup(); open_new_window_for_path(t); })), pd, [](gpointer d, GClosure*){ delete static_cast<std::pair<GtkWidget*,std::string>*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(pvb), b, FALSE, FALSE, 0);
			}
			g_object_set_data_full(G_OBJECT(pb), "ppop", ppop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_signal_connect(pb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d){ toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d)); })), ppop);
			gtk_box_pack_start(GTK_BOX(pr->box), pb, FALSE, FALSE, 0);
		} else if (item.id == "quicklaunch") {
			GtkWidget* qb = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);
			pr->quick_box = qb;
			static const GtkTargetEntry ql_dnd[] = {
				{ const_cast<gchar*>("tpp-quick-app"), GTK_TARGET_SAME_APP, 1 },
				{ const_cast<gchar*>("text/uri-list"), 0, 2 }
			};
			for (const auto& qa : pr->cfg.quick_apps) {
				size_t t1 = qa.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : qa.find(';', t1 + 1);
				if (t2 == std::string::npos) continue;
				std::string qname = qa.substr(0, t1), qicon = qa.substr(t1 + 1, t2 - t1 - 1), qcmd = qa.substr(t2 + 1);
				GtkWidget* b = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				int qico_sz = std::clamp(pr->cfg.size - 12, 16, 44);
				GtkIconTheme* th = gtk_icon_theme_get_default();
				const char* iname = (!qicon.empty() && gtk_icon_theme_has_icon(th, qicon.c_str())) ? qicon.c_str() : "application-x-executable";
				GtkWidget* im = nullptr;
				if (!qicon.empty() && qicon[0] == '/' && g_file_test(qicon.c_str(), G_FILE_TEST_EXISTS)) {
					if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(qicon.c_str(), qico_sz, qico_sz, TRUE, nullptr)) {
						im = gtk_image_new_from_pixbuf(pb); g_object_unref(pb);
					}
				}
				if (!im) {
					im = gtk_image_new_from_icon_name(iname, GTK_ICON_SIZE_MENU);
					gtk_image_set_pixel_size(GTK_IMAGE(im), qico_sz);
				}
				gtk_container_add(GTK_CONTAINER(b), im);
				gtk_widget_set_tooltip_text(b, (qname + " (Middle-click: New window • Right-click: Options)").c_str());
				g_object_set_data_full(G_OBJECT(b), "qname", g_strdup(qname.c_str()), g_free);
				g_object_set_data_full(G_OBJECT(b), "qicon", g_strdup(qicon.c_str()), g_free);
				g_object_set_data_full(G_OBJECT(b), "qcmd", g_strdup(qcmd.c_str()), g_free);
				g_object_set_data_full(G_OBJECT(b), "qspec", g_strdup(qa.c_str()), g_free);
				gtk_drag_source_set(b, GDK_BUTTON1_MASK, ql_dnd, 1, GDK_ACTION_MOVE);
				gtk_drag_source_set_icon_name(b, iname);
				gtk_drag_dest_set(b, GTK_DEST_DEFAULT_DROP, ql_dnd, 2, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
				g_signal_connect(b, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint time, gpointer) -> gboolean {
					gtk_style_context_add_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
					gdk_drag_status(ctx, GDK_ACTION_MOVE, time);
					return TRUE;
				})), nullptr);
				g_signal_connect(b, "drag-leave", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, guint, gpointer) {
					gtk_style_context_remove_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
				})), nullptr);
				g_signal_connect(b, "drag-drop", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint time, gpointer) -> gboolean {
					gtk_drag_get_data(w, ctx, gdk_atom_intern_static_string("tpp-quick-app"), time);
					return TRUE;
				})), nullptr);
				g_signal_connect(b, "drag-data-get", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, GtkSelectionData* sel, guint, guint, gpointer) {
					const char* qs = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "qspec"));
					if (qs) gtk_selection_data_set(sel, gdk_atom_intern_static_string("tpp-quick-app"), 8, reinterpret_cast<const guchar*>(qs), std::strlen(qs));
				})), nullptr);
				g_signal_connect(b, "drag-data-received", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel, guint info, guint time, gpointer) {
					gtk_style_context_remove_class(gtk_widget_get_style_context(w), "tpp-dnd-guide");
					if (info == 2) {
						const char* qc = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "qcmd"));
						gchar** uris = gtk_selection_data_get_uris(sel);
						if (qc && *qc && uris && uris[0]) {
							std::string args;
							for (int i = 0; uris[i]; ++i) if (gchar* lp = g_filename_from_uri(uris[i], nullptr, nullptr)) { args += " " + shell_quote_arg(lp); g_free(lp); }
							if (!args.empty()) spawn_detached_cmd(std::string(qc) + args);
							gtk_drag_finish(ctx, TRUE, FALSE, time);
						} else gtk_drag_finish(ctx, FALSE, FALSE, time);
						if (uris) g_strfreev(uris);
						return;
					}
					const char* dst_s = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "qspec"));
					int len = gtk_selection_data_get_length(sel);
					if (g_panel && dst_s && len > 0) {
						std::string src_s(reinterpret_cast<const char*>(gtk_selection_data_get_data(sel)), len);
						auto& q = g_panel->cfg.quick_apps;
						auto it_s = std::find(q.begin(), q.end(), src_s);
						auto it_d = std::find(q.begin(), q.end(), dst_s);
						if (it_s != q.end() && it_d != q.end() && src_s != dst_s) {
							q.erase(it_s);
							it_d = std::find(q.begin(), q.end(), dst_s);
							q.insert(it_d, src_s);
							g_panel->cfg.save();
							gtk_drag_finish(ctx, TRUE, FALSE, time);
							g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
							return;
						}
					}
					gtk_drag_finish(ctx, FALSE, FALSE, time);
				})), nullptr);
				gtk_widget_add_events(b, GDK_BUTTON_PRESS_MASK);
				g_signal_connect(b, "button-press-event", G_CALLBACK((+[](GtkWidget* btn, GdkEventButton* ev, gpointer) -> gboolean {
					if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
						if (auto* fn = reinterpret_cast<void(*)(GtkButton*)>(g_object_get_data(G_OBJECT(btn), "launch_fn"))) fn(GTK_BUTTON(btn));
						return TRUE;
					}
					if (ev->type == GDK_BUTTON_PRESS && ev->button == 3 && g_panel) {
						const char* qn = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qname"));
						const char* qc = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qcmd"));
						const char* qs = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qspec"));
						GtkWidget* m = create_self_unreffing_menu();
						std::string qcmd_s = qc ? qc : "", qname_s = qn ? qn : "";
						const AppDesktopItem* matched_ap = nullptr;
						auto installed_ql = load_installed_apps();
						for (const auto& ap : installed_ql) {
							if ((qcmd_s.empty() || ap.exec != qcmd_s) && (qname_s.empty() || to_lower(ap.name) != to_lower(qname_s))) continue;
							bool has_nw = false;
							for (const auto& ea : ap.extra_actions) if (to_lower(ea.first).find("new") != std::string::npos) has_nw = true;
							if (!matched_ap || has_nw) matched_ap = &ap;
							if (has_nw) break;
						}
						bool ql_has_new = false;
						if (matched_ap && !matched_ap->extra_actions.empty()) {
							for (const auto& act : matched_ap->extra_actions) {
								if (to_lower(act.first).find("new") != std::string::npos) ql_has_new = true;
								GtkWidget* ait = gtk_menu_item_new_with_label(act.first.c_str());
								g_signal_connect_data(ait, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
									spawn_detached_cmd(*static_cast<std::string*>(p));
								})), new std::string(act.second), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
								gtk_menu_shell_append(GTK_MENU_SHELL(m), ait);
							}
						}
						if (!ql_has_new) {
							GtkWidget* oit = gtk_menu_item_new_with_label((std::string("Open New ") + (!qname_s.empty() ? qname_s : "Window")).c_str());
							g_signal_connect_data(oit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
								std::string cmd = *static_cast<std::string*>(p);
								if (cmd.find("thunarcpp") != std::string::npos || cmd.find("thunar-cpp") != std::string::npos) {
									bool is_dv = (cmd.find("-driveview") != std::string::npos);
									char self_exe[4096] = {0};
									ssize_t len = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
									if (len > 0) { self_exe[len] = '\0'; cmd = std::string("\"") + self_exe + (is_dv ? "\" -driveview" : "\" -n"); }
								}
								spawn_detached_cmd(cmd);
							})), new std::string(qcmd_s), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
							gtk_menu_shell_append(GTK_MENU_SHELL(m), oit);
						}
						GtkWidget* eit = make_panel_mnem_item(m, "Edit Shortcut...");
						g_signal_connect_data(eit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							std::string sp = *static_cast<std::string*>(p);
							g_idle_add(+[](gpointer d)->gboolean{ std::unique_ptr<std::string> h(static_cast<std::string*>(d)); show_edit_quick_app_dialog(*h); return G_SOURCE_REMOVE; }, new std::string(std::move(sp)));
						})), new std::string(qs ? qs : ""), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), eit);
						gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
						GtkWidget* uit = make_panel_mnem_item(m, "Unpin from Panel");
						g_signal_connect_data(uit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) { std::string sp = *static_cast<std::string*>(p); if (!g_panel) return; auto& qa = g_panel->cfg.quick_apps; auto it = std::find(qa.begin(), qa.end(), sp); if (it != qa.end()) { qa.erase(it); g_panel->cfg.save(); close_active_panel_popup(); g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr); } })), new std::string(qs ? qs : ""), [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), uit); gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev); return TRUE;
					}
					return FALSE;
				})), nullptr);
				auto launch_ql = +[](GtkButton* btn) {
					const char* c = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qcmd"));
					if (!c || !*c) return;
					pulse_panel_launch_cursor(750);
					std::string cmd(c);
					if (cmd.find("thunarcpp") != std::string::npos || cmd.find("thunar-cpp") != std::string::npos) {
						bool is_dv = (cmd.find("-driveview") != std::string::npos);
						gchar** av = nullptr; std::string arg_target;
						if (g_shell_parse_argv(cmd.c_str(), nullptr, &av, nullptr) && av) {
							for (int k = 1; av[k]; ++k) if (av[k][0] != '-') { arg_target = av[k]; break; }
							g_strfreev(av);
						}
						const char* hm = std::getenv("HOME");
						open_new_window_for_path(is_dv ? "computer:///" : (!arg_target.empty() ? arg_target : (hm ? hm : "/")));
						return;
					}
					spawn_detached_cmd(cmd);
				};
				g_object_set_data(G_OBJECT(b), "launch_fn", reinterpret_cast<gpointer>(+launch_ql));
				g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer) {
					static guint64 last_ql_us = 0;
					guint64 now_us = g_get_monotonic_time();
					if (now_us - last_ql_us < 320000ULL) return;
					last_ql_us = now_us;
					const char* c = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qcmd"));
					const char* qn = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qname"));
					const char* qi = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qicon"));
					auto wins = find_running_windows_for_pin(g_panel, c, qn, qi);
					if (!wins.empty()) { Window tgt = wins[0].w; for (const auto& tw : wins) if (tw.w == g_panel->last_active_win) tgt = tw.w; x11_activate_or_min_window(tgt); return; }
					if (auto* fn = reinterpret_cast<void(*)(GtkButton*)>(g_object_get_data(G_OBJECT(btn), "launch_fn"))) fn(btn);
				})), nullptr);
				gtk_box_pack_start(GTK_BOX(qb), b, FALSE, FALSE, 0);
			}
			gtk_box_pack_start(GTK_BOX(pr->box), qb, FALSE, FALSE, 2);
		} else if (item.id == "show_desktop") {
			GtkWidget* b = gtk_button_new();
			gtk_widget_set_size_request(b, vert ? -1 : 6, vert ? 6 : -1);
			gtk_style_context_add_class(gtk_widget_get_style_context(b), "tpp-show-desk");
			gtk_widget_set_tooltip_text(b, tr("Show Desktop (Right-click for Peek option)"));
			gtk_widget_add_events(b, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(b, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3 && g_panel) {
					GtkWidget* m = create_self_unreffing_menu();
					GtkWidget* chk = gtk_check_menu_item_new_with_label(tr("Peek at desktop on hover"));
					gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(chk), g_panel->cfg.peek_desktop_hover);
					g_signal_connect(chk, "toggled", G_CALLBACK(+[](GtkCheckMenuItem* ci, gpointer) {
						set_panel_peek_hover(gtk_check_menu_item_get_active(ci));
						void sync_desktop_props_ui(AppState*);
						if (g_panel && g_panel->app) sync_desktop_props_ui(g_panel->app);
					}), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), chk);
					gtk_widget_show_all(m);
					safe_popup_menu_at_pointer(m, ev);
					return TRUE;
				}
				return FALSE;
			})), nullptr);
			g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				static guint64 last_sd_us = 0;
				guint64 now_us = g_get_monotonic_time();
				if (now_us - last_sd_us < 300000ULL) return;
				last_sd_us = now_us;
				bool was_peeking = false;
				if (g_panel && g_panel->win) {
					struct PanelEdgePeek { guint tid = 0; guint watch_tid = 0; bool peeking = false; };
					if (auto* ep = static_cast<PanelEdgePeek*>(g_object_get_data(G_OBJECT(g_panel->win), "edge_peek"))) {
						if (ep->tid != 0) { g_source_remove(ep->tid); ep->tid = 0; }
						was_peeking = ep->peeking;
						ep->peeking = false;
					}
				}
				if (!was_peeking || !x11_is_showing_desktop()) x11_toggle_show_desktop();
				g_timeout_add(90, +[](gpointer) -> gboolean {
					if (g_panel) refresh_window_buttons(g_panel, true);
					return G_SOURCE_REMOVE;
				}, nullptr);
			})), nullptr);
			gtk_widget_add_events(b, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_POINTER_MOTION_MASK);
			g_signal_connect(b, "enter-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventCrossing*, gpointer) -> gboolean {
				if (!g_panel || !g_panel->win) return FALSE;
				auto fn = reinterpret_cast<void(*)(GtkWidget*, double, double, PanelRuntime*)>(g_object_get_data(G_OBJECT(g_panel->win), "edge_peek_fn"));
				int aw = gtk_widget_get_allocated_width(g_panel->win), ah = gtk_widget_get_allocated_height(g_panel->win);
				if (fn) fn(g_panel->win, aw - 2.0, ah - 2.0, g_panel);
				return FALSE;
			})), nullptr);
			g_signal_connect(b, "leave-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventCrossing*, gpointer) -> gboolean {
				if (!g_panel || !g_panel->win) return FALSE;
				auto fn = reinterpret_cast<void(*)(GtkWidget*, double, double, PanelRuntime*)>(g_object_get_data(G_OBJECT(g_panel->win), "edge_peek_fn"));
				if (fn) fn(g_panel->win, -100.0, -100.0, g_panel);
				return FALSE;
			})), nullptr);
			gtk_box_pack_end(GTK_BOX(pr->box), b, FALSE, FALSE, 0);
		} else if (item.id == "window_buttons") {
			pr->task_box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);
			
			GtkWidget* tsc = gtk_scrolled_window_new(nullptr, nullptr);
			gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tsc), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
			gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(tsc), TRUE);
			gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(tsc), GTK_SHADOW_NONE);
			gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(tsc), 8);
			if (pr->cfg.win11_style) {
				int mw = get_primary_monitor_rect(false).width;
				gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(tsc), std::max(220, mw / 2));
			}
			gtk_widget_add_events(tsc, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(tsc, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer) -> gboolean {
				return handle_taskbar_wheel_scroll(ev, nullptr);
			})), nullptr);
			gtk_widget_set_hexpand(tsc, !pr->cfg.win11_style && !vert);
			gtk_container_add(GTK_CONTAINER(tsc), pr->task_box);
			gtk_box_pack_start(GTK_BOX(pr->box), tsc, !pr->cfg.win11_style, !pr->cfg.win11_style, 0);
			refresh_window_buttons(pr, true);
		} else if (item.id == "separator") {
			GtkWidget* sep = gtk_separator_new(vert ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
			gtk_box_pack_start(GTK_BOX(pr->box), sep, FALSE, FALSE, 4);
		} else if (item.id == "workspace") {
			pr->ws_box = gtk_grid_new();
			gtk_grid_set_row_spacing(GTK_GRID(pr->ws_box), 1);
			gtk_grid_set_column_spacing(GTK_GRID(pr->ws_box), 1);
			gtk_grid_set_row_homogeneous(GTK_GRID(pr->ws_box), TRUE);
			gtk_grid_set_column_homogeneous(GTK_GRID(pr->ws_box), TRUE);
			gtk_widget_set_valign(pr->ws_box, GTK_ALIGN_CENTER);
			GdkDisplay* gd = gdk_display_get_default();
			if (gd && GDK_IS_X11_DISPLAY(gd)) {
				Display* dpy = gdk_x11_display_get_xdisplay(gd); Window root = DefaultRootWindow(dpy);
				Atom a_num = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False), a_cur = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False), act;
				int fmt; unsigned long n, af; unsigned char* dt = nullptr; long cnt = 4, cur = 0;
				if (XGetWindowProperty(dpy, root, a_num, 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) { if (n) cnt = std::clamp(*reinterpret_cast<long*>(dt), 1L, 8L); XFree(dt); }
				if (XGetWindowProperty(dpy, root, a_cur, 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) { if (n) cur = *reinterpret_cast<long*>(dt); XFree(dt); }
				int rows = (cnt > 1) ? 2 : 1;
				int cell_h = std::max(12, (pr->cfg.size - 6) / rows);
				int cell_w = std::max(18, cell_h + 6);
				for (long i = 0; i < cnt; ++i) {
					GtkWidget* wb = gtk_button_new_with_label(std::to_string(i + 1).c_str());
					gtk_button_set_relief(GTK_BUTTON(wb), GTK_RELIEF_NONE);
					gtk_widget_set_size_request(wb, cell_w, cell_h);
					gtk_widget_set_tooltip_text(wb, ("Workspace " + std::to_string(i + 1)).c_str());
					GtkStyleContext* wsc = gtk_widget_get_style_context(wb);
					gtk_style_context_add_class(wsc, "tpp-ws-cell");
					if (i == cur) gtk_style_context_add_class(wsc, "tpp-ws-active");
					g_object_set_data(G_OBJECT(wb), "ws_idx", GINT_TO_POINTER(static_cast<int>(i)));
					g_signal_connect(wb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
						long idx = reinterpret_cast<intptr_t>(d);
						if (GtkWidget* gr = gtk_widget_get_parent(GTK_WIDGET(b)); gr && GTK_IS_CONTAINER(gr)) {
							GList* ch = gtk_container_get_children(GTK_CONTAINER(gr));
							for (GList* l = ch; l; l = l->next) {
								GtkStyleContext* sc = gtk_widget_get_style_context(GTK_WIDGET(l->data));
								if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "ws_idx")) == idx) gtk_style_context_add_class(sc, "tpp-ws-active");
								else gtk_style_context_remove_class(sc, "tpp-ws-active");
							}
							g_list_free(ch);
						}
						if (GdkDisplay* g = gdk_display_get_default(); g && GDK_IS_X11_DISPLAY(g)) {
							gdk_x11_display_error_trap_push(g);
							Display* dp = gdk_x11_display_get_xdisplay(g);
							Window rt = DefaultRootWindow(dp);
							Atom a_cd = XInternAtom(dp, "_NET_CURRENT_DESKTOP", False);
							guint32 ts = gtk_get_current_event_time();
							XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = rt;
							ev.xclient.message_type = a_cd;
							ev.xclient.format = 32; ev.xclient.data.l[0] = idx;
							ev.xclient.data.l[1] = ts ? static_cast<long>(ts) : CurrentTime;
							XSendEvent(dp, rt, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
							XFlush(dp);
							gdk_x11_display_error_trap_pop_ignored(g);
							g_timeout_add(90, +[](gpointer) -> gboolean {
								if (g_panel && g_panel->task_box) refresh_window_buttons(g_panel, true);
								return G_SOURCE_REMOVE;
							}, nullptr);
						}
					})), reinterpret_cast<gpointer>(static_cast<intptr_t>(i)));
					int r = vert ? static_cast<int>(i / rows) : static_cast<int>(i % rows);
					int c = vert ? static_cast<int>(i % rows) : static_cast<int>(i / rows);
					gtk_grid_attach(GTK_GRID(pr->ws_box), wb, c, r, 1, 1);
				}
			}
			gtk_widget_add_events(pr->ws_box, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(pr->ws_box, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer) -> gboolean {
				int step = 0;
				if (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) step = -1;
				else if (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) step = 1;
				else if (ev->direction == GDK_SCROLL_SMOOTH && std::abs(ev->delta_y) >= 0.25) step = (ev->delta_y > 0) ? 1 : -1;
				if (step == 0) return FALSE;
				GdkDisplay* gd = gdk_display_get_default();
				if (!gd || !GDK_IS_X11_DISPLAY(gd)) return FALSE;
				Display* dp = gdk_x11_display_get_xdisplay(gd);
				Window rt = DefaultRootWindow(dp);
				Atom act; int fmt; unsigned long n = 0, af = 0; unsigned char* dt = nullptr;
				long cnt = 1, cur = 0;
				if (XGetWindowProperty(dp, rt, XInternAtom(dp, "_NET_NUMBER_OF_DESKTOPS", False), 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) {
					if (n) cnt = std::clamp(*reinterpret_cast<long*>(dt), 1L, 8L);
					XFree(dt); dt = nullptr;
				}
				if (XGetWindowProperty(dp, rt, XInternAtom(dp, "_NET_CURRENT_DESKTOP", False), 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) {
					if (n) cur = *reinterpret_cast<long*>(dt);
					XFree(dt);
				}
				if (cnt <= 1) return TRUE;
				long nxt = (cur + cnt + step) % cnt;
				XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = rt;
				xev.xclient.message_type = XInternAtom(dp, "_NET_CURRENT_DESKTOP", False);
				xev.xclient.format = 32; xev.xclient.data.l[0] = nxt; xev.xclient.data.l[1] = CurrentTime;
				XSendEvent(dp, rt, False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
				XFlush(dp);
				if (g_panel && g_panel->ws_box && GTK_IS_CONTAINER(g_panel->ws_box)) {
					GList* wch = gtk_container_get_children(GTK_CONTAINER(g_panel->ws_box));
					for (GList* l = wch; l; l = l->next) {
						long widx = static_cast<long>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "ws_idx")));
						GtkStyleContext* sc = gtk_widget_get_style_context(GTK_WIDGET(l->data));
						if (widx == nxt) gtk_style_context_add_class(sc, "tpp-ws-active");
						else gtk_style_context_remove_class(sc, "tpp-ws-active");
					}
					g_list_free(wch);
				}
				return TRUE;
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->ws_box, FALSE, FALSE, 2);
		} else if (item.id == "network") {
			pr->net_btn = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(pr->net_btn), GTK_RELIEF_NONE);
			update_network_button(pr);
			GtkWidget* nvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); gtk_container_set_border_width(GTK_CONTAINER(nvb), 10); gtk_widget_set_size_request(nvb, 300, -1);
			GtkWidget* hdr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget* wf_sw = gtk_check_button_new_with_label("Enable Wi-Fi");
			GtkWidget* info_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(info_btn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(info_btn, "Click to copy connection details");
			GtkWidget* info_lbl = gtk_label_new("Checking link...");
			gtk_widget_set_halign(info_lbl, GTK_ALIGN_START);
			gtk_widget_set_opacity(info_lbl, 0.85);
			gtk_label_set_ellipsize(GTK_LABEL(info_lbl), PANGO_ELLIPSIZE_END);
			gtk_container_add(GTK_CONTAINER(info_btn), info_lbl);
			g_signal_connect(info_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
				if (const char* tip = gtk_widget_get_tooltip_text(GTK_WIDGET(b))) {
					gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), tip, -1);
					if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "Copied connection info to clipboard");
				}
			}), nullptr);
			GtkWidget* rescan_btn = gtk_button_new_from_icon_name("view-refresh-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(rescan_btn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(rescan_btn, "Rescan Wi-Fi Networks");
			gtk_box_pack_start(GTK_BOX(hdr_row), wf_sw, TRUE, TRUE, 0);
			gtk_box_pack_end(GTK_BOX(hdr_row), rescan_btn, FALSE, FALSE, 0);
			GtkWidget* net_list = gtk_list_box_new();
			GtkWidget* nsc = gtk_scrolled_window_new(nullptr, nullptr);
			gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nsc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
			gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(nsc), 300);
			gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(nsc), TRUE);
			gtk_container_add(GTK_CONTAINER(nsc), net_list);
			g_signal_connect(wf_sw, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer) {
				if (g_object_get_data(G_OBJECT(b), "sync_lock")) return;
				spawn_detached_cmd(std::string("nmcli radio wifi ") + (gtk_toggle_button_get_active(b) ? "on" : "off"));
			})), nullptr);
			g_signal_connect(net_list, "row-activated", G_CALLBACK((+[](GtkListBox*, GtkListBoxRow* r, gpointer) {
				const char* ssid = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "ssid"));
				bool saved = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "is_saved")) != 0);
				bool sec = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "is_sec")) != 0);
				if (!ssid || !*ssid) return;
				close_active_panel_popup();
				if (saved || !sec) {
					gchar* qs = g_shell_quote(ssid);
					std::string cmd = saved ? (std::string("nmcli connection up ") + qs) : (std::string("nmcli dev wifi connect ") + qs);
					g_free(qs);
					gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
					g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
					if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, std::string("Connecting to ") + ssid + "...");
				} else {
					show_wifi_connection_editor(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr, ssid, false);
				}
			})), nullptr);
			GtkWidget* nm_btn = gtk_button_new_with_label("Network Activity Monitor (Live Connections)...");
			g_signal_connect(nm_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				close_active_panel_popup();
				show_network_monitor_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
			})), nullptr);
			GtkWidget* hid_btn = gtk_button_new_with_label("Connect to Hidden Wi-Fi...");
			g_signal_connect(hid_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer) {
				close_active_panel_popup();
				show_hidden_wifi_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
			}), nullptr);
			gtk_box_pack_start(GTK_BOX(nvb), hdr_row, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(nvb), info_btn, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(nvb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(nvb), nsc, TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(nvb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(nvb), hid_btn, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(nvb), nm_btn, FALSE, FALSE, 0);
			GtkWidget* npop = make_panel_popup_window(nvb);
			g_object_set_data_full(G_OBJECT(pr->net_btn), "npop", npop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_object_set_data(G_OBJECT(npop), "wf_sw", wf_sw); g_object_set_data(G_OBJECT(npop), "net_list", net_list);
			g_object_set_data(G_OBJECT(npop), "info_lbl", info_lbl);
			g_object_set_data(G_OBJECT(npop), "info_btn", info_btn);
			auto trigger_wifi_scan = +[](GtkWidget* pop_w, bool rescan) {
				if (rescan) {
					if (GtkWidget* lb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pop_w), "net_list"))) {
						GList* ch = gtk_container_get_children(GTK_CONTAINER(lb));
						for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
						g_list_free(ch);
						GtkWidget* srow = gtk_list_box_row_new();
						GtkWidget* slbl = gtk_label_new("Scanning for Wi-Fi networks...");
						gtk_widget_set_margin_top(slbl, 8); gtk_widget_set_margin_bottom(slbl, 8);
						gtk_container_add(GTK_CONTAINER(srow), slbl);
						gtk_list_box_insert(GTK_LIST_BOX(lb), srow, -1);
						gtk_widget_show_all(lb);
					}
				}
				GtkWidget* pop = GTK_WIDGET(g_object_ref(pop_w));
				std::thread([pop, rescan]() {
					if (!has_program_in_path("nmcli")) {
						GtkWidget* pop_ref = pop;
						g_idle_add(+[](gpointer p) -> gboolean {
							GtkWidget* pw = GTK_WIDGET(p);
							if (GTK_IS_WINDOW(pw)) {
								if (GtkWidget* lb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pw), "net_list"))) {
									GList* ch = gtk_container_get_children(GTK_CONTAINER(lb));
									for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
									g_list_free(ch);
									GtkWidget* row = gtk_list_box_row_new();
									GtkWidget* lbl = gtk_label_new("NetworkManager (nmcli) is not installed");
									gtk_widget_set_margin_top(lbl, 8); gtk_widget_set_margin_bottom(lbl, 8);
									gtk_container_add(GTK_CONTAINER(row), lbl);
									gtk_list_box_insert(GTK_LIST_BOX(lb), row, -1);
									gtk_widget_show_all(lb);
								}
							}
							g_object_unref(pw);
							return G_SOURCE_REMOVE;
						}, pop_ref);
						return;
					}
					gchar* combo_out = nullptr;
					std::string rs_flag = rescan ? "yes" : "no";
					std::string wcmd = std::string("export LC_ALL=C PATH=\"$PATH:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin\"; "
					                               "T=\"\"; command -v timeout >/dev/null 2>&1 && T=\"timeout 8\"; "
					                               "printf '===RADIO===\n'; $T nmcli radio wifi 2>/dev/null; "
					                               "printf '===INFO===\n'; "
					                               "IF=$(ip -br -4 addr 2>/dev/null | awk '$1!=\"lo\" && $2==\"UP\"{print $1; exit}'); "
					                               "if [ -n \"$IF\" ]; then "
					                               "  IP4=$(ip -br -4 addr show dev \"$IF\" 2>/dev/null | awk '{print $3; exit}'); "
					                               "  MAC=$(cat /sys/class/net/\"$IF\"/address 2>/dev/null); "
					                               "  SPD=$(cat /sys/class/net/\"$IF\"/speed 2>/dev/null); "
					                               "  GW=$(ip route show default dev \"$IF\" 2>/dev/null | awk '/default/{print $3; exit}'); "
					                               "  DNS=$( ($T nmcli -t -f IP4.DNS dev show \"$IF\" 2>/dev/null | cut -d: -f2; awk '/^nameserver/{print $2}' /etc/resolv.conf 2>/dev/null) | awk '!seen[$0]++' | paste -sd ',' - ); "
					                               "  printf 'META\t%s\t%s\t%s\t%s\t%s\n' \"$IF\" \"$IP4\" \"$GW\" \"$DNS\" \"$MAC\"; "
					                               "  [ -n \"$SPD\" ] && [ \"$SPD\" -gt 0 ] 2>/dev/null && printf 'SPD\t%s Mb/s\n' \"$SPD\"; "
					                               "fi; "
					                               "$T nmcli -t -f ACTIVE,FREQ,CHAN,RATE dev wifi list --rescan no 2>/dev/null | awk -F: '$1==\"yes\"{print \"BAND\t\" $2 \"\t\" $3 \"\t\" $4; exit}'; "
					                               "printf '===SAVED===\n'; $T nmcli -t -f NAME,TYPE,DEVICE connection show 2>/dev/null; "
					                               "printf '===LIST===\n'; $T nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan ") + rs_flag + " 2>/dev/null";
					gchar* w_av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(wcmd.c_str()), nullptr };
					g_spawn_sync(nullptr, w_av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &combo_out, nullptr, nullptr, nullptr);
					std::string all_s = combo_out ? combo_out : ""; g_free(combo_out);
					size_t p_rd = all_s.find("===RADIO===\n"), p_in = all_s.find("===INFO===\n");
					size_t p_sv = all_s.find("===SAVED===\n"), p_ls = all_s.find("===LIST===\n");
					std::string r_s = (p_rd != std::string::npos && p_in != std::string::npos && p_in >= p_rd + 12) ? all_s.substr(p_rd + 12, p_in - (p_rd + 12)) : "";
					std::string i_s = (p_in != std::string::npos && p_sv != std::string::npos && p_sv >= p_in + 11) ? all_s.substr(p_in + 11, p_sv - (p_in + 11)) : "";
					std::string s_s = (p_sv != std::string::npos && p_ls != std::string::npos && p_ls >= p_sv + 12) ? all_s.substr(p_sv + 12, p_ls - (p_sv + 12)) : "";
					std::string l_s = (p_ls != std::string::npos) ? all_s.substr(p_ls + 11) : "";
					struct NetRes { GtkWidget* pop; std::string radio, info, list, saved; ~NetRes() { if (pop) g_object_unref(pop); } };
					auto* nr = new NetRes{pop, std::move(r_s), std::move(i_s), std::move(l_s), std::move(s_s)};
					g_idle_add(+[](gpointer p) -> gboolean {
						std::unique_ptr<NetRes> r(static_cast<NetRes*>(p));
						if (!g_panel || !GTK_IS_WINDOW(r->pop) || !gtk_widget_get_visible(r->pop)) return G_SOURCE_REMOVE;
						if (GtkWidget* sw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(r->pop), "wf_sw"))) {
							bool wifi_on = (r->radio.find("enabled") != std::string::npos) ||
							               (r->radio.find("disabled") == std::string::npos && (g_net_state.load() == 1 || !r->list.empty()));
							g_object_set_data(G_OBJECT(sw), "sync_lock", GINT_TO_POINTER(1));
							gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sw), wifi_on);
							g_object_set_data(G_OBJECT(sw), "sync_lock", nullptr);
						}
						if (GtkWidget* il = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(r->pop), "info_lbl"))) {
							std::istringstream iss_i(r->info); std::string ln_i, if_s, ip_s, gw_s, dns_s, mac_s, band_s, spd_s;
							while (std::getline(iss_i, ln_i)) {
								std::vector<std::string> p; std::stringstream ss(ln_i); std::string tok;
								while (std::getline(ss, tok, '\t')) p.push_back(tok);
								if (p.size() >= 2 && p[0] == "META") {
									if_s = p[1]; if (p.size() > 2) ip_s = p[2]; if (p.size() > 3) gw_s = p[3];
									if (p.size() > 4) dns_s = p[4];
									if (p.size() > 5) mac_s = p[5];
								} else if (p.size() >= 2 && p[0] == "SPD") spd_s = p[1];
								else if (p.size() >= 2 && p[0] == "BAND") {
									int mhz = std::atoi(p[1].c_str());
									band_s = (mhz >= 5900) ? "6 GHz" : ((mhz >= 4900) ? "5 GHz" : ((mhz > 0) ? "2.4 GHz" : ""));
									if (p.size() > 2 && !p[2].empty()) band_s += " (Ch " + p[2] + ")";
									if (p.size() > 3 && !p[3].empty()) spd_s = p[3];
								}
							}
							std::string summary = ip_s.empty() ? "Disconnected"
								: (if_s + ": " + ip_s + (band_s.empty() ? "" : (" • " + band_s)) + (spd_s.empty() ? "" : (" • " + spd_s)));
							gtk_label_set_text(GTK_LABEL(il), summary.c_str());
							if (GtkWidget* ib = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(r->pop), "info_btn"))) {
								std::string tip = ip_s.empty() ? "No active IPv4 connection"
									: ("Interface: " + if_s + (mac_s.empty() ? "" : (" (" + mac_s + ")")) + "\nIPv4: " + ip_s +
									   (gw_s.empty() ? "" : ("\nGateway: " + gw_s)) + (dns_s.empty() ? "" : ("\nDNS: " + dns_s)) +
									   (band_s.empty() ? "" : ("\nBand: " + band_s)) + (spd_s.empty() ? "" : ("\nLink Speed: " + spd_s)) +
									   "\n(Click to copy)");
								gtk_widget_set_tooltip_text(ib, tip.c_str());
							}
						}
						std::unordered_set<std::string> saved_ssids;
						struct OtherConn { std::string name, kind; bool active; };
						std::vector<OtherConn> other_conns;
						{ std::istringstream sss(r->saved); std::string sl;
						  while (std::getline(sss, sl)) {
							while (!sl.empty() && (sl.back() == '\r' || sl.back() == '\n')) sl.pop_back();
							std::vector<std::string> f; std::string cur;
							for (size_t k = 0; k < sl.size(); ++k) {
								if (sl[k] == '\\' && k + 1 < sl.size()) cur += sl[++k];
								else if (sl[k] == ':') { f.push_back(std::move(cur)); cur.clear(); }
								else cur += sl[k];
							}
							f.push_back(std::move(cur));
							if (f.size() < 2 || f[0].empty()) continue;
							bool act_c = (f.size() >= 3 && !f[2].empty() && f[2] != "--");
							if (f[1].find("wireless") != std::string::npos) saved_ssids.insert(f[0]);
							else if (f[1].find("ethernet") != std::string::npos) other_conns.push_back({f[0], "Wired", act_c});
							else if (f[1].find("vpn") != std::string::npos || f[1].find("wireguard") != std::string::npos) other_conns.push_back({f[0], "VPN", act_c});
						  }
						}
						if (GtkWidget* lb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(r->pop), "net_list"))) {
							GList* ch = gtk_container_get_children(GTK_CONTAINER(lb)); for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data)); g_list_free(ch);
							std::istringstream iss(r->list); std::string ln; std::unordered_set<std::string> seen;
							while (std::getline(iss, ln)) {
								std::vector<std::string> cols;
								std::string cur;
								for (size_t k = 0; k < ln.size(); ++k) {
									if (ln[k] == '\\' && k + 1 < ln.size()) { cur += ln[++k]; }
									else if (ln[k] == ':') { cols.push_back(std::move(cur)); cur.clear(); }
									else { cur += ln[k]; }
								}
								cols.push_back(std::move(cur));
								if (cols.size() < 4) continue;
								std::string ssid = std::move(cols[1]);
								if (ssid.empty() || !seen.insert(ssid).second) continue;
								bool act = (cols[0] == "*");
								int sig = std::atoi(cols[2].c_str());
								std::string sec_s = std::move(cols[3]);
								bool is_sec = (!sec_s.empty() && sec_s != "--"), is_sav = saved_ssids.count(ssid) > 0;
								const char* sico = sig >= 75 ? "network-wireless-signal-excellent-symbolic" : (sig >= 50 ? "network-wireless-signal-good-symbolic" : (sig >= 25 ? "network-wireless-signal-ok-symbolic" : "network-wireless-signal-weak-symbolic"));
								GtkWidget* row = gtk_list_box_row_new();
								GtkWidget* rh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
								gtk_box_pack_start(GTK_BOX(rh), gtk_image_new_from_icon_name(sico, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
								GtkWidget* lbl = gtk_label_new((std::string(act ? "✓ " : "") + ssid).c_str());
								gtk_widget_set_halign(lbl, GTK_ALIGN_START); gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
								gtk_box_pack_start(GTK_BOX(rh), lbl, TRUE, TRUE, 0);
								if (is_sec) gtk_box_pack_start(GTK_BOX(rh), gtk_image_new_from_icon_name("network-wireless-encrypted-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
								GtkWidget* ebtn = gtk_button_new_from_icon_name("emblem-system-symbolic", GTK_ICON_SIZE_MENU);
								gtk_button_set_relief(GTK_BUTTON(ebtn), GTK_RELIEF_NONE); gtk_widget_set_tooltip_text(ebtn, "Edit Password, IPv4 & DNS...");
								g_object_set_data_full(G_OBJECT(ebtn), "ssid", g_strdup(ssid.c_str()), g_free);
								g_object_set_data(G_OBJECT(ebtn), "is_saved", GINT_TO_POINTER(is_sav ? 1 : 0));
								g_signal_connect(ebtn, "clicked", G_CALLBACK((+[](GtkButton* eb, gpointer) {
									const char* s_id = static_cast<const char*>(g_object_get_data(G_OBJECT(eb), "ssid"));
									bool sv = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(eb), "is_saved")) != 0);
									close_active_panel_popup();
									if (s_id) show_wifi_connection_editor(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr, s_id, sv);
								})), nullptr);
								gtk_box_pack_end(GTK_BOX(rh), ebtn, FALSE, FALSE, 0);
								if (act) {
									GtkWidget* dbtn = gtk_button_new_from_icon_name("network-offline-symbolic", GTK_ICON_SIZE_MENU);
									gtk_button_set_relief(GTK_BUTTON(dbtn), GTK_RELIEF_NONE); gtk_widget_set_tooltip_text(dbtn, "Disconnect");
									g_object_set_data_full(G_OBJECT(dbtn), "ssid", g_strdup(ssid.c_str()), g_free);
									g_signal_connect(dbtn, "clicked", G_CALLBACK((+[](GtkButton* db, gpointer) {
										const char* s_id = static_cast<const char*>(g_object_get_data(G_OBJECT(db), "ssid"));
										close_active_panel_popup();
										if (s_id) { gchar* qs = g_shell_quote(s_id); spawn_detached_cmd(std::string("nmcli connection down ") + qs); g_free(qs); }
									})), nullptr);
									gtk_box_pack_end(GTK_BOX(rh), dbtn, FALSE, FALSE, 0);
								}
								gtk_container_add(GTK_CONTAINER(row), rh);
								g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(ssid.c_str()), g_free);
								g_object_set_data(G_OBJECT(row), "is_saved", GINT_TO_POINTER(is_sav ? 1 : 0));
								g_object_set_data(G_OBJECT(row), "is_sec", GINT_TO_POINTER(is_sec ? 1 : 0));
								gtk_list_box_insert(GTK_LIST_BOX(lb), row, -1);
							}
															for (const auto& sv_ssid : saved_ssids) {
									if (sv_ssid.empty() || !seen.insert(sv_ssid).second) continue;
									GtkWidget* row = gtk_list_box_row_new();
									GtkWidget* rh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
									gtk_box_pack_start(GTK_BOX(rh), gtk_image_new_from_icon_name("network-wireless-offline-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
									GtkWidget* lbl = gtk_label_new((sv_ssid + " (Saved)").c_str());
									gtk_widget_set_opacity(lbl, 0.72);
									gtk_widget_set_halign(lbl, GTK_ALIGN_START); gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
									gtk_box_pack_start(GTK_BOX(rh), lbl, TRUE, TRUE, 0);
									GtkWidget* ebtn = gtk_button_new_from_icon_name("emblem-system-symbolic", GTK_ICON_SIZE_MENU);
									gtk_button_set_relief(GTK_BUTTON(ebtn), GTK_RELIEF_NONE); gtk_widget_set_tooltip_text(ebtn, "Edit or Forget Saved Network...");
									g_object_set_data_full(G_OBJECT(ebtn), "ssid", g_strdup(sv_ssid.c_str()), g_free);
									g_object_set_data(G_OBJECT(ebtn), "is_saved", GINT_TO_POINTER(1));
									g_signal_connect(ebtn, "clicked", G_CALLBACK((+[](GtkButton* eb, gpointer) {
										const char* s_id = static_cast<const char*>(g_object_get_data(G_OBJECT(eb), "ssid"));
										close_active_panel_popup();
										if (s_id) show_wifi_connection_editor(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr, s_id, true);
									})), nullptr);
									gtk_box_pack_end(GTK_BOX(rh), ebtn, FALSE, FALSE, 0);
									gtk_container_add(GTK_CONTAINER(row), rh);
									g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(sv_ssid.c_str()), g_free);
									g_object_set_data(G_OBJECT(row), "is_saved", GINT_TO_POINTER(1));
									gtk_list_box_insert(GTK_LIST_BOX(lb), row, -1);
								}
								for (const auto& oc : other_conns) {
									GtkWidget* row = gtk_list_box_row_new();
									GtkWidget* rh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
									const char* ico = (oc.kind == "VPN") ? "network-vpn-symbolic" : "network-wired-symbolic";
									gtk_box_pack_start(GTK_BOX(rh), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
									GtkWidget* lbl = gtk_label_new((std::string(oc.active ? "✓ " : "") + oc.name + " [" + oc.kind + "]").c_str());
									gtk_widget_set_halign(lbl, GTK_ALIGN_START); gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
									gtk_box_pack_start(GTK_BOX(rh), lbl, TRUE, TRUE, 0);
									GtkWidget* tbtn = gtk_button_new_with_label(oc.active ? "Off" : "On");
									auto* act_p = new std::pair<std::string, bool>(oc.name, oc.active);
									g_signal_connect_data(tbtn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
										auto* x = static_cast<std::pair<std::string, bool>*>(d);
										gchar* qs = g_shell_quote(x->first.c_str());
										spawn_detached_cmd(std::string("nmcli connection ") + (x->second ? "down " : "up ") + qs);
										g_free(qs); close_active_panel_popup();
									})), act_p, [](gpointer d, GClosure*) { delete static_cast<std::pair<std::string, bool>*>(d); }, static_cast<GConnectFlags>(0));
									gtk_box_pack_end(GTK_BOX(rh), tbtn, FALSE, FALSE, 0);
									gtk_container_add(GTK_CONTAINER(row), rh);
									gtk_list_box_insert(GTK_LIST_BOX(lb), row, -1);
								}
								if (seen.empty() && other_conns.empty()) {
									GtkWidget* erow = gtk_list_box_row_new();
									GtkWidget* elbl = gtk_label_new("No Wi-Fi networks found (click refresh to scan)");
									gtk_widget_set_opacity(elbl, 0.72);
									gtk_widget_set_margin_top(elbl, 8); gtk_widget_set_margin_bottom(elbl, 8);
									gtk_container_add(GTK_CONTAINER(erow), elbl);
									gtk_list_box_insert(GTK_LIST_BOX(lb), erow, -1);
								}
								gtk_widget_show_all(lb);
								reposition_panel_popup_window(r->pop);
						}
						return G_SOURCE_REMOVE;
					}, nr);
				}).detach();
			};
			g_signal_connect(rescan_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
				auto* fn = reinterpret_cast<void(*)(GtkWidget*, bool)>(g_object_get_data(G_OBJECT(d), "scan_fn"));
				if (fn) fn(GTK_WIDGET(d), true);
			}), npop);
			g_object_set_data(G_OBJECT(npop), "scan_fn", reinterpret_cast<gpointer>(+trigger_wifi_scan));
			g_signal_connect(pr->net_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				if (GtkWidget* sw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "wf_sw"))) {
					if (g_net_state.load() == 1 && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sw))) {
						g_object_set_data(G_OBJECT(sw), "sync_lock", GINT_TO_POINTER(1));
						gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sw), TRUE);
						g_object_set_data(G_OBJECT(sw), "sync_lock", nullptr);
					}
				}
				auto* fn = reinterpret_cast<void(*)(GtkWidget*, bool)>(g_object_get_data(G_OBJECT(d), "scan_fn"));
				if (fn) { fn(GTK_WIDGET(d), false); if (g_net_state.load() == 0) fn(GTK_WIDGET(d), true); }
				toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d));
			})), npop);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->net_btn, FALSE, FALSE, 0);
		} else if (item.id == "systray") {
			int tsz = std::clamp(pr->cfg.size - 12, 16, 40);
			if (preserved_tray) {
				pr->tray_box = preserved_tray;
				preserved_tray = nullptr;
				gtk_orientable_set_orientation(GTK_ORIENTABLE(pr->tray_box), vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
				GList* tch = gtk_container_get_children(GTK_CONTAINER(pr->tray_box));
				for (GList* l = tch; l; l = l->next) {
					GtkWidget* sw = GTK_WIDGET(l->data);
					if (GTK_IS_SOCKET(sw) && !gtk_socket_get_plug_window(GTK_SOCKET(sw))) {
						gtk_widget_destroy(sw);
					} else {
						gtk_widget_set_size_request(sw, tsz, tsz);
						gtk_widget_set_hexpand(sw, FALSE);
						gtk_widget_set_vexpand(sw, FALSE);
					}
				}
				g_list_free(tch);
			} else {
				pr->tray_box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);
			}
			gtk_box_set_homogeneous(GTK_BOX(pr->tray_box), FALSE);
			gtk_widget_set_hexpand(pr->tray_box, FALSE);
			gtk_widget_set_vexpand(pr->tray_box, FALSE);
			gtk_widget_set_valign(pr->tray_box, GTK_ALIGN_CENTER);
			gtk_widget_set_halign(pr->tray_box, GTK_ALIGN_CENTER);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->tray_box, FALSE, FALSE, 2);
		} else if (item.id == "volume") {
			pr->vol_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(pr->vol_btn), GTK_RELIEF_NONE);
			GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
			gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
			gtk_widget_set_size_request(vb, 235, -1);
			GtkWidget* out_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			GtkWidget* mbtn = gtk_button_new_from_icon_name("audio-volume-high-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(mbtn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(mbtn, "Mute / Unmute Output");
			GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
			gtk_scale_set_value_pos(GTK_SCALE(sc), GTK_POS_RIGHT);
			gtk_range_set_value(GTK_RANGE(sc), query_volume_percent());
			g_signal_connect(sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer d) {
				set_volume_percent(static_cast<int>(gtk_range_get_value(r)));
				update_volume_button(static_cast<PanelRuntime*>(d), true);
			})), pr);
			g_signal_connect(mbtn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				toggle_volume_mute();
				gtk_button_set_image(b, gtk_image_new_from_icon_name(g_cached_vol_muted.load() ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic", GTK_ICON_SIZE_MENU));
				update_volume_button(static_cast<PanelRuntime*>(d), true);
			})), pr);
			gtk_box_pack_start(GTK_BOX(out_row), mbtn, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(out_row), sc, TRUE, TRUE, 0);
			GtkWidget* mic_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			GtkWidget* mic_mbtn = gtk_button_new_from_icon_name("audio-input-microphone-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(mic_mbtn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(mic_mbtn, "Mute / Unmute Microphone");
			GtkWidget* mic_sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
			gtk_scale_set_value_pos(GTK_SCALE(mic_sc), GTK_POS_RIGHT);
			gtk_range_set_value(GTK_RANGE(mic_sc), 50);
			g_signal_connect(mic_sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer) {
				set_mic_percent(static_cast<int>(gtk_range_get_value(r)));
			})), nullptr);
			g_signal_connect(mic_mbtn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer) {
				toggle_mic_mute();
				gtk_button_set_image(b, gtk_image_new_from_icon_name(g_cached_mic_muted.load() ? "microphone-sensitivity-muted-symbolic" : "audio-input-microphone-symbolic", GTK_ICON_SIZE_MENU));
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(mic_row), mic_mbtn, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(mic_row), mic_sc, TRUE, TRUE, 0);
			GtkWidget* mix_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget* dsp_chk = gtk_check_button_new_with_label("DSP");
			gtk_widget_set_tooltip_text(dsp_chk, "Enable / Disable Equalizer & DSP Service");
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dsp_chk), eq_dsp_service::enabled_ref());
			g_signal_connect(dsp_chk, "toggled", G_CALLBACK(+[](GtkToggleButton* tb, gpointer) {
				bool on = gtk_toggle_button_get_active(tb);
				if (eq_dsp_service::enabled_ref() == on) return;
				eq_dsp_service::set_enabled(on);
				extern AppState* g_primary_app; void save_desktop_prefs_only(AppState*);
				if (g_primary_app) { g_primary_app->service_equalizer = on; save_desktop_prefs_only(g_primary_app); }
			}), nullptr);
			GtkWidget* mix_btn = gtk_button_new_with_label(tr("Audio Mixer..."));
			g_signal_connect(mix_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				close_active_panel_popup();
				show_audio_mixer_dialog();
			})), nullptr);
			GtkWidget* bt_sc = gtk_scrolled_window_new(nullptr, nullptr);
			gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(bt_sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
			gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(bt_sc), TRUE);
			gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(bt_sc), std::min(180, get_primary_monitor_rect(false).height / 3));
			gtk_widget_set_no_show_all(bt_sc, TRUE);
			GtkWidget* bt_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
			gtk_container_add(GTK_CONTAINER(bt_sc), bt_box);
			GtkWidget* mtray_box = build_docked_mini_player_box([]() { close_active_panel_popup(); });
			gtk_box_pack_start(GTK_BOX(vb), mtray_box, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), out_row, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), mic_row, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), bt_sc, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(mix_row), mix_btn, TRUE, TRUE, 0);
			gtk_box_pack_end(GTK_BOX(mix_row), dsp_chk, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), mix_row, FALSE, FALSE, 0);
			GtkWidget* vpop = make_panel_popup_window(vb);
			g_signal_connect(vpop, "size-allocate", G_CALLBACK(+[](GtkWidget* w, GdkRectangle* al, gpointer) {
				if (!al || al->width <= 0 || al->height <= 0 || !gtk_widget_get_visible(w)) return;
				GdkRectangle mon_g = get_primary_monitor_rect(false);
				std::string pos = g_panel ? g_panel->cfg.position : "bottom";
				int psz = g_panel ? g_panel->cfg.size : 34;
				int px = std::clamp(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "target_px")), mon_g.x, std::max(mon_g.x, mon_g.x + mon_g.width - al->width));
				int py = (pos == "top") ? (mon_g.y + psz + 1) : std::max(mon_g.y, mon_g.y + mon_g.height - psz - al->height - 1);
				if (pos == "left") { px = mon_g.x + psz + 1; py = std::clamp(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "target_py")), mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - al->height)); }
				else if (pos == "right") { px = mon_g.x + mon_g.width - psz - al->width - 1; py = std::clamp(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "target_py")), mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - al->height)); }
				gtk_window_move(GTK_WINDOW(w), px, py);
				if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_move(gw, px, py);
			}), nullptr);
			g_object_set_data_full(G_OBJECT(pr->vol_btn), "vpop", vpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_object_set_data(G_OBJECT(vpop), "vol_scale", sc);
			g_object_set_data(G_OBJECT(vpop), "vol_mbtn", mbtn);
			g_object_set_data(G_OBJECT(vpop), "mic_scale", mic_sc);
			g_object_set_data(G_OBJECT(vpop), "mic_mbtn", mic_mbtn);
			g_object_set_data(G_OBJECT(vpop), "bt_box", bt_box);
			g_object_set_data(G_OBJECT(vpop), "bt_sc", bt_sc);
			g_signal_connect(pr->vol_btn, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
					toggle_volume_mute();
					update_volume_button(static_cast<PanelRuntime*>(d), true);
					return TRUE;
				}
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
					GtkWidget* m = create_self_unreffing_menu();
					GtkWidget* it = make_panel_mnem_item(m, "Open Audio Mixer...");
					g_signal_connect(it, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer){ show_audio_mixer_dialog(); }), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
					gtk_widget_show_all(m);
					safe_popup_menu_at_pointer(m, ev);
					return TRUE;
				}
				return FALSE;
			})), pr);
			g_object_set_data(G_OBJECT(vpop), "mtray_box", mtray_box);
			g_object_set_data(G_OBJECT(vpop), "dsp_chk", dsp_chk);
			g_signal_connect(pr->vol_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				sync_docked_mini_player_box(static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "mtray_box")));
				if (GtkWidget* dc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "dsp_chk")))
					gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dc), eq_dsp_service::enabled_ref());
				bool om = false, mm = false;
				int ov = query_volume_percent(&om), mv = query_mic_percent(&mm);
				if (GtkWidget* scw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "vol_scale"))) {
					g_signal_handlers_block_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, g_panel);
					gtk_range_set_value(GTK_RANGE(scw), ov);
					g_signal_handlers_unblock_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, g_panel);
				}
				if (GtkWidget* mb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "vol_mbtn")))
					gtk_button_set_image(GTK_BUTTON(mb), gtk_image_new_from_icon_name(om ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic", GTK_ICON_SIZE_MENU));
				if (GtkWidget* msc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "mic_scale"))) {
					g_signal_handlers_block_matched(msc, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, nullptr);
					gtk_range_set_value(GTK_RANGE(msc), mv);
					g_signal_handlers_unblock_matched(msc, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, nullptr);
				}
				if (GtkWidget* mmb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "mic_mbtn")))
					gtk_button_set_image(GTK_BUTTON(mmb), gtk_image_new_from_icon_name(mm ? "microphone-sensitivity-muted-symbolic" : "audio-input-microphone-symbolic", GTK_ICON_SIZE_MENU));
				if (GtkWidget* btb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "bt_box"))) {
					bool bt_on = g_file_test("/sys/class/rfkill", G_FILE_TEST_IS_DIR) ? query_bluetooth_radio_enabled() : (g_panel && g_panel->app && g_panel->app->bluetooth_enabled);
					if (!bt_on) {
						GList* ch = gtk_container_get_children(GTK_CONTAINER(btb));
						for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
						g_list_free(ch);
						GtkWidget* bsc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "bt_sc"));
						if (bsc) { gtk_widget_set_no_show_all(bsc, TRUE); gtk_widget_hide(bsc); }
						gtk_widget_hide(btb);
						GtkWidget* top_w = gtk_widget_get_toplevel(btb);
						if (GTK_IS_WINDOW(top_w)) gtk_window_resize(GTK_WINDOW(top_w), 1, 1);
						reposition_panel_popup_window(top_w);
					} else {
					struct BtAsyncFill { GtkWidget* box; std::vector<BtAudioDevice> devs; std::string cards_out; };
					auto* req = new BtAsyncFill{btb, {}, {}};
					g_object_add_weak_pointer(G_OBJECT(btb), reinterpret_cast<gpointer*>(&req->box));
					std::thread([req]() {
						req->devs = query_paired_bt_audio_devices();
						gchar* co = nullptr;
						if (g_spawn_command_line_sync("pactl list cards", &co, nullptr, nullptr, nullptr) && co) req->cards_out = co;
						g_free(co);
						g_idle_add(+[](gpointer ptr) -> gboolean {
							std::unique_ptr<BtAsyncFill> h(static_cast<BtAsyncFill*>(ptr));
							if (!h->box || !GTK_IS_BOX(h->box)) return G_SOURCE_REMOVE;
							g_object_remove_weak_pointer(G_OBJECT(h->box), reinterpret_cast<gpointer*>(&h->box));
							GList* ch = gtk_container_get_children(GTK_CONTAINER(h->box));
							for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
							g_list_free(ch);
							GtkWidget* tw = gtk_widget_get_toplevel(h->box);
							GtkWidget* bsc = GTK_IS_WIDGET(tw) ? static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(tw), "bt_sc")) : nullptr;
							if (h->devs.empty()) {
								if (bsc) { gtk_widget_set_no_show_all(bsc, TRUE); gtk_widget_hide(bsc); }
								gtk_widget_hide(h->box);
								if (GTK_IS_WINDOW(tw)) gtk_window_resize(GTK_WINDOW(tw), 1, 1);
								reposition_panel_popup_window(tw);
								return G_SOURCE_REMOVE;
							}
							if (bsc) { gtk_widget_set_no_show_all(bsc, FALSE); gtk_widget_show_all(bsc); }
							gtk_box_pack_start(GTK_BOX(h->box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
							for (const auto& bd : h->devs) {
								GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
								gtk_box_pack_start(GTK_BOX(row), gtk_image_new_from_icon_name("audio-headphones-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
								GtkWidget* lbl = gtk_label_new(bd.name.c_str());
								gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
								gtk_widget_set_halign(lbl, GTK_ALIGN_START);
								GtkWidget* cbtn = gtk_button_new_with_label(bd.connected ? "Disconnect" : "Connect");
								struct BtPopAct { std::string mac, name; bool conn; };
								g_signal_connect_data(cbtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
									auto* a = static_cast<BtPopAct*>(p);
									close_active_panel_popup();
									toggle_bt_audio_device_async(a->mac, a->name, a->conn);
								}), new BtPopAct{bd.mac, bd.name, !bd.connected}, [](gpointer p, GClosure*){ delete static_cast<BtPopAct*>(p); }, static_cast<GConnectFlags>(0));
								gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);
								gtk_box_pack_end(GTK_BOX(row), cbtn, FALSE, FALSE, 0);
								if (bd.connected && g_panel) {
									std::string mac_u = bd.mac;
									for (char& ch : mac_u) if (ch == ':') ch = '_';
									const std::string& p_info = h->cards_out;
									bool is_mic_now = false;
									size_t cpos = p_info.find("bluez_card." + mac_u);
									if (cpos == std::string::npos) cpos = p_info.find("bluez_card.");
									if (cpos != std::string::npos) {
										size_t ap = p_info.find("Active Profile:", cpos);
										if (ap != std::string::npos) {
											size_t eol = p_info.find('\n', ap);
											std::string act_p = p_info.substr(ap, eol == std::string::npos ? std::string::npos : eol - ap);
											is_mic_now = (act_p.find("headset") != std::string::npos || act_p.find("handsfree") != std::string::npos || act_p.find("hfp") != std::string::npos || act_p.find("hsp") != std::string::npos);
										}
									}
									GtkWidget* pbtn = gtk_button_new_with_label(is_mic_now ? "Mic" : "AAC");
									gtk_widget_set_tooltip_text(pbtn, "Toggle Bluetooth Profile: AAC (Music) / Mic (Calling)");
									g_object_set_data_full(G_OBJECT(pbtn), "bt_mac", g_strdup(bd.mac.c_str()), g_free);
									g_object_set_data(G_OBJECT(pbtn), "is_mic", GINT_TO_POINTER(is_mic_now ? 1 : 0));
									g_signal_connect(pbtn, "clicked", G_CALLBACK((+[](GtkButton* pb, gpointer) {
										if (!g_panel) return;
										const char* m = static_cast<const char*>(g_object_get_data(G_OBJECT(pb), "bt_mac"));
										std::string mac_s = m ? m : "";
										bool to_mic = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pb), "is_mic")) == 0);
										g_object_set_data(G_OBJECT(pb), "is_mic", GINT_TO_POINTER(to_mic ? 1 : 0));
										std::string next_id = to_mic ? "headset" : "aac";
										gtk_widget_set_sensitive(GTK_WIDGET(pb), FALSE);
										gtk_button_set_label(pb, to_mic ? "Mic" : "AAC");
										g_panel->cfg.bt_preferred_codec = next_id;
										if (next_id != "headset") g_panel->cfg.save();
										apply_bt_default_and_codec_async(mac_s, true);
										if (g_panel->app) show_desktop_osd(g_panel->app, to_mic ? "Bluetooth: Mic (Calling)" : "Bluetooth: AAC (Music)");
										g_timeout_add_full(G_PRIORITY_DEFAULT, 900, +[](gpointer p) -> gboolean {
											GtkWidget* b = GTK_WIDGET(p);
											if (GTK_IS_WIDGET(b)) gtk_widget_set_sensitive(b, TRUE);
											eq_dsp_service::on_hw_sink_changed();
											g_vol_cache_ts.store(0);
											if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
											return G_SOURCE_REMOVE;
										}, g_object_ref(pb), g_object_unref);
									})), nullptr);
									gtk_box_pack_end(GTK_BOX(row), pbtn, FALSE, FALSE, 0);
								}
								gtk_box_pack_start(GTK_BOX(h->box), row, FALSE, FALSE, 0);
							}
							gtk_widget_show_all(h->box);
							if (GTK_IS_WINDOW(tw)) gtk_window_resize(GTK_WINDOW(tw), 1, 1);
							reposition_panel_popup_window(tw);
							return G_SOURCE_REMOVE;
						}, req);
					}).detach();
					}
				}
				toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d));
			})), vpop);
			gtk_widget_add_events(pr->vol_btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(pr->vol_btn, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
				int cur = query_volume_percent();
				int delta = (ev->direction == GDK_SCROLL_UP || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y < 0)) ? 5
				          : (ev->direction == GDK_SCROLL_DOWN || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y > 0)) ? -5 : 0;
				if (delta != 0) { set_volume_percent(cur + delta); update_volume_button(static_cast<PanelRuntime*>(d), true); return TRUE; }
				return FALSE;
			})), pr);
			update_volume_button(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->vol_btn, FALSE, FALSE, 0);
			GtkWidget* eq_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(eq_btn), GTK_RELIEF_NONE);
			const char* eq_icon_name = "multimedia-volume-control";
			if (GtkIconTheme* it = gtk_icon_theme_get_default()) {
			for (const char* cand : {"multimedia-equalizer-symbolic", "multimedia-equalizer", "multimedia-volume-control-symbolic", "multimedia-volume-control", "audio-card-symbolic", "preferences-desktop-sound"}) {
			if (gtk_icon_theme_has_icon(it, cand)) { eq_icon_name = cand; break; }
			}
			}
			GtkWidget* eq_ico = gtk_image_new_from_icon_name(eq_icon_name, GTK_ICON_SIZE_MENU);
			gtk_image_set_pixel_size(GTK_IMAGE(eq_ico), std::clamp(pr->cfg.size - 14, 16, 40));
			gtk_widget_show(eq_ico);
			gtk_container_add(GTK_CONTAINER(eq_btn), eq_ico);
			gtk_widget_set_tooltip_text(eq_btn, tr("Equalizer & DSP"));
			gtk_widget_set_no_show_all(eq_btn, TRUE);
			gtk_widget_set_visible(eq_btn, eq_dsp_service::enabled_ref());
			g_signal_connect(eq_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer) { eq_dsp_service::show_dialog(); }), nullptr);
			eq_dsp_service::attach_panel_button(eq_btn);
			eq_dsp_service::sync_panel_icon();
			gtk_box_pack_start(GTK_BOX(pr->box), eq_btn, FALSE, FALSE, 0);
			auto mtray_weak = std::make_shared<GtkWidget*>(mtray_box);
			g_object_add_weak_pointer(G_OBJECT(mtray_box), reinterpret_cast<gpointer*>(mtray_weak.get()));
			media_preview_service::on_tray_state_ref() = [mtray_weak](bool act) {
				if (*mtray_weak && GTK_IS_WIDGET(*mtray_weak)) {
					gtk_widget_set_no_show_all(*mtray_weak, !act);
					if (act) gtk_widget_show_all(*mtray_weak); else gtk_widget_hide(*mtray_weak);
				}
				if (g_panel && g_panel->vol_btn) update_volume_button(g_panel, false);
			};
		} else if (item.id == "sysmon") {
			GtkWidget* sb = gtk_button_new();
			pr->sysmon_btn = sb;
			gtk_button_set_relief(GTK_BUTTON(sb), GTK_RELIEF_NONE);
			pr->sysmon_lbl = gtk_label_new("CPU 0%  RAM 0%");
			gtk_container_add(GTK_CONTAINER(sb), pr->sysmon_lbl);
			g_signal_connect(sb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				static guint64 last_sm_us = 0;
				guint64 now_us = g_get_monotonic_time();
				if (now_us - last_sm_us < 320000ULL) return;
				last_sm_us = now_us;
				std::string warn;
				std::string cmd = task_manager_service::resolve_command(&warn);
				if (!warn.empty() && g_panel && g_panel->app) show_desktop_osd(g_panel->app, warn);
				if (g_panel) {
					std::string base = to_lower(fs::path(cmd.substr(0, cmd.find(' '))).filename().string());
					const std::string& m = task_manager_service::mode_ref();
					std::string needle = (m == "htop" || cmd.find("exec htop") != std::string::npos) ? "htop"
					                   : (cmd.find("exec btop") != std::string::npos ? "btop" : base);
					for (const auto& tw : g_panel->all_tracked_wins) {
						std::string tl = to_lower(tw.title);
						if (!needle.empty() && (tl == needle || tl.find(needle) != std::string::npos || tw.wm_class.find(needle) != std::string::npos)) {
							x11_activate_or_min_window(tw.w);
							return;
						}
					}
				}
				spawn_detached_cmd(cmd);
			})), nullptr);
			gtk_widget_add_events(sb, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(sb, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
				GtkWidget* m = create_self_unreffing_menu();
				for (const auto& mon : task_manager_service::installed_monitors()) {
					GtkWidget* mi = gtk_menu_item_new_with_label(("Open " + mon.first).c_str());
					g_signal_connect_data(mi, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
						spawn_detached_cmd(*static_cast<std::string*>(d));
					})), new std::string(mon.second), [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), mi);
				}
				if (task_manager_service::monitors_enabled_ref()) {
					GtkWidget* dm_it = gtk_menu_item_new_with_label("Disk Activity Monitor (Live File I/O)...");
					g_signal_connect(dm_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
						show_disk_monitor_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
					})), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), dm_it);
					GtkWidget* nm_it = gtk_menu_item_new_with_label("Network Activity Monitor (Live Connections)...");
					g_signal_connect(nm_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
						show_network_monitor_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
					})), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), nm_it);
				}
				if (g_panel) {
					gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
					auto add_chk = [&](const char* lbl, bool cur, int which) {
						GtkWidget* ci = gtk_check_menu_item_new_with_label(lbl);
						gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ci), cur);
						g_signal_connect(ci, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* b, gpointer wp) {
							if (!g_panel) return;
							int w = GPOINTER_TO_INT(wp);
							bool act = gtk_check_menu_item_get_active(b);
							auto& c = g_panel->cfg;
							if (w == 1) c.sysmon_cpu = act;
							else if (w == 2) c.sysmon_ram = act;
							else if (w == 3) c.sysmon_disk = act;
							else if (w == 4) c.sysmon_net = act;
							else if (w == 5) c.sysmon_gpu = act;
							if (!c.sysmon_cpu && !c.sysmon_ram && !c.sysmon_disk && !c.sysmon_net && !c.sysmon_gpu) c.sysmon_cpu = true;
							c.save();
							update_sysmon_label(g_panel);
						})), GINT_TO_POINTER(which));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), ci);
					};
					bool gpu_avail = false; (void)query_gpu_usage_percent(&gpu_avail);
					add_chk(tr("Show CPU"), g_panel->cfg.sysmon_cpu, 1);
					add_chk(tr("Show RAM"), g_panel->cfg.sysmon_ram, 2);
					if (gpu_avail) add_chk(tr("Show GPU"), g_panel->cfg.sysmon_gpu, 5);
					add_chk(tr("Show Disk Activity"), g_panel->cfg.sysmon_disk, 3);
					add_chk(tr("Show Network Activity"), g_panel->cfg.sysmon_net, 4);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
					GtkWidget* gchk = gtk_check_menu_item_new_with_label("Show Activity Graph");
					gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(gchk), g_panel->cfg.sysmon_graph);
					g_signal_connect(gchk, "toggled", G_CALLBACK(+[](GtkCheckMenuItem* b, gpointer) {
						if (!g_panel) return;
						toggle_sysmon_graph_window(g_panel, gtk_check_menu_item_get_active(b));
						g_panel->cfg.save();
					}), nullptr);
					gtk_menu_shell_append(GTK_MENU_SHELL(m), gchk);
				}
				gtk_widget_show_all(m);
				safe_popup_menu_at_pointer(m, ev);
				return TRUE;
			})), nullptr);
			update_sysmon_label(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), sb, FALSE, FALSE, 2);
			if (pr->cfg.sysmon_graph) g_idle_add(+[](gpointer d) -> gboolean {
				auto* rt = static_cast<PanelRuntime*>(d);
				if (g_panel == rt && rt->cfg.sysmon_graph) toggle_sysmon_graph_window(rt, true);
				return G_SOURCE_REMOVE;
			}, pr);
		} else if (item.id == "battery") {
			pr->bat_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(pr->bat_btn), GTK_RELIEF_NONE);
			gtk_widget_set_valign(pr->bat_btn, GTK_ALIGN_CENTER);
			GtkWidget* bhb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			GtkWidget* bgm_lbl = gtk_label_new(nullptr);
			gtk_label_set_markup(GTK_LABEL(bgm_lbl), "<span foreground='#f59e0b' size='small' weight='bold'>⚡</span>");
			gtk_widget_set_valign(bgm_lbl, GTK_ALIGN_CENTER);
			gtk_widget_set_no_show_all(bgm_lbl, TRUE);
			g_object_set_data(G_OBJECT(pr->bat_btn), "bat_gm_lbl", bgm_lbl);
			GtkWidget* bpres_lbl = gtk_label_new(nullptr);
			gtk_label_set_markup(GTK_LABEL(bpres_lbl), "<span foreground='#38bdf8' size='small' weight='bold'>🖥</span>");
			gtk_widget_set_valign(bpres_lbl, GTK_ALIGN_CENTER);
			gtk_widget_set_no_show_all(bpres_lbl, TRUE);
			g_object_set_data(G_OBJECT(pr->bat_btn), "bat_pres_lbl", bpres_lbl);
			gtk_widget_set_valign(bhb, GTK_ALIGN_CENTER);
			GtkWidget* bimg = gtk_image_new_from_icon_name("battery-full-symbolic", GTK_ICON_SIZE_MENU);
			GtkWidget* bled = gtk_drawing_area_new();
			gtk_widget_set_has_window(bled, FALSE);
			gtk_widget_set_valign(bimg, GTK_ALIGN_CENTER);
			gtk_widget_set_valign(bled, GTK_ALIGN_CENTER);
			g_signal_connect(bled, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer dptr) -> gboolean {
				auto* p = static_cast<PanelRuntime*>(dptr);
				int cap = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "bat_cap"));
				bool on_ac = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "bat_chg")) != 0);
				GdkRGBA fg{0.9, 0.95, 1.0, 1.0};
				gtk_style_context_lookup_color(gtk_widget_get_style_context(w), "theme_fg_color", &fg);
				if (cap >= 0 && !on_ac && cap < 30) fg = {0.94, 0.27, 0.27, 1.0};
				else if (cap >= 0 && !on_ac && cap < 40) fg = {0.96, 0.62, 0.04, 1.0};
				if (p && !p->cfg.led_font) {
					std::string btxt = (cap < 0) ? "--" : (std::to_string(cap) + "%");
					PangoLayout* pl = gtk_widget_create_pango_layout(w, btxt.c_str());
					int tw = 0, th = 0; pango_layout_get_pixel_size(pl, &tw, &th);
					cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
					cairo_move_to(cr, 2.0, std::max(0.0, (gtk_widget_get_allocated_height(w) - th) * 0.5));
					pango_cairo_show_layout(cr, pl); g_object_unref(pl);
					return FALSE;
				}
				int psz = p ? p->cfg.size : 34;
				double dh = std::clamp((psz - 10) * 0.62, 13.0, 30.0);
				double dw = std::max(7.0, static_cast<double>(static_cast<int>(dh * 0.54 + 0.5))), gap = std::max(2.5, dw * 0.28);
				double oy = std::max(1.0, (gtk_widget_get_allocated_height(w) - dh) * 0.5), x = 2.0;
				if (cap < 0) { draw_7seg_digit(cr, x, oy, dw, dh, 10, fg); draw_7seg_digit(cr, x + dw + gap, oy, dw, dh, 11, fg); return FALSE; }
				if (cap >= 100) { draw_7seg_digit(cr, x, oy, dw, dh, 1, fg); x += dw + gap; draw_7seg_digit(cr, x, oy, dw, dh, 0, fg); x += dw + gap; draw_7seg_digit(cr, x, oy, dw, dh, 0, fg); x += dw + gap; }
				else { if (cap >= 10) { draw_7seg_digit(cr, x, oy, dw, dh, cap / 10, fg); x += dw + gap; } draw_7seg_digit(cr, x, oy, dw, dh, cap % 10, fg); x += dw + gap; }
				draw_7seg_percent(cr, x, oy, dh, fg);
				return FALSE;
			})), pr);
			gtk_box_pack_start(GTK_BOX(bhb), bimg, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(bhb), bled, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(bhb), bgm_lbl, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(bhb), bpres_lbl, FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(pr->bat_btn), bhb);
			g_object_set_data(G_OBJECT(pr->bat_btn), "bat_img", bimg);
			g_object_set_data(G_OBJECT(pr->bat_btn), "bat_led", bled);
			GtkWidget* pvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
			gtk_container_set_border_width(GTK_CONTAINER(pvb), 10);
			GtkWidget* br_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			gtk_box_pack_start(GTK_BOX(br_hdr), gtk_image_new_from_icon_name("display-brightness-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			GtkWidget* br_lbl = gtk_label_new("Brightness: 100%");
			gtk_widget_set_halign(br_lbl, GTK_ALIGN_START);
			gtk_box_pack_start(GTK_BOX(br_hdr), br_lbl, TRUE, TRUE, 0);
			GtkWidget* br_sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 5, 100, 5);
			gtk_scale_set_draw_value(GTK_SCALE(br_sc), FALSE);
			gtk_widget_set_size_request(br_sc, 175, -1);
			int init_br = (pr->cfg.brightness_pct >= 5 && pr->cfg.brightness_pct <= 100) ? pr->cfg.brightness_pct : query_brightness_percent();
			if (init_br < 0) init_br = 100;
			gtk_range_set_value(GTK_RANGE(br_sc), init_br);
			gtk_label_set_text(GTK_LABEL(br_lbl), ("Brightness: " + std::to_string(init_br) + "%").c_str());
			g_signal_connect(br_sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer d) {
				int v = static_cast<int>(gtk_range_get_value(r));
				gtk_label_set_text(GTK_LABEL(d), ("Brightness: " + std::to_string(v) + "%").c_str());
				set_brightness_percent(v);
				if (g_panel) {
					g_panel->cfg.brightness_pct = v;
					static guint br_save_tid = 0;
					if (br_save_tid != 0) g_source_remove(br_save_tid);
					br_save_tid = g_timeout_add(300, +[](gpointer) -> gboolean {
						br_save_tid = 0;
						if (g_panel) g_panel->cfg.save();
						return G_SOURCE_REMOVE;
					}, nullptr);
				}
			})), br_lbl);
			gtk_box_pack_start(GTK_BOX(pvb), br_hdr, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), br_sc, FALSE, FALSE, 2);
			GtkWidget* nl_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			gtk_box_pack_start(GTK_BOX(nl_hdr), gtk_image_new_from_icon_name("night-light-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			GtkWidget* nl_lbl = gtk_label_new(("Night Light: " + std::to_string(100 - pr->cfg.night_light_pct) + "%").c_str());
			gtk_widget_set_halign(nl_lbl, GTK_ALIGN_START);
			gtk_box_pack_start(GTK_BOX(nl_hdr), nl_lbl, TRUE, TRUE, 0);
			GtkWidget* nl_sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 70, 5);
			gtk_scale_set_draw_value(GTK_SCALE(nl_sc), FALSE);
			gtk_range_set_value(GTK_RANGE(nl_sc), 100 - pr->cfg.night_light_pct);
			g_signal_connect(nl_sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer d) {
				int warm = static_cast<int>(gtk_range_get_value(r));
				gtk_label_set_text(GTK_LABEL(d), ("Night Light: " + std::to_string(warm) + "%").c_str());
				apply_night_light_pct(100 - warm);
				if (g_panel) { g_panel->cfg.night_light_pct = 100 - warm; g_panel->cfg.save(); }
			})), nl_lbl);
			gtk_box_pack_start(GTK_BOX(pvb), nl_hdr, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), nl_sc, FALSE, FALSE, 2);
			GtkWidget* bp_chk = gtk_check_button_new_with_label(tr("Show Battery Percentage"));
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bp_chk), pr->cfg.show_battery_pct);
			GtkWidget* bp_full_chk = gtk_check_button_new_with_label(tr("Hide percentage when full"));
			gtk_widget_set_margin_start(bp_full_chk, 18);
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bp_full_chk), pr->cfg.hide_battery_pct_when_full);
			gtk_widget_set_sensitive(bp_full_chk, pr->cfg.show_battery_pct);
			g_signal_connect(bp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
				if (!g_panel) return;
				bool on = gtk_toggle_button_get_active(b);
				g_panel->cfg.show_battery_pct = on;
				gtk_widget_set_sensitive(GTK_WIDGET(d), on);
				g_panel->cfg.save();
				update_battery_button(g_panel);
			})), bp_full_chk);
			g_signal_connect(bp_full_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer) {
				if (!g_panel) return;
				g_panel->cfg.hide_battery_pct_when_full = gtk_toggle_button_get_active(b);
				g_panel->cfg.save();
				update_battery_button(g_panel);
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(pvb), bp_chk, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), bp_full_chk, FALSE, FALSE, 0);
			GtkWidget* tp_chk = gtk_check_button_new_with_label("Enable Touchpad");
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tp_chk), pr->cfg.touchpad_enabled);
			g_signal_connect(tp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer) {
				bool on = gtk_toggle_button_get_active(b);
				if (g_panel) { g_panel->cfg.touchpad_enabled = on; g_panel->cfg.save(); }
				apply_touchpad_enabled(on);
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(pvb), tp_chk, FALSE, FALSE, 0);
			GtkWidget* pm_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget* pm_cb = gtk_combo_box_text_new();
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pm_cb), tr("Power Saver"));
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pm_cb), tr("Balanced (Normal)"));
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pm_cb), tr("Game Mode (Performance)"));
			int pm_idx = (pr->cfg.power_mode == "power-saver") ? 0 : (pr->cfg.power_mode == "performance" ? 2 : 1);
			gtk_combo_box_set_active(GTK_COMBO_BOX(pm_cb), pm_idx);
			gtk_box_pack_start(GTK_BOX(pm_row), gtk_label_new("Power Mode:"), FALSE, FALSE, 0);
			gtk_box_pack_end(GTK_BOX(pm_row), pm_cb, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), pm_row, FALSE, FALSE, 2);
			GtkWidget* pm_stat = gtk_label_new("");
			gtk_widget_set_halign(pm_stat, GTK_ALIGN_START);
			gtk_widget_set_opacity(pm_stat, 0.78);
			gtk_box_pack_start(GTK_BOX(pvb), pm_stat, FALSE, FALSE, 0);

			GtkWidget* pres_chk = gtk_check_button_new_with_label("Presentation Mode (Keep Awake)");
			GtkWidget* slp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget* slp_chk = gtk_check_button_new_with_label("Auto Sleep (min):");
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(slp_chk), pr->cfg.auto_sleep_enabled);
			GtkWidget* slp_spin = gtk_spin_button_new_with_range(5, 60, 5);
			gtk_spin_button_set_value(GTK_SPIN_BUTTON(slp_spin), pr->cfg.auto_sleep_mins);
			bool slp_allowed = !is_sleep_inhibited();
			gtk_widget_set_sensitive(slp_chk, slp_allowed);
			gtk_widget_set_sensitive(slp_spin, slp_allowed && pr->cfg.auto_sleep_enabled);
			auto* pm_pair = new std::pair<GtkWidget*, GtkWidget*>(slp_chk, slp_spin);
			g_object_set_data_full(G_OBJECT(pm_cb), "pm_pair", pm_pair, [](gpointer d) { delete static_cast<std::pair<GtkWidget*, GtkWidget*>*>(d); });
			g_signal_connect(pm_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
				if (g_object_get_data(G_OBJECT(cb), "reverting")) return;
				auto* rw = static_cast<std::pair<GtkWidget*, GtkWidget*>*>(d);
				int i = gtk_combo_box_get_active(cb);
				std::string m = (i == 0) ? "power-saver" : (i == 2 ? "performance" : "balanced");
				if (g_panel) {
					std::string prev = g_panel->cfg.power_mode;
					GtkWidget* pop_w = gtk_widget_get_toplevel(GTK_WIDGET(cb));
					if (GTK_IS_WINDOW(pop_w)) g_object_set_data(G_OBJECT(pop_w), "ctx_menu_open", GINT_TO_POINTER(1));
					bool ok = apply_power_mode(m);
					if (GTK_IS_WINDOW(pop_w)) { g_object_set_data(G_OBJECT(pop_w), "ctx_menu_open", nullptr); if (gtk_widget_get_visible(pop_w)) gtk_window_present(GTK_WINDOW(pop_w)); }
					if (!ok) {
						int pidx = (prev == "power-saver") ? 0 : (prev == "performance" ? 2 : 1);
						g_object_set_data(G_OBJECT(cb), "reverting", GINT_TO_POINTER(1));
						gtk_combo_box_set_active(cb, pidx);
						g_object_set_data(G_OBJECT(cb), "reverting", nullptr);
						if (g_panel->app) show_desktop_osd(g_panel->app, "Power Mode change cancelled");
						return;
					}
					g_panel->cfg.power_mode = m;
					g_panel->cfg.save();
					update_battery_button(g_panel);
					apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, g_panel->cfg.auto_sleep_mins);
					if (g_panel->app) {
						const char* osd = (i == 0) ? "Power Mode: Power Saver" : (i == 2 ? "Power Mode: Game Mode (Performance)" : "Power Mode: Balanced");
						show_desktop_osd(g_panel->app, osd);
					}
				}
				bool allow = !is_sleep_inhibited();
				gtk_widget_set_sensitive(rw->first, allow);
				gtk_widget_set_sensitive(rw->second, allow && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(rw->first)));
				if (GtkWidget* pop = gtk_widget_get_toplevel(GTK_WIDGET(cb)); GTK_IS_WIDGET(pop)) {
					if (GtkWidget* ps = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(pop), "pm_stat"))) {
						std::string st = format_power_status_line();
						gtk_label_set_text(GTK_LABEL(ps), st.c_str());
						g_timeout_add_full(G_PRIORITY_DEFAULT, 300, +[](gpointer d) -> gboolean {
							if (GTK_IS_LABEL(d) && gtk_widget_get_parent(GTK_WIDGET(d))) {
								std::string s2 = format_power_status_line();
								gtk_label_set_text(GTK_LABEL(d), s2.c_str());
							}
							return G_SOURCE_REMOVE;
						}, g_object_ref(ps), g_object_unref);
					}
				}
			})), pm_pair);
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pres_chk), g_presentation_mode);
			auto* slp_pair = new std::pair<GtkWidget*, GtkWidget*>(slp_chk, slp_spin);
			g_object_set_data_full(G_OBJECT(pres_chk), "slp_pair", slp_pair, [](gpointer d) { delete static_cast<std::pair<GtkWidget*, GtkWidget*>*>(d); });
			g_signal_connect(pres_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
				auto* pr_w = static_cast<std::pair<GtkWidget*, GtkWidget*>*>(d);
				g_presentation_mode = gtk_toggle_button_get_active(b);
				bool allow_slp = !is_sleep_inhibited();
				gtk_widget_set_sensitive(pr_w->first, allow_slp);
				gtk_widget_set_sensitive(pr_w->second, allow_slp && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(pr_w->first)));
				if (g_panel) {
					update_battery_button(g_panel);
					apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, g_panel->cfg.auto_sleep_mins);
					if (g_panel->app) show_desktop_osd(g_panel->app, g_presentation_mode ? "Presentation Mode: ON" : "Presentation Mode: OFF");
				}
			})), slp_pair);
			gtk_box_pack_start(GTK_BOX(pvb), pres_chk, FALSE, FALSE, 0);
			g_signal_connect(slp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
				bool on = gtk_toggle_button_get_active(b);
				gtk_widget_set_sensitive(GTK_WIDGET(d), on);
				if (g_panel) {
					g_panel->cfg.auto_sleep_enabled = on;
					g_panel->cfg.save();
					apply_auto_sleep_dpms(on, g_panel->cfg.auto_sleep_mins);
				}
			})), slp_spin);
			g_signal_connect(slp_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer) {
				int m = gtk_spin_button_get_value_as_int(sb);
				if (g_panel) {
					g_panel->cfg.auto_sleep_mins = m;
					g_panel->cfg.save();
					apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, m);
				}
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(slp_row), slp_chk, TRUE, TRUE, 0);
			gtk_box_pack_end(GTK_BOX(slp_row), slp_spin, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), slp_row, FALSE, FALSE, 0);
			GtkWidget* inh_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
			gtk_widget_set_no_show_all(inh_box, TRUE);
			gtk_box_pack_start(GTK_BOX(pvb), inh_box, FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(pvb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
			auto make_pwr_btn = [&](const char* lbl, const char* tip, const char* ico_name, int act_id) -> GtkWidget* {
				GtkWidget* b = gtk_button_new();
				gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				gtk_widget_set_tooltip_text(b, tip);
				GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
				gtk_widget_set_halign(hb, GTK_ALIGN_CENTER);
				gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name(ico_name, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(hb), gtk_label_new(lbl), FALSE, FALSE, 0);
				gtk_container_add(GTK_CONTAINER(b), hb);
				g_object_set_data(G_OBJECT(b), "act_id", GINT_TO_POINTER(act_id));
				g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer) {
					close_active_panel_popup();
					int aid = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "act_id"));
					if (aid == 0) show_desktop_lock_screen();
					else if (aid == 1) spawn_detached_cmd(detect_session_logout_cmd());
					else if (aid == 2) {
						show_desktop_lock_screen();
						g_timeout_add(250, +[](gpointer) -> gboolean { spawn_detached_cmd("systemctl suspend 2>/dev/null || loginctl suspend 2>/dev/null || zzz 2>/dev/null || pm-suspend"); return G_SOURCE_REMOVE; }, nullptr);
					} else if (aid == 3) spawn_detached_cmd("systemctl reboot 2>/dev/null || loginctl reboot 2>/dev/null || reboot");
					else if (aid == 4) spawn_detached_cmd("systemctl poweroff 2>/dev/null || loginctl poweroff 2>/dev/null || poweroff");
				})), nullptr);
				return b;
			};
			GtkWidget* pwr_row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
			gtk_box_set_homogeneous(GTK_BOX(pwr_row1), TRUE);
			gtk_box_pack_start(GTK_BOX(pwr_row1), make_pwr_btn("Lock", tr("Lock Screen"), "system-lock-screen-symbolic", 0), TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(pwr_row1), make_pwr_btn(tr("Sleep"), "Suspend / Sleep", "weather-clear-night-symbolic", 2), TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(pwr_row1), make_pwr_btn(tr("Log Out"), "Log Out of Session", "system-log-out-symbolic", 1), TRUE, TRUE, 0);
			GtkWidget* pwr_row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
			gtk_box_set_homogeneous(GTK_BOX(pwr_row2), TRUE);
			gtk_box_pack_start(GTK_BOX(pwr_row2), make_pwr_btn(tr("Restart"), "Restart System", "system-reboot-symbolic", 3), TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(pwr_row2), make_pwr_btn(tr("Shut Down"), "Shut Down System", "system-shutdown-symbolic", 4), TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), pwr_row1, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pvb), pwr_row2, FALSE, FALSE, 0);
			GtkWidget* bpop = make_panel_popup_window(pvb);
			g_object_set_data_full(G_OBJECT(pr->bat_btn), "bpop", bpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_object_set_data(G_OBJECT(bpop), "pm_stat", pm_stat);
			g_object_set_data(G_OBJECT(bpop), "pm_cb", pm_cb);
			g_signal_connect(pm_cb, "notify::popup-shown", G_CALLBACK((+[](GObject* obj, GParamSpec*, gpointer d) {
				gboolean shown = FALSE;
				g_object_get(obj, "popup-shown", &shown, nullptr);
				g_object_set_data(G_OBJECT(d), "ctx_menu_open", shown ? GINT_TO_POINTER(1) : nullptr);
				if (!shown && GTK_IS_WINDOW(d) && gtk_widget_get_visible(GTK_WIDGET(d))) gtk_window_present(GTK_WINDOW(d));
			})), bpop);
			g_object_set_data(G_OBJECT(bpop), "br_scale", br_sc);
			g_object_set_data(G_OBJECT(bpop), "br_label", br_lbl);
			g_object_set_data(G_OBJECT(bpop), "nl_scale", nl_sc);
			g_object_set_data(G_OBJECT(bpop), "nl_label", nl_lbl);
			g_object_set_data(G_OBJECT(bpop), "bp_chk", bp_chk);
			g_object_set_data(G_OBJECT(bpop), "bp_full_chk", bp_full_chk);
			g_object_set_data(G_OBJECT(bpop), "slp_chk", slp_chk);
			g_object_set_data(G_OBJECT(bpop), "slp_spin", slp_spin);
			g_object_set_data(G_OBJECT(bpop), "tp_chk", tp_chk);
			g_object_set_data(G_OBJECT(bpop), "inh_box", inh_box);
			g_signal_connect(pr->bat_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				if (GtkWidget* ps = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "pm_stat"))) {
					std::string st = format_power_status_line();
					gtk_label_set_text(GTK_LABEL(ps), st.c_str());
				}
				if (GtkWidget* pcb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "pm_cb")); pcb && g_panel) {
					std::string gov, epp, prof;
					std::ifstream fg("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"); std::getline(fg, gov);
					std::ifstream fe("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"); std::getline(fe, epp);
					std::ifstream fp("/sys/firmware/acpi/platform_profile"); std::getline(fp, prof);
					std::string det = g_panel->cfg.power_mode;
					if (!prof.empty()) {
						if (prof == "performance") det = "performance";
						else if (prof == "low-power") det = "power-saver";
						else det = "balanced";
					} else if (!epp.empty()) {
						if (epp == "performance") det = "performance";
						else if (epp == "power" || epp == "balance_power") det = "power-saver";
						else det = "balanced";
					} else if (!gov.empty()) {
						if (gov == "performance") det = "performance";
						else if (gov == "powersave") det = "power-saver";
						else det = "balanced";
					}
					if (det != "performance" && g_panel->cfg.power_mode != "performance") g_panel->cfg.power_mode = det;
					const std::string& eff_pm = g_panel->cfg.power_mode;
					int want_i = (eff_pm == "power-saver") ? 0 : (eff_pm == "performance" ? 2 : 1);
					g_object_set_data(G_OBJECT(pcb), "reverting", GINT_TO_POINTER(1));
					gtk_combo_box_set_active(GTK_COMBO_BOX(pcb), want_i);
					g_object_set_data(G_OBJECT(pcb), "reverting", nullptr);
				}
				if (g_panel) {
					if (GtkWidget* nls = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "nl_scale")))
						gtk_range_set_value(GTK_RANGE(nls), 100 - g_panel->cfg.night_light_pct);
					if (GtkWidget* bpc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "bp_chk")))
						gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bpc), g_panel->cfg.show_battery_pct);
					if (GtkWidget* bpfc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "bp_full_chk"))) {
						gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bpfc), g_panel->cfg.hide_battery_pct_when_full);
						gtk_widget_set_sensitive(bpfc, g_panel->cfg.show_battery_pct);
					}
					if (GtkWidget* sck = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "slp_chk"))) {
						bool allow_s = !is_sleep_inhibited();
						gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sck), g_panel->cfg.auto_sleep_enabled);
						gtk_widget_set_sensitive(sck, allow_s);
						if (GtkWidget* ssp = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "slp_spin"))) {
							gtk_spin_button_set_value(GTK_SPIN_BUTTON(ssp), g_panel->cfg.auto_sleep_mins);
							gtk_widget_set_sensitive(ssp, allow_s && g_panel->cfg.auto_sleep_enabled);
						}
					}
				}
				if (GtkWidget* ib = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "inh_box"))) {
					GList* ch = gtk_container_get_children(GTK_CONTAINER(ib));
					for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
					g_list_free(ch);
					if (!is_sleep_inhibited()) { gtk_widget_hide(ib); }
					else {
						GtkWidget* hdr = gtk_label_new(nullptr);
						gtk_label_set_markup(GTK_LABEL(hdr), "<small><b>Sleep Inhibited By:</b></small>");
						gtk_widget_set_halign(hdr, GTK_ALIGN_START);
						gtk_box_pack_start(GTK_BOX(ib), hdr, FALSE, FALSE, 0);
						std::unordered_set<std::string> seen_inh;
						auto add_inh = [&](const std::string& raw_a, const std::string& rsn) {
							std::string bn = format_inhibit_app_name(raw_a);
							if (!seen_inh.insert(bn).second) return;
							std::string txt = "• " + bn + (rsn.empty() ? "" : (" (" + rsn + ")"));
							GtkWidget* l = gtk_label_new(txt.c_str());
							gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
							gtk_label_set_max_width_chars(GTK_LABEL(l), 28);
							gtk_widget_set_halign(l, GTK_ALIGN_START);
							gtk_widget_set_margin_start(l, 6);
							gtk_widget_set_tooltip_text(l, (raw_a + (rsn.empty() ? "" : (" — " + rsn))).c_str());
							gtk_box_pack_start(GTK_BOX(ib), l, FALSE, FALSE, 0);
						};
						if (g_presentation_mode) add_inh("Presentation Mode", "Manual");
						if (g_panel && g_panel->cfg.power_mode == "performance") add_inh("Game Mode", "Performance Profile");
						for (const auto& kv : g_dbus_inhibits) add_inh(kv.second.app, kv.second.reason);
						gtk_widget_show_all(ib);
					}
				}
				if (GtkWidget* tc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "tp_chk"))) {
					guint tid = g_signal_lookup("toggled", GTK_TYPE_TOGGLE_BUTTON);
					g_signal_handlers_block_matched(tc, G_SIGNAL_MATCH_ID, tid, 0, nullptr, nullptr, nullptr);
					gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tc), g_panel ? g_panel->cfg.touchpad_enabled : TRUE);
					g_signal_handlers_unblock_matched(tc, G_SIGNAL_MATCH_ID, tid, 0, nullptr, nullptr, nullptr);
				}
				int cur = query_brightness_percent();
				if (cur >= 0) {
					if (GtkWidget* lb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "br_label"))) {
						gtk_label_set_text(GTK_LABEL(lb), ("Brightness: " + std::to_string(cur) + "%").c_str());
						if (GtkWidget* sc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "br_scale"))) {
							g_signal_handlers_block_matched(sc, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, lb);
							gtk_range_set_value(GTK_RANGE(sc), cur);
							g_signal_handlers_unblock_matched(sc, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, lb);
						}
					}
				}
				toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d));
			})), bpop);
			gtk_widget_add_events(pr->bat_btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(pr->bat_btn, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
				auto* p = static_cast<PanelRuntime*>(d);
				int delta = (ev->direction == GDK_SCROLL_UP || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y < 0)) ? 5
				          : (ev->direction == GDK_SCROLL_DOWN || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y > 0)) ? -5 : 0;
				if (delta == 0) return FALSE;
				int cur = (p && p->cfg.brightness_pct >= 5) ? p->cfg.brightness_pct : query_brightness_percent();
				int nxt = std::clamp((cur < 0 ? 100 : cur) + delta, 5, 100);
				set_brightness_percent(nxt);
				if (p) {
					p->cfg.brightness_pct = nxt;
					p->cfg.save();
					if (GtkWidget* bp = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(p->bat_btn), "bpop")); bp && gtk_widget_get_visible(bp)) {
						if (GtkWidget* sc = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(bp), "br_scale")))
							gtk_range_set_value(GTK_RANGE(sc), nxt);
					}
					if (p->app) show_desktop_osd(p->app, "Brightness: " + std::to_string(nxt) + "%");
				}
				return TRUE;
			})), pr);
			update_battery_button(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->bat_btn, FALSE, FALSE, 0);
		} else if (item.id == "screenshot") {
			GtkWidget* sb = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(sb), GTK_RELIEF_NONE);
			GtkWidget* simg = gtk_image_new_from_icon_name("camera-photo-symbolic", GTK_ICON_SIZE_MENU);
			gtk_image_set_pixel_size(GTK_IMAGE(simg), std::clamp(pr->cfg.size - 14, 16, 40));
			gtk_container_add(GTK_CONTAINER(sb), simg);
			gtk_widget_set_tooltip_text(sb, "Take Screenshot (Print Screen • Right-click for options)");
			g_signal_connect(sb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				static guint64 last_sc_us = 0;
				guint64 now_us = g_get_monotonic_time();
				if (now_us - last_sc_us < 400000ULL) return;
				last_sc_us = now_us;
				g_timeout_add(120, +[](gpointer) -> gboolean { take_desktop_screenshot(false); return G_SOURCE_REMOVE; }, nullptr);
			})), nullptr);
			gtk_widget_add_events(sb, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(sb, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
				GtkWidget* m = create_self_unreffing_menu();
				auto start_shot_timer = +[](int delay_sec, bool win_only) {
					if (g_shot_cd_tid != 0) { g_source_remove(g_shot_cd_tid); g_shot_cd_tid = 0; }
					if (delay_sec <= 0) {
						g_timeout_add(240, +[](gpointer d) -> gboolean { take_desktop_screenshot(GPOINTER_TO_INT(d) != 0); return G_SOURCE_REMOVE; }, GINT_TO_POINTER(win_only ? 1 : 0));
						return;
					}
					struct ShotCd { int rem; bool win; guint* tid; };
					auto* sc = new ShotCd{delay_sec, win_only, &g_shot_cd_tid};
					if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "Screenshot in " + std::to_string(delay_sec) + "s...");
					g_shot_cd_tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 1000, +[](gpointer d) -> gboolean {
						auto* c = static_cast<ShotCd*>(d);
						if (--c->rem > 0) {
							if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "Screenshot in " + std::to_string(c->rem) + "s...");
							return G_SOURCE_CONTINUE;
						}
						*c->tid = 0;
						if (g_panel && g_panel->app) show_desktop_osd(g_panel->app, "");
						g_timeout_add(240, +[](gpointer wd) -> gboolean { take_desktop_screenshot(GPOINTER_TO_INT(wd) != 0); return G_SOURCE_REMOVE; }, GINT_TO_POINTER(c->win ? 1 : 0));
						return G_SOURCE_REMOVE;
					}, sc, [](gpointer d) { delete static_cast<ShotCd*>(d); });
				};
				auto add_shot_opt = [&](const char* lbl, int sec, bool win_only) {
					GtkWidget* it = make_panel_mnem_item(m, lbl);
					struct Opt { void (*fn)(int, bool); int s; bool w; };
					auto* o = new Opt{start_shot_timer, sec, win_only};
					g_signal_connect_data(it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<Opt*>(d); x->fn(x->s, x->w);
					})), o, [](gpointer d, GClosure*) { delete static_cast<Opt*>(d); }, static_cast<GConnectFlags>(0));
					gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
				};
				add_shot_opt("Capture Full Screen (Print)", 0, false);
				add_shot_opt("Capture Active Window (Alt+Print)", 0, true);
				GtkWidget* reg_it = gtk_menu_item_new_with_label(tr("Capture Selected Area (Region)"));
				g_signal_connect(reg_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
					g_timeout_add(240, +[](gpointer) -> gboolean { take_region_screenshot(); return G_SOURCE_REMOVE; }, nullptr);
				})), nullptr);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), reg_it);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
				add_shot_opt("Full Screen in 3 Seconds", 3, false);
				add_shot_opt("Full Screen in 5 Seconds", 5, false);
				add_shot_opt("Full Screen in 10 Seconds", 10, false);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
				add_shot_opt("Active Window in 3 Seconds", 3, true);
				add_shot_opt("Active Window in 5 Seconds", 5, true);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
				GtkWidget* o_it = make_panel_mnem_item(m, "Open Pictures/Screenshot Folder");
				g_signal_connect(o_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
					const char* pic = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
					const char* hm = std::getenv("HOME");
					fs::path dir = (pic && *pic) ? (fs::path(pic) / "Screenshot") : (fs::path(hm ? hm : "/tmp") / "Pictures/Screenshot");
					std::error_code ec; fs::create_directories(dir, ec);
					open_new_window_for_path(dir.string());
				})), nullptr);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), o_it);
				gtk_widget_show_all(m); safe_popup_menu_at_pointer(m, ev);
				return TRUE;
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(pr->box), sb, FALSE, FALSE, 0);
		} else if (item.id == "clock") {
			GtkWidget* cb = gtk_button_new();
			pr->clock_btn = cb;
			gtk_button_set_relief(GTK_BUTTON(cb), GTK_RELIEF_NONE);
			gtk_style_context_add_class(gtk_widget_get_style_context(cb), "tpp-clock-btn");
			GtkWidget* da = gtk_drawing_area_new();
			int tf0 = user_time_format_ref();
			bool has_sec0 = (tf0 == 2 || tf0 == 3);
			int ch = std::max(20, pr->cfg.size - 4);
			double dh0 = std::clamp(static_cast<double>(ch - 2), 16.0, 46.0);
			double dw0 = static_cast<int>(dh0 * 0.56 + 0.5);
			double gap0 = std::max(3.0, dw0 * 0.28);
			double sec_w0 = has_sec0 ? (gap0 * 1.4 + (dw0 + gap0) * 2.0) : 0.0;
			int base_w = static_cast<int>(4.0 + (dw0 + gap0) * 2.0 + gap0 * 1.5 + (dw0 + gap0) * 2.0 + sec_w0 + gap0 * 0.5 + (pr->cfg.clock_24h ? 0.0 : (dw0 + gap0 * 1.5)) + 8.0);
			int date_extra_w = static_cast<int>(dh0 * 3.4 + 8.0);
			gtk_widget_set_size_request(da, vert ? pr->cfg.size - 4 : (pr->cfg.show_date ? base_w + date_extra_w : base_w), vert ? (pr->cfg.show_date ? 58 : 44) : ch);
			g_signal_connect(da, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer dptr) -> gboolean {
				auto* p = static_cast<PanelRuntime*>(dptr);
				time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
				int tf = user_time_format_ref();
				bool is24 = (tf == 1 || tf == 3) || (tf == 0 && p && p->cfg.clock_24h);
				bool show_sec = (tf == 2 || tf == 3);
				int hr = is24 ? tb.tm_hour : (tb.tm_hour % 12 == 0 ? 12 : tb.tm_hour % 12);
				int d[6] = {hr / 10, hr % 10, tb.tm_min / 10, tb.tm_min % 10, tb.tm_sec / 10, tb.tm_sec % 10};
				GdkRGBA fg{0.9, 0.95, 1.0, 1.0};
				gtk_style_context_lookup_color(gtk_widget_get_style_context(w), "theme_fg_color", &fg);
				bool is_v = (p && (p->cfg.position == "left" || p->cfg.position == "right"));
				if (p && !p->cfg.led_font) {
					char tbuf[64];
					std::strftime(tbuf, sizeof(tbuf), is24 ? (show_sec ? "%H:%M:%S" : "%H:%M") : (show_sec ? "%I:%M:%S %p" : "%I:%M %p"), &tb);
					std::string cstr = tbuf;
					if (!is24 && cstr.size() > 1 && cstr[0] == '0') cstr.erase(0, 1);
					if (p->cfg.show_date) cstr += (is_v ? "\n" : "  ") + format_panel_date_str(tb, is24);
					PangoLayout* pl = gtk_widget_create_pango_layout(w, cstr.c_str());
					if (is_v) pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER);
					int tw = 0, th = 0; pango_layout_get_pixel_size(pl, &tw, &th);
					int cur_w = 0, cur_h = 0; gtk_widget_get_size_request(w, &cur_w, &cur_h);
					int want_w = is_v ? (p->cfg.size - 4) : (tw + 8);
					if (std::abs(want_w - cur_w) > 2) gtk_widget_set_size_request(w, want_w, cur_h > 0 ? cur_h : (p->cfg.size - 4));
					cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
					cairo_move_to(cr, std::max(2.0, (gtk_widget_get_allocated_width(w) - tw) * 0.5), std::max(1.0, (gtk_widget_get_allocated_height(w) - th) * 0.5));
					pango_cairo_show_layout(cr, pl); g_object_unref(pl);
					return FALSE;
				}
				int ah = gtk_widget_get_allocated_height(w);
				double ox = is_v ? std::max(2.0, (gtk_widget_get_allocated_width(w) - 19.0) * 0.5) : 2.0;
				double oy = is_v ? 3.0 : std::max(2.0, (ah - 18.0) * 0.5);
				if (is_v) {
					draw_7seg_digit(cr, ox, oy, 8, 14, d[0], fg, !is24 && d[0] == 0); draw_7seg_digit(cr, ox+11, oy, 8, 14, d[1], fg);
					draw_7seg_digit(cr, ox, oy+18, 8, 14, d[2], fg); draw_7seg_digit(cr, ox+11, oy+18, 8, 14, d[3], fg);
				} else {
					int psz = p ? p->cfg.size : 34;
					double dh = std::clamp(static_cast<double>(psz - 6), 16.0, 46.0), dw = static_cast<int>(dh * 0.56 + 0.5), gap = std::max(3.0, dw * 0.28);
					oy = std::max(1.0, (ah - dh) * 0.5);
					double x = ox;
					auto put_dig = [&](int dv, double g_after) {
						if (dv == 1) x += draw_7seg_slim_one(cr, x, oy, dh, fg) + g_after;
						else { draw_7seg_digit(cr, x, oy, dw, dh, dv, fg); x += dw + g_after; }
					};
					if (is24 || d[0] != 0) put_dig(d[0], gap);
					put_dig(d[1], gap * 1.1);
					cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
					cairo_arc(cr, x + 1.0, oy + dh * 0.32, std::max(1.4, dh * 0.075), 0, 6.283);
					cairo_arc(cr, x + 1.0, oy + dh * 0.68, std::max(1.4, dh * 0.075), 0, 6.283); cairo_fill(cr);
					x += gap * 1.4;
					put_dig(d[2], gap);
					if (show_sec) {
						put_dig(d[3], gap * 1.1);
						cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.95);
						cairo_arc(cr, x + 1.0, oy + dh * 0.32, std::max(1.4, dh * 0.075), 0, 6.283);
						cairo_arc(cr, x + 1.0, oy + dh * 0.68, std::max(1.4, dh * 0.075), 0, 6.283); cairo_fill(cr);
						x += gap * 1.4;
						put_dig(d[4], gap);
						put_dig(d[5], gap * 1.5);
					} else {
						put_dig(d[3], gap * 1.5);
					}
					double text_x = x;
					if (!is24) {
						draw_7seg_digit(cr, x, oy, dw, dh, (tb.tm_hour >= 12) ? 11 : 10, fg);
						text_x = x + dw + 2.0;
					}
					if (p && p->cfg.show_date) {
						std::string dstr = format_panel_date_str(tb, is24); const char* dbuf = dstr.c_str();
						double fsz = std::clamp(dh * 0.45, 13.0, 20.0);
						cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
						cairo_set_font_size(cr, fsz);
						cairo_text_extents_t ext{};
						cairo_text_extents(cr, dbuf, &ext);
						double ty = oy + (dh - ext.height) * 0.5 - ext.y_bearing;
						int need_w = static_cast<int>(text_x + ext.x_advance + 6.0);
						int cur_w = 0, cur_h = 0;
						gtk_widget_get_size_request(w, &cur_w, &cur_h);
						if (std::abs(need_w - cur_w) > 2 && need_w < 320)
							gtk_widget_set_size_request(w, need_w, cur_h > 0 ? cur_h : (psz - 4));
						cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.92);
						cairo_move_to(cr, text_x, ty); cairo_show_text(cr, dbuf);
					} else {
						int need_w = static_cast<int>(text_x + 1.0);
						int cur_w = 0, cur_h = 0;
						gtk_widget_get_size_request(w, &cur_w, &cur_h);
						if (need_w != cur_w && need_w > 20 && need_w < 240) {
							gtk_widget_set_size_request(w, need_w, cur_h > 0 ? cur_h : (psz - 4));
							gtk_widget_queue_resize(w);
						}
					}
				}
				return FALSE;
			})), pr);
			pr->clock_lbl = da;
			GtkWidget* chb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
			GtkWidget* c_badge = gtk_label_new(nullptr);
			gtk_widget_set_no_show_all(c_badge, TRUE);
			g_object_set_data(G_OBJECT(cb), "clk_sm_badge", c_badge);
			gtk_box_pack_start(GTK_BOX(chb), da, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(chb), c_badge, FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(cb), chb);
			gtk_widget_add_events(cb, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(cb, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
					auto* rt = static_cast<PanelRuntime*>(d);
					show_datetime_settings_dialog(rt && rt->win ? GTK_WINDOW(rt->win) : nullptr);
					return TRUE;
				}
				return FALSE;
			})), pr);
			g_signal_connect(cb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer) {
				GtkWidget* cpop = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "cpop"));
				GtkWidget* cal = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "ccal"));
				if (!cpop) {
					GtkWidget* cvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
					gtk_container_set_border_width(GTK_CONTAINER(cvb), 8);
					cal = gtk_calendar_new();
					GtkWidget* crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
					GtkWidget* today_b = gtk_button_new_with_label("Today");
					g_signal_connect(today_b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
						time_t n = time(nullptr); struct tm t{}; localtime_r(&n, &t);
						gtk_calendar_select_month(GTK_CALENDAR(d), t.tm_mon, t.tm_year + 1900);
						gtk_calendar_select_day(GTK_CALENDAR(d), t.tm_mday);
					}), cal);
					GtkWidget* dtset_b = gtk_button_new_with_label("Date & Time Settings...");
					g_signal_connect(dtset_b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer) {
						close_active_panel_popup();
						show_datetime_settings_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
					}), nullptr);
					gtk_box_pack_start(GTK_BOX(crow), today_b, FALSE, FALSE, 0);
					gtk_box_pack_end(GTK_BOX(crow), dtset_b, FALSE, FALSE, 0);
					gtk_box_pack_start(GTK_BOX(cvb), cal, FALSE, FALSE, 0);
					gtk_box_pack_start(GTK_BOX(cvb), crow, FALSE, FALSE, 0);
					cpop = make_panel_popup_window(cvb);
					g_object_set_data(G_OBJECT(b), "ccal", cal);
					g_object_set_data_full(G_OBJECT(b), "cpop", cpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
				}
				if (cal && GTK_IS_CALENDAR(cal)) {
					time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
					gtk_calendar_select_month(GTK_CALENDAR(cal), tb.tm_mon, tb.tm_year + 1900);
					gtk_calendar_select_day(GTK_CALENDAR(cal), tb.tm_mday);
				}
				toggle_panel_popup_window(GTK_WIDGET(b), cpop);
			})), nullptr);
			gtk_box_pack_start(GTK_BOX(pr->box), cb, FALSE, FALSE, 2);
		}
	}
	{
		GtkWidget* cb_btn = gtk_button_new();
		gtk_button_set_relief(GTK_BUTTON(cb_btn), GTK_RELIEF_NONE);
		GtkWidget* cb_ico = gtk_image_new_from_icon_name("edit-paste-symbolic", GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(cb_ico), std::clamp(pr->cfg.size - 14, 16, 40));
		gtk_widget_show(cb_ico);
		gtk_container_add(GTK_CONTAINER(cb_btn), cb_ico);
		gtk_widget_set_tooltip_text(cb_btn, "Clipboard History");
		g_signal_connect(cb_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer) {
			clipboard_service::show_popup_menu(GTK_WIDGET(b), nullptr);
		})), nullptr);
		clipboard_service::attach_panel_button(cb_btn);
		gtk_box_pack_start(GTK_BOX(pr->box), cb_btn, FALSE, FALSE, 0);

	}
	if (pr->cfg.win11_style && !vert) {
		gtk_box_pack_start(GTK_BOX(pr->box), gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), TRUE, TRUE, 0);
	}
	if (pr->clock_btn) {
		time_t nt = time(nullptr); struct tm tb{}; localtime_r(&nt, &tb);
		pr->last_clock_min = tb.tm_min;
		update_clock_tooltip(pr, tb);
	}
	gtk_widget_show_all(pr->win);
	g_idle_add(+[](gpointer d)->gboolean{ if(g_panel && g_panel == d) refresh_window_buttons(g_panel, true); return G_SOURCE_REMOVE; }, pr);
	refresh_window_buttons(pr, true);
	unity_service::set_task_box(pr->task_box);
	unity_service::refresh_task_buttons_visuals();
	apply_panel_geometry(pr);
	if (preserved_tray) {
		g_object_unref(preserved_tray);
	}
	if (!pr->tray_box && pr->tray_owner != None) {
		if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
			Display* dpy = gdk_x11_display_get_xdisplay(gd);
			char tatom[64]; std::snprintf(tatom, sizeof(tatom), "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
			Atom at = XInternAtom(dpy, tatom, False);
			if (XGetSelectionOwner(dpy, at) == pr->tray_owner) XSetSelectionOwner(dpy, at, None, CurrentTime);
			XFlush(dpy);
		}
		pr->tray_owner = None;
	} else if (pr->tray_box && pr->tray_owner == None && gtk_widget_get_realized(pr->win)) {
		claim_system_tray(pr);
	}
	if (!pr->bat_btn) {
		g_presentation_mode = false;
		apply_auto_sleep_dpms(false, pr->cfg.auto_sleep_mins);
		if (pr->cfg.night_light_pct < 100) apply_night_light_pct(100);
	}
}

static void claim_system_tray(PanelRuntime* pr) {
	if (!pr || !pr->win || !pr->tray_box || pr->tray_owner != None) return;
	GdkWindow* gw = gtk_widget_get_window(pr->win);
	if (!gw || !GDK_IS_X11_WINDOW(gw)) return;
	Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
	char tray_atom_name[64];
	std::snprintf(tray_atom_name, sizeof(tray_atom_name), "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
	Atom a_tray = XInternAtom(dpy, tray_atom_name, False);
	if (pr->cfg.mode == "always" || XGetSelectionOwner(dpy, a_tray) == None) {
		pr->tray_owner = gdk_x11_window_get_xid(gw);
		long orient = (pr->cfg.position == "left" || pr->cfg.position == "right") ? 1 : 0;
		XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&orient), 1);
		GdkVisual* gvis = gdk_window_get_visual(gw);
		VisualID vid = gvis ? XVisualIDFromVisual(gdk_x11_visual_get_xvisual(gvis)) : XVisualIDFromVisual(DefaultVisual(dpy, DefaultScreen(dpy)));
		XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_VISUAL", False), XA_VISUALID, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&vid), 1);
		unsigned long colors[12] = {65535,65535,65535, 65535,0,0, 0,65535,0, 65535,65535,0};
		XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_COLORS", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(colors), 12);
		XSetSelectionOwner(dpy, a_tray, pr->tray_owner, CurrentTime);
		XSync(dpy, False);
		XEvent mev{}; mev.xclient.type = ClientMessage; mev.xclient.window = DefaultRootWindow(dpy);
		mev.xclient.message_type = XInternAtom(dpy, "MANAGER", False); mev.xclient.format = 32;
		mev.xclient.data.l[0] = CurrentTime; mev.xclient.data.l[1] = a_tray; mev.xclient.data.l[2] = pr->tray_owner;
		XSendEvent(dpy, DefaultRootWindow(dpy), False, StructureNotifyMask, &mev);
		gdk_window_remove_filter(gw, x11_tray_filter, pr);
		gdk_window_add_filter(gw, x11_tray_filter, pr);
		apply_panel_geometry(pr);
	}
}

static void schedule_panel_autohide_check(PanelRuntime* p) {
	if (!p || !p->win || !p->cfg.autohide) return;
	if (p->hide_timer) g_source_remove(p->hide_timer);
	p->hide_timer = g_timeout_add(450, +[](gpointer x) -> gboolean {
		auto* rt = static_cast<PanelRuntime*>(x);
		if (!rt || !rt->win || !rt->cfg.autohide) { if (rt) rt->hide_timer = 0; return G_SOURCE_REMOVE; }
		if ((g_active_panel_popup && gtk_widget_get_visible(g_active_panel_popup)) || gtk_grab_get_current() != nullptr)
			return G_SOURCE_CONTINUE;
		GdkWindow* gw = gtk_widget_get_window(rt->win);
		GdkDisplay* gd = gw ? gdk_window_get_display(gw) : nullptr;
		GdkSeat* seat = gd ? gdk_display_get_default_seat(gd) : nullptr;
		GdkDevice* ptr = seat ? gdk_seat_get_pointer(seat) : nullptr;
		if (gw && ptr) {
			gint px = 0, py = 0;
			gdk_window_get_device_position(gw, ptr, &px, &py, nullptr);
			if (px >= 0 && py >= 0 && px < gtk_widget_get_allocated_width(rt->win) && py < gtk_widget_get_allocated_height(rt->win)) {
				rt->hide_timer = 0; return G_SOURCE_REMOVE;
			}
		}
		rt->hide_timer = 0;
		rt->hidden_now = true; apply_panel_geometry(rt);
		return G_SOURCE_REMOVE;
	}, p);
}

void init_desktop_panel(AppState* app, const std::string& cli_panel_mode, bool safe_mode) {
	if (g_inhibit_pid != 0) { kill(g_inhibit_pid, SIGTERM); g_spawn_close_pid(g_inhibit_pid); g_inhibit_pid = 0; }
	g_presentation_mode = false;
	g_dbus_inhibits.clear();
	if (!app || !app->desktop_mode || g_panel) return;
	DesktopPanelConfig cfg;
	cfg.safe_mode = safe_mode;
	if (safe_mode) {
		cfg.plugins = DesktopPanelConfig::default_plugins();
		cfg.quick_apps = {
			"Computer;computer;thunarcpp -driveview",
			"Thunar++;system-file-manager;thunarcpp",
			"Terminal;utilities-terminal;" + detect_default_terminal_cmd(),
			default_web_browser_spec()
		};
	} else cfg.load();
	if (cli_panel_mode == "auto") cfg.mode = "auto";
	else if (cli_panel_mode == "override" || cli_panel_mode == "always") cfg.mode = "always";
	else if (cli_panel_mode == "off" || cli_panel_mode == "never") cfg.mode = "never";
	if (cfg.mode == "never" || (cfg.mode == "auto" && is_external_panel_running())) return;
	if (cfg.mode == "always") stop_external_panels();
	auto* pr = new PanelRuntime();
	pr->app = app;
	pr->cfg = std::move(cfg);
	g_panel = pr;
	pr->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	if (GdkScreen* scr = gtk_widget_get_screen(pr->win)) {
		if (gdk_screen_is_composited(scr)) {
			if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) gtk_widget_set_visual(pr->win, rgba);
		} else if (GdkVisual* sysv = gdk_screen_get_system_visual(scr)) {
			gtk_widget_set_visual(pr->win, sysv);
		}
	}

	gtk_window_set_gravity(GTK_WINDOW(pr->win), GDK_GRAVITY_STATIC);
	gtk_window_set_type_hint(GTK_WINDOW(pr->win), GDK_WINDOW_TYPE_HINT_DOCK);
	gtk_window_set_keep_above(GTK_WINDOW(pr->win), FALSE);
	gtk_window_set_decorated(GTK_WINDOW(pr->win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pr->win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(pr->win), TRUE);
	gtk_window_stick(GTK_WINDOW(pr->win));
	gtk_style_context_add_class(gtk_widget_get_style_context(pr->win), "tpp-panel");
	static bool panel_css_added = false;
	if (!panel_css_added) {
		panel_css_added = true;
		GtkCssProvider* pcss = gtk_css_provider_new();
		gtk_css_provider_load_from_data(pcss, ".tpp-panel button.tpp-show-desk { min-width: 4px; min-height: 4px; padding: 0; margin: 0; border-radius: 0; } .tpp-panel button.tpp-clock-btn { padding-top: 0; padding-bottom: 0; } .tpp-panel.tpp-lowres label { font-size: 10.5px; } .tpp-panel.tpp-lowres button { padding-left: 3px; padding-right: 3px; } .tpp-panel button.tpp-dnd-guide { border-left: 3px solid #4cc2ff; background-color: rgba(76, 194, 255, 0.24); } .tpp-panel button.tpp-task-btn { border: 1px solid transparent; } .tpp-panel list > row { border-radius: 4px; transition: background-color 80ms ease; } .tpp-panel list > row:hover, .tpp-panel list > row.tpp-row-hover { background-image: none; background-color: rgba(53, 132, 228, 0.28); } .tpp-panel list > row.tpp-android-row, .tpp-panel list > row.tpp-android-row:hover, .tpp-panel list > row.tpp-android-row.tpp-row-hover { background-image: none; background-color: transparent; } .tpp-panel list > row.tpp-android-row button:hover { background-image: none; background-color: rgba(53, 132, 228, 0.34); border-radius: 8px; } .tpp-panel button.tpp-task-urgent { background-color: rgba(245, 166, 35, 0.30); border-color: rgba(245, 166, 35, 0.85); box-shadow: inset 0 -2px 0 #f5a623; } .tpp-panel button.tpp-task-active { background-color: rgba(53, 132, 228, 0.22); border-color: rgba(53, 132, 228, 0.65); box-shadow: inset 0 -2px 0 #3584e4; } .tpp-panel button.tpp-ws-cell, .tpp-panel.w11-panel button.tpp-ws-cell { min-width: 18px; min-height: 12px; padding: 0 4px; margin: 0; font-size: 9.5px; border-radius: 3px; border: 1px solid rgba(128,128,128,0.40); opacity: 0.78; } .tpp-panel button.tpp-ws-cell.tpp-ws-active, .tpp-panel.w11-panel button.tpp-ws-cell.tpp-ws-active { background-image: none; background-color: #1e78d6; color: #ffffff; border-color: #7cc4ff; border-bottom: 2px solid #ffffff; font-weight: bold; opacity: 1.0; }", -1, nullptr);
		gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(pcss), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
		g_object_unref(pcss);
	}
	gtk_widget_add_events(pr->win, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
	pr->hidden_now = pr->cfg.autohide;
	gtk_widget_add_events(pr->win, GDK_POINTER_MOTION_MASK);
	struct PanelEdgePeek { guint tid = 0; guint watch_tid = 0; bool peeking = false; };
	auto* edge_pk = new PanelEdgePeek();
	g_object_set_data_full(G_OBJECT(pr->win), "edge_peek", edge_pk, [](gpointer d) {
		auto* c = static_cast<PanelEdgePeek*>(d);
		if (c->tid != 0) g_source_remove(c->tid);
		if (c->watch_tid != 0) g_source_remove(c->watch_tid);
		delete c;
	});
	auto check_edge_peek = +[](GtkWidget* w, double ex, double ey, PanelRuntime* p) {
		auto* c = static_cast<PanelEdgePeek*>(g_object_get_data(G_OBJECT(w), "edge_peek"));
		if (!c || !p) return;
		bool has_sd = false;
		for (const auto& it : p->cfg.plugins) if (it.id == "show_desktop" && it.enabled) { has_sd = true; break; }
		int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
		bool vert = (p->cfg.position == "left" || p->cfg.position == "right");
		bool in_zone = has_sd && p->cfg.peek_desktop_hover &&
		               (vert ? (ey >= ah - 10 && ey <= ah + 2) : (ex >= aw - 10 && ex <= aw + 2));
		auto ptr_in_strip = []() -> bool {
			if (!g_panel || !g_panel->win) return false;
			GdkDisplay* gd = gdk_display_get_default();
			GdkSeat* seat = gd ? gdk_display_get_default_seat(gd) : nullptr;
			GdkDevice* ptr = seat ? gdk_seat_get_pointer(seat) : nullptr;
			if (!ptr) return false;
			gint rx = 0, ry = 0; gdk_device_get_position(ptr, nullptr, &rx, &ry);
			int wx = 0, wy = 0; gtk_window_get_position(GTK_WINDOW(g_panel->win), &wx, &wy);
			int w = gtk_widget_get_allocated_width(g_panel->win), h = gtk_widget_get_allocated_height(g_panel->win);
			bool vp = (g_panel->cfg.position == "left" || g_panel->cfg.position == "right");
			return vp ? (rx >= wx - 2 && rx <= wx + w + 2 && ry >= wy + h - 14 && ry <= wy + h + 4)
			          : (rx >= wx + w - 14 && rx <= wx + w + 4 && ry >= wy - 2 && ry <= wy + h + 2);
		};
		if (in_zone || ptr_in_strip()) {
			if (!c->peeking && c->tid == 0) {
				c->tid = g_timeout_add(380, +[](gpointer ptr) -> gboolean {
					auto* x = static_cast<PanelEdgePeek*>(ptr);
					x->tid = 0;
					if (g_panel && g_panel->cfg.peek_desktop_hover && !x->peeking && !x11_is_showing_desktop()) {
						x->peeking = true;
						x11_toggle_show_desktop();
						if (x->watch_tid == 0) x->watch_tid = g_timeout_add(90, +[](gpointer wp) -> gboolean {
							auto* st = static_cast<PanelEdgePeek*>(wp);
							if (!st->peeking || !g_panel || !g_panel->win) { st->watch_tid = 0; return G_SOURCE_REMOVE; }
							GdkDisplay* gd = gdk_display_get_default();
							GdkSeat* seat = gd ? gdk_display_get_default_seat(gd) : nullptr;
							GdkDevice* dev = seat ? gdk_seat_get_pointer(seat) : nullptr;
							gint rx = -999, ry = -999; if (dev) gdk_device_get_position(dev, nullptr, &rx, &ry);
							int wx = 0, wy = 0; gtk_window_get_position(GTK_WINDOW(g_panel->win), &wx, &wy);
							int w = gtk_widget_get_allocated_width(g_panel->win), h = gtk_widget_get_allocated_height(g_panel->win);
							bool vp = (g_panel->cfg.position == "left" || g_panel->cfg.position == "right");
							bool inside = vp ? (rx >= wx - 2 && rx <= wx + w + 2 && ry >= wy + h - 14 && ry <= wy + h + 4)
							                 : (rx >= wx + w - 14 && rx <= wx + w + 4 && ry >= wy - 2 && ry <= wy + h + 2);
							if (!inside) { st->peeking = false; st->watch_tid = 0; if (x11_is_showing_desktop()) x11_toggle_show_desktop(); return G_SOURCE_REMOVE; }
							return G_SOURCE_CONTINUE;
						}, x);
					}
					return G_SOURCE_REMOVE;
				}, c);
			}
		} else {
			if (c->tid != 0) { g_source_remove(c->tid); c->tid = 0; }
			if (c->peeking) { c->peeking = false; if (x11_is_showing_desktop()) x11_toggle_show_desktop(); }
		}
	};
	g_object_set_data(G_OBJECT(pr->win), "edge_peek_fn", reinterpret_cast<gpointer>(+check_edge_peek));
	g_signal_connect(pr->win, "motion-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
		auto fn = reinterpret_cast<void(*)(GtkWidget*, double, double, PanelRuntime*)>(g_object_get_data(G_OBJECT(w), "edge_peek_fn"));
		if (fn) fn(w, ev->x, ev->y, static_cast<PanelRuntime*>(d));
		return FALSE;
	})), pr);
	g_signal_connect(pr->win, "enter-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventCrossing* ev, gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (p->hide_timer) { g_source_remove(p->hide_timer); p->hide_timer = 0; }
		if (p->cfg.autohide && p->hidden_now) { p->hidden_now = false; apply_panel_geometry(p); }
		auto fn = reinterpret_cast<void(*)(GtkWidget*, double, double, PanelRuntime*)>(g_object_get_data(G_OBJECT(w), "edge_peek_fn"));
		if (fn) fn(w, ev->x, ev->y, p);
		return FALSE;
	})), pr);
	g_signal_connect(pr->win, "leave-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventCrossing* ev, gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (ev->detail != GDK_NOTIFY_INFERIOR) {
			auto fn = reinterpret_cast<void(*)(GtkWidget*, double, double, PanelRuntime*)>(g_object_get_data(G_OBJECT(w), "edge_peek_fn"));
			if (fn) fn(w, -100.0, -100.0, p);
		}
		if (!p->cfg.autohide || ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
		int alloc_w = gtk_widget_get_allocated_width(w), alloc_h = gtk_widget_get_allocated_height(w);
		if (ev->x >= 0 && ev->y >= 0 && ev->x < alloc_w && ev->y < alloc_h) return FALSE;
		schedule_panel_autohide_check(p);
		return FALSE;
	})), pr);
	g_signal_connect(pr->win, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
			close_active_panel_popup();
			return FALSE;
		}
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
			auto* rt = static_cast<PanelRuntime*>(d);
			GtkWidget* m = create_self_unreffing_menu();
			GtkWidget* dp_it = make_panel_mnem_item(m, "Desktop Properties...");
			g_signal_connect(dp_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
				if (auto* a = static_cast<PanelRuntime*>(p)->app) show_desktop_properties_dialog(a);
			})), rt);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), dp_it);
			GtkWidget* pp_it = gtk_menu_item_new_with_label(tr("Panel Preferences..."));
			g_signal_connect(pp_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
				show_panel_preferences_dialog(static_cast<PanelRuntime*>(p)->app);
			})), rt);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), pp_it);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
			GtkWidget* sd_it = gtk_menu_item_new_with_label(tr("Show Desktop"));
			g_signal_connect(sd_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
				x11_toggle_show_desktop();
			})), nullptr);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), sd_it);
			GtkWidget* tm_it = gtk_menu_item_new_with_label(task_manager_service::menu_label().c_str());
			g_signal_connect(tm_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
				{ std::string warn; std::string cmd = task_manager_service::resolve_command(&warn); if (!warn.empty() && g_panel && g_panel->app) show_desktop_osd(g_panel->app, warn); spawn_detached_cmd(cmd); }
			})), nullptr);
			gtk_menu_shell_append(GTK_MENU_SHELL(m), tm_it);
			if (task_manager_service::monitors_enabled_ref()) {
				GtkWidget* pdm_it = make_panel_mnem_item(m, "Disk Activity Monitor...");
				g_signal_connect(pdm_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
					show_disk_monitor_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
				})), nullptr);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), pdm_it);
				GtkWidget* pnm_it = make_panel_mnem_item(m, "Network Activity Monitor...");
				g_signal_connect(pnm_it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
					show_network_monitor_dialog(g_panel && g_panel->win ? GTK_WINDOW(g_panel->win) : nullptr);
				})), nullptr);
				gtk_menu_shell_append(GTK_MENU_SHELL(m), pnm_it);
			}
			gtk_widget_show_all(m);
			safe_popup_menu_at_pointer(m, ev);
			return TRUE;
		}
		return FALSE;
	})), pr);
	animate_window_fade_in(pr->win);
	rebuild_panel_widgets(pr);
	claim_system_tray(pr);
	auto tick_fn = +[](gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (!p->win) return G_SOURCE_REMOVE;
		time_t now_t = time(nullptr); struct tm cur_tm{}; localtime_r(&now_t, &cur_tm);
		int cur_tf = user_time_format_ref();
		bool want_sec = (cur_tf == 2 || cur_tf == 3);
		int stamp = want_sec ? (cur_tm.tm_min * 60 + cur_tm.tm_sec) : cur_tm.tm_min;
		if (p->clock_lbl && stamp != p->last_clock_min) {
			p->last_clock_min = stamp;
			gtk_widget_queue_draw(p->clock_lbl);
			update_clock_tooltip(p, cur_tm);
		}
		static int slow_sync = 0;
		if (++slow_sync >= 5) { slow_sync = 0; update_battery_button(p); }
		update_network_button(p);
		update_sysmon_label(p);
		{ int tf = user_time_format_ref(); startmenu_service::is_24h_ref() = (tf == 1 || tf == 3) || (tf == 0 && p->cfg.clock_24h); }
		if (!startmenu_service::action_cb()) startmenu_service::action_cb() = [](const std::string& act) {
			if (act == "lock") show_desktop_lock_screen();
			else if (act == "sleep") { show_desktop_lock_screen(); g_timeout_add(250, +[](gpointer)->gboolean{ spawn_detached_cmd("systemctl suspend 2>/dev/null || loginctl suspend 2>/dev/null || zzz 2>/dev/null || pm-suspend"); return G_SOURCE_REMOVE; }, nullptr); }
			else if (act == "reboot") spawn_detached_cmd("systemctl reboot 2>/dev/null || loginctl reboot 2>/dev/null || reboot");
			else if (act == "poweroff") spawn_detached_cmd("systemctl poweroff 2>/dev/null || loginctl poweroff 2>/dev/null || poweroff");
		};
		startmenu_service::tick_1s();
		if (p->clock_btn) {
			if (GtkWidget* cbg = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(p->clock_btn), "clk_sm_badge"))) {
				bool has_cd = startmenu_service::cfg().enabled && (startmenu_service::countdown_run() || startmenu_service::countdown_sec() > 0);
				bool has_al = false;
				if (startmenu_service::cfg().enabled) for (const auto& a : startmenu_service::alarms()) if (a.enabled) { has_al = true; break; }
				if (has_cd || has_al) {
					int cs = startmenu_service::countdown_sec();
					char mb[96];
					if (has_cd) std::snprintf(mb, sizeof(mb), "<span foreground='#38bdf8' size='small' weight='bold'>⏳%02d:%02d</span>", cs / 60, cs % 60);
					else std::snprintf(mb, sizeof(mb), "<span foreground='#f59e0b' size='small' weight='bold'>⏰</span>");
					gtk_label_set_markup(GTK_LABEL(cbg), mb);
					gtk_widget_show(cbg);
				} else gtk_widget_hide(cbg);
			}
		}
		if (p->vol_btn && !g_pactl_sub_active.load()) {
			start_audio_event_watcher();
			update_volume_button(p, false);
		}
		if (!p->bat_btn) {
			/* battery/power plugin disabled */
		} else if (is_sleep_inhibited()) {
			g_last_x11_active_us = g_get_monotonic_time();
		} else if (p->cfg.auto_sleep_enabled) {
			guint64 now_us = g_get_monotonic_time();
			if (g_last_x11_active_us == 0) g_last_x11_active_us = now_us;
			static int prev_rx = -1, prev_ry = -1;
			static unsigned int prev_mask = 0;
			static char prev_keys[32] = {0};
			if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
				gdk_x11_display_error_trap_push(gd);
				Display* dpy = gdk_x11_display_get_xdisplay(gd);
				Window rr = None, cr = None;
				int rx = 0, ry = 0, wx = 0, wy = 0;
				unsigned int mask = 0;
				char keys[32] = {0};
				XQueryPointer(dpy, DefaultRootWindow(dpy), &rr, &cr, &rx, &ry, &wx, &wy, &mask);
				XQueryKeymap(dpy, keys);
				gdk_x11_display_error_trap_pop_ignored(gd);
				if (rx != prev_rx || ry != prev_ry || mask != prev_mask || std::memcmp(keys, prev_keys, 32) != 0) {
					prev_rx = rx; prev_ry = ry; prev_mask = mask;
					std::memcpy(prev_keys, keys, 32);
					g_last_x11_active_us = now_us;
				} else if ((now_us - g_last_x11_active_us) >= static_cast<guint64>(p->cfg.auto_sleep_mins) * 60000000ULL) {
					g_last_x11_active_us = now_us;
					show_desktop_lock_screen();
					g_timeout_add(300, +[](gpointer) -> gboolean {
						g_last_x11_active_us = g_get_monotonic_time();
						spawn_detached_cmd("systemctl suspend 2>/dev/null || loginctl suspend 2>/dev/null || zzz 2>/dev/null || pm-suspend");
						return G_SOURCE_REMOVE;
					}, nullptr);
				}
			}
		}
		return G_SOURCE_CONTINUE;
	};
	g_signal_connect_swapped(pr->win, "map-event", G_CALLBACK(apply_panel_geometry), pr);
	g_signal_connect_swapped(pr->win, "style-updated", G_CALLBACK(apply_panel_geometry), pr);
	g_signal_connect(pr->win, "style-updated", G_CALLBACK(+[](GtkWidget*, gpointer d) {
		g_timeout_add(80, +[](gpointer p) -> gboolean {
			if (g_panel && g_panel == p && g_panel->win) update_tray_colors_for_panel(g_panel);
			return G_SOURCE_REMOVE;
		}, d);
	}), pr);
	g_signal_connect(pr->win, "size-allocate", G_CALLBACK((+[](GtkWidget* w, GdkRectangle* al, gpointer d) {
		auto* rt = static_cast<PanelRuntime*>(d);
		if (!rt || !al || al->height <= 0 || al->width <= 0) return;
		GdkRectangle wa = get_panel_monitor_rect(rt->cfg);
		bool slide_sa = (rt->cfg.autohide && rt->hidden_now);
		auto [tx, ty] = compute_panel_target_pos(rt->cfg, wa, al->width, al->height, slide_sa);
		int cx = 0, cy = 0;
		gtk_window_get_position(GTK_WINDOW(w), &cx, &cy);
		if (cx != tx || cy != ty) {
			gtk_window_move(GTK_WINDOW(w), tx, ty);
		}
	})), pr);
	if (GdkScreen* scr = gdk_screen_get_default()) {
		auto sched_geom = +[](GdkScreen*, gpointer d) {
			auto* rt = static_cast<PanelRuntime*>(d);
			window_snap_service::saved_geoms().clear();
			window_snap_service::last_zones().clear();
			apply_panel_geometry(rt);
			refresh_window_buttons(rt, true);
			for (guint delay : {180U, 450U}) {
				g_timeout_add(delay, +[](gpointer p) -> gboolean {
					if (g_panel && g_panel == p && g_panel->win) {
						apply_panel_geometry(g_panel);
						refresh_window_buttons(g_panel, true);
						if (g_panel->cfg.night_light_pct < 100) apply_night_light_pct(g_panel->cfg.night_light_pct);
					}
					return G_SOURCE_REMOVE;
				}, rt);
			}
			g_timeout_add(200, +[](gpointer) -> gboolean {
				wm_switcher_service::notify_wm_randr_changed();
				return G_SOURCE_REMOVE;
			}, nullptr);
		};
		g_signal_connect(scr, "size-changed", G_CALLBACK(sched_geom), pr);
		g_signal_connect(scr, "monitors-changed", G_CALLBACK(sched_geom), pr);
	}
	g_bus_get(G_BUS_TYPE_SESSION, nullptr, +[](GObject*, GAsyncResult* res, gpointer d) {
		auto* rt = static_cast<PanelRuntime*>(d);
		GDBusConnection* conn = g_bus_get_finish(res, nullptr);
		if (!conn) return;
		if (g_panel != rt || !g_panel->win) { g_object_unref(conn); return; }
		rt->dbus_conn = conn;
		unity_service::start(conn, rt->task_box);
		auto procs = scan_running_proc_comms();
		bool has_ext_pm = procs.count("xfce4-power-manager") || procs.count("mate-power-manager");
		if (!has_ext_pm) {
		static const gchar* inh_xml =
			"<node>"
			"<interface name='org.freedesktop.ScreenSaver'><method name='Inhibit'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='out'/></method><method name='UnInhibit'><arg type='u' direction='in'/></method></interface>"
			"<interface name='org.freedesktop.PowerManagement.Inhibit'><method name='Inhibit'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='out'/></method><method name='UnInhibit'><arg type='u' direction='in'/></method></interface>"
			"</node>";
		if (GDBusNodeInfo* ni = g_dbus_node_info_new_for_xml(inh_xml, nullptr)) {
			static const GDBusInterfaceVTable vt = {
				+[](GDBusConnection*, const gchar* sender, const gchar*, const gchar*, const gchar* method, GVariant* params, GDBusMethodInvocation* inv, gpointer) {
					bool was_inh = is_sleep_inhibited();
					if (g_strcmp0(method, "Inhibit") == 0) {
						const gchar *app_n = nullptr, *rsn = nullptr;
						g_variant_get(params, "(&s&s)", &app_n, &rsn);
						std::string raw_a = (app_n && *app_n) ? app_n : "Application";
						std::string bn = format_inhibit_app_name(raw_a);
						std::string rstr = (rsn && *rsn) ? rsn : "";
						uint32_t ck = g_next_inhibit_cookie++;
						if (g_dbus_inhibits.size() < 64) g_dbus_inhibits[ck] = {sender ? sender : "", raw_a, rstr};
						if (g_panel) {
							if (!was_inh) apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, g_panel->cfg.auto_sleep_mins);
							static std::unordered_map<std::string, guint64> last_inh_osd;
							guint64 now_u = g_get_monotonic_time();
							bool fs_act = false;
							if (g_panel->last_active_win != None && GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
								Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
								Atom a_st = XInternAtom(dpy, "_NET_WM_STATE", False), a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False), act;
								int fmt; unsigned long nn = 0, af = 0; unsigned char* dt = nullptr;
								if (XGetWindowProperty(dpy, g_panel->last_active_win, a_st, 0, 16, False, XA_ATOM, &act, &fmt, &nn, &af, &dt) == Success && dt) {
									Atom* sts = reinterpret_cast<Atom*>(dt);
									for (unsigned long k = 0; k < nn; ++k) if (sts[k] == a_fs) fs_act = true;
									XFree(dt);
								}
							}
							if (g_panel->app && !was_inh && !fs_act && (now_u - last_inh_osd[bn] > 30000000ULL)) {
								last_inh_osd[bn] = now_u;
								std::string msg = "Power: " + bn + " is inhibiting sleep" + (rstr.empty() ? "" : (" (" + rstr + ")"));
								show_desktop_osd(g_panel->app, msg);
							}
						}
						g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", ck));
					} else if (g_strcmp0(method, "UnInhibit") == 0) {
						uint32_t ck = 0; g_variant_get(params, "(u)", &ck);
						if (auto it = g_dbus_inhibits.find(ck); it != g_dbus_inhibits.end()) g_dbus_inhibits.erase(it);
						if (was_inh && !is_sleep_inhibited() && g_panel) {
							apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, g_panel->cfg.auto_sleep_mins);
						}
						g_dbus_method_invocation_return_value(inv, nullptr);
					}
				}, nullptr, nullptr, {nullptr}
			};
			const char* paths[2] = {"/org/freedesktop/ScreenSaver", "/org/freedesktop/PowerManagement/Inhibit"};
			for (int i = 0; i < 2; ++i)
				rt->inh_reg[i] = g_dbus_connection_register_object(conn, paths[i], ni->interfaces[i], &vt, nullptr, nullptr, nullptr);
			rt->inh_own[0] = g_bus_own_name_on_connection(conn, "org.freedesktop.ScreenSaver", G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
			rt->inh_own[1] = g_bus_own_name_on_connection(conn, "org.freedesktop.PowerManagement.Inhibit", G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
			rt->inh_sub = g_dbus_connection_signal_subscribe(conn, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
				+[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* p, gpointer) {
					const gchar *nm = nullptr, *old_o = nullptr, *new_o = nullptr;
					g_variant_get(p, "(&s&s&s)", &nm, &old_o, &new_o);
					if (old_o && *old_o && (!new_o || !*new_o)) {
						bool was = is_sleep_inhibited();
						std::string closed_app;
						for (auto it = g_dbus_inhibits.begin(); it != g_dbus_inhibits.end(); )
							if (it->second.sender == old_o) { closed_app = it->second.app; it = g_dbus_inhibits.erase(it); } else ++it;
						if (was && !is_sleep_inhibited() && g_panel) {
							apply_auto_sleep_dpms(g_panel->cfg.auto_sleep_enabled, g_panel->cfg.auto_sleep_mins);
						}
					}
				}, nullptr, nullptr);
			g_dbus_node_info_unref(ni);
		}
		}
	}, pr);
	if (pr->cfg.brightness_pct >= 5 && pr->cfg.brightness_pct <= 100) set_brightness_percent(pr->cfg.brightness_pct);
	if (pr->cfg.night_light_pct < 100) apply_night_light_pct(pr->cfg.night_light_pct);
	if (pr->cfg.volume_pct >= 0 && pr->cfg.volume_pct <= 100) {
		g_cached_vol_muted.store(pr->cfg.volume_muted);
		set_volume_percent(pr->cfg.volume_pct, false);
		apply_volume_mute_cmd(pr->cfg.volume_muted ? 1 : 0);
		update_volume_button(pr);
	}
	g_bus_get(G_BUS_TYPE_SYSTEM, nullptr, +[](GObject*, GAsyncResult* res, gpointer) {
		GDBusConnection* sbus = g_bus_get_finish(res, nullptr);
		if (!sbus) return;
		if (!g_sys_bus) g_sys_bus = sbus; else g_object_unref(sbus);
		static GDBusConnection* sleep_sub_bus = nullptr;
		if (sleep_sub_bus != g_sys_bus) {
			sleep_sub_bus = g_sys_bus;
			g_dbus_connection_signal_subscribe(g_sys_bus,
				"org.freedesktop.login1", "org.freedesktop.login1.Manager", "PrepareForSleep",
				"/org/freedesktop/login1", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
				+[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* params, gpointer) {
					gboolean going_to_sleep = FALSE;
					g_variant_get(params, "(b)", &going_to_sleep);
					if (going_to_sleep && g_panel) show_desktop_lock_screen();
				}, nullptr, nullptr);
		}
	}, nullptr);
	apply_power_mode(pr->cfg.power_mode, false);
	apply_auto_sleep_dpms(pr->cfg.auto_sleep_enabled, pr->cfg.auto_sleep_mins);
	apply_touchpad_enabled(pr->cfg.touchpad_enabled);
	if (!pr->cfg.touchpad_enabled) {
		g_timeout_add(1200, +[](gpointer) -> gboolean {
			if (g_panel && !g_panel->cfg.touchpad_enabled) apply_touchpad_enabled(false);
			return G_SOURCE_REMOVE;
		}, nullptr);
	}
	setup_super_keygrab(pr, true);
	if (pr->vol_btn) {
		start_audio_event_watcher();
	}
	tick_fn(pr);
	pr->tick_timer = g_timeout_add_seconds(1, tick_fn, pr);
	malloc_trim(0);
}

void destroy_desktop_panel() {
	g_panel_last_hide_state = -1;
	stop_audio_event_watcher();
	if (g_inhibit_pid != 0) {
		kill(g_inhibit_pid, SIGTERM);
		g_spawn_close_pid(g_inhibit_pid);
		g_inhibit_pid = 0;
	}
	wm_switcher_service::on_wm_switched_ref() = nullptr;
	unity_service::stop();
	window_snap_service::stop_runtime();
	clipboard_service::set_enabled(false);
	eq_dsp_service::set_enabled(false);
	startmenu_service::save_notes(); startmenu_service::save_alarms(); startmenu_service::save_priorities();
	DesktopPanelConfig::flush_now();
	clear_cached_root_pw();
	x11_clear_icon_cache();
	destroy_lock_window();
	destroy_disk_monitor_dialog();
	destroy_network_monitor_dialog();
	if (g_shot_cd_tid != 0) { g_source_remove(g_shot_cd_tid); g_shot_cd_tid = 0; }
	dismiss_screenshot_toast();
	if (!g_panel) return;
	if (g_panel->dbus_conn) {
		if (g_panel->inh_sub) { g_dbus_connection_signal_unsubscribe(g_panel->dbus_conn, g_panel->inh_sub); g_panel->inh_sub = 0; }
		for (int i = 0; i < 2; ++i) {
			if (g_panel->inh_reg[i]) { g_dbus_connection_unregister_object(g_panel->dbus_conn, g_panel->inh_reg[i]); g_panel->inh_reg[i] = 0; }
			if (g_panel->inh_own[i]) { g_bus_unown_name(g_panel->inh_own[i]); g_panel->inh_own[i] = 0; }
		}
		g_object_unref(g_panel->dbus_conn);
		g_panel->dbus_conn = nullptr;
	}
	if (g_sys_bus) { g_object_unref(g_sys_bus); g_sys_bus = nullptr; g_logind_br_ok = true; }
	setup_super_keygrab(g_panel, false);
	close_active_panel_popup();
	if (GdkScreen* scr = gdk_screen_get_default()) g_signal_handlers_disconnect_by_data(scr, g_panel);
	if (g_panel->sysmon_graph_win && GTK_IS_WIDGET(g_panel->sysmon_graph_win)) { gtk_widget_destroy(g_panel->sysmon_graph_win); g_panel->sysmon_graph_win = nullptr; }
	if (g_panel->tick_timer) { g_source_remove(g_panel->tick_timer); g_panel->tick_timer = 0; }
	if (g_panel->hide_timer) { g_source_remove(g_panel->hide_timer); g_panel->hide_timer = 0; }
	if (g_panel->tray_box && GTK_IS_CONTAINER(g_panel->tray_box)) {
		GdkDisplay* gd = gdk_display_get_default();
		Display* dpy = (gd && GDK_IS_X11_DISPLAY(gd)) ? gdk_x11_display_get_xdisplay(gd) : nullptr;
		if (gd) gdk_x11_display_error_trap_push(gd);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(g_panel->tray_box));
		for (GList* l = ch; l; l = l->next) {
			if (GTK_IS_SOCKET(l->data)) {
				GdkWindow* pw = gtk_socket_get_plug_window(GTK_SOCKET(l->data));
				if (pw && GDK_IS_X11_WINDOW(pw) && dpy) {
					Window xid = gdk_x11_window_get_xid(pw);
					XUnmapWindow(dpy, xid);
					XWithdrawWindow(dpy, xid, DefaultScreen(dpy));
				}
			}
		}
		g_list_free(ch);
		if (dpy && g_panel->tray_owner != None) {
			char tatom[64]; std::snprintf(tatom, sizeof(tatom), "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
			Atom at = XInternAtom(dpy, tatom, False);
			if (XGetSelectionOwner(dpy, at) == g_panel->tray_owner) XSetSelectionOwner(dpy, at, None, CurrentTime);
			g_panel->tray_owner = None;
		}
		if (dpy) XSync(dpy, False);
		if (gd) gdk_x11_display_error_trap_pop_ignored(gd);
	}
	if (g_panel->win) {
		if (GdkWindow* gw = gtk_widget_get_window(g_panel->win)) {
			gdk_window_remove_filter(gw, x11_tray_filter, g_panel);
		}
		g_panel->tray_box = nullptr;
		gtk_widget_destroy(g_panel->win);
		g_panel->win = nullptr;
	}
	delete g_panel; g_panel = nullptr;
	{ std::lock_guard<std::mutex> lk(g_apps_mtx); g_apps_cache.clear(); g_apps_cache.shrink_to_fit(); g_apps_loaded = false; }
}

void show_desktop_logout_dialog(GtkWindow* parent) {
	show_kde_session_dialog(parent, 1);
}

bool get_panel_peek_hover() { return g_panel ? g_panel->cfg.peek_desktop_hover : false; }
void set_panel_peek_hover(bool enable) { if (g_panel) { g_panel->cfg.peek_desktop_hover = enable; g_panel->cfg.save(); } }


void refresh_panel_tray_backgrounds() {
	if (!g_panel || !g_panel->tray_box || !GTK_IS_CONTAINER(g_panel->tray_box)) return;
	GList* tch = gtk_container_get_children(GTK_CONTAINER(g_panel->tray_box));
	for (GList* l = tch; l; l = l->next) {
		g_object_set_data(G_OBJECT(l->data), "last_bg_sig", nullptr);
		g_signal_emit_by_name(l->data, "style-updated");
	}
	g_list_free(tch);
}

void resync_desktop_panel_wm() {
	if (!g_panel || !g_panel->win) return;
	static int saved_ws_cnt = 0;
	int cur_cnt = get_x11_desktop_count();
	if (saved_ws_cnt > 1 && cur_cnt != saved_ws_cnt) set_x11_desktop_count(saved_ws_cnt);
	else if (cur_cnt > 0) saved_ws_cnt = cur_cnt;
	rebuild_panel_widgets(g_panel);
	setup_super_keygrab(g_panel, false);
	setup_super_keygrab(g_panel, true);
}

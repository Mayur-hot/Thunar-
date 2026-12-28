#pragma once
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <filesystem>
#include <string>
#include <functional>
#include <vector>
#include <thread>
#include <memory>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <unistd.h>
#include <sys/wait.h>
#include <pty.h>
#include <poll.h>
#include <fcntl.h>
#include <utmpx.h>
#include "xfce_integration.hpp"
#include "x11_utils.hpp"

namespace fs = std::filesystem;

inline GtkWidget*& lock_win_ref() { static GtkWidget* w = nullptr; return w; }
inline void destroy_lock_window() {
	if (lock_win_ref() && GTK_IS_WIDGET(lock_win_ref())) {
		gtk_widget_destroy(lock_win_ref());
		lock_win_ref() = nullptr;
	}
}

inline bool verify_linux_user_password(const std::string& pw) {
	if (pw.empty()) return false;
	const char* u = g_get_user_name();
	if (!u || !*u) return false;
	int mfd = -1;
	pid_t pid = forkpty(&mfd, nullptr, nullptr, nullptr);
	if (pid < 0) return false;
	if (pid == 0) {
		setenv("LC_ALL", "C", 1);
		execlp("su", "su", u, "-s", "/bin/sh", "-c", "true", nullptr);
		_exit(127);
	}
	struct pollfd pfd{mfd, POLLIN, 0};
	char pbuf[128];
	for (int w_ms = 0; w_ms < 800; w_ms += 40) {
		if (poll(&pfd, 1, 40) > 0 && (pfd.revents & POLLIN)) {
			ssize_t nr = read(mfd, pbuf, sizeof(pbuf) - 1);
			if (nr > 0) { pbuf[nr] = '\0'; if (std::strchr(pbuf, ':')) break; }
		}
	}
	std::string line = pw + "\n";
	ssize_t w = write(mfd, line.data(), line.size());
	(void)w;
	int st = 0;
	fcntl(mfd, F_SETFL, O_NONBLOCK);
	char drain[256];
	for (int i = 0; i < 40; ++i) {
		while (read(mfd, drain, sizeof(drain)) > 0) {}
		if (waitpid(pid, &st, WNOHANG) == pid) break;
		usleep(50000);
	}
	explicit_bzero(line.data(), line.size());
	if (waitpid(pid, &st, WNOHANG) != pid) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
	close(mfd);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

inline std::string detect_session_logout_cmd() {
	auto procs = scan_running_proc_comms();
	if (procs.count("thunarcpp-xsess") || procs.count("thunarcpp-xsession"))
		return "pkill -TERM -f '[t]hunarcpp-xsession' 2>/dev/null || loginctl terminate-session \"${XDG_SESSION_ID:-}\"";
	if (procs.count("xfce4-session")) return "xfce4-session-logout --logout";
	if (procs.count("lxsession")) return "lxsession-logout";
	if (procs.count("mate-session")) return "mate-session-save --logout";
	if (procs.count("openbox") || procs.count("openbox-session")) return "openbox --exit 2>/dev/null || pkill -TERM -x openbox 2>/dev/null || pkill -TERM -f '(^|/)openbox-session($|[[:space:]])' 2>/dev/null || loginctl terminate-session \"${XDG_SESSION_ID:-}\"";
	if (procs.count("icewm") || procs.count("icewm-session")) return "pkill -TERM -x icewm 2>/dev/null || pkill -TERM -f '(^|/)icewm-session($|[[:space:]])' 2>/dev/null || loginctl terminate-session \"${XDG_SESSION_ID:-}\"";
	if (procs.count("fluxbox") || procs.count("startfluxbox")) return "fluxbox-remote exit 2>/dev/null || pkill -TERM -x fluxbox 2>/dev/null || pkill -TERM -f '(^|/)startfluxbox($|[[:space:]])' 2>/dev/null || loginctl terminate-session \"${XDG_SESSION_ID:-}\"";
	if (procs.count("i3")) return "i3-msg exit";
	return "openbox --exit 2>/dev/null || xfce4-session-logout --logout 2>/dev/null || loginctl terminate-session \"${XDG_SESSION_ID:-}\" 2>/dev/null || loginctl terminate-user \"${USER:-$(id -un)}\"";
}


inline void shake_lock_card_widget(GtkWidget* card) {
	if (!card || !GTK_IS_WIDGET(card)) return;
	struct ShakeCtx { GtkWidget* w; int step = 0; };
	auto* sc = new ShakeCtx{GTK_WIDGET(g_object_ref(card)), 0};
	g_timeout_add_full(G_PRIORITY_DEFAULT, 28, +[](gpointer d) -> gboolean {
		auto* c = static_cast<ShakeCtx*>(d);
		if (!GTK_IS_WIDGET(c->w)) return G_SOURCE_REMOVE;
		static const int offsets[] = {-12, 12, -9, 9, -6, 6, -3, 3, 0};
		if (c->step >= 9) { gtk_widget_set_margin_start(c->w, 0); gtk_widget_set_margin_end(c->w, 0); return G_SOURCE_REMOVE; }
		int off = offsets[c->step++];
		gtk_widget_set_margin_start(c->w, off > 0 ? off * 2 : 0);
		gtk_widget_set_margin_end(c->w, off < 0 ? -off * 2 : 0);
		return G_SOURCE_CONTINUE;
	}, sc, [](gpointer d) { auto* c = static_cast<ShakeCtx*>(d); g_object_unref(c->w); delete c; });
}

inline std::string detect_other_logged_in_ttys();

inline void show_desktop_lock_screen(GdkPixbuf* wp_scaled, const std::function<void()>& on_before_open, const std::function<void(const std::string&)>& run_cmd, bool clock_24h = false, bool greeter_mode = false) {
	if (on_before_open) on_before_open();
	if (lock_win_ref() && GTK_IS_WIDGET(lock_win_ref())) {
		gtk_window_present(GTK_WINDOW(lock_win_ref()));
		return;
	}
	GdkDisplay* gd = gdk_display_get_default();
	GdkRectangle mg = get_primary_monitor_rect(false);
	while (GtkWidget* gr = gtk_grab_get_current()) gtk_grab_remove(gr);
	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	lock_win_ref() = win;
	gtk_grab_add(win);
	gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
	gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
	gtk_window_stick(GTK_WINDOW(win));
	gtk_window_set_default_size(GTK_WINDOW(win), mg.width, mg.height);
	gtk_window_move(GTK_WINDOW(win), mg.x, mg.y);
	GtkWidget* ov = gtk_overlay_new();
	GtkWidget* bg = gtk_drawing_area_new();
	gtk_widget_set_size_request(bg, mg.width, mg.height);
	gtk_container_add(GTK_CONTAINER(ov), bg);
	gtk_container_add(GTK_CONTAINER(win), ov);
	if (wp_scaled) g_object_set_data_full(G_OBJECT(bg), "wp_pb", g_object_ref(wp_scaled), g_object_unref);
	g_signal_connect(bg, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
		int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
		cairo_set_source_rgb(cr, 0.06, 0.09, 0.14);
		cairo_paint(cr);
		if (GdkPixbuf* pb = static_cast<GdkPixbuf*>(g_object_get_data(G_OBJECT(w), "wp_pb"))) {
			gdk_cairo_set_source_pixbuf(cr, pb, (aw - gdk_pixbuf_get_width(pb)) / 2, (ah - gdk_pixbuf_get_height(pb)) / 2);
			cairo_paint(cr);
		}
		cairo_set_source_rgba(cr, 0.04, 0.07, 0.12, 0.62);
		cairo_paint(cr);
		return FALSE;
	})), nullptr);
	GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(card), 38);
	gtk_widget_set_app_paintable(card, TRUE);
	g_signal_connect(card, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
		double aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w), r = 16.0;
		cairo_save(cr); cairo_new_sub_path(cr);
		cairo_arc(cr, aw - r, r, r, -1.5708, 0.0); cairo_arc(cr, aw - r, ah - r, r, 0.0, 1.5708);
		cairo_arc(cr, r, ah - r, r, 1.5708, 3.1416); cairo_arc(cr, r, r, r, 3.1416, 4.7124);
		cairo_close_path(cr); cairo_set_source_rgba(cr, 0.07, 0.10, 0.16, 0.78); cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.22); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
		cairo_restore(cr); return FALSE;
	})), nullptr);
	gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
	gtk_widget_set_size_request(card, 380, -1);
	GtkWidget* host_lbl = gtk_label_new(nullptr);
	if (greeter_mode) {
		gchar* hesc = g_markup_escape_text(g_get_host_name(), -1);
		gchar* hmk = g_strdup_printf("<span size='small' foreground='#94a3b8'>%s</span>", hesc);
		gtk_label_set_markup(GTK_LABEL(host_lbl), hmk);
		g_free(hesc); g_free(hmk);
		gtk_widget_set_halign(host_lbl, GTK_ALIGN_END);
		gtk_widget_set_valign(host_lbl, GTK_ALIGN_START);
		gtk_widget_set_margin_top(host_lbl, 14);
		gtk_widget_set_margin_end(host_lbl, 18);
		gtk_overlay_add_overlay(GTK_OVERLAY(ov), host_lbl);
	}
	GtkWidget* clk = gtk_label_new(nullptr);
	gtk_widget_set_margin_top(clk, 14);
	GtkWidget* av = gtk_drawing_area_new();
	gtk_widget_set_size_request(av, 84, 84);
	gtk_widget_set_halign(av, GTK_ALIGN_CENTER);
	const char* hm_env = std::getenv("HOME");
	std::string face_p = hm_env ? (std::string(hm_env) + "/.face") : "";
	GdkPixbuf* face_pb = (!face_p.empty() && g_file_test(face_p.c_str(), G_FILE_TEST_EXISTS)) ? gdk_pixbuf_new_from_file_at_scale(face_p.c_str(), 80, 80, FALSE, nullptr) : nullptr;
	if (!face_pb) face_pb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "avatar-default-symbolic", 52, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);
	g_object_set_data_full(G_OBJECT(av), "face_pb", face_pb, [](gpointer p){ if (p) g_object_unref(p); });
	g_signal_connect(av, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
		GdkPixbuf* pb = static_cast<GdkPixbuf*>(g_object_get_data(G_OBJECT(w), "face_pb"));
		cairo_save(cr); cairo_arc(cr, 42, 42, 38, 0, 6.2832);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.14); cairo_fill_preserve(cr); cairo_clip(cr);
		if (pb) { gdk_cairo_set_source_pixbuf(cr, pb, 42 - gdk_pixbuf_get_width(pb)/2, 42 - gdk_pixbuf_get_height(pb)/2); cairo_paint(cr); }
		cairo_restore(cr); cairo_arc(cr, 42, 42, 38, 0, 6.2832);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_set_line_width(cr, 1.8); cairo_stroke(cr);
		return FALSE;
	})), nullptr);
	GtkWidget* ulbl = gtk_label_new(nullptr);
	gchar* uesc = g_markup_escape_text(g_get_real_name(), -1);
	gchar* umk = g_strdup_printf("<span size='x-large' weight='bold' foreground='#ffffff'>%s</span>", uesc);
	gtk_label_set_markup(GTK_LABEL(ulbl), umk); g_free(uesc); g_free(umk);
	GtkWidget* pw_ent = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw_ent), FALSE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(pw_ent), "Enter Password to Unlock...");
	gtk_entry_set_icon_from_icon_name(GTK_ENTRY(pw_ent), GTK_ENTRY_ICON_SECONDARY, "view-reveal-symbolic");
	g_signal_connect(pw_ent, "icon-press", G_CALLBACK((+[](GtkEntry* e, GtkEntryIconPosition pos, GdkEvent*, gpointer) {
		if (pos == GTK_ENTRY_ICON_SECONDARY) {
			bool vis = !gtk_entry_get_visibility(e);
			gtk_entry_set_visibility(e, vis);
			gtk_entry_set_icon_from_icon_name(e, GTK_ENTRY_ICON_SECONDARY, vis ? "view-conceal-symbolic" : "view-reveal-symbolic");
		}
	})), nullptr);
	GtkWidget* st_lbl = gtk_label_new("");
	gtk_widget_set_size_request(pw_ent, -1, 38);
	gtk_widget_set_margin_start(pw_ent, 16); gtk_widget_set_margin_end(pw_ent, 16);
	gtk_style_context_add_class(gtk_widget_get_style_context(pw_ent), "tpp-lock-entry");
	static bool lock_css_added = false;
	if (!lock_css_added) {
		lock_css_added = true;
		GtkCssProvider* lcss = gtk_css_provider_new();
		gtk_css_provider_load_from_data(lcss, "entry.tpp-lock-entry { padding-left: 10px; padding-right: 8px; }", -1, nullptr);
		gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(lcss), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
		g_object_unref(lcss);
	}
	GtkWidget* brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_widget_set_margin_top(brow, 14); gtk_widget_set_margin_bottom(brow, 16);
	gtk_widget_set_margin_start(brow, 16); gtk_widget_set_margin_end(brow, 16);
	GtkWidget* unl_b = gtk_button_new_with_label("Unlock");
	gtk_widget_set_size_request(unl_b, 110, 34);
	gtk_style_context_add_class(gtk_widget_get_style_context(unl_b), "suggested-action");
	GtkWidget* lo_b = gtk_button_new_with_label("Log Out...");
	gtk_widget_set_size_request(lo_b, 100, 34);
	gtk_box_pack_start(GTK_BOX(brow), lo_b, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(brow), unl_b, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(card), clk, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(card), av, FALSE, FALSE, 4);
	GtkWidget* usr_cb = gtk_combo_box_text_new();
	GtkWidget* ses_cb = gtk_combo_box_text_new();
	if (greeter_mode) {
		gtk_widget_hide(ulbl);
		std::vector<std::string> pw_lines;
		if (FILE* gp = popen("getent passwd 2>/dev/null || cat /etc/passwd", "r")) {
			char lbuf[512];
			while (std::fgets(lbuf, sizeof(lbuf), gp)) pw_lines.emplace_back(lbuf);
			pclose(gp);
		}
		if (!pw_lines.empty()) {
			for (auto ln : pw_lines) {
				while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r')) ln.pop_back();
				std::vector<std::string> f; std::string tok;
				for (char c : ln) { if (c == ':') { f.push_back(tok); tok.clear(); } else tok += c; }
				f.push_back(tok);
				if (f.size() >= 7) {
					int uid = std::atoi(f[2].c_str());
					if (uid >= 1000 && uid < 65534 && f[6].find("nologin") == std::string::npos && f[6].find("false") == std::string::npos)
						gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(usr_cb), f[0].c_str(), f[0].c_str());
				}
			}
		}
		std::string last_u, last_s;
		if (std::ifstream lf("/var/lib/thunarcpp-dm/last-login"); lf) { std::getline(lf, last_u); std::getline(lf, last_s); }
		gtk_combo_box_set_active(GTK_COMBO_BOX(usr_cb), 0);
		if (!last_u.empty()) gtk_combo_box_set_active_id(GTK_COMBO_BOX(usr_cb), last_u.c_str());
		g_object_set_data(G_OBJECT(av), "bg_da", bg);
		auto sync_avatar = +[](GtkComboBoxText* cb, gpointer d) {
			gchar* u = gtk_combo_box_text_get_active_text(cb);
			std::string uname = u ? u : "";
			g_free(u);
			std::string fp = !uname.empty() ? ("/home/" + uname + "/.face") : "";
			GdkPixbuf* pb = (!fp.empty() && g_file_test(fp.c_str(), G_FILE_TEST_EXISTS)) ? gdk_pixbuf_new_from_file_at_scale(fp.c_str(), 80, 80, FALSE, nullptr) : nullptr;
			if (!pb) pb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "avatar-default-symbolic", 52, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);
			g_object_set_data_full(G_OBJECT(d), "face_pb", pb, [](gpointer x){ if (x) g_object_unref(x); });
			gtk_widget_queue_draw(GTK_WIDGET(d));
			GtkWidget* bg_w = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "bg_da"));
			if (bg_w && !uname.empty()) {
				std::ifstream din("/home/" + uname + "/.config/thunar-cpp/desktop.ini");
				std::string ln, wp_path;
				while (std::getline(din, ln)) {
					if (ln.rfind("wallpaper=", 0) == 0) { wp_path = ln.substr(10); break; }
				}
				if (!wp_path.empty() && g_file_test(wp_path.c_str(), G_FILE_TEST_EXISTS)) {
					GdkRectangle r = get_primary_monitor_rect(false);
					if (GdkPixbuf* wpb = gdk_pixbuf_new_from_file_at_scale(wp_path.c_str(), r.width, r.height, TRUE, nullptr)) {
						g_object_set_data_full(G_OBJECT(bg_w), "wp_pb", wpb, g_object_unref);
						gtk_widget_queue_draw(bg_w);
					}
				}
			}
		};
		sync_avatar(GTK_COMBO_BOX_TEXT(usr_cb), av);
		g_signal_connect(usr_cb, "changed", G_CALLBACK(sync_avatar), av);
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ses_cb), "thunarcpp-xsession", "Thunar++ Multi-WM Desktop");
		std::error_code sec;
		if (fs::is_directory("/usr/share/xsessions", sec)) {
			for (const auto& de : fs::directory_iterator("/usr/share/xsessions", sec)) {
				if (de.path().extension() != ".desktop" || de.path().filename() == "thunarcpp-session.desktop") continue;
				GKeyFile* kf = g_key_file_new();
				if (g_key_file_load_from_file(kf, de.path().c_str(), G_KEY_FILE_NONE, nullptr)) {
					gchar* nm = g_key_file_get_string(kf, "Desktop Entry", "Name", nullptr);
					gchar* ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", nullptr);
					if (nm && ex) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ses_cb), ex, nm);
					g_free(nm); g_free(ex);
				}
				g_key_file_free(kf);
			}
		}
		gtk_combo_box_set_active(GTK_COMBO_BOX(ses_cb), 0);
		if (!last_s.empty()) gtk_combo_box_set_active_id(GTK_COMBO_BOX(ses_cb), last_s.c_str());
		if (g_file_test("/run/thunarcpp-dm/auth-failed", G_FILE_TEST_EXISTS)) {
			unlink("/run/thunarcpp-dm/auth-failed");
			gtk_label_set_markup(GTK_LABEL(st_lbl), "<span foreground='#fca5a5'>Incorrect password. Please try again.</span>");
			g_idle_add(+[](gpointer w) -> gboolean { shake_lock_card_widget(GTK_WIDGET(w)); return G_SOURCE_REMOVE; }, card);
		}
		gtk_widget_set_margin_start(usr_cb, 16); gtk_widget_set_margin_end(usr_cb, 16);
		gtk_widget_set_margin_start(ses_cb, 16); gtk_widget_set_margin_end(ses_cb, 16);
		gtk_box_pack_start(GTK_BOX(card), usr_cb, FALSE, FALSE, 2);
		gtk_box_pack_start(GTK_BOX(card), ses_cb, FALSE, FALSE, 2);
	} else {
		gtk_box_pack_start(GTK_BOX(card), ulbl, FALSE, FALSE, 2);
	}
	gtk_box_pack_start(GTK_BOX(card), pw_ent, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(card), st_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(card), brow, FALSE, FALSE, 2);
	gtk_overlay_add_overlay(GTK_OVERLAY(ov), card);
	struct LockCtx { GtkWidget *win, *ent, *btn, *st, *clk, *usr_cb, *ses_cb; guint tid = 0; bool busy = false; bool alive = true; bool clock_24h = false; bool greeter_mode = false; std::function<void(const std::string&)> run_cmd; };
	auto lc_sp = std::make_shared<LockCtx>(LockCtx{win, pw_ent, unl_b, st_lbl, clk, usr_cb, ses_cb, 0, false, true, clock_24h, greeter_mode, run_cmd});
	auto* lc = lc_sp.get();
	auto upd_clk = +[](gpointer d) -> gboolean {
		auto* c = static_cast<LockCtx*>(d);
		if (!c->alive || !GTK_IS_LABEL(c->clk)) return G_SOURCE_REMOVE;
		time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
		const char* fmt = c->clock_24h
			? "<span size='xx-large' weight='bold' foreground='#ffffff'>%H:%M</span>\n<span foreground='#cbd5e1'>%A, %d %B %Y</span>"
			: "<span size='xx-large' weight='bold' foreground='#ffffff'>%I:%M %p</span>\n<span foreground='#cbd5e1'>%A, %d %B %Y</span>";
		char buf[256]; std::strftime(buf, sizeof(buf), fmt, &tb);
		gtk_label_set_markup(GTK_LABEL(c->clk), buf);
		gtk_label_set_justify(GTK_LABEL(c->clk), GTK_JUSTIFY_CENTER);
		if (!c->busy && GTK_IS_LABEL(c->st)) {
			GdkKeymap* km = gdk_keymap_get_for_display(gdk_display_get_default());
			bool caps = km && gdk_keymap_get_caps_lock_state(km);
			const char* cur_t = gtk_label_get_text(GTK_LABEL(c->st));
			if (caps && (!cur_t || !*cur_t)) gtk_label_set_markup(GTK_LABEL(c->st), "<span foreground='#fde047'>Caps Lock is ON</span>");
			else if (!caps && cur_t && std::strstr(cur_t, "Caps Lock")) gtk_label_set_text(GTK_LABEL(c->st), "");
		}
		return G_SOURCE_CONTINUE;
	};
	upd_clk(lc);
	lc->tid = g_timeout_add_seconds(1, upd_clk, lc);
	auto try_unlock = +[](gpointer d) {
		auto* c = static_cast<LockCtx*>(d);
		if (c->busy) return;
		std::string pw = gtk_entry_get_text(GTK_ENTRY(c->ent));
		c->busy = true;
		gtk_widget_set_sensitive(c->ent, FALSE); gtk_widget_set_sensitive(c->btn, FALSE);
		gtk_label_set_markup(GTK_LABEL(c->st), "<span foreground='#93c5fd'>Checking password...</span>");
		auto guard = std::make_shared<LockCtx*>(c);
		g_object_add_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(guard.get()));
		gchar* raw_u = (c->greeter_mode && c->usr_cb) ? gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->usr_cb)) : nullptr;
		std::string g_user = raw_u ? raw_u : "";
		g_free(raw_u);
		const char* raw_s = (c->greeter_mode && c->ses_cb) ? gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->ses_cb)) : nullptr;
		std::string g_sess = raw_s ? raw_s : "thunarcpp-xsession";
		if (c->greeter_mode) {
			if (!g_user.empty() && !pw.empty()) {
				std::printf("%s\t%s\t%s\n", g_user.c_str(), pw.c_str(), g_sess.c_str());
				std::fflush(stdout);
				explicit_bzero(pw.data(), pw.size());
				gtk_widget_destroy(c->win);
			} else { c->busy = false; gtk_widget_set_sensitive(c->ent, TRUE); gtk_widget_set_sensitive(c->btn, TRUE); }
			return;
		}
		std::thread([guard, pw = std::move(pw)]() {
			bool ok = verify_linux_user_password(pw);
			auto* res = new std::pair<std::shared_ptr<LockCtx*>, bool>(guard, ok);
			g_main_context_invoke(nullptr, +[](gpointer p) -> gboolean {
				std::unique_ptr<std::pair<std::shared_ptr<LockCtx*>, bool>> h(static_cast<std::pair<std::shared_ptr<LockCtx*>, bool>*>(p));
				LockCtx* x = *h->first;
				if (!x || !x->alive || !lock_win_ref() || !GTK_IS_WIDGET(x->win)) return G_SOURCE_REMOVE;
				g_object_remove_weak_pointer(G_OBJECT(x->win), reinterpret_cast<gpointer*>(h->first.get()));
				x->busy = false;
				if (h->second) { gtk_widget_destroy(x->win); return G_SOURCE_REMOVE; }
				gtk_widget_set_sensitive(x->ent, TRUE); gtk_widget_set_sensitive(x->btn, TRUE);
				gtk_entry_set_text(GTK_ENTRY(x->ent), ""); gtk_widget_grab_focus(x->ent);
				gtk_label_set_markup(GTK_LABEL(x->st), "<span foreground='#fca5a5'>Incorrect password. Try again.</span>");
				shake_lock_card_widget(gtk_widget_get_parent(x->ent));
				return G_SOURCE_REMOVE;
			}, res);
		}).detach();
	};
	g_signal_connect_swapped(pw_ent, "activate", G_CALLBACK(try_unlock), lc);
	g_signal_connect_swapped(unl_b, "clicked", G_CALLBACK(try_unlock), lc);
	if (greeter_mode) gtk_button_set_label(GTK_BUTTON(lo_b), std::getenv("TPP_DM_SOCKET") ? "Power ▾" : "Close Preview");
	g_signal_connect(lo_b, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
		auto* c = static_cast<LockCtx*>(d);
		if (c->greeter_mode && !std::getenv("TPP_DM_SOCKET")) { destroy_lock_window(); return; }
		if (c->greeter_mode) {
			GtkWidget* m = create_self_unreffing_menu();
			for (const auto& op : std::vector<std::pair<const char*, const char*>>{{"Suspend", "systemctl suspend"}, {"Restart", "systemctl reboot"}, {"Shut Down", "systemctl poweroff"}}) {
				GtkWidget* it = gtk_menu_item_new_with_label(op.first);
				auto* cmd_p = new std::string(op.second);
				g_signal_connect_data(it, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer p){
					const std::string& cmd = *static_cast<std::string*>(p);
					std::string ttys = detect_other_logged_in_ttys();
					if (!ttys.empty() && (cmd.find("reboot") != std::string::npos || cmd.find("poweroff") != std::string::npos)) {
						GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(lock_win_ref()), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK_CANCEL,
							"Active TTY sessions detected (%s). Proceed anyway?", ttys.c_str());
						gint r = gtk_dialog_run(GTK_DIALOG(md)); gtk_widget_destroy(md);
						if (r != GTK_RESPONSE_OK) return;
					}
					g_spawn_command_line_async(cmd.c_str(), nullptr);
				}), cmd_p, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
				gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
			}
			gtk_widget_show_all(m);
			gtk_menu_popup_at_widget(GTK_MENU(m), GTK_WIDGET(b), GDK_GRAVITY_NORTH_WEST, GDK_GRAVITY_SOUTH_WEST, nullptr);
			return;
		}
		std::string cmd = detect_session_logout_cmd();
		if (cmd.find("-logout") != std::string::npos) destroy_lock_window();
		if (c->run_cmd) c->run_cmd(cmd);
	})), lc);
	g_signal_connect(win, "delete-event", G_CALLBACK((+[](GtkWidget*, GdkEvent*, gpointer) -> gboolean { return TRUE; })), nullptr);
	auto* lc_holder = new std::shared_ptr<LockCtx>(lc_sp);
	g_signal_connect_data(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		auto& c = *static_cast<std::shared_ptr<LockCtx>*>(d);
		c->alive = false;
		if (c->tid) { g_source_remove(c->tid); c->tid = 0; }
		lock_win_ref() = nullptr;
		if (GdkDisplay* g = gdk_display_get_default())
			if (GdkSeat* s = gdk_display_get_default_seat(g)) gdk_seat_ungrab(s);
	})), lc_holder, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<LockCtx>*>(d); }, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(win); gtk_window_present(GTK_WINDOW(win)); gtk_widget_grab_focus(pw_ent);
	std::vector<GtkWidget*> shields;
	for (int mi = 0; gd && mi < gdk_display_get_n_monitors(gd); ++mi) {
		GdkMonitor* m2 = gdk_display_get_monitor(gd, mi);
		if (!m2 || m2 == gdk_display_get_primary_monitor(gd)) continue;
		GdkRectangle r2{}; gdk_monitor_get_geometry(m2, &r2);
		GtkWidget* sw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
		gtk_window_set_decorated(GTK_WINDOW(sw), FALSE); gtk_window_set_keep_above(GTK_WINDOW(sw), TRUE);
		gtk_window_set_skip_taskbar_hint(GTK_WINDOW(sw), TRUE); gtk_window_set_skip_pager_hint(GTK_WINDOW(sw), TRUE);
		gtk_window_stick(GTK_WINDOW(sw));
		gtk_window_set_default_size(GTK_WINDOW(sw), r2.width, r2.height); gtk_window_move(GTK_WINDOW(sw), r2.x, r2.y);
		gtk_widget_show_all(sw); shields.push_back(sw);
	}
	g_object_set_data_full(G_OBJECT(win), "shields", new std::vector<GtkWidget*>(std::move(shields)), [](gpointer p){
		auto* v = static_cast<std::vector<GtkWidget*>*>(p);
		for (GtkWidget* s : *v) if (GTK_IS_WIDGET(s)) gtk_widget_destroy(s);
		delete v;
	});
	g_signal_connect(win, "realize", G_CALLBACK((+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w)) {
			if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "left_ptr")) {
				gdk_window_set_cursor(gw, cur);
				g_object_unref(cur);
			}
		}
	})), nullptr);
	g_signal_connect(win, "map-event", G_CALLBACK((+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
		auto grab_fn = +[](gpointer ptr) -> gboolean {
			GtkWidget* lw = GTK_WIDGET(ptr);
			if (!lock_win_ref() || lw != lock_win_ref() || !GTK_IS_WIDGET(lw)) return G_SOURCE_REMOVE;
			GdkDisplay* d = gdk_display_get_default();
			GdkWindow* gw = gtk_widget_get_window(lw);
			if (gw && d) {
				if (GdkSeat* seat = gdk_display_get_default_seat(d)) {
					if (gdk_seat_grab(seat, gw, GDK_SEAT_CAPABILITY_ALL, TRUE, nullptr, nullptr, nullptr, nullptr) != GDK_GRAB_SUCCESS)
						return G_SOURCE_CONTINUE;
				}
			}
			return G_SOURCE_REMOVE;
		};
		if (grab_fn(w) == G_SOURCE_CONTINUE) g_timeout_add(40, grab_fn, w);
		return FALSE;
	})), nullptr);
}

inline std::string detect_other_logged_in_ttys() {
	std::vector<std::string> sessions;
	setutxent();
	while (struct utmpx* u = getutxent()) {
		if (u->ut_type != USER_PROCESS || !u->ut_user[0]) continue;
		std::string line(u->ut_line, strnlen(u->ut_line, sizeof(u->ut_line)));
		std::string usr(u->ut_user, strnlen(u->ut_user, sizeof(u->ut_user)));
		if (line.rfind("tty", 0) == 0 || line.rfind("pts/", 0) == 0) {
			std::string tag = usr + "@" + line;
			if (std::find(sessions.begin(), sessions.end(), tag) == sessions.end())
				sessions.push_back(std::move(tag));
		}
	}
	endutxent();
	if (sessions.size() <= 1) return "";
	std::string out;
	for (size_t i = 0; i < sessions.size() && i < 4; ++i) {
		if (i > 0) out += ", ";
		out += sessions[i];
	}
	return out;
}

inline void show_kde_session_dialog(GtkWindow* parent, int default_resp,
                                    const std::function<void()>& on_lock,
                                    const std::function<void(const std::string&)>& run_cmd) {
	GtkWidget* backdrop = nullptr;
	guint fade_tid = 0;
	double* bd_alpha = new double(0.0);
	if (GdkScreen* scr = gdk_screen_get_default(); scr && gdk_screen_is_composited(scr)) {
		if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) {
			backdrop = gtk_window_new(GTK_WINDOW_TOPLEVEL);
			gtk_window_set_role(GTK_WINDOW(backdrop), "thunarcpp-logout-backdrop");
			gtk_widget_set_visual(backdrop, rgba);
			gtk_widget_set_app_paintable(backdrop, TRUE);
			gtk_window_set_decorated(GTK_WINDOW(backdrop), FALSE);
			gtk_window_set_skip_taskbar_hint(GTK_WINDOW(backdrop), TRUE);
			gtk_window_set_skip_pager_hint(GTK_WINDOW(backdrop), TRUE);
			gtk_window_set_accept_focus(GTK_WINDOW(backdrop), FALSE);
			gtk_window_set_keep_above(GTK_WINDOW(backdrop), TRUE);
			gtk_window_stick(GTK_WINDOW(backdrop));
			GdkRectangle mr = get_primary_monitor_rect(false);
			int sw = mr.width, sh = mr.height;
			if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
				Display* dpy = gdk_x11_display_get_xdisplay(gd);
				XWindowAttributes ra{};
				if (XGetWindowAttributes(dpy, DefaultRootWindow(dpy), &ra) && ra.width > 0 && ra.height > 0) { sw = ra.width; sh = ra.height; }
			}
			gtk_window_set_default_size(GTK_WINDOW(backdrop), sw, sh);
			gtk_window_move(GTK_WINDOW(backdrop), 0, 0);
			g_signal_connect(backdrop, "draw", G_CALLBACK(+[](GtkWidget*, cairo_t* cr, gpointer d) -> gboolean {
				double a = *static_cast<double*>(d);
				cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
				cairo_set_source_rgba(cr, 0.04, 0.07, 0.12, a);
				cairo_paint(cr);
				return TRUE;
			}), bd_alpha);
			gtk_widget_show_all(backdrop);
			struct FadeCtx { GtkWidget* w; double* a; guint* tid; };
			auto* fctx = new FadeCtx{backdrop, bd_alpha, &fade_tid};
			fade_tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 16, +[](gpointer d) -> gboolean {
				auto* fp = static_cast<FadeCtx*>(d);
				if (!GTK_IS_WIDGET(fp->w)) { *fp->tid = 0; return G_SOURCE_REMOVE; }
				*fp->a = std::min(0.60, *fp->a + 0.055);
				gtk_widget_queue_draw(fp->w);
				if (*fp->a < 0.60) return G_SOURCE_CONTINUE;
				*fp->tid = 0;
				return G_SOURCE_REMOVE;
			}, fctx, [](gpointer d) { delete static_cast<FadeCtx*>(d); });
		}
	}

	GtkWidget* dlg = gtk_dialog_new_with_buttons("Leave Session", backdrop ? GTK_WINDOW(backdrop) : parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "Loc_k Screen", 5, "_Log Out", 1,
		"_Suspend", 2, "_Restart", 3, "_Shut Down", 4, nullptr);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	if (GtkWidget* sd = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), 4))
		gtk_style_context_add_class(gtk_widget_get_style_context(sd), "destructive-action");
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), default_resp);

	GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(hb), 16);
	GtkWidget* ico = gtk_image_new_from_icon_name("system-log-out", GTK_ICON_SIZE_DIALOG);
	gtk_image_set_pixel_size(GTK_IMAGE(ico), 48);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
	GtkWidget* title = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(title), "<span size='large' weight='bold'>End Current Session?</span>");
	gtk_widget_set_halign(title, GTK_ALIGN_START);
	GtkWidget* sub = gtk_label_new("All open windows and unsaved work in this X11 session will be closed.");
	gtk_label_set_line_wrap(GTK_LABEL(sub), TRUE);
	gtk_widget_set_halign(sub, GTK_ALIGN_START);
	const char* act_verb = (default_resp == 2) ? "Suspending" : (default_resp == 3) ? "Restarting" : (default_resp == 4) ? "Shutting down" : "Logging out";
	GtkWidget* cd_lbl = gtk_label_new((std::string(act_verb) + " automatically in 30 seconds...").c_str());
	gtk_widget_set_halign(cd_lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(vb), title, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sub, FALSE, FALSE, 0);
	if (std::string ttys = detect_other_logged_in_ttys(); !ttys.empty()) {
		GtkWidget* tty_lbl = gtk_label_new(nullptr);
		gchar* esc_t = g_markup_escape_text(ttys.c_str(), -1);
		gchar* mk_t = g_strdup_printf("<span foreground='#f59e0b' weight='bold'>⚠ Active TTY/Console sessions: %s</span>", esc_t);
		gtk_label_set_markup(GTK_LABEL(tty_lbl), mk_t);
		gtk_widget_set_halign(tty_lbl, GTK_ALIGN_START);
		g_free(esc_t); g_free(mk_t);
		gtk_box_pack_start(GTK_BOX(vb), tty_lbl, FALSE, FALSE, 2);
	}
	gtk_box_pack_start(GTK_BOX(vb), cd_lbl, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(hb), ico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hb), vb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), hb, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);

	struct CdCtx { GtkDialog* d; GtkLabel* l; const char* verb; int left; int def_resp; };
	CdCtx cd{GTK_DIALOG(dlg), GTK_LABEL(cd_lbl), act_verb, 30, default_resp};
	guint cd_tid = g_timeout_add_seconds(1, +[](gpointer p) -> gboolean {
		auto* c = static_cast<CdCtx*>(p);
		if (--c->left <= 0) { gtk_dialog_response(c->d, c->def_resp); return G_SOURCE_REMOVE; }
		gtk_label_set_text(c->l, (std::string(c->verb) + " automatically in " + std::to_string(c->left) + " seconds...").c_str());
		return G_SOURCE_CONTINUE;
	}, &cd);

	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	if (cd_tid) g_source_remove(cd_tid);
	if (fade_tid) g_source_remove(fade_tid);
	gtk_widget_destroy(dlg);
	if (backdrop && GTK_IS_WIDGET(backdrop)) gtk_widget_destroy(backdrop);
	delete bd_alpha;
	if (resp == 1 || resp == 2 || resp == 3 || resp == 4) DebouncedDiskFile::flush_all();
	if (resp == 5 && on_lock) on_lock();
	else if (resp == 1 && run_cmd) run_cmd(detect_session_logout_cmd());
	else if (resp == 2) {
		if (on_lock) on_lock();
		if (run_cmd) {
			auto* fn = new std::function<void(const std::string&)>(run_cmd);
			g_timeout_add_full(G_PRIORITY_DEFAULT, 250, +[](gpointer p) -> gboolean {
				(*static_cast<std::function<void(const std::string&)>*>(p))("systemctl suspend 2>/dev/null || loginctl suspend 2>/dev/null || zzz 2>/dev/null || pm-suspend");
				return G_SOURCE_REMOVE;
			}, fn, [](gpointer p) { delete static_cast<std::function<void(const std::string&)>*>(p); });
		}
	} else if (resp == 3 && run_cmd) run_cmd("systemctl reboot 2>/dev/null || loginctl reboot 2>/dev/null || reboot");
	else if (resp == 4 && run_cmd) run_cmd("systemctl poweroff 2>/dev/null || loginctl poweroff 2>/dev/null || poweroff");
}

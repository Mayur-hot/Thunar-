#include "desktop_panel.hpp"
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <gtk/gtkx.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <ctime>
#include <cstdio>
#include <cstdlib>

namespace fs = std::filesystem;

std::string to_lower(std::string s);
void open_new_window_for_path(const std::string& target_dir);

std::vector<PanelPluginItem> DesktopPanelConfig::default_plugins() {
	return {
		{"whisker", "Start Menu (Applications)", true},
		{"places", "Places Menu", true},
		{"quicklaunch", "Quick Launch Apps", true},
		{"window_buttons", "Window Buttons", true},
		{"separator", "Separator (Spacer)", true},
		{"systray", "System Tray", true},
		{"volume", "Volume Controller", true},
		{"sysmon", "CPU & RAM Monitor", false},
		{"battery", "Power / Battery Manager", true},
		{"clock", "LCD Clock & Calendar", true},
		{"show_desktop", "Show Desktop (Windows Edge Strip)", true}
	};
}

static fs::path panel_ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "panel.ini";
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
		else if (line.rfind("size=", 0) == 0) size = std::clamp(std::atoi(line.substr(5).c_str()), 24, 64);
		else if (line.rfind("clock_24h=", 0) == 0) clock_24h = (line.substr(10) == "1");
		else if (line.rfind("autohide=", 0) == 0) autohide = (line.substr(9) == "1");
		else if (line.rfind("show_date=", 0) == 0) show_date = (line.substr(10) == "1");
		else if (line.rfind("win11_style=", 0) == 0) win11_style = (line.substr(12) == "1");
		else if (line.rfind("quick_apps=", 0) == 0) { std::stringstream qs(line.substr(11)); std::string q; while (std::getline(qs, q, '|')) if (!q.empty()) { if (gchar* u = g_uri_unescape_string(q.c_str(), nullptr)) { quick_apps.emplace_back(u); g_free(u); } else quick_apps.push_back(q); } }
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
}

void DesktopPanelConfig::save() const {
	fs::path p = panel_ini_path();
	std::error_code ec;
	fs::create_directories(p.parent_path(), ec);
	std::ofstream out(p);
	if (!out) return;
	out << "mode=" << mode << "\n";
	out << "position=" << position << "\n";
	out << "size=" << size << "\n";
	out << "clock_24h=" << (clock_24h ? "1" : "0") << "\n";
	out << "autohide=" << (autohide ? "1" : "0") << "\n";
	out << "show_date=" << (show_date ? "1" : "0") << "\n";
	out << "win11_style=" << (win11_style ? "1" : "0") << "\n";
	out << "quick_apps="; for (size_t i=0;i<quick_apps.size();++i){ if(i) out<<"|"; gchar* e = g_uri_escape_string(quick_apps[i].c_str(), ";/", TRUE); out << (e ? e : quick_apps[i]); g_free(e); } out << "\n";
	out << "plugins=";
	for (size_t i = 0; i < plugins.size(); ++i) {
		if (i > 0) out << ",";
		out << plugins[i].id << ":" << (plugins[i].enabled ? "1" : "0");
	}
	out << "\n";
}

static void stop_external_panels() {
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"),
		const_cast<gchar*>("pkill -x 'xfce4-panel|lxpanel|tint2|polybar|fbpanel|mate-panel|plank|wingpanel' >/dev/null 2>&1 || true"), nullptr };
	g_spawn_sync(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
	g_usleep(120000);
}

bool is_external_panel_running() {
	static const std::unordered_set<std::string> known = {
		"xfce4-panel", "lxpanel", "tint2", "polybar", "fbpanel", "mate-panel", "plank", "cairo-dock", "wingpanel"
	};
	std::error_code ec;
	for (const auto& de : fs::directory_iterator("/proc", fs::directory_options::skip_permission_denied, ec)) {
		std::string fn = de.path().filename().string();
		if (fn.empty() || fn[0] < '0' || fn[0] > '9') continue;
		std::ifstream cf(de.path() / "comm");
		std::string c;
		if (std::getline(cf, c)) {
			while (!c.empty() && (c.back() == '\n' || c.back() == '\r')) c.pop_back();
			if (known.count(c)) return true;
		}
	}
	return false;
}

struct AppDesktopItem {
	std::string name;
	std::string exec;
	std::string icon;
	std::string comment;
	std::string category;
};

static std::vector<AppDesktopItem> load_installed_apps() {
	static std::vector<AppDesktopItem> cache;
	if (!cache.empty()) return cache;
	const char* hm = std::getenv("HOME");
	std::vector<fs::path> dirs = {"/usr/share/applications", "/usr/local/share/applications"};
	if (hm) dirs.insert(dirs.begin(), fs::path(hm) / ".local/share/applications");
	std::unordered_set<std::string> seen;
	std::error_code ec;
	for (const auto& d : dirs) {
		if (!fs::exists(d, ec)) continue;
		for (const auto& de : fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
			if (de.path().extension() != ".desktop") continue;
			std::string id = de.path().filename().string();
			if (!seen.insert(id).second) continue;
			std::ifstream in(de.path());
			std::string line, name, exec, icon, comment, cats, type;
			bool in_entry = false, no_disp = false, hidden = false;
			while (std::getline(in, line)) {
				while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
				if (line.empty() || line[0] == '#') continue;
				if (line[0] == '[') { in_entry = (line == "[Desktop Entry]"); continue; }
				if (!in_entry) continue;
				if (line.rfind("Name=", 0) == 0 && name.empty()) name = line.substr(5);
				else if (line.rfind("Exec=", 0) == 0) exec = line.substr(5);
				else if (line.rfind("Icon=", 0) == 0) icon = line.substr(5);
				else if (line.rfind("Comment=", 0) == 0 && comment.empty()) comment = line.substr(8);
				else if (line.rfind("Categories=", 0) == 0) cats = line.substr(11);
				else if (line.rfind("Type=", 0) == 0) type = line.substr(5);
				else if (line == "NoDisplay=true" || line == "Hidden=true") no_disp = hidden = true;
			}
			if (no_disp || hidden || type != "Application" || name.empty() || exec.empty()) continue;
			std::string clean_exec;
			for (size_t i = 0; i < exec.size(); ++i) {
				if (exec[i] == '%' && i + 1 < exec.size()) { ++i; continue; }
				clean_exec += exec[i];
			}
			std::string cat = "Other";
			if (cats.find("AudioVideo") != std::string::npos || cats.find("Audio") != std::string::npos || cats.find("Video") != std::string::npos) cat = "Multimedia";
			else if (cats.find("Development") != std::string::npos) cat = "Development";
			else if (cats.find("Graphics") != std::string::npos) cat = "Graphics";
			else if (cats.find("Network") != std::string::npos) cat = "Internet";
			else if (cats.find("Office") != std::string::npos) cat = "Office";
			else if (cats.find("Settings") != std::string::npos) cat = "Settings";
			else if (cats.find("System") != std::string::npos) cat = "System";
			else if (cats.find("Utility") != std::string::npos) cat = "Accessories";
			cache.push_back({std::move(name), std::move(clean_exec), std::move(icon), std::move(comment), std::move(cat)});
		}
	}
	std::sort(cache.begin(), cache.end(), [](const AppDesktopItem& a, const AppDesktopItem& b) {
		return g_ascii_strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
	});
	return cache;
}

struct PanelRuntime {
	AppState* app = nullptr;
	DesktopPanelConfig cfg;
	GtkWidget* win = nullptr;
	GtkWidget* box = nullptr;
	GtkWidget* task_box = nullptr;
	GtkWidget* tray_box = nullptr;
	GtkWidget* clock_lbl = nullptr;
	GtkWidget* vol_btn = nullptr;
	GtkWidget* bat_btn = nullptr;
	GtkWidget* sysmon_lbl = nullptr;
	uint64_t prev_cpu_tot = 0, prev_cpu_idle = 0;
	bool hidden_now = false;
	guint hide_timer = 0;
	guint tick_timer = 0;
	Window tray_owner = None;
	std::string last_task_sig;
};
static PanelRuntime* g_panel = nullptr;

static void x11_toggle_show_desktop() {
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	Atom a_show = XInternAtom(dpy, "_NET_SHOWING_DESKTOP", False);
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	long cur = 0;
	if (XGetWindowProperty(dpy, root, a_show, 0, 1, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) cur = *reinterpret_cast<long*>(data);
		XFree(data);
	}
	XEvent ev{};
	ev.xclient.type = ClientMessage;
	ev.xclient.window = root;
	ev.xclient.message_type = a_show;
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = cur ? 0 : 1;
	ev.xclient.data.l[1] = CurrentTime;
	XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	XFlush(dpy);
}

static void x11_activate_or_min_window(Window target, bool is_active) {
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	if (is_active) {
		XIconifyWindow(dpy, target, DefaultScreen(dpy));
	} else {
		XEvent ev{};
		ev.xclient.type = ClientMessage;
		ev.xclient.window = target;
		ev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
		ev.xclient.format = 32;
		ev.xclient.data.l[0] = 2;
		ev.xclient.data.l[1] = CurrentTime;
		XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
		XMapRaised(dpy, target);
	}
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

static GdkPixbuf* x11_get_window_icon(Display* dpy, Window w, int sz) {
	GdkDisplay* gd = gdk_display_get_default();
	if (gd) gdk_x11_display_error_trap_push(gd);
	Atom a_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	if (XGetWindowProperty(dpy, w, a_icon, 0, 65536, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) != Success || !data) { if (gd) gdk_x11_display_error_trap_pop_ignored(gd); return nullptr; }
	unsigned long* p = reinterpret_cast<unsigned long*>(data);
	unsigned long* best = nullptr; unsigned long bw = 0, bh = 0;
	for (unsigned long i = 0; i + 2 < n; ) {
		unsigned long iw = p[i], ih = p[i + 1], len = iw * ih;
		if (iw == 0 || ih == 0 || i + 2 + len > n) break;
		if (!best || (iw >= static_cast<unsigned long>(sz) && (bw < static_cast<unsigned long>(sz) || iw < bw)) || (bw < static_cast<unsigned long>(sz) && iw > bw)) {
			best = &p[i + 2]; bw = iw; bh = ih;
		}
		i += 2 + len;
	}
	GdkPixbuf* out = nullptr;
	if (best && bw <= 512 && bh <= 512) {
		GdkPixbuf* raw = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, bw, bh);
		guchar* dst = gdk_pixbuf_get_pixels(raw);
		int rs = gdk_pixbuf_get_rowstride(raw);
		for (unsigned long y = 0; y < bh; ++y) {
			guchar* row = dst + y * rs;
			for (unsigned long x = 0; x < bw; ++x) {
				uint32_t px = static_cast<uint32_t>(best[y * bw + x]);
				row[x * 4 + 0] = (px >> 16) & 0xFF;
				row[x * 4 + 1] = (px >> 8) & 0xFF;
				row[x * 4 + 2] = px & 0xFF;
				row[x * 4 + 3] = (px >> 24) & 0xFF;
			}
		}
		out = gdk_pixbuf_scale_simple(raw, sz, sz, GDK_INTERP_BILINEAR);
		g_object_unref(raw);
	}
	XFree(data);
	if (gd) gdk_x11_display_error_trap_pop_ignored(gd);
	return out;
}

static GtkWidget* g_active_panel_popup = nullptr;
static void rebuild_panel_widgets(PanelRuntime* pr);

static void refresh_window_buttons(PanelRuntime* pr, bool force = false) {
	if (!pr || !pr->task_box) return;
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	Atom a_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
	Atom a_act = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
	Atom a_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	Atom a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	Atom a_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	Atom a_desk = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	Atom a_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
	Atom a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
	Atom a_skip = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);

	Window active_w = None;
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	if (XGetWindowProperty(dpy, root, a_act, 0, 1, False, XA_WINDOW, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) active_w = *reinterpret_cast<Window*>(data);
		XFree(data);
	}
	if (XGetWindowProperty(dpy, root, a_list, 0, 256, False, XA_WINDOW, &actual, &fmt, &n, &after, &data) == Success && data) {
		Window* wins = reinterpret_cast<Window*>(data);
		std::string sig = std::to_string(active_w) + "|";
		struct TaskEntry { Window w; std::string title; std::string wm_class; };
		std::vector<TaskEntry> items;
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
			if (skip) continue;
			std::string title = "Window";
			unsigned char* ndata = nullptr;
			if (XGetWindowProperty(dpy, w, a_name, 0, 128, False, a_utf8, &actual, &fmt, &tn, &after, &ndata) == Success && ndata) {
				if (tn > 0) title = reinterpret_cast<char*>(ndata);
				XFree(ndata);
			}
			std::string wcls;
			unsigned char* cdata = nullptr;
			if (XGetWindowProperty(dpy, w, XA_WM_CLASS, 0, 64, False, XA_STRING, &actual, &fmt, &tn, &after, &cdata) == Success && cdata) {
				if (tn > 0) {
					const char* s0 = reinterpret_cast<const char*>(cdata);
					size_t l0 = strnlen(s0, tn);
					wcls = to_lower((l0 + 1 < tn && s0[l0 + 1]) ? std::string(s0 + l0 + 1, strnlen(s0 + l0 + 1, tn - l0 - 1)) : std::string(s0, l0));
				}
				XFree(cdata);
			}
			sig += std::to_string(w) + ":" + title + ";";
			items.push_back({w, std::move(title), std::move(wcls)});
		}
		XFree(data);
		if (!force && sig == pr->last_task_sig) { gdk_x11_display_error_trap_pop_ignored(gd); return; }
		pr->last_task_sig = std::move(sig);
		GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->task_box));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		GtkIconTheme* itheme = gtk_icon_theme_get_default();
		for (const auto& kv : items) {
			Window w = kv.w; const std::string& title = kv.title;
			bool is_act = (w == active_w);
			GtkWidget* btn = gtk_toggle_button_new();
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(btn), is_act);
			gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
			gtk_style_context_add_class(gtk_widget_get_style_context(btn), "tpp-task-btn");
			GtkWidget* bh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
			GtkWidget* wico = nullptr;
			if (GdkPixbuf* xpb = x11_get_window_icon(dpy, w, 16)) { wico = gtk_image_new_from_pixbuf(xpb); g_object_unref(xpb); }
			else {
				const char* iname = (!kv.wm_class.empty() && gtk_icon_theme_has_icon(itheme, kv.wm_class.c_str())) ? kv.wm_class.c_str() : "application-x-executable";
				wico = gtk_image_new_from_icon_name(iname, GTK_ICON_SIZE_MENU);
			}
			gtk_box_pack_start(GTK_BOX(bh), wico, FALSE, FALSE, 0);
			gtk_widget_set_tooltip_text(btn, title.c_str());
			bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right") || pr->cfg.win11_style;
			if (!vert) {
				GtkWidget* lbl = gtk_label_new(title.c_str());
				gtk_label_set_max_width_chars(GTK_LABEL(lbl), 20);
				gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
				gtk_box_pack_start(GTK_BOX(bh), lbl, TRUE, TRUE, 0);
			}
			gtk_container_add(GTK_CONTAINER(btn), bh);
			std::string pin_spec;
			for (const auto& ap : load_installed_apps()) {
				if (!kv.wm_class.empty() && (to_lower(ap.exec).find(kv.wm_class) != std::string::npos || to_lower(ap.icon).find(kv.wm_class) != std::string::npos || to_lower(ap.name) == kv.wm_class)) {
					pin_spec = ap.name + ";" + ap.icon + ";" + ap.exec; break;
				}
			}
			if (pin_spec.empty() && !kv.wm_class.empty()) pin_spec = kv.wm_class + ";" + kv.wm_class + ";" + kv.wm_class;
			struct TaskData { Window w; bool act; std::string spec; };
			auto* td = new TaskData{w, is_act, std::move(pin_spec)};
			g_signal_connect(btn, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
				auto* t = static_cast<TaskData*>(d);
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
					Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
					XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = t->w;
					xev.xclient.message_type = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
					xev.xclient.format = 32; xev.xclient.data.l[0] = CurrentTime; xev.xclient.data.l[1] = 2;
					XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
					XFlush(dpy); return TRUE;
				}
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
					GtkWidget* m = gtk_menu_new(); g_object_ref_sink(m);
					g_signal_connect(m, "deactivate", G_CALLBACK(+[](GtkMenuShell* ms, gpointer) { g_idle_add(+[](gpointer x)->gboolean{ g_object_unref(x); return G_SOURCE_REMOVE; }, ms); }), nullptr);
					auto add_w = [&](const char* lbl, int op) {
						GtkWidget* it = gtk_menu_item_new_with_label(lbl);
						auto* ctx = new std::pair<Window, int>(t->w, op);
						g_signal_connect_data(it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							auto* c = static_cast<std::pair<Window, int>*>(p);
							Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
							auto wm = [&](const char* a, long l0, long l1=0, long l2=0) {
								XEvent xev{}; xev.xclient.type = ClientMessage; xev.xclient.window = c->first;
								xev.xclient.message_type = XInternAtom(dpy, a, False);
								xev.xclient.format = 32; xev.xclient.data.l[0] = l0; xev.xclient.data.l[1] = l1; xev.xclient.data.l[2] = l2;
								XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev); XFlush(dpy);
							};
							if (c->second == 1) XIconifyWindow(dpy, c->first, DefaultScreen(dpy));
							else if (c->second == 2) wm("_NET_WM_STATE", 2, XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False), XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False));
							else if (c->second == 3) wm("_NET_WM_STATE", 2, XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False));
							else if (c->second == 4) wm("_NET_CLOSE_WINDOW", CurrentTime, 2);
							XFlush(dpy);
						})), ctx, [](gpointer p, GClosure*) { delete static_cast<std::pair<Window, int>*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
					};
					add_w("Minimize", 1); add_w("Maximize / Restore", 2); add_w("Always on Top", 3);
					if (g_panel && !t->spec.empty()) {
						auto& qa = g_panel->cfg.quick_apps;
						bool pinned = (std::find(qa.begin(), qa.end(), t->spec) != qa.end()) || (to_lower(t->spec).find("thunar") != std::string::npos || to_lower(t->spec).find("terminal") != std::string::npos);
						GtkWidget* pit = gtk_menu_item_new_with_label(pinned ? "Unpin from Panel" : "Pin to Panel");
						auto* sp_copy = new std::string(t->spec);
						g_signal_connect_data(pit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
							std::string sp = *static_cast<std::string*>(p);
							if (!g_panel) return;
							auto& q = g_panel->cfg.quick_apps;
							auto it = std::find(q.begin(), q.end(), sp);
							if (it != q.end()) q.erase(it); else q.push_back(sp);
							g_panel->cfg.save(); g_active_panel_popup = nullptr;
							g_idle_add(+[](gpointer)->gboolean{ if(g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
						})), sp_copy, [](gpointer p, GClosure*){ delete static_cast<std::string*>(p); }, static_cast<GConnectFlags>(0));
						gtk_menu_shell_append(GTK_MENU_SHELL(m), pit);
					}
					gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
					add_w("Close", 4);
					gtk_widget_show_all(m); gtk_menu_popup_at_pointer(GTK_MENU(m), reinterpret_cast<GdkEvent*>(ev));
					return TRUE;
				}
				return FALSE;
			})), td);
			g_signal_connect_data(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				auto* t = static_cast<TaskData*>(d);
				x11_activate_or_min_window(t->w, t->act);
			})), td, [](gpointer d, GClosure*) { delete static_cast<TaskData*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(pr->task_box), btn, TRUE, TRUE, 1);
		}
	}
	gtk_widget_show_all(pr->task_box);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

static void toggle_panel_popup_window(GtkWidget* btn, GtkWidget* popup_win) {
	if (!btn || !popup_win) return;
	if (g_active_panel_popup && g_active_panel_popup != popup_win && GTK_IS_WIDGET(g_active_panel_popup)) {
		gtk_widget_hide(g_active_panel_popup);
	}
	if (gtk_widget_get_visible(popup_win)) { gtk_widget_hide(popup_win); g_active_panel_popup = nullptr; return; }
	g_active_panel_popup = popup_win;
	gtk_widget_show_all(popup_win);
	GtkWidget* top = gtk_widget_get_toplevel(btn);
	int wx = 0, wy = 0, bx = 0, by = 0;
	if (GTK_IS_WINDOW(top)) gtk_window_get_position(GTK_WINDOW(top), &wx, &wy);
	gtk_widget_translate_coordinates(btn, top, 0, 0, &bx, &by);
	GtkAllocation ba{};
	gtk_widget_get_allocation(btn, &ba);
	int pw_w = 0, pw_h = 0;
	gtk_widget_get_preferred_width(popup_win, nullptr, &pw_w);
	gtk_widget_get_preferred_height(popup_win, nullptr, &pw_h);
	pw_w = std::max(160, pw_w); pw_h = std::max(80, pw_h);
	GdkRectangle mon_g{0, 0, 1024, 768};
	if (GdkDisplay* gd = gdk_display_get_default()) {
		if (GdkMonitor* m = gdk_display_get_primary_monitor(gd)) gdk_monitor_get_geometry(m, &mon_g);
	}
	bool center_w11 = (g_panel && g_panel->cfg.win11_style && gtk_style_context_has_class(gtk_widget_get_style_context(popup_win), "w11-start-pop"));
	int px = center_w11 ? (mon_g.x + (mon_g.width - pw_w) / 2) : std::clamp(wx + bx, mon_g.x, std::max(mon_g.x, mon_g.x + mon_g.width - pw_w));
	int py = wy - pw_h - 1;
	if (py < mon_g.y) py = wy + (g_panel ? g_panel->cfg.size : ba.height) + 1;
	if (g_panel && g_panel->cfg.position == "left") { px = wx + g_panel->cfg.size + 1; py = std::clamp(wy + by, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h)); }
	else if (g_panel && g_panel->cfg.position == "right") { px = wx - pw_w - 1; py = std::clamp(wy + by, mon_g.y, std::max(mon_g.y, mon_g.y + mon_g.height - pw_h)); }
	gtk_window_move(GTK_WINDOW(popup_win), px, py);
	gtk_window_set_keep_above(GTK_WINDOW(popup_win), TRUE);
	gtk_window_present(GTK_WINDOW(popup_win));
	if (GdkWindow* gw = gtk_widget_get_window(popup_win)) gdk_window_raise(gw);
}

static GtkWidget* make_panel_popup_window(GtkWidget* child) {
	GtkWidget* pw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_decorated(GTK_WINDOW(pw), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pw), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(pw), TRUE);
	gtk_window_set_type_hint(GTK_WINDOW(pw), GDK_WINDOW_TYPE_HINT_POPUP_MENU);
	gtk_window_set_keep_above(GTK_WINDOW(pw), TRUE);
	gtk_style_context_add_class(gtk_widget_get_style_context(pw), "tpp-panel");
	GtkWidget* frame = gtk_frame_new(nullptr);
	gtk_container_add(GTK_CONTAINER(frame), child);
	gtk_container_add(GTK_CONTAINER(pw), frame);
	g_signal_connect(pw, "focus-out-event", G_CALLBACK((+[](GtkWidget* w, GdkEventFocus*, gpointer) -> gboolean { gtk_widget_hide(w); return FALSE; })), nullptr);
	g_signal_connect(pw, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean { if (ev->keyval == GDK_KEY_Escape) { gtk_widget_hide(w); return TRUE; } return FALSE; })), nullptr);
	return pw;
}

static void show_datetime_settings_dialog(GtkWindow* parent) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Date & Time Settings", parent, GTK_DIALOG_MODAL,
		"_Close", GTK_RESPONSE_CLOSE, "_Apply", GTK_RESPONSE_APPLY, nullptr);
	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);

	GtkWidget* ntp_chk = gtk_check_button_new_with_label("Automatic Date & Time (NTP Sync)");
	gchar* out = nullptr;
	bool ntp_on = false;
	if (g_spawn_command_line_sync("timedatectl show -p NTP --value", &out, nullptr, nullptr, nullptr) && out) {
		ntp_on = (std::string(out).find("yes") != std::string::npos);
	}
	g_free(out);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ntp_chk), ntp_on);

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
	GtkWidget* prev_lbl = gtk_label_new("");
	gtk_widget_set_halign(prev_lbl, GTK_ALIGN_START);

	GtkWidget* sync_btn = gtk_button_new_with_label("Sync Now");
	gtk_box_pack_end(GTK_BOX(tbox), sync_btn, FALSE, FALSE, 0);
	gtk_widget_set_sensitive(cal, !ntp_on);
	gtk_widget_set_sensitive(h_sp, !ntp_on);
	gtk_widget_set_sensitive(m_sp, !ntp_on);
	gtk_widget_set_sensitive(s_sp, !ntp_on);
	struct DtW { GtkWidget *cal, *h, *m, *s, *prev; };
	auto* dtw = new DtW{cal, h_sp, m_sp, s_sp, prev_lbl};
	auto upd_prev = +[](gpointer d) {
		auto* w = static_cast<DtW*>(d);
		int h24 = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->h));
		int mn = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->m));
		int sc = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w->s));
		guint y=0, mo=0, dy=0; gtk_calendar_get_date(GTK_CALENDAR(w->cal), &y, &mo, &dy);
		int h12 = (h24 % 12 == 0) ? 12 : (h24 % 12);
		char buf[96]; std::snprintf(buf, sizeof(buf), "<b>12H Preview:</b> %02d:%02d:%02d %s  (%04u-%02u-%02u)", h12, mn, sc, h24 >= 12 ? "PM" : "AM", y, mo+1, dy);
		gtk_label_set_markup(GTK_LABEL(w->prev), buf);
	};
	upd_prev(dtw);
	g_signal_connect_swapped(h_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(m_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(s_sp, "value-changed", G_CALLBACK(upd_prev), dtw);
	g_signal_connect_swapped(cal, "day-selected", G_CALLBACK(upd_prev), dtw);
	g_object_set_data_full(G_OBJECT(dlg), "dtw", dtw, [](gpointer d) { delete static_cast<DtW*>(d); });
	g_signal_connect(ntp_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* w = static_cast<DtW*>(d); bool man = !gtk_toggle_button_get_active(b);
		gtk_widget_set_sensitive(w->cal, man); gtk_widget_set_sensitive(w->h, man);
		gtk_widget_set_sensitive(w->m, man); gtk_widget_set_sensitive(w->s, man);
	})), dtw);
	g_signal_connect(sync_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
		gchar* av[] = { const_cast<gchar*>("pkexec"), const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"),
			const_cast<gchar*>("timedatectl set-ntp true; systemctl restart systemd-timesyncd 2>/dev/null || chronyc makestep 2>/dev/null || ntpdate -u pool.ntp.org 2>/dev/null || true"), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	})), nullptr);

	gtk_box_pack_start(GTK_BOX(box), ntp_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), cal, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), tbox, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), prev_lbl, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_APPLY) {
		bool use_ntp = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ntp_chk));
		std::string cmd = use_ntp ? "timedatectl set-ntp true" : [&]() {
			guint y=0, mo=0, dy=0; gtk_calendar_get_date(GTK_CALENDAR(cal), &y, &mo, &dy);
			char ts[64]; std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02d:%02d:%02d", y, mo+1, dy,
				gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(h_sp)),
				gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(m_sp)),
				gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(s_sp)));
			return std::string("timedatectl set-ntp false && timedatectl set-time '") + ts + "' || (date -s '" + ts + "' && hwclock -w)";
		}();
		gchar* av[] = { const_cast<gchar*>("pkexec"), const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_sync(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
		if (g_panel && g_panel->clock_lbl) gtk_widget_queue_draw(g_panel->clock_lbl);
	}
	gtk_widget_destroy(dlg);
}


static GtkWidget* build_whisker_popover(GtkWidget*, AppState* app) {
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* pop = make_panel_popup_window(vbox);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 8);
	bool is11 = (g_panel && g_panel->cfg.win11_style);
	gtk_widget_set_size_request(vbox, is11 ? 540 : 440, is11 ? 440 : 380);

	GtkWidget* search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Search apps (Right-click to Pin)...");
	gtk_box_pack_start(GTK_BOX(vbox), search, FALSE, FALSE, 0);

	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* app_list = gtk_list_box_new();
	GtkWidget* app_sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(app_sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(app_sc), app_list);
	gtk_box_pack_start(GTK_BOX(hbox), app_sc, TRUE, TRUE, 0);

	gtk_box_pack_start(GTK_BOX(hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);

	// Built-in Places column inside Start Menu
	GtkWidget* places_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_widget_set_size_request(places_box, 155, -1);
	GtkWidget* pl_hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(pl_hdr), "<b>Places</b>");
	gtk_widget_set_halign(pl_hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(places_box), pl_hdr, FALSE, FALSE, 4);

	const char* hm = std::getenv("HOME");
	std::string h = hm ? hm : "/";
	std::vector<std::pair<std::string, std::pair<std::string, const char*>>> places = {
		{"Home", {h, "user-home-symbolic"}},
		{"Desktop", {h + "/Desktop", "user-desktop-symbolic"}},
		{"Downloads", {h + "/Downloads", "folder-download-symbolic"}},
		{"Documents", {h + "/Documents", "folder-documents-symbolic"}},
		{"Pictures", {h + "/Pictures", "folder-pictures-symbolic"}},
		{"Music", {h + "/Music", "folder-music-symbolic"}},
		{"Videos", {h + "/Videos", "folder-videos-symbolic"}},
		{"Computer", {"computer:///", "computer-symbolic"}},
		{"File System", {"/", "drive-harddisk-symbolic"}},
		{"Trash", {"trash:///", "user-trash-symbolic"}}
	};
	for (const auto& pl : places) {
		GtkWidget* pb = gtk_button_new();
		gtk_button_set_relief(GTK_BUTTON(pb), GTK_RELIEF_NONE);
		GtkWidget* ph = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_box_pack_start(GTK_BOX(ph), gtk_image_new_from_icon_name(pl.second.second, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
		GtkWidget* lbl = gtk_label_new(pl.first.c_str());
		gtk_widget_set_halign(lbl, GTK_ALIGN_START);
		gtk_box_pack_start(GTK_BOX(ph), lbl, TRUE, TRUE, 0);
		gtk_container_add(GTK_CONTAINER(pb), ph);
		auto* pd = new std::pair<GtkWidget*, std::string>(pop, pl.second.first);
		g_signal_connect_data(pb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* x = static_cast<std::pair<GtkWidget*, std::string>*>(d);
			gtk_widget_hide(x->first);
			open_new_window_for_path(x->second);
		})), pd, [](gpointer d, GClosure*) { delete static_cast<std::pair<GtkWidget*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(places_box), pb, FALSE, FALSE, 0);
	}
	gtk_box_pack_start(GTK_BOX(places_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
	GtkWidget* pref_btn = gtk_button_new_with_label("Panel Settings...");
	gtk_button_set_relief(GTK_BUTTON(pref_btn), GTK_RELIEF_NONE);
	auto* p_pair = new std::pair<GtkWidget*, AppState*>(pop, app);
	g_signal_connect_data(pref_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* x = static_cast<std::pair<GtkWidget*, AppState*>*>(d);
		gtk_widget_hide(x->first);
		show_panel_preferences_dialog(x->second);
	})), p_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<GtkWidget*, AppState*>*>(d); }, static_cast<GConnectFlags>(0));
	GtkWidget* lo_btn = gtk_button_new_with_label("Log Out...");
	gtk_button_set_relief(GTK_BUTTON(lo_btn), GTK_RELIEF_NONE);
	g_signal_connect(lo_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		gtk_widget_hide(GTK_WIDGET(d));
		const char* xdg = std::getenv("XDG_CURRENT_DESKTOP");
		const char* dsk = std::getenv("DESKTOP_SESSION");
		std::string env = to_lower(std::string(xdg ? xdg : "") + " " + (dsk ? dsk : ""));
		const char* cmd = (env.find("xfce") != std::string::npos) ? "xfce4-session-logout --logout"
			: (env.find("lxde") != std::string::npos) ? "lxsession-logout"
			: (env.find("openbox") != std::string::npos) ? "openbox --exit"
			: (env.find("fluxbox") != std::string::npos) ? "fluxbox-remote exit || pkill -TERM -x fluxbox"
			: "xfce4-session-logout --logout 2>/dev/null || openbox --exit 2>/dev/null || fluxbox-remote exit 2>/dev/null || loginctl terminate-session \"$XDG_SESSION_ID\"";
		gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
		g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	})), pop);
	gtk_box_pack_end(GTK_BOX(places_box), lo_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(places_box), pref_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), places_box, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), hbox, TRUE, TRUE, 0);

	auto fill_apps = [app_list, pop](const std::string& q_raw) {
		GList* ch = gtk_container_get_children(GTK_CONTAINER(app_list));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		std::string q = to_lower(q_raw);
		for (const auto& item : load_installed_apps()) {
			if (!q.empty() && to_lower(item.name).find(q) == std::string::npos && to_lower(item.comment).find(q) == std::string::npos) continue;
			GtkWidget* row = gtk_list_box_row_new();
			GtkWidget* rh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
			gtk_container_set_border_width(GTK_CONTAINER(rh), 4);
			GtkWidget* ico = item.icon.empty() ? gtk_image_new_from_icon_name("application-x-executable", GTK_ICON_SIZE_LARGE_TOOLBAR)
				: gtk_image_new_from_icon_name(item.icon.c_str(), GTK_ICON_SIZE_LARGE_TOOLBAR);
			gtk_image_set_pixel_size(GTK_IMAGE(ico), 24);
			GtkWidget* lbl = gtk_label_new(item.name.c_str());
			gtk_widget_set_halign(lbl, GTK_ALIGN_START);
			gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
			gtk_box_pack_start(GTK_BOX(rh), ico, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(rh), lbl, TRUE, TRUE, 0);
			gtk_container_add(GTK_CONTAINER(row), rh);
			g_object_set_data_full(G_OBJECT(row), "exec_cmd", g_strdup(item.exec.c_str()), g_free);
			std::string spec = item.name + ";" + item.icon + ";" + item.exec;
			g_object_set_data_full(G_OBJECT(row), "pin_spec", g_strdup(spec.c_str()), g_free);
			gtk_widget_add_events(row, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(row, "button-press-event", G_CALLBACK((+[](GtkWidget* rw, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3 && g_panel) {
					const char* sp = static_cast<const char*>(g_object_get_data(G_OBJECT(rw), "pin_spec"));
					if (sp && std::find(g_panel->cfg.quick_apps.begin(), g_panel->cfg.quick_apps.end(), sp) == g_panel->cfg.quick_apps.end()) {
						g_panel->cfg.quick_apps.emplace_back(sp);
						g_panel->cfg.save();
						if (g_active_panel_popup) gtk_widget_hide(g_active_panel_popup);
						g_active_panel_popup = nullptr;
						g_idle_add(+[](gpointer) -> gboolean { if (g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr);
					}
					return TRUE;
				}
				return FALSE;
			})), nullptr);
			gtk_list_box_insert(GTK_LIST_BOX(app_list), row, -1);
		}
		gtk_widget_show_all(app_list);
	};
	fill_apps("");
	auto* f_fn = new decltype(fill_apps)(fill_apps);
	g_object_set_data_full(G_OBJECT(search), "fill_fn", f_fn, [](gpointer d) { delete static_cast<decltype(fill_apps)*>(d); });
	g_signal_connect(search, "search-changed", G_CALLBACK((+[](GtkSearchEntry* se, gpointer d) {
		(*static_cast<decltype(fill_apps)*>(d))(gtk_entry_get_text(GTK_ENTRY(se)));
	})), f_fn);
	g_signal_connect(app_list, "row-activated", G_CALLBACK((+[](GtkListBox*, GtkListBoxRow* r, gpointer d) {
		const char* cmd = static_cast<const char*>(g_object_get_data(G_OBJECT(r), "exec_cmd"));
		gtk_widget_hide(GTK_WIDGET(d));
		if (cmd && *cmd) {
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
			g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
		}
	})), pop);

	if (is11) gtk_style_context_add_class(gtk_widget_get_style_context(pop), "w11-start-pop");
	return pop;
}

static int query_volume_percent(bool* out_muted = nullptr) {
	if (out_muted) *out_muted = false;
	gchar* out = nullptr;
	const gchar* cmd = R"SH(v=$(pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null | grep -o '[0-9]\+%' | head -n1 | tr -d '%'); if [ -n "$v" ]; then m=$(pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null | grep -q yes && echo 1 || echo 0); echo "$v $m"; else amixer sget Master 2>/dev/null | awk -F'[][]' '/%/ {gsub(/%/,"",$2); m=($4=="off"?1:0); print $2, m; exit}'; fi)SH";
	gchar* argv[] = { const_cast<gchar*>("timeout"), const_cast<gchar*>("-k"), const_cast<gchar*>("0.2"), const_cast<gchar*>("0.4"),
	                  const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd), nullptr };
	int pct = 50;
	if (g_spawn_sync(nullptr, argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
		int v = 50, m = 0;
		if (std::sscanf(out, "%d %d", &v, &m) >= 1) {
			if (v >= 0 && v <= 150) pct = v;
			if (out_muted) *out_muted = (m == 1);
		}
	}
	g_free(out);
	return pct;
}

static void set_volume_percent(int pct) {
	pct = std::clamp(pct, 0, 100);
	std::string cmd = "pactl set-sink-volume @DEFAULT_SINK@ " + std::to_string(pct) + "% 2>/dev/null || amixer -q sset Master " + std::to_string(pct) + "% 2>/dev/null";
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
}

static void toggle_volume_mute() {
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"),
		const_cast<gchar*>("pactl set-sink-mute @DEFAULT_SINK@ toggle 2>/dev/null || amixer -q sset Master toggle 2>/dev/null"), nullptr };
	g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
}

static void update_volume_button(PanelRuntime* pr) {
	if (!pr || !pr->vol_btn) return;
	bool muted = false;
	int pct = query_volume_percent(&muted);
	const char* ico = muted || pct == 0 ? "audio-volume-muted-symbolic"
		: (pct < 35 ? "audio-volume-low-symbolic" : (pct < 70 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic"));
	gtk_button_set_image(GTK_BUTTON(pr->vol_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU));
	std::string tip = muted ? "Volume: Muted" : ("Volume: " + std::to_string(pct) + "%");
	gtk_widget_set_tooltip_text(pr->vol_btn, tip.c_str());
}

static void update_sysmon_label(PanelRuntime* pr) {
	if (!pr || !pr->sysmon_lbl) return;
	int cpu_pct = 0, ram_pct = 0;
	{ std::ifstream f("/proc/stat"); std::string tag; uint64_t u=0,n=0,sy=0,id=0,io=0,ir=0,so=0,st=0;
	  if ((f >> tag >> u >> n >> sy >> id >> io >> ir >> so >> st) && tag == "cpu") {
	    uint64_t idle = id + io, tot = u + n + sy + idle + ir + so + st;
	    if (pr->prev_cpu_tot > 0 && tot > pr->prev_cpu_tot)
	      cpu_pct = static_cast<int>(((tot - pr->prev_cpu_tot - (idle - pr->prev_cpu_idle)) * 100ULL) / (tot - pr->prev_cpu_tot));
	    pr->prev_cpu_tot = tot; pr->prev_cpu_idle = idle;
	  }
	}
	{ std::ifstream f("/proc/meminfo"); std::string k; uint64_t val=0, mtot=0, mavail=0;
	  while (f >> k >> val) { f.ignore(256, '\n'); if (k == "MemTotal:") mtot = val; else if (k == "MemAvailable:") mavail = val; }
	  if (mtot > 0 && mtot >= mavail) ram_pct = static_cast<int>(((mtot - mavail) * 100ULL) / mtot);
	}
	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right"); char buf[48]; std::snprintf(buf, sizeof(buf), vert ? "CPU %d%%\nRAM %d%%" : "CPU %d%%  RAM %d%%", cpu_pct, ram_pct);
	gtk_label_set_text(GTK_LABEL(pr->sysmon_lbl), buf);
}

static void update_battery_button(PanelRuntime* pr) {
	if (!pr || !pr->bat_btn) return;
	std::error_code ec;
	int cap = -1; bool charging = false;
	fs::path ps_dir("/sys/class/power_supply");
	if (fs::exists(ps_dir, ec)) {
		for (const auto& de : fs::directory_iterator(ps_dir, ec)) {
			std::string nm = de.path().filename().string();
			if (nm.rfind("BAT", 0) == 0) {
				std::ifstream cf(de.path() / "capacity");
				if (cf >> cap) {}
				std::ifstream sf(de.path() / "status");
				std::string st;
				if (std::getline(sf, st) && st.find("Charging") != std::string::npos) charging = true;
				break;
			}
		}
	}
	if (cap < 0) {
		gtk_button_set_image(GTK_BUTTON(pr->bat_btn), gtk_image_new_from_icon_name("ac-adapter-symbolic", GTK_ICON_SIZE_MENU));
		gtk_widget_set_tooltip_text(pr->bat_btn, "Power: AC / Desktop");
		return;
	}
	const char* ico = charging ? "battery-full-charging-symbolic"
		: (cap >= 80 ? "battery-full-symbolic" : (cap >= 40 ? "battery-good-symbolic" : (cap >= 15 ? "battery-low-symbolic" : "battery-caution-symbolic")));
	gtk_button_set_image(GTK_BUTTON(pr->bat_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU));
	std::string tip = "Battery: " + std::to_string(cap) + "%" + (charging ? " (Charging)" : "");
	gtk_widget_set_tooltip_text(pr->bat_btn, tip.c_str());
}

static void configure_tray_socket(GtkWidget* sock, int tsz) {
	gtk_widget_set_size_request(sock, tsz, tsz);
	gtk_widget_set_app_paintable(sock, TRUE);
	g_signal_connect(sock, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w); gw && GDK_IS_X11_WINDOW(gw)) {
			XSetWindowBackground(GDK_WINDOW_XDISPLAY(gw), GDK_WINDOW_XID(gw), 0);
			XClearWindow(GDK_WINDOW_XDISPLAY(gw), GDK_WINDOW_XID(gw));
		}
	}), nullptr);
	g_signal_connect(sock, "draw", G_CALLBACK((+[](GtkWidget*, cairo_t* cr, gpointer) -> gboolean {
		cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr); cairo_restore(cr);
		return FALSE;
	})), nullptr);
	g_signal_connect(sock, "plug-removed", G_CALLBACK((+[](GtkSocket* w, gpointer) -> gboolean {
		gtk_widget_destroy(GTK_WIDGET(w)); return TRUE;
	})), nullptr);
}

static GdkFilterReturn x11_tray_filter(GdkXEvent* xev, GdkEvent*, gpointer d) {
	auto* pr = static_cast<PanelRuntime*>(d);
	XEvent* ev = static_cast<XEvent*>(xev);
	if (!pr || !pr->tray_box || !GTK_IS_CONTAINER(pr->tray_box)) return GDK_FILTER_CONTINUE;
	if (ev->type == ClientMessage) {
		GdkDisplay* gd = gdk_display_get_default();
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Atom a_op = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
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
			int tsz = std::clamp(pr->cfg.size - 12, 16, 32);
			configure_tray_socket(sock, tsz);
			gtk_box_pack_start(GTK_BOX(pr->tray_box), sock, FALSE, FALSE, 2);
			gtk_widget_show_all(pr->tray_box);
			gtk_widget_realize(sock);
			gtk_socket_add_id(GTK_SOCKET(sock), icon_win);
			XResizeWindow(dpy, icon_win, tsz, tsz);
			XMapRaised(dpy, icon_win);
			XSync(dpy, False);
			gtk_widget_queue_resize(pr->tray_box);
			if (gd) gdk_x11_display_error_trap_pop_ignored(gd);

		}
	}
	return GDK_FILTER_CONTINUE;
}


static void apply_panel_geometry(PanelRuntime* pr) {
	if (!pr || !pr->win) return;
	GdkDisplay* gd = gdk_display_get_default();
	GdkMonitor* mon = gd ? gdk_display_get_primary_monitor(gd) : nullptr;
	if (!mon && gd && gdk_display_get_n_monitors(gd) > 0) mon = gdk_display_get_monitor(gd, 0);
	GdkRectangle wa{0, 0, 1024, 768};
	if (mon) gdk_monitor_get_geometry(mon, &wa);

	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right");
	int eff_sz = (pr->cfg.autohide && pr->hidden_now) ? 3 : pr->cfg.size;
	int w = vert ? eff_sz : wa.width;
	int h = vert ? wa.height : eff_sz;
	int x = wa.x, y = wa.y;
	if (pr->cfg.position == "bottom") y = wa.y + wa.height - h;
	else if (pr->cfg.position == "right") x = wa.x + wa.width - w;

	gtk_window_resize(GTK_WINDOW(pr->win), w, h);
	gtk_window_move(GTK_WINDOW(pr->win), x, y);

	GdkWindow* gw = gtk_widget_get_window(pr->win);
	if (gw && GDK_IS_X11_WINDOW(gw)) {
		Display* dpy = gdk_x11_display_get_xdisplay(gd);
		Window xw = gdk_x11_window_get_xid(gw);
		Atom a_strut = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
		long strut[12] = {0};
		if (!pr->cfg.autohide) {
			if (pr->cfg.position == "left") { strut[0] = w; strut[4] = y; strut[5] = y + h - 1; }
			else if (pr->cfg.position == "right") { strut[1] = w; strut[6] = y; strut[7] = y + h - 1; }
			else if (pr->cfg.position == "top") { strut[2] = h; strut[8] = x; strut[9] = x + w - 1; }
			else { strut[3] = h; strut[10] = x; strut[11] = x + w - 1; }
		}
		XChangeProperty(dpy, xw, a_strut, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(strut), 12);
		if (pr->tray_owner != None) {
			long orient = vert ? 1 : 0;
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&orient), 1);
			GdkVisual* gvis = gdk_window_get_visual(gw); VisualID vid = gvis ? XVisualIDFromVisual(gdk_x11_visual_get_xvisual(gvis)) : XVisualIDFromVisual(DefaultVisual(dpy, DefaultScreen(dpy)));
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_VISUAL", False), XA_VISUALID, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&vid), 1);
		}
	}
}

void show_panel_preferences_dialog(AppState* app) {
	if (!g_panel) return;
	PanelRuntime* pr = g_panel;
	GtkWindow* par = (app && app->window) ? GTK_WINDOW(app->window) : GTK_WINDOW(pr->win);
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Panel Preferences", par, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 420, 420);
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 12);

	GtkWidget* grid = gtk_grid_new();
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

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Panel Position:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), pos_cb, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Row Size (px):"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), sz_spin, 1, 1, 1, 1);
	GtkWidget* clk_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(clk_cb), "12-Hour (AM/PM)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(clk_cb), "24-Hour");
	gtk_combo_box_set_active(GTK_COMBO_BOX(clk_cb), pr->cfg.clock_24h ? 1 : 0);
	g_signal_connect(clk_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.clock_24h = (gtk_combo_box_get_active(cb) == 1);
		p->cfg.save();
		if (p->clock_lbl) gtk_widget_queue_draw(p->clock_lbl);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Clock Format:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), clk_cb, 1, 2, 1, 1);
	GtkWidget* ah_chk = gtk_check_button_new_with_label("Auto-hide panel when pointer leaves");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ah_chk), pr->cfg.autohide);
	g_signal_connect(ah_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.autohide = gtk_toggle_button_get_active(b);
		p->hidden_now = p->cfg.autohide;
		p->cfg.save();
		apply_panel_geometry(p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), ah_chk, 0, 3, 2, 1);
	GtkWidget* dt_chk = gtk_check_button_new_with_label("Show date on clock");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dt_chk), pr->cfg.show_date);
	g_signal_connect(dt_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.show_date = gtk_toggle_button_get_active(b);
		p->cfg.save();
		rebuild_panel_widgets(p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), dt_chk, 0, 4, 2, 1);
	GtkWidget* sty_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sty_cb), "Windows 7 (Classic Left)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sty_cb), "Windows 11 (Centered Taskbar & Start)");
	gtk_combo_box_set_active(GTK_COMBO_BOX(sty_cb), pr->cfg.win11_style ? 1 : 0);
	g_signal_connect(sty_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* p = static_cast<PanelRuntime*>(d);
		p->cfg.win11_style = (gtk_combo_box_get_active(cb) == 1);
		p->cfg.save(); rebuild_panel_widgets(p);
	})), pr);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Panel Style:"), 0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), sty_cb, 1, 5, 1, 1);
	gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

	GtkListStore* st = gtk_list_store_new(3, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING);
	for (const auto& it : pr->cfg.plugins) {
		GtkTreeIter iter; gtk_list_store_append(st, &iter);
		gtk_list_store_set(st, &iter, 0, it.enabled, 1, it.label.c_str(), 2, it.id.c_str(), -1);
	}
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Show", tog, "active", 0, nullptr);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Plugin", gtk_cell_renderer_text_new(), "text", 1, nullptr);

	auto sync_cfg = [pr, st]() {
		pr->cfg.plugins.clear();
		GtkTreeIter it;
		for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(st), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(st), &it)) {
			gboolean en = TRUE; gchar *lbl = nullptr, *id = nullptr;
			gtk_tree_model_get(GTK_TREE_MODEL(st), &it, 0, &en, 1, &lbl, 2, &id, -1);
			if (id && lbl) pr->cfg.plugins.push_back({id, lbl, en != FALSE});
			g_free(lbl); g_free(id);
		}
		pr->cfg.save();
		rebuild_panel_widgets(pr);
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
		apply_panel_geometry(p);
	})), pr);

	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sc), GTK_SHADOW_IN);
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
	gtk_box_pack_start(GTK_BOX(ord_row), up_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ord_row), dn_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), ord_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vbox, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
}

static void rebuild_panel_widgets(PanelRuntime* pr) {
	if (!pr || !pr->win) return;
	g_active_panel_popup = nullptr;
	std::vector<Window> saved_plugs;
	if (pr->tray_box) {
		GList* ch = gtk_container_get_children(GTK_CONTAINER(pr->tray_box));
		for (GList* l = ch; l; l = l->next) {
			if (GTK_IS_SOCKET(l->data)) {
				GdkWindow* pw = gtk_socket_get_plug_window(GTK_SOCKET(l->data));
				if (pw && GDK_IS_X11_WINDOW(pw)) saved_plugs.push_back(gdk_x11_window_get_xid(pw));
			}
		}
		g_list_free(ch);
	}
	if (pr->box) gtk_widget_destroy(pr->box);
	bool vert = (pr->cfg.position == "left" || pr->cfg.position == "right");
	pr->box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_container_set_border_width(GTK_CONTAINER(pr->box), 2);
	gtk_container_add(GTK_CONTAINER(pr->win), pr->box);
	GtkStyleContext* wsc = gtk_widget_get_style_context(pr->win);
	if (pr->cfg.win11_style) {
		gtk_style_context_add_class(wsc, "w11-panel");
		if (!vert) gtk_box_pack_start(GTK_BOX(pr->box), gtk_label_new(""), TRUE, TRUE, 0);
	} else gtk_style_context_remove_class(wsc, "w11-panel");
	pr->task_box = nullptr; pr->tray_box = nullptr; pr->clock_lbl = nullptr; pr->vol_btn = nullptr; pr->bat_btn = nullptr; pr->sysmon_lbl = nullptr; pr->last_task_sig.clear();

	for (const auto& item : pr->cfg.plugins) {
		if (!item.enabled) continue;
		if (item.id == "whisker") {
			GtkWidget* mb = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(mb), GTK_RELIEF_NONE);
			GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_icon_name("view-app-grid-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			if (!vert) gtk_box_pack_start(GTK_BOX(hb), gtk_label_new("Start"), FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(mb), hb);
			GtkWidget* wpop = build_whisker_popover(mb, pr->app);
			g_object_set_data_full(G_OBJECT(mb), "wpop", wpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_signal_connect(mb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) { toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d)); })), wpop);
			gtk_box_pack_start(GTK_BOX(pr->box), mb, FALSE, FALSE, 0);
		} else if (item.id == "places") {
			GtkWidget* pb = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(pb), GTK_RELIEF_NONE);
			GtkWidget* ph = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			gtk_box_pack_start(GTK_BOX(ph), gtk_image_new_from_icon_name("folder-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			if (!vert) gtk_box_pack_start(GTK_BOX(ph), gtk_label_new("Places"), FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(pb), ph);
			GtkWidget* pvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2); gtk_container_set_border_width(GTK_CONTAINER(pvb), 6);
			GtkWidget* ppop = make_panel_popup_window(pvb);
			const char* hm = std::getenv("HOME"); std::string h = hm ? hm : "/";
			std::vector<std::tuple<const char*,std::string,const char*>> pls = {
				{"Home",h,"user-home-symbolic"},{"Desktop",h+"/Desktop","user-desktop-symbolic"},{"Downloads",h+"/Downloads","folder-download-symbolic"},
				{"Documents",h+"/Documents","folder-documents-symbolic"},{"Pictures",h+"/Pictures","folder-pictures-symbolic"},{"Music",h+"/Music","folder-music-symbolic"},
				{"Videos",h+"/Videos","folder-videos-symbolic"},{"Computer","computer:///","computer-symbolic"},{"File System","/","drive-harddisk-symbolic"},{"Trash","trash:///","user-trash-symbolic"}
			};
			for (const auto& it : pls) {
				GtkWidget* b = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				GtkWidget* bh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				gtk_box_pack_start(GTK_BOX(bh), gtk_image_new_from_icon_name(std::get<2>(it), GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
				GtkWidget* l = gtk_label_new(std::get<0>(it)); gtk_widget_set_halign(l, GTK_ALIGN_START);
				gtk_box_pack_start(GTK_BOX(bh), l, TRUE, TRUE, 0); gtk_container_add(GTK_CONTAINER(b), bh);
				auto* pd = new std::pair<GtkWidget*,std::string>(ppop, std::get<1>(it));
				g_signal_connect_data(b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d){ auto* x=static_cast<std::pair<GtkWidget*,std::string>*>(d); gtk_widget_hide(x->first); open_new_window_for_path(x->second); })), pd, [](gpointer d, GClosure*){ delete static_cast<std::pair<GtkWidget*,std::string>*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(pvb), b, FALSE, FALSE, 0);
			}
			g_object_set_data_full(G_OBJECT(pb), "ppop", ppop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_signal_connect(pb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d){ toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d)); })), ppop);
			gtk_box_pack_start(GTK_BOX(pr->box), pb, FALSE, FALSE, 0);
		} else if (item.id == "quicklaunch") {
			GtkWidget* qb = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);
			std::vector<std::tuple<std::string,std::string,std::string>> entries = {
				{"Thunar++", "system-file-manager", "thunar-cpp"},
				{"Terminal", "utilities-terminal", "xfce4-terminal || x-terminal-emulator"},
				{"Web Browser", "web-browser", "x-www-browser"}
			};
			for (const auto& qa : pr->cfg.quick_apps) {
				size_t t1 = qa.find(';'), t2 = (t1 == std::string::npos) ? std::string::npos : qa.find(';', t1 + 1);
				if (t2 != std::string::npos) entries.emplace_back(qa.substr(0, t1), qa.substr(t1 + 1, t2 - t1 - 1), qa.substr(t2 + 1));
			}
			for (const auto& e : entries) {
				GtkWidget* b = gtk_button_new(); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				GtkWidget* im = gtk_image_new_from_icon_name(std::get<1>(e).empty() ? "application-x-executable" : std::get<1>(e).c_str(), GTK_ICON_SIZE_MENU);
				gtk_image_set_pixel_size(GTK_IMAGE(im), 18); gtk_container_add(GTK_CONTAINER(b), im);
				gtk_widget_set_tooltip_text(b, std::get<0>(e).c_str());
				g_object_set_data_full(G_OBJECT(b), "qcmd", g_strdup(std::get<2>(e).c_str()), g_free);
				std::string qspec = std::get<0>(e) + ";" + std::get<1>(e) + ";" + std::get<2>(e);
				g_object_set_data_full(G_OBJECT(b), "qspec", g_strdup(qspec.c_str()), g_free);
				gtk_widget_add_events(b, GDK_BUTTON_PRESS_MASK);
				g_signal_connect(b, "button-press-event", G_CALLBACK((+[](GtkWidget* btn, GdkEventButton* ev, gpointer) -> gboolean {
					if (ev->type == GDK_BUTTON_PRESS && ev->button == 3 && g_panel) {
						const char* qs = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qspec"));
						auto& qa = g_panel->cfg.quick_apps;
						auto it = qs ? std::find(qa.begin(), qa.end(), qs) : qa.end();
						if (it != qa.end()) { qa.erase(it); g_panel->cfg.save(); g_active_panel_popup = nullptr; g_idle_add(+[](gpointer) -> gboolean { if (g_panel) rebuild_panel_widgets(g_panel); return G_SOURCE_REMOVE; }, nullptr); return TRUE; }
					}
					return FALSE;
				})), nullptr);
				g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer) {
					const char* c = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "qcmd"));
					if (c && *c) { gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(c), nullptr }; g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr); }
				})), nullptr);
				gtk_box_pack_start(GTK_BOX(qb), b, FALSE, FALSE, 0);
			}
			gtk_box_pack_start(GTK_BOX(pr->box), qb, FALSE, FALSE, 2);
		} else if (item.id == "show_desktop") {
			GtkWidget* b = gtk_button_new();
			GtkWidget* strip = gtk_drawing_area_new();
			gtk_widget_set_size_request(strip, vert ? -1 : 4, vert ? 4 : -1);
			gtk_container_add(GTK_CONTAINER(b), strip);
			gtk_widget_set_size_request(b, vert ? -1 : 4, vert ? 4 : -1);
			gtk_style_context_add_class(gtk_widget_get_style_context(b), "tpp-show-desk");
			gtk_widget_set_tooltip_text(b, "Show Desktop");
			g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) { x11_toggle_show_desktop(); })), nullptr);
			gtk_box_pack_start(GTK_BOX(pr->box), b, FALSE, FALSE, 0);
		} else if (item.id == "window_buttons") {
			pr->task_box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);
			
			GtkWidget* tsc = gtk_scrolled_window_new(nullptr, nullptr);
			gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tsc), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
			gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(tsc), TRUE);
			if (pr->cfg.win11_style) gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(tsc), 460);
			gtk_widget_add_events(tsc, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(tsc, "scroll-event", G_CALLBACK((+[](GtkWidget* sw, GdkEventScroll* ev, gpointer) -> gboolean {
				GtkAdjustment* ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sw));
				if (!ha) return FALSE;
				double d = (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) ? -36.0
				         : (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) ? 36.0 : (ev->delta_y * 36.0);
				gtk_adjustment_set_value(ha, std::clamp(gtk_adjustment_get_value(ha) + d, 0.0, std::max(0.0, gtk_adjustment_get_upper(ha) - gtk_adjustment_get_page_size(ha))));
				return TRUE;
			})), nullptr);
			gtk_container_add(GTK_CONTAINER(tsc), pr->task_box);
			gtk_box_pack_start(GTK_BOX(pr->box), tsc, FALSE, FALSE, 0);
			refresh_window_buttons(pr, true);
		} else if (item.id == "separator") {
			GtkWidget* sep = gtk_separator_new(vert ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
			gtk_box_pack_start(GTK_BOX(pr->box), sep, TRUE, TRUE, 4);
		} else if (item.id == "systray") {
			pr->tray_box = gtk_box_new(vert ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 2);

			gtk_box_pack_start(GTK_BOX(pr->box), pr->tray_box, FALSE, FALSE, 2);
		} else if (item.id == "volume") {
			pr->vol_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(pr->vol_btn), GTK_RELIEF_NONE);
			GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
			gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
			GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
			gtk_widget_set_size_request(sc, 150, -1);
			gtk_range_set_value(GTK_RANGE(sc), query_volume_percent());
			g_signal_connect(sc, "value-changed", G_CALLBACK((+[](GtkRange* r, gpointer d) {
				set_volume_percent(static_cast<int>(gtk_range_get_value(r)));
				update_volume_button(static_cast<PanelRuntime*>(d));
			})), pr);
			GtkWidget* mbtn = gtk_button_new_with_label("Mute / Unmute");
			g_signal_connect(mbtn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				toggle_volume_mute();
				update_volume_button(static_cast<PanelRuntime*>(d));
			})), pr);
			gtk_box_pack_start(GTK_BOX(vb), sc, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vb), mbtn, FALSE, FALSE, 0);
			GtkWidget* vpop = make_panel_popup_window(vb);
			g_object_set_data_full(G_OBJECT(pr->vol_btn), "vpop", vpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_object_set_data(G_OBJECT(vpop), "vol_scale", sc);
			g_signal_connect(pr->vol_btn, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
					toggle_volume_mute();
					update_volume_button(static_cast<PanelRuntime*>(d));
					return TRUE;
				}
				return FALSE;
			})), pr);
			g_signal_connect(pr->vol_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
				if (GtkWidget* scw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "vol_scale"))) {
					g_signal_handlers_block_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, g_panel);
					gtk_range_set_value(GTK_RANGE(scw), query_volume_percent());
					g_signal_handlers_unblock_matched(scw, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, g_panel);
				}
				toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d));
			})), vpop);
			gtk_widget_add_events(pr->vol_btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			g_signal_connect(pr->vol_btn, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
				int cur = query_volume_percent();
				int delta = (ev->direction == GDK_SCROLL_UP || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y < 0)) ? 5
				          : (ev->direction == GDK_SCROLL_DOWN || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y > 0)) ? -5 : 0;
				if (delta != 0) { set_volume_percent(cur + delta); update_volume_button(static_cast<PanelRuntime*>(d)); return TRUE; }
				return FALSE;
			})), pr);
			update_volume_button(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->vol_btn, FALSE, FALSE, 0);
		} else if (item.id == "sysmon") {
			GtkWidget* sb = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(sb), GTK_RELIEF_NONE);
			pr->sysmon_lbl = gtk_label_new("CPU 0%  RAM 0%");
			gtk_container_add(GTK_CONTAINER(sb), pr->sysmon_lbl);
			g_signal_connect(sb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
				gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>("xfce4-taskmanager 2>/dev/null || mate-system-monitor 2>/dev/null || x-terminal-emulator -e top &"), nullptr };
				g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
			})), nullptr);
			update_sysmon_label(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), sb, FALSE, FALSE, 2);
		} else if (item.id == "battery") {
			pr->bat_btn = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(pr->bat_btn), GTK_RELIEF_NONE);
			GtkWidget* pvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
			gtk_container_set_border_width(GTK_CONTAINER(pvb), 8);
			auto add_pwr = [&](const char* lbl, const char* cmd) {
				GtkWidget* b = gtk_button_new_with_label(lbl);
				gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
				g_object_set_data_full(G_OBJECT(b), "pcmd", g_strdup(cmd), g_free);
				g_signal_connect(b, "clicked", G_CALLBACK((+[](GtkButton* btn, gpointer) {
					const char* c = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "pcmd"));
					if (c) { gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(c), nullptr }; g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr); }
				})), nullptr);
				gtk_box_pack_start(GTK_BOX(pvb), b, FALSE, FALSE, 0);
			};
			add_pwr("Suspend", "systemctl suspend");
			add_pwr("Restart", "systemctl reboot");
			add_pwr("Shut Down", "systemctl poweroff");
			GtkWidget* bpop = make_panel_popup_window(pvb);
			g_object_set_data_full(G_OBJECT(pr->bat_btn), "bpop", bpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			g_signal_connect(pr->bat_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) { toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d)); })), bpop);
			update_battery_button(pr);
			gtk_box_pack_start(GTK_BOX(pr->box), pr->bat_btn, FALSE, FALSE, 0);
		} else if (item.id == "clock") {
			GtkWidget* cb = gtk_button_new();
			gtk_button_set_relief(GTK_BUTTON(cb), GTK_RELIEF_NONE);
			gtk_style_context_add_class(gtk_widget_get_style_context(cb), "tpp-clock-btn");
			GtkWidget* da = gtk_drawing_area_new();
			int ch = std::max(22, pr->cfg.size - 2);
			int dw0 = static_cast<int>((ch - 2) * 0.56 + 0.5);
			int gap0 = std::max(3, static_cast<int>(dw0 * 0.28 + 0.5));
			int base_w = dw0 * (pr->cfg.clock_24h ? 4 : 5) + gap0 * (pr->cfg.clock_24h ? 4 : 5) + 12;
			gtk_widget_set_size_request(da, vert ? pr->cfg.size - 4 : (pr->cfg.show_date ? base_w + 54 : base_w), vert ? 44 : ch);
			g_signal_connect(da, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer dptr) -> gboolean {
				auto* p = static_cast<PanelRuntime*>(dptr);
				time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
				bool is24 = (p && p->cfg.clock_24h);
				int hr = is24 ? tb.tm_hour : (tb.tm_hour % 12 == 0 ? 12 : tb.tm_hour % 12);
				int d[4] = {hr / 10, hr % 10, tb.tm_min / 10, tb.tm_min % 10};
				static const uint8_t segs[12] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F,0x77,0x73};
				GdkRGBA fg{0.9, 0.95, 1.0, 1.0};
				gtk_style_context_lookup_color(gtk_widget_get_style_context(w), "theme_fg_color", &fg);
				auto draw_dig = [&](double x, double y, double dw, double dh, int val, bool blank) {
					uint8_t m = blank ? 0 : segs[val];
					double t = std::max(1.8, dh * 0.11), h2 = dh * 0.5;
					double r[7][4] = {{x+t,y,dw-2*t,t},{x+dw-t,y+t,t,h2-1.5*t},{x+dw-t,y+h2+0.5*t,t,h2-1.5*t},
						{x+t,y+dh-t,dw-2*t,t},{x,y+h2+0.5*t,t,h2-1.5*t},{x,y+t,t,h2-1.5*t},{x+t,y+h2-0.5*t,dw-2*t,t}};
					for (int k = 0; k < 7; ++k) {
						cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, (m & (1 << k)) ? 0.95 : 0.12);
						cairo_rectangle(cr, r[k][0], r[k][1], r[k][2], r[k][3]); cairo_fill(cr);
					}
				};
				bool is_v = (p && (p->cfg.position == "left" || p->cfg.position == "right"));
				int ah = gtk_widget_get_allocated_height(w);
				double ox = is_v ? std::max(2.0, (gtk_widget_get_allocated_width(w) - 19.0) * 0.5) : 4.0;
				double oy = is_v ? 3.0 : std::max(2.0, (ah - 18.0) * 0.5);
				if (is_v) {
					draw_dig(ox, oy, 8, 14, d[0], !is24 && d[0] == 0); draw_dig(ox+11, oy, 8, 14, d[1], false);
					draw_dig(ox, oy+18, 8, 14, d[2], false); draw_dig(ox+11, oy+18, 8, 14, d[3], false);
				} else {
					double dh = std::clamp(ah - 4.0, 18.0, 46.0), dw = static_cast<int>(dh * 0.56 + 0.5), gap = std::max(3.0, dw * 0.28);
					oy = std::max(1.0, (ah - dh) * 0.5);
					double x = ox;
					draw_dig(x, oy, dw, dh, d[0], !is24 && d[0] == 0); x += dw + gap;
					draw_dig(x, oy, dw, dh, d[1], false); x += dw + gap * 1.1;
					cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, (tb.tm_sec % 2 == 0) ? 0.95 : 0.30);
					cairo_arc(cr, x + 1.0, oy + dh * 0.32, std::max(1.4, dh * 0.075), 0, 6.283);
					cairo_arc(cr, x + 1.0, oy + dh * 0.68, std::max(1.4, dh * 0.075), 0, 6.283); cairo_fill(cr);
					x += gap * 1.4;
					draw_dig(x, oy, dw, dh, d[2], false); x += dw + gap;
					draw_dig(x, oy, dw, dh, d[3], false); x += dw + gap * 1.5;
					double text_x = x;
					if (!is24) {
						draw_dig(x, oy, dw, dh, (tb.tm_hour >= 12) ? 11 : 10, false);
						text_x = x + dw + gap * 1.5;
					}
					if (p && p->cfg.show_date) {
						char dbuf[32] = ""; std::strftime(dbuf, sizeof(dbuf), is24 ? "%d %b" : "• %d %b", &tb);
						cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
						cairo_set_font_size(cr, 10.5); cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.90);
						cairo_move_to(cr, text_x, oy + 14.0); cairo_show_text(cr, dbuf);
					}
				}
				return FALSE;
			})), pr);
			pr->clock_lbl = da;
			gtk_container_add(GTK_CONTAINER(cb), da);
			GtkWidget* cal = gtk_calendar_new();
			GtkWidget* cpop = make_panel_popup_window(cal);
			g_object_set_data_full(G_OBJECT(cb), "cpop", cpop, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
			gtk_widget_add_events(cb, GDK_BUTTON_PRESS_MASK);
			g_signal_connect(cb, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
					auto* rt = static_cast<PanelRuntime*>(d);
					show_datetime_settings_dialog(rt && rt->win ? GTK_WINDOW(rt->win) : nullptr);
					return TRUE;
				}
				return FALSE;
			})), pr);
			g_signal_connect(cb, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) { toggle_panel_popup_window(GTK_WIDGET(b), GTK_WIDGET(d)); })), cpop);
			gtk_box_pack_start(GTK_BOX(pr->box), cb, FALSE, FALSE, 2);
		}
	}
	gtk_widget_show_all(pr->win);
	apply_panel_geometry(pr);
	if (pr->tray_box) {
		for (Window pw : saved_plugs) {
			GtkWidget* sk = gtk_socket_new(); int tsz = std::clamp(pr->cfg.size - 12, 16, 32);
			configure_tray_socket(sk, tsz);
			gtk_box_pack_start(GTK_BOX(pr->tray_box), sk, FALSE, FALSE, 2); gtk_widget_show(sk);
			gtk_socket_add_id(GTK_SOCKET(sk), pw);
		}
	}
}

void init_desktop_panel(AppState* app, const std::string& cli_panel_mode) {
	if (!app || !app->desktop_mode || g_panel) return;
	DesktopPanelConfig cfg; cfg.load();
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
		if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) gtk_widget_set_visual(pr->win, rgba);
	}
	gtk_window_set_type_hint(GTK_WINDOW(pr->win), GDK_WINDOW_TYPE_HINT_DOCK);
	gtk_window_set_keep_above(GTK_WINDOW(pr->win), TRUE);
	gtk_window_set_decorated(GTK_WINDOW(pr->win), FALSE);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pr->win), TRUE);
	gtk_window_set_skip_pager_hint(GTK_WINDOW(pr->win), TRUE);
	gtk_window_stick(GTK_WINDOW(pr->win));
	gtk_style_context_add_class(gtk_widget_get_style_context(pr->win), "tpp-panel");
	static bool panel_css_added = false;
	if (!panel_css_added) {
		panel_css_added = true;
		GtkCssProvider* pcss = gtk_css_provider_new();
		gtk_css_provider_load_from_data(pcss, ".tpp-panel button.tpp-show-desk { min-width: 4px; min-height: 4px; padding: 0; margin: 0; border-radius: 0; } .tpp-panel button.tpp-clock-btn { padding-top: 0; padding-bottom: 0; }", -1, nullptr);
		gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(pcss), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
		g_object_unref(pcss);
	}
	gtk_widget_add_events(pr->win, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
	pr->hidden_now = pr->cfg.autohide;
	g_signal_connect(pr->win, "enter-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventCrossing*, gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (p->hide_timer) { g_source_remove(p->hide_timer); p->hide_timer = 0; }
		if (p->cfg.autohide && p->hidden_now) { p->hidden_now = false; if (p->box) gtk_widget_show(p->box); apply_panel_geometry(p); }
		return FALSE;
	})), pr);
	g_signal_connect(pr->win, "leave-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventCrossing* ev, gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (!p->cfg.autohide || ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
		if (g_active_panel_popup && gtk_widget_get_visible(g_active_panel_popup)) return FALSE;
		if (p->hide_timer) g_source_remove(p->hide_timer);
		p->hide_timer = g_timeout_add(450, +[](gpointer x) -> gboolean {
			auto* rt = static_cast<PanelRuntime*>(x);
			rt->hide_timer = 0;
			if (rt->cfg.autohide && !(g_active_panel_popup && gtk_widget_get_visible(g_active_panel_popup))) { rt->hidden_now = true; if (rt->box) gtk_widget_hide(rt->box); apply_panel_geometry(rt); }
			return G_SOURCE_REMOVE;
		}, p);
		return FALSE;
	})), pr);
	g_signal_connect(pr->win, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
			show_panel_preferences_dialog(static_cast<PanelRuntime*>(d)->app);
			return TRUE;
		}
		return FALSE;
	})), pr);
	rebuild_panel_widgets(pr);
	GdkWindow* gw = gtk_widget_get_window(pr->win);
	if (gw && GDK_IS_X11_WINDOW(gw)) {
		Display* dpy = gdk_x11_display_get_xdisplay(gdk_display_get_default());
		Atom a_tray = XInternAtom(dpy, "_NET_SYSTEM_TRAY_S0", False);
		if (pr->cfg.mode == "always" || XGetSelectionOwner(dpy, a_tray) == None) {
			pr->tray_owner = gdk_x11_window_get_xid(gw);
			long orient = (pr->cfg.position == "left" || pr->cfg.position == "right") ? 1 : 0;
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&orient), 1);
			unsigned long colors[12] = {65535,65535,65535, 65535,0,0, 0,65535,0, 65535,65535,0};
			XChangeProperty(dpy, pr->tray_owner, XInternAtom(dpy, "_NET_SYSTEM_TRAY_COLORS", False), XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(colors), 12);
			XSetSelectionOwner(dpy, a_tray, pr->tray_owner, CurrentTime);
			XSync(dpy, False);
			XEvent mev{};
			mev.xclient.type = ClientMessage;
			mev.xclient.window = DefaultRootWindow(dpy);
			mev.xclient.message_type = XInternAtom(dpy, "MANAGER", False);
			mev.xclient.format = 32;
			mev.xclient.data.l[0] = CurrentTime;
			mev.xclient.data.l[1] = a_tray;
			mev.xclient.data.l[2] = pr->tray_owner;
			XSendEvent(dpy, DefaultRootWindow(dpy), False, StructureNotifyMask, &mev);
			gdk_window_add_filter(gw, x11_tray_filter, pr);
			gchar* sni_argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"),
				const_cast<gchar*>("command -v snixembed >/dev/null 2>&1 && ! pgrep -x snixembed >/dev/null 2>&1 && (snixembed >/dev/null 2>&1 &)"), nullptr };
			g_spawn_async(nullptr, sni_argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
		}
	}
	auto tick_fn = +[](gpointer d) -> gboolean {
		auto* p = static_cast<PanelRuntime*>(d);
		if (!p->win) return G_SOURCE_REMOVE;
		if (p->clock_lbl) gtk_widget_queue_draw(p->clock_lbl);
		refresh_window_buttons(p);
		update_battery_button(p);
		update_sysmon_label(p);
		return G_SOURCE_CONTINUE;
	};
	if (GdkScreen* scr = gdk_screen_get_default()) {
		g_signal_connect_swapped(scr, "size-changed", G_CALLBACK(apply_panel_geometry), pr);
		g_signal_connect_swapped(scr, "monitors-changed", G_CALLBACK(apply_panel_geometry), pr);
	}
	tick_fn(pr);
	pr->tick_timer = g_timeout_add_seconds(2, tick_fn, pr);
}

void destroy_desktop_panel() {
	if (!g_panel) return;
	g_active_panel_popup = nullptr;
	if (GdkScreen* scr = gdk_screen_get_default()) g_signal_handlers_disconnect_by_data(scr, g_panel);
	if (g_panel->tick_timer) { g_source_remove(g_panel->tick_timer); g_panel->tick_timer = 0; }
	if (g_panel->hide_timer) { g_source_remove(g_panel->hide_timer); g_panel->hide_timer = 0; }
	if (g_panel->win) {
		if (GdkWindow* gw = gtk_widget_get_window(g_panel->win)) {
			gdk_window_remove_filter(gw, x11_tray_filter, g_panel);
		}
		gtk_widget_destroy(g_panel->win);
		g_panel->win = nullptr;
	}
	delete g_panel; g_panel = nullptr;
}

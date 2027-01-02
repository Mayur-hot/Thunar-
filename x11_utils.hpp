#pragma once
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <unordered_map>

inline void set_window_busy_cursor(GtkWidget* win, bool busy) {
	if (!win || !GTK_IS_WIDGET(win)) return;
	GdkWindow* gw = gtk_widget_get_window(win);
	if (!gw) return;
	int depth = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(win), "tpp_busy_depth"));
	depth = busy ? (depth + 1) : std::max(0, depth - 1);
	g_object_set_data(G_OBJECT(win), "tpp_busy_depth", GINT_TO_POINTER(depth));
	if (depth > 0) {
		if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "watch")) {
			gdk_window_set_cursor(gw, cur);
			g_object_unref(cur);
		}
	} else {
		gdk_window_set_cursor(gw, nullptr);
	}
	if (GdkDisplay* gd = gdk_window_get_display(gw)) gdk_display_flush(gd);
}

inline void pulse_window_launch_cursor(GtkWidget* win, guint ms = 650) {
	if (!win || !GTK_IS_WIDGET(win)) return;
	GdkWindow* gw = gtk_widget_get_window(win);
	if (!gw) return;
	if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(win), "tpp_busy_depth")) <= 0) {
		if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "progress")) {
			gdk_window_set_cursor(gw, cur);
			g_object_unref(cur);
			if (GdkDisplay* gd = gdk_window_get_display(gw)) gdk_display_flush(gd);
		}
	}
	auto** wp = new GtkWidget*(win);
	g_object_add_weak_pointer(G_OBJECT(win), reinterpret_cast<gpointer*>(wp));
	g_timeout_add_full(G_PRIORITY_DEFAULT, ms, +[](gpointer d) -> gboolean {
		GtkWidget* w = *static_cast<GtkWidget**>(d);
		if (w && GTK_IS_WIDGET(w) && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "tpp_busy_depth")) <= 0)
			if (GdkWindow* g = gtk_widget_get_window(w)) gdk_window_set_cursor(g, nullptr);
		return G_SOURCE_REMOVE;
	}, wp, [](gpointer d) {
		auto** ptr = static_cast<GtkWidget**>(d);
		if (*ptr) g_object_remove_weak_pointer(G_OBJECT(*ptr), reinterpret_cast<gpointer*>(ptr));
		delete ptr;
	});
}

inline void animate_window_fade_in(GtkWidget* win) {
	if (!win || !GTK_IS_WIDGET(win)) return;
	if (!gdk_screen_is_composited(gtk_widget_get_screen(win))) return;
	gtk_widget_set_opacity(win, 0.0);
	struct WinFade { GtkWidget* w; double t; };
	auto* wf = new WinFade{win, 0.0};
	g_object_add_weak_pointer(G_OBJECT(win), reinterpret_cast<gpointer*>(&wf->w));
	g_timeout_add_full(G_PRIORITY_DEFAULT, 16, +[](gpointer d) -> gboolean {
		auto* f = static_cast<WinFade*>(d);
		if (!f->w || !GTK_IS_WIDGET(f->w)) return G_SOURCE_REMOVE;
		f->t = std::min(1.0, f->t + 0.065);
		double ease = 1.0 - (1.0 - f->t) * (1.0 - f->t) * (1.0 - f->t);
		gtk_widget_set_opacity(f->w, ease);
		return (f->t < 1.0) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
	}, wf, [](gpointer d) {
		auto* f = static_cast<WinFade*>(d);
		if (f->w) g_object_remove_weak_pointer(G_OBJECT(f->w), reinterpret_cast<gpointer*>(&f->w));
		delete f;
	});
}

inline GdkRectangle get_primary_monitor_rect(bool workarea = false) {
	GdkRectangle r{0, 0, 0, 0};
	if (GdkDisplay* gd = gdk_display_get_default()) {
		GdkMonitor* mn = gdk_display_get_primary_monitor(gd);
		if (!mn && gdk_display_get_n_monitors(gd) > 0) mn = gdk_display_get_monitor(gd, 0);
		if (mn) { if (workarea) gdk_monitor_get_workarea(mn, &r); else gdk_monitor_get_geometry(mn, &r); }
		if ((r.width <= 0 || r.height <= 0) && GDK_IS_X11_DISPLAY(gd)) {
			Display* dpy = gdk_x11_display_get_xdisplay(gd);
			XWindowAttributes ra{};
			if (XGetWindowAttributes(dpy, DefaultRootWindow(dpy), &ra)) { r.width = ra.width; r.height = ra.height; }
		}
	}
	if (r.width <= 0) r.width = 1024;
	if (r.height <= 0) r.height = 768;
	return r;
}

inline void stamp_x11_launch_uri(GtkWidget* win, const char* uri, int len = -1) {
	if (!win || !uri || !*uri) return;
	GdkWindow* gw = gtk_widget_get_window(win);
	if (!gw || !GDK_IS_X11_WINDOW(gw)) return;
	Display* dp = GDK_WINDOW_XDISPLAY(gw);
	static Display* cached_dp = nullptr;
	static Atom a_uri = None, a_utf8 = None;
	if (cached_dp != dp) {
		cached_dp = dp;
		a_uri = XInternAtom(dp, "_TPP_LAUNCH_URI", False);
		a_utf8 = XInternAtom(dp, "UTF8_STRING", False);
	}
	int n = (len >= 0) ? len : static_cast<int>(std::strlen(uri));
	XChangeProperty(dp, GDK_WINDOW_XID(gw), a_uri, a_utf8, 8, PropModeReplace,
	                reinterpret_cast<const unsigned char*>(uri), n);
}

inline std::vector<Window>& x11_hidden_desktop_wins() {
	static std::vector<Window> v;
	return v;
}

inline bool x11_is_showing_desktop() {
	if (!x11_hidden_desktop_wins().empty()) return true;
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return false;
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	bool showing = false;
	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_NET_SHOWING_DESKTOP", False),
	                       0, 1, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) showing = (*reinterpret_cast<long*>(data) != 0);
		XFree(data);
	}
	return showing;
}

inline void x11_toggle_show_desktop() {
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	Atom a_list = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
	Atom a_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	Atom a_desk = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	Atom a_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
	Atom a_st = XInternAtom(dpy, "_NET_WM_STATE", False);
	Atom a_hid = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
	Atom a_skip = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
	Atom a_curd = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
	Atom a_wmd = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
	unsigned long cur_d = 0;
	if (XGetWindowProperty(dpy, root, a_curd, 0, 1, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) == Success && data) {
		if (n > 0) cur_d = *reinterpret_cast<unsigned long*>(data);
		XFree(data); data = nullptr;
	}
	if (XGetWindowProperty(dpy, root, a_list, 0, 256, False, XA_WINDOW, &actual, &fmt, &n, &after, &data) != Success || !data) {
		a_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
		XGetWindowProperty(dpy, root, a_list, 0, 256, False, XA_WINDOW, &actual, &fmt, &n, &after, &data);
	}
	std::vector<Window> to_min;
	if (data) {
		Window* wins = reinterpret_cast<Window*>(data);
		for (unsigned long i = 0; i < n; ++i) {
			XWindowAttributes wa{};
			if (!XGetWindowAttributes(dpy, wins[i], &wa) || wa.map_state != IsViewable) continue;
			unsigned char* td = nullptr; unsigned long tn = 0; bool skip = false;
			if (XGetWindowProperty(dpy, wins[i], a_type, 0, 8, False, XA_ATOM, &actual, &fmt, &tn, &after, &td) == Success && td) {
				Atom* ts = reinterpret_cast<Atom*>(td);
				for (unsigned long k = 0; k < tn; ++k) if (ts[k] == a_desk || ts[k] == a_dock) skip = true;
				XFree(td);
			}
			if (!skip && XGetWindowProperty(dpy, wins[i], a_st, 0, 16, False, XA_ATOM, &actual, &fmt, &tn, &after, &td) == Success && td) {
				Atom* ss = reinterpret_cast<Atom*>(td);
				for (unsigned long k = 0; k < tn; ++k) if (ss[k] == a_hid || ss[k] == a_skip) skip = true;
				XFree(td);
			}
			if (!skip && XGetWindowProperty(dpy, wins[i], a_wmd, 0, 1, False, XA_CARDINAL, &actual, &fmt, &tn, &after, &td) == Success && td) {
				if (tn > 0) {
					unsigned long wd = *reinterpret_cast<unsigned long*>(td);
					if (wd != 0xFFFFFFFFUL && wd != cur_d) skip = true;
				}
				XFree(td);
			}
			if (!skip && wa.override_redirect) skip = true;
			if (!skip) {
				XClassHint ch{};
				if (XGetClassHint(dpy, wins[i], &ch)) {
					const char* rname = ch.res_name ? ch.res_name : "";
					const char* rcls = ch.res_class ? ch.res_class : "";
					if (g_ascii_strcasecmp(rname, "mpv") == 0 || g_ascii_strcasecmp(rcls, "mpv") == 0 ||
					    g_ascii_strcasecmp(rname, "vlc") == 0 || g_ascii_strcasecmp(rcls, "vlc") == 0)
						skip = true;
					if (ch.res_name) XFree(ch.res_name);
					if (ch.res_class) XFree(ch.res_class);
				}
			}
			if (!skip) to_min.push_back(wins[i]);
		}
		XFree(data);
	}
	auto& hidden_wins = x11_hidden_desktop_wins();
	if (!to_min.empty()) {
		hidden_wins = to_min;
		for (Window w : to_min) XIconifyWindow(dpy, w, DefaultScreen(dpy));
	} else if (!hidden_wins.empty()) {
		XWindowAttributes wa{};
		for (Window w : hidden_wins) if (XGetWindowAttributes(dpy, w, &wa)) XMapRaised(dpy, w);
		hidden_wins.clear();
	}
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

inline void x11_activate_or_min_window(Window target) {
	if (target == None) return;
	GdkDisplay* gd = gdk_display_get_default();
	if (!GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy);
	XWindowAttributes twa{};
	if (!XGetWindowAttributes(dpy, target, &twa)) {
		gdk_x11_display_error_trap_pop_ignored(gd);
		return;
	}
	static Display* act_dpy = nullptr;
	static Atom a_act = None, a_st = None, a_hid = None, a_wd = None, a_curd = None;
	if (act_dpy != dpy) {
		act_dpy = dpy;
		a_act = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
		a_st = XInternAtom(dpy, "_NET_WM_STATE", False);
		a_hid = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
		a_wd = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
		a_curd = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
	}
	Atom act_t; int fmt; unsigned long n, af; unsigned char* dt = nullptr;
	Window cur_act = None; bool is_hid = (twa.map_state != IsViewable);
	if (XGetWindowProperty(dpy, root, a_act, 0, 1, False, XA_WINDOW, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
		if (n > 0) cur_act = *reinterpret_cast<Window*>(dt);
		XFree(dt); dt = nullptr;
	}
	if (XGetWindowProperty(dpy, target, a_st, 0, 16, False, XA_ATOM, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
		Atom* sts = reinterpret_cast<Atom*>(dt);
		for (unsigned long k = 0; k < n; ++k) if (sts[k] == a_hid) is_hid = true;
		XFree(dt); dt = nullptr;
	}
	if (cur_act == target && !is_hid) {
		XIconifyWindow(dpy, target, DefaultScreen(dpy));
	} else {
		unsigned long cur_d = 0xFFFFFFFFUL, win_d = 0xFFFFFFFFUL;
		if (XGetWindowProperty(dpy, root, a_curd, 0, 1, False, XA_CARDINAL, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
			if (n > 0) cur_d = *reinterpret_cast<unsigned long*>(dt);
			XFree(dt); dt = nullptr;
		}
		if (XGetWindowProperty(dpy, target, a_wd, 0, 1, False, XA_CARDINAL, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
			if (n > 0) win_d = *reinterpret_cast<unsigned long*>(dt);
			XFree(dt); dt = nullptr;
		}
		if (win_d != 0xFFFFFFFFUL && win_d != cur_d) {
			XEvent dev{}; dev.xclient.type = ClientMessage; dev.xclient.window = root;
			dev.xclient.message_type = a_curd; dev.xclient.format = 32;
			dev.xclient.data.l[0] = win_d; dev.xclient.data.l[1] = CurrentTime;
			XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &dev);
		}
		if (is_hid) {
			XMapRaised(dpy, target);
			auto& hw = x11_hidden_desktop_wins();
			hw.erase(std::remove(hw.begin(), hw.end(), target), hw.end());
		}
		XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = target;
		ev.xclient.message_type = a_act; ev.xclient.format = 32;
		ev.xclient.data.l[0] = 2; ev.xclient.data.l[1] = CurrentTime;
		XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	}
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

inline std::unordered_map<uint64_t, GdkPixbuf*>& x11_win_icon_cache() {
	static std::unordered_map<uint64_t, GdkPixbuf*> cache;
	return cache;
}

inline void x11_clear_icon_cache() {
	for (auto& kv : x11_win_icon_cache()) if (kv.second) g_object_unref(kv.second);
	x11_win_icon_cache().clear();
}

inline Window x11_get_active_window(Display* dpy) {
	Window aw = None;
	static Display* cached_dpy = nullptr;
	static Atom a_act = None;
	if (cached_dpy != dpy) { cached_dpy = dpy; a_act = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False); }
	Atom act; int fmt; unsigned long n, af; unsigned char* dt = nullptr;
	if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), a_act, 0, 1, False, XA_WINDOW, &act, &fmt, &n, &af, &dt) == Success && dt) {
		if (n > 0) aw = *reinterpret_cast<Window*>(dt);
		XFree(dt);
	}
	return aw;
}

inline bool x11_get_frame_extents(Display* dpy, Window w, const char* prop_name, long& l, long& r, long& t, long& b) {
	l = r = t = b = 0;
	static Display* cached_dpy = nullptr;
	static std::unordered_map<std::string, Atom> atom_cache;
	if (cached_dpy != dpy) { cached_dpy = dpy; atom_cache.clear(); }
	auto ait = atom_cache.find(prop_name);
	Atom prop = (ait != atom_cache.end()) ? ait->second : (atom_cache[prop_name] = XInternAtom(dpy, prop_name, False));
	Atom act; int fmt; unsigned long n, af; unsigned char* dt = nullptr;
	if (XGetWindowProperty(dpy, w, prop, 0, 4, False, XA_CARDINAL, &act, &fmt, &n, &af, &dt) == Success && dt) {
		bool ok = (n >= 4);
		if (ok) { long* e = reinterpret_cast<long*>(dt); l = e[0]; r = e[1]; t = e[2]; b = e[3]; }
		XFree(dt);
		return ok;
	}
	return false;
}

inline GdkPixbuf* x11_get_window_icon(Display* dpy, Window w, int sz) {
	uint64_t ckey = (static_cast<uint64_t>(w) << 16) | static_cast<uint64_t>(sz);
	auto& cache = x11_win_icon_cache();
	if (auto cit = cache.find(ckey); cit != cache.end())
		return cit->second ? GDK_PIXBUF(g_object_ref(cit->second)) : nullptr;
	GdkDisplay* gd = gdk_display_get_default();
	if (gd) gdk_x11_display_error_trap_push(gd);
	static Display* ic_dpy = nullptr; static Atom a_icon = None;
	if (ic_dpy != dpy) { ic_dpy = dpy; a_icon = XInternAtom(dpy, "_NET_WM_ICON", False); }
	Atom actual; int fmt; unsigned long n, after; unsigned char* data = nullptr;
	if (XGetWindowProperty(dpy, w, a_icon, 0, 262144, False, XA_CARDINAL, &actual, &fmt, &n, &after, &data) != Success || !data) {
		if (gd) gdk_x11_display_error_trap_pop_ignored(gd);
		return nullptr;
	}
	unsigned long* p = reinterpret_cast<unsigned long*>(data);
	unsigned long* best = nullptr, bw = 0, bh = 0;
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
		if (raw) {
		guchar* dst = gdk_pixbuf_get_pixels(raw);
		int rs = gdk_pixbuf_get_rowstride(raw);
		for (unsigned long y = 0; y < bh; ++y) {
			guchar* row = dst + y * rs;
			for (unsigned long x = 0; x < bw; ++x) {
				uint32_t px = static_cast<uint32_t>(best[y * bw + x]);
				row[x * 4 + 0] = (px >> 16) & 0xFF; row[x * 4 + 1] = (px >> 8) & 0xFF;
				row[x * 4 + 2] = px & 0xFF; row[x * 4 + 3] = (px >> 24) & 0xFF;
			}
		}
		out = gdk_pixbuf_scale_simple(raw, sz, sz, GDK_INTERP_BILINEAR);
		g_object_unref(raw);
		}
	}
	XFree(data);
	if (gd) gdk_x11_display_error_trap_pop_ignored(gd);
	if (cache.size() > 128) x11_clear_icon_cache();
	cache[ckey] = out ? GDK_PIXBUF(g_object_ref(out)) : nullptr;
	return out;
}

inline cairo_surface_t* x11_create_drag_badge_surface(size_t count) {
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64);
	cairo_t* cr = cairo_create(surf);
	if (GdkPixbuf* pb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "document-multiple", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr)) {
		gdk_cairo_set_source_pixbuf(cr, pb, 4, 8); cairo_paint(cr); g_object_unref(pb);
	}
	cairo_arc(cr, 48, 16, 13, 0, 6.2832); cairo_set_source_rgb(cr, 0.16, 0.50, 0.92); cairo_fill(cr);
	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 12.0); cairo_set_source_rgb(cr, 1, 1, 1);
	std::string txt = std::to_string(count);
	cairo_text_extents_t ext{}; cairo_text_extents(cr, txt.c_str(), &ext);
	cairo_move_to(cr, 48 - ext.width * 0.5, 16 + ext.height * 0.5); cairo_show_text(cr, txt.c_str());
	cairo_destroy(cr);
	return surf;
}

namespace x11_utils {
inline bool get_cardinal_prop(Display* dp, Window w, Atom prop, unsigned long& out) {
	if (!dp || w == None || prop == None) return false;
	Atom act = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
	if (XGetWindowProperty(dp, w, prop, 0, 1, False, XA_CARDINAL, &act, &fmt, &n, &after, &data) == Success && data) {
		if (n >= 1 && fmt == 32) { out = *reinterpret_cast<unsigned long*>(data); XFree(data); return true; }
		XFree(data);
	}
	return false;
}

inline std::string get_string_prop(Display* dp, Window w, Atom prop, Atom req_type = AnyPropertyType) {
	if (!dp || w == None || prop == None) return "";
	Atom act = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
	std::string res;
	if (XGetWindowProperty(dp, w, prop, 0, 1024, False, req_type, &act, &fmt, &n, &after, &data) == Success && data) {
		if (fmt == 8 && n > 0) res.assign(reinterpret_cast<char*>(data), strnlen(reinterpret_cast<char*>(data), n));
		XFree(data);
	}
	return res;
}
} // namespace x11_utils


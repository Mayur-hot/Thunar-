#pragma once
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <algorithm>
#include <unordered_map>
#include <string>
#include "xfce_integration.hpp"
#include "x11_utils.hpp"

void get_desktop_panel_insets(int* top, int* bottom, int* left, int* right);

namespace window_snap_service {

enum class SnapZone { NONE, LEFT, RIGHT, TOP_LEFT, BOTTOM_LEFT, TOP_RIGHT, BOTTOM_RIGHT, MAXIMIZE };

struct SavedGeom { int x, y, w, h; };
inline std::unordered_map<Window, SavedGeom>& saved_geoms() { static std::unordered_map<Window, SavedGeom> m; return m; }
inline std::unordered_map<Window, SnapZone>& last_zones() { static std::unordered_map<Window, SnapZone> m; return m; }
inline void prune_dead_windows(Display* dpy) {
	auto& sg = saved_geoms();
	auto& lz = last_zones();
	if (sg.size() <= 16 && lz.size() <= 16) return;
	XWindowAttributes attr{};
	for (auto it = sg.begin(); it != sg.end(); )
		it = (!XGetWindowAttributes(dpy, it->first, &attr)) ? sg.erase(it) : std::next(it);
	for (auto it = lz.begin(); it != lz.end(); )
		it = (!XGetWindowAttributes(dpy, it->first, &attr)) ? lz.erase(it) : std::next(it);
}
inline GtkWidget*& preview_win_ref() { static GtkWidget* w = nullptr; return w; }
inline bool& enabled_ref() { static bool e = false; return e; }
inline bool& key_enabled_ref() { static bool e = false; return e; }
inline guint& timer_id_ref() { static guint id = 0; return id; }
inline Window& active_drag_win_ref() { static Window w = None; return w; }

inline GdkRectangle get_usable_workarea(int px = -1, int py = -1) {
	GdkRectangle wa{0, 0, 1024, 768};
	bool is_pri = true;
	if (GdkDisplay* gd = gdk_display_get_default()) {
		GdkMonitor* pri = gdk_display_get_primary_monitor(gd);
		GdkMonitor* mon = (px >= 0 && py >= 0) ? gdk_display_get_monitor_at_point(gd, px, py) : nullptr;
		if (!mon) mon = pri;
		if (!mon && gdk_display_get_n_monitors(gd) > 0) mon = gdk_display_get_monitor(gd, 0);
		if (mon) { gdk_monitor_get_geometry(mon, &wa); is_pri = (!pri || mon == pri); }
	}
	if (is_pri) {
		int pt = 0, pb = 0, pl = 0, pr = 0;
		get_desktop_panel_insets(&pt, &pb, &pl, &pr);
		wa.x += pl; wa.y += pt;
		wa.width = std::max(200, wa.width - pl - pr);
		wa.height = std::max(200, wa.height - pt - pb);
	}
	return wa;
}

inline GdkRectangle zone_rect(SnapZone z, const GdkRectangle& wa) {
	int hw = wa.width / 2, hh = wa.height / 2;
	switch (z) {
		case SnapZone::LEFT:         return {wa.x, wa.y, hw, wa.height};
		case SnapZone::RIGHT:        return {wa.x + hw, wa.y, wa.width - hw, wa.height};
		case SnapZone::TOP_LEFT:     return {wa.x, wa.y, hw, hh};
		case SnapZone::BOTTOM_LEFT:  return {wa.x, wa.y + hh, hw, wa.height - hh};
		case SnapZone::TOP_RIGHT:    return {wa.x + hw, wa.y, wa.width - hw, hh};
		case SnapZone::BOTTOM_RIGHT: return {wa.x + hw, wa.y + hh, wa.width - hw, wa.height - hh};
		case SnapZone::MAXIMIZE:     return wa;
		default:                     return {0, 0, 0, 0};
	}
}

inline void show_preview(SnapZone z, const GdkRectangle& wa) {
	GtkWidget*& pw = preview_win_ref();
	if (z == SnapZone::NONE) {
		if (pw && GTK_IS_WIDGET(pw)) gtk_widget_hide(pw);
		return;
	}
	GdkRectangle r = zone_rect(z, wa);
	if (!pw || !GTK_IS_WIDGET(pw)) {
		pw = gtk_window_new(GTK_WINDOW_POPUP);
		gtk_window_set_decorated(GTK_WINDOW(pw), FALSE);
		gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pw), TRUE);
		gtk_window_set_accept_focus(GTK_WINDOW(pw), FALSE);
		gtk_widget_set_app_paintable(pw, TRUE);
		if (GdkScreen* scr = gtk_widget_get_screen(pw))
			if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) gtk_widget_set_visual(pw, rgba);
		g_signal_connect(pw, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
			double bw = gtk_widget_get_allocated_width(w), bh = gtk_widget_get_allocated_height(w);
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			cairo_set_source_rgba(cr, 0.22, 0.56, 0.94, 0.26);
			cairo_paint(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			cairo_rectangle(cr, 1.5, 1.5, bw - 3.0, bh - 3.0);
			cairo_set_source_rgba(cr, 0.35, 0.72, 1.0, 0.92);
			cairo_set_line_width(cr, 2.5);
			cairo_stroke(cr);
			return FALSE;
		})), nullptr);
	}
	gtk_window_move(GTK_WINDOW(pw), r.x + 4, r.y + 4);
	gtk_window_resize(GTK_WINDOW(pw), std::max(10, r.width - 8), std::max(10, r.height - 8));
	gtk_widget_show_all(pw);
	if (GdkWindow* gw = gtk_widget_get_window(pw)) gdk_window_raise(gw);
}

inline bool get_win_rect(Display* dpy, Window w, int& ox, int& oy, int& ow, int& oh) {
	XWindowAttributes attr{};
	if (!XGetWindowAttributes(dpy, w, &attr) || attr.map_state != IsViewable) return false;
	Window child = None;
	XTranslateCoordinates(dpy, w, DefaultRootWindow(dpy), 0, 0, &ox, &oy, &child);
	ow = attr.width; oh = attr.height;
	return true;
}

inline void apply_snap_to_window(Display* dpy, Window w, SnapZone z, const GdkRectangle& wa) {
	if (w == None || z == SnapZone::NONE) return;
	Window root = DefaultRootWindow(dpy);
	Atom a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
	Atom a_mv = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	Atom a_mh = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
	if (z == SnapZone::MAXIMIZE) {
		XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = w;
		ev.xclient.message_type = a_state; ev.xclient.format = 32;
		ev.xclient.data.l[0] = 1; ev.xclient.data.l[1] = a_mv; ev.xclient.data.l[2] = a_mh; ev.xclient.data.l[3] = 2;
		XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
		XFlush(dpy);
		return;
	}
	XEvent unm{}; unm.xclient.type = ClientMessage; unm.xclient.window = w;
	unm.xclient.message_type = a_state; unm.xclient.format = 32;
	unm.xclient.data.l[0] = 0; unm.xclient.data.l[1] = a_mv; unm.xclient.data.l[2] = a_mh; unm.xclient.data.l[3] = 2;
	XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &unm);

	long fl = 0, fr = 0, ft = 0, fb = 0, gl = 0, gr = 0, gt = 0, gb = 0;
	if (!x11_get_frame_extents(dpy, w, "_NET_FRAME_EXTENTS", fl, fr, ft, fb))
		x11_get_frame_extents(dpy, w, "_GTK_FRAME_EXTENTS", gl, gr, gt, gb);
	GdkRectangle r = zone_rect(z, wa);
	int fx = r.x - static_cast<int>(gl);
	int fy = r.y - static_cast<int>(gt);
	int cw = std::max(100, r.width - static_cast<int>(fl + fr) + static_cast<int>(gl + gr));
	int ch = std::max(80, r.height - static_cast<int>(ft + fb) + static_cast<int>(gt + gb));
	XEvent mr{}; mr.xclient.type = ClientMessage; mr.xclient.window = w;
	mr.xclient.message_type = XInternAtom(dpy, "_NET_MOVERESIZE_WINDOW", False);
	mr.xclient.format = 32;
	mr.xclient.data.l[0] = 1 | (1 << 8) | (1 << 9) | (1 << 10) | (1 << 11) | (2 << 12);
	mr.xclient.data.l[1] = fx; mr.xclient.data.l[2] = fy;
	mr.xclient.data.l[3] = cw; mr.xclient.data.l[4] = ch;
	XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &mr);
	XFlush(dpy);
}

inline bool& popup_busy_ref() { static bool b = false; return b; }

inline gboolean poll_mouse_drag(gpointer) {
	if (!enabled_ref()) { timer_id_ref() = 0; return G_SOURCE_REMOVE; }
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return G_SOURCE_CONTINUE;

	Window& drag_win = active_drag_win_ref();
	if (drag_win == None && (popup_busy_ref() || gtk_grab_get_current() != nullptr))
		return G_SOURCE_CONTINUE;
	GdkSeat* seat = gdk_display_get_default_seat(gd);
	GdkDevice* ptr = seat ? gdk_seat_get_pointer(seat) : nullptr;
	GdkWindow* root_gw = gdk_get_default_root_window();
	int rx = 0, ry = 0; GdkModifierType gmask = static_cast<GdkModifierType>(0);
	if (ptr && root_gw) gdk_window_get_device_position(root_gw, ptr, &rx, &ry, &gmask);
	bool btn1_pre = (gmask & GDK_BUTTON1_MASK) != 0;
	if (!btn1_pre && drag_win == None) return G_SOURCE_CONTINUE;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy), rr = None, cr = None;
	int wx = 0, wy = 0; unsigned int mask = 0;
	if (!XQueryPointer(dpy, root, &rr, &cr, &rx, &ry, &wx, &wy, &mask)) {
		gdk_x11_display_error_trap_pop_ignored(gd);
		return G_SOURCE_CONTINUE;
	}


	static int start_wx = 0, start_wy = 0, start_ww = 0, start_wh = 0;
	static bool moved = false, fast_mode = false;
	static SnapZone cur_zone = SnapZone::NONE;

	Window active_w = x11_get_active_window(dpy);
	if (active_w != None) {
		Atom a_st = XInternAtom(dpy, "_NET_WM_STATE", False);
		Atom a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
		Atom act_t; int fmt; unsigned long n = 0, af = 0; unsigned char* dt = nullptr;
		bool is_fs = false;
		if (XGetWindowProperty(dpy, active_w, a_st, 0, 16, False, XA_ATOM, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
			Atom* sts = reinterpret_cast<Atom*>(dt);
			for (unsigned long k = 0; k < n; ++k) if (sts[k] == a_fs) is_fs = true;
			XFree(dt);
		}
		if (is_fs) {
			if (drag_win != None || cur_zone != SnapZone::NONE) {
				drag_win = None; moved = false; cur_zone = SnapZone::NONE;
				show_preview(SnapZone::NONE, {});
			}
			gdk_x11_display_error_trap_pop_ignored(gd);
			return G_SOURCE_CONTINUE;
		}
	}

	bool btn1 = (mask & Button1Mask) != 0;
	if (btn1 != fast_mode) {
		fast_mode = btn1;
		prune_dead_windows(dpy);
		gdk_x11_display_error_trap_pop_ignored(gd);
		timer_id_ref() = g_timeout_add(fast_mode ? 25 : 120, poll_mouse_drag, nullptr);
		return G_SOURCE_REMOVE;
	}
	if (btn1) {
		if (drag_win == None) {
			drag_win = x11_get_active_window(dpy);
			if (drag_win != None) {
				Atom a_st = XInternAtom(dpy, "_NET_WM_STATE", False);
				Atom a_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
				Atom act_t; int fmt; unsigned long n = 0, af = 0; unsigned char* dt = nullptr;
				bool is_fs = false;
				if (XGetWindowProperty(dpy, drag_win, a_st, 0, 16, False, XA_ATOM, &act_t, &fmt, &n, &af, &dt) == Success && dt) {
					Atom* sts = reinterpret_cast<Atom*>(dt);
					for (unsigned long k = 0; k < n; ++k) if (sts[k] == a_fs) is_fs = true;
					XFree(dt);
				}
				if (is_fs || !get_win_rect(dpy, drag_win, start_wx, start_wy, start_ww, start_wh)) drag_win = None;
				moved = false; cur_zone = SnapZone::NONE;
			}
		} else {
			int cx = 0, cy = 0, cw = 0, ch = 0;
			if (get_win_rect(dpy, drag_win, cx, cy, cw, ch)) {
				if (cw != start_ww || ch != start_wh) {
					if (cw < start_ww || ch < start_wh) { start_wx = cx; start_wy = cy; start_ww = cw; start_wh = ch; moved = true; }
					else { start_wx = cx; start_wy = cy; start_ww = cw; start_wh = ch; }
				} else if (std::abs(cx - start_wx) > 10 || std::abs(cy - start_wy) > 10) {
					moved = true;
				}
				if (moved) {
					GdkRectangle wa = get_usable_workarea(rx, ry);
					SnapZone z = SnapZone::NONE;
					if (rx <= wa.x + 8) z = (ry <= wa.y + 80) ? SnapZone::TOP_LEFT : ((ry >= wa.y + wa.height - 80) ? SnapZone::BOTTOM_LEFT : SnapZone::LEFT);
					else if (rx >= wa.x + wa.width - 8) z = (ry <= wa.y + 80) ? SnapZone::TOP_RIGHT : ((ry >= wa.y + wa.height - 80) ? SnapZone::BOTTOM_RIGHT : SnapZone::RIGHT);
					else if (ry <= wa.y + 6) z = SnapZone::MAXIMIZE;
					if (z != cur_zone) { cur_zone = z; show_preview(z, wa); }
					if (z == SnapZone::NONE && saved_geoms().count(drag_win)) {
						SavedGeom sg = saved_geoms()[drag_win]; saved_geoms().erase(drag_win);
						XResizeWindow(dpy, drag_win, sg.w, sg.h); start_ww = sg.w; start_wh = sg.h;
					}
				}
			} else {
				drag_win = None; moved = false; cur_zone = SnapZone::NONE;
				show_preview(SnapZone::NONE, {});
			}
		}
	} else if (drag_win != None) {
		if (moved && cur_zone != SnapZone::NONE) {
			if (!saved_geoms().count(drag_win)) saved_geoms()[drag_win] = {start_wx, start_wy, start_ww, start_wh};
			apply_snap_to_window(dpy, drag_win, cur_zone, get_usable_workarea(rx, ry));
		}
		drag_win = None; moved = false; cur_zone = SnapZone::NONE;
		show_preview(SnapZone::NONE, {});
	}
	gdk_x11_display_error_trap_pop_ignored(gd);
	return G_SOURCE_CONTINUE;
}

inline fs::path backup_rc_path() { return openbox_rc_path().string() + ".thunarcpp"; }

inline bool is_active_on_disk() {
	std::error_code ec;
	return fs::is_regular_file(backup_rc_path(), ec);
}

inline void stop_runtime() {
	enabled_ref() = false;
	if (timer_id_ref() != 0) { g_source_remove(timer_id_ref()); timer_id_ref() = 0; }
	if (preview_win_ref() && GTK_IS_WIDGET(preview_win_ref())) { gtk_widget_destroy(preview_win_ref()); preview_win_ref() = nullptr; }
	active_drag_win_ref() = None;
	saved_geoms().clear();
	last_zones().clear();
}

inline bool restore_default_openbox_rc() {
	stop_runtime();
	std::error_code ec;
	fs::path rc = openbox_rc_path();
	fs::path bak = backup_rc_path();
	fs::remove(bak, ec);
	fs::path sys_rc;
	for (const char* cand : {"/etc/xdg/openbox/rc.xml", "/usr/share/openbox/rc.xml"}) {
		if (fs::is_regular_file(cand, ec)) { sys_rc = cand; break; }
	}
	if (sys_rc.empty()) return false;
	fs::create_directories(rc.parent_path(), ec);
	fs::copy_file(sys_rc, rc, fs::copy_options::overwrite_existing, ec);
	if (ec) return false;
	reconfigure_openbox();
	return true;
}

inline void snap_active_window_key(int dir) {
	if (!key_enabled_ref()) return;
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return;
	gdk_x11_display_error_trap_push(gd);
	Display* dpy = gdk_x11_display_get_xdisplay(gd);
	Window root = DefaultRootWindow(dpy), aw = x11_get_active_window(dpy);
	int wx = 0, wy = 0, ww = 0, wh = 0;
	if (aw != None && get_win_rect(dpy, aw, wx, wy, ww, wh)) {
		GdkRectangle wa = get_usable_workarea(wx + ww / 2, wy + wh / 2);
		auto& last_z = last_zones();
		auto lit = last_z.find(aw);
		SnapZone cur = (lit != last_z.end()) ? lit->second : SnapZone::NONE, nxt = SnapZone::NONE;
		if (dir == 0) nxt = (cur == SnapZone::LEFT) ? SnapZone::TOP_LEFT : ((cur == SnapZone::TOP_LEFT) ? SnapZone::BOTTOM_LEFT : SnapZone::LEFT);
		else if (dir == 1) nxt = (cur == SnapZone::RIGHT) ? SnapZone::TOP_RIGHT : ((cur == SnapZone::TOP_RIGHT) ? SnapZone::BOTTOM_RIGHT : SnapZone::RIGHT);
		else if (dir == 2) nxt = SnapZone::MAXIMIZE;
		else if (dir == 3) {
			if (saved_geoms().count(aw)) {
				SavedGeom sg = saved_geoms()[aw]; saved_geoms().erase(aw); last_z.erase(aw);
				XEvent u{}; u.xclient.type = ClientMessage; u.xclient.window = aw; u.xclient.message_type = XInternAtom(dpy, "_NET_WM_STATE", False); u.xclient.format = 32;
				u.xclient.data.l[0] = 0; u.xclient.data.l[1] = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False); u.xclient.data.l[2] = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False); u.xclient.data.l[3] = 2;
				XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &u);
				XMoveResizeWindow(dpy, aw, sg.x, sg.y, sg.w, sg.h);
			} else XIconifyWindow(dpy, aw, DefaultScreen(dpy));
		}
		if (nxt != SnapZone::NONE) {
			if (!saved_geoms().count(aw)) saved_geoms()[aw] = {wx, wy, ww, wh};
			last_z[aw] = nxt;
			apply_snap_to_window(dpy, aw, nxt, wa);
		}
	}
	XFlush(dpy);
	gdk_x11_display_error_trap_pop_ignored(gd);
}

inline void set_enabled(bool en) {
	fs::path rc = openbox_rc_path();
	fs::path bak = backup_rc_path();
	std::error_code ec;
	if (!en) {
		stop_runtime();
		fs::remove(bak, ec);
		return;
	}
	enabled_ref() = true;
	if (std::string xml = read_openbox_rc(); is_valid_openbox_xml(xml)) {
		atomic_write_file(bak, "1\n");
		size_t p1 = xml.find("<screenEdgeWarpTime>");
		size_t p2 = (p1 != std::string::npos) ? xml.find("</screenEdgeWarpTime>", p1) : std::string::npos;
		if (p2 != std::string::npos && xml.substr(p1 + 20, p2 - (p1 + 20)) != "0") {
			xml.replace(p1 + 20, p2 - (p1 + 20), "0");
			write_openbox_rc(xml, true);
		}
	}
	if (timer_id_ref() == 0) timer_id_ref() = g_timeout_add(120, poll_mouse_drag, nullptr);
}

} // namespace window_snap_service

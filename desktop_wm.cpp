#include "desktop_wm.hpp"
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unistd.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
struct WmClient {
	Window client = None, frame = None;
	int x = 100, y = 100, w = 800, h = 600;
	int rx = 100, ry = 100, rw = 800, rh = 600;
	bool decorated = true, max_h = false, max_v = false, full = false, iconic = false;
	unsigned long desk = 0;
	bool hidden_ws = false;
	Window transient_for = None;
	cairo_surface_t* icon_surf = nullptr;
	std::string title;
};

struct WmAnim { Window c = None; int sx = 0, sy = 0, sw = 0, sh = 0, tx = 0, ty = 0, tw = 0, th = 0, step = 0, steps = 9; };

struct WmState {
	Display* dpy = nullptr;
	Window root = None, check_win = None, snap_win = None, active = None;
	bool running = false, x11_err = false, dark_theme = true;
	int scr = 0, sw = 1024, sh = 768, tb_h = 30, bdr = 2;
	unsigned long cur_desk = 0;
	Atom wm_s0 = None, wm_protos = None, wm_del = None, wm_state = None, wm_ch_state = None;
	Atom net_sup = None, net_chk = None, net_name = None, net_cls = None, net_act = None;
	Atom net_work = None, net_wtype = None, net_wt_desk = None, net_wt_dock = None;
	Atom net_wt_menu = None, net_wt_splash = None, net_st = None, net_st_mh = None;
	Atom net_st_mv = None, net_st_fs = None, net_st_hid = None, net_mvres = None;
	Atom net_strut = None, net_strut_p = None, motif_hints = None, gtk_ext = None, net_close = None, net_num_d = None, net_cur_d = None, net_wm_d = None;
	std::unordered_map<Window, WmClient> by_client;
	std::unordered_map<Window, Window> frame_to_client;
	std::vector<Window> order;
	Window drag_c = None;
	int drag_mode = 0, drag_rx = 0, drag_ry = 0, drag_wx = 0, drag_wy = 0, drag_ww = 0, drag_wh = 0, drag_min_y = 0;
	int snap_zone = 0, hover_btn = 0;
	Time last_tb_click = 0;
	Window last_tb_win = None;
	Window hover_c = None, tab_win = None;
	std::vector<Window> tab_list;
	int tab_idx = 0;
	std::vector<WmAnim> anims;
	guint anim_tid = 0;
} g_wm;

int wm_x_err_handler(Display*, XErrorEvent*) { g_wm.x11_err = true; return 0; }

void wm_get_workarea(int& wx, int& wy, int& ww, int& wh) {
	int top = 0, bot = 0, left = 0, right = 0;
	Window r_ret = None, p_ret = None, *kids = nullptr; unsigned int nk = 0;
	if (XQueryTree(g_wm.dpy, g_wm.root, &r_ret, &p_ret, &kids, &nk) && kids) {
		for (unsigned int i = 0; i < nk; ++i) {
			Atom act = None; int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
			if (XGetWindowProperty(g_wm.dpy, kids[i], g_wm.net_strut_p, 0, 12, False, XA_CARDINAL, &act, &fmt, &n, &rem, &prop) == Success && prop && n >= 4) {
				long* v = reinterpret_cast<long*>(prop);
				left = std::max(left, (int)v[0]); right = std::max(right, (int)v[1]);
				top = std::max(top, (int)v[2]); bot = std::max(bot, (int)v[3]);
			}
			if (prop) XFree(prop);
		}
		XFree(kids);
	}
	wx = left; wy = top; ww = std::max(200, g_wm.sw - left - right); wh = std::max(150, g_wm.sh - top - bot);
	long wa[4] = { wx, wy, ww, wh };
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_work, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(wa), 4);
}

std::string wm_read_title(Window w) {
	Atom act = None, utf8 = XInternAtom(g_wm.dpy, "UTF8_STRING", False);
	int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
	if (XGetWindowProperty(g_wm.dpy, w, g_wm.net_name, 0, 256, False, utf8, &act, &fmt, &n, &rem, &prop) == Success && prop) {
		std::string s(reinterpret_cast<char*>(prop), n); XFree(prop); return s;
	}
	char* nm = nullptr;
	if (XFetchName(g_wm.dpy, w, &nm) && nm) { std::string s(nm); XFree(nm); return s; }
	return "Window";
}

bool wm_should_decorate(Window w) {
	Atom act = None; int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
	if (XGetWindowProperty(g_wm.dpy, w, g_wm.gtk_ext, 0, 4, False, XA_CARDINAL, &act, &fmt, &n, &rem, &prop) == Success && prop) {
		XFree(prop); return false;
	}
	if (XGetWindowProperty(g_wm.dpy, w, g_wm.motif_hints, 0, 5, False, AnyPropertyType, &act, &fmt, &n, &rem, &prop) == Success && prop && n >= 3) {
		long* m = reinterpret_cast<long*>(prop);
		bool no_dec = (m[0] & 2) && (m[2] == 0);
		XFree(prop); if (no_dec) return false;
	}
	return true;
}

void wm_set_client_state(WmClient& wc, bool ic) {
	wc.iconic = ic;
	long st[2] = { ic ? IconicState : NormalState, None };
	XChangeProperty(g_wm.dpy, wc.client, g_wm.wm_state, g_wm.wm_state, 32, PropModeReplace, (unsigned char*)st, 2);
	Atom n[4]; int k = 0; if (ic) n[k++] = g_wm.net_st_hid; if (wc.max_h) n[k++] = g_wm.net_st_mh;
	if (wc.max_v) n[k++] = g_wm.net_st_mv;
	if (wc.full) n[k++] = g_wm.net_st_fs;
	XChangeProperty(g_wm.dpy, wc.client, g_wm.net_st, XA_ATOM, 32, PropModeReplace, (unsigned char*)n, k);
}
void wm_sync_ewmh_lists() {
	std::vector<Window> vis;
	for (Window c : g_wm.order) if (g_wm.by_client.count(c)) vis.push_back(c);
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_cls, XA_WINDOW, 32, PropModeReplace,
	                reinterpret_cast<unsigned char*>(vis.data()), (int)vis.size());
	Window act = g_wm.active;
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_act, XA_WINDOW, 32, PropModeReplace,
	                reinterpret_cast<unsigned char*>(&act), 1);
}

void wm_draw_frame(WmClient& wc) {
	if (!wc.decorated || wc.frame == None || wc.w <= 0 || wc.h <= 0) return;
	int fw = std::max(1, wc.w + (wc.max_h ? 0 : g_wm.bdr * 2)), fh = std::max(1, wc.h + g_wm.tb_h + (wc.max_v ? 0 : g_wm.bdr));
	cairo_surface_t* sf = cairo_xlib_surface_create(g_wm.dpy, wc.frame, DefaultVisual(g_wm.dpy, g_wm.scr), fw, fh);
	cairo_t* cr = cairo_create(sf);
	bool act = (wc.client == g_wm.active);
	if (g_wm.dark_theme) cairo_set_source_rgb(cr, act ? 0.13 : 0.18, act ? 0.16 : 0.21, act ? 0.22 : 0.26);
	else cairo_set_source_rgb(cr, act ? 0.84 : 0.90, act ? 0.89 : 0.93, act ? 0.95 : 0.97);
	cairo_paint(cr);
	cairo_set_source_rgba(cr, act ? 0.24 : 0.45, act ? 0.62 : 0.50, act ? 0.96 : 0.56, 0.85);
	cairo_rectangle(cr, 0, g_wm.tb_h - 1.5, fw, 1.5); cairo_fill(cr);
	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, act ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 12.0); if (g_wm.dark_theme) cairo_set_source_rgb(cr, act ? 0.96 : 0.72, act ? 0.97 : 0.76, act ? 1.0 : 0.80);
	else cairo_set_source_rgb(cr, act ? 0.08 : 0.35, act ? 0.13 : 0.38, act ? 0.20 : 0.42);
	int tx = 10;
	if (!wc.icon_surf) {
		Atom ic_act = None, a_ic = XInternAtom(g_wm.dpy, "_NET_WM_ICON", False);
	int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* d = nullptr;
	if (XGetWindowProperty(g_wm.dpy, wc.client, a_ic, 0, 262144, False, XA_CARDINAL, &ic_act, &fmt, &n, &rem, &d) == Success && d) {
		unsigned long* u = (unsigned long*)d; unsigned long iw = n > 2 ? u[0] : 0, ih = n > 2 ? u[1] : 0;
		if (iw > 0 && ih > 0 && iw <= 512 && ih <= 512 && 2 + iw * ih <= n) {
			std::vector<uint32_t> px(iw * ih); for (size_t i = 0; i < px.size(); ++i) px[i] = (uint32_t)u[2 + i];
			cairo_surface_t* ic = cairo_image_surface_create_for_data((unsigned char*)px.data(), CAIRO_FORMAT_ARGB32, iw, ih, iw * 4);
			wc.icon_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16);
			cairo_t* icr = cairo_create(wc.icon_surf); cairo_scale(icr, 16.0/iw, 16.0/ih);
			cairo_set_source_surface(icr, ic, 0, 0); cairo_paint(icr); cairo_destroy(icr); cairo_surface_destroy(ic);
		} XFree(d);
	}
	}
	if (wc.icon_surf) { cairo_set_source_surface(cr, wc.icon_surf, 8, (g_wm.tb_h - 16) * 0.5); cairo_paint(cr); tx = 30; }
	cairo_move_to(cr, tx, g_wm.tb_h * 0.5 + 4.5); cairo_show_text(cr, wc.title.c_str());
	int bw = 36, bx0 = fw - bw * 3;
	for (int i = 0; i < 3; ++i) {
		int bx = bx0 + i * bw;
		bool hov = (g_wm.hover_c == wc.client && g_wm.hover_btn == i + 1);
		if (hov) {
			if (i == 2) cairo_set_source_rgba(cr, 0.88, 0.22, 0.24, 0.92);
			else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14);
			cairo_rectangle(cr, bx, 0, bw, g_wm.tb_h - 1.5); cairo_fill(cr);
		}
		cairo_set_source_rgb(cr, 0.94, 0.96, 0.99); cairo_set_line_width(cr, 1.3);
		double cx = bx + bw * 0.5, cy = g_wm.tb_h * 0.5;
		if (i == 0) { cairo_move_to(cr, cx - 5, cy + 3); cairo_line_to(cr, cx + 5, cy + 3); }
		else if (i == 1) { cairo_rectangle(cr, cx - 4.5, cy - 4.5, 9, 9); }
		else { cairo_move_to(cr, cx - 4.5, cy - 4.5); cairo_line_to(cr, cx + 4.5, cy + 4.5); cairo_move_to(cr, cx + 4.5, cy - 4.5); cairo_line_to(cr, cx - 4.5, cy + 4.5); }
		cairo_stroke(cr);
	}
	cairo_destroy(cr); cairo_surface_destroy(sf);
}

void wm_draw_switcher() {
	if (g_wm.tab_win == None || g_wm.tab_list.empty()) return;
	int n = (int)g_wm.tab_list.size(), cw = 136, ch = 96, pad = 12;
	int w = std::min(g_wm.sw - 40, n * cw + pad * 2), h = ch + pad * 2;
	XMoveResizeWindow(g_wm.dpy, g_wm.tab_win, (g_wm.sw - w)/2, (g_wm.sh - h)/2, w, h);
	XMapRaised(g_wm.dpy, g_wm.tab_win);
	cairo_surface_t* sf = cairo_xlib_surface_create(g_wm.dpy, g_wm.tab_win, DefaultVisual(g_wm.dpy, g_wm.scr), w, h);
	cairo_t* cr = cairo_create(sf); cairo_set_source_rgba(cr, 0.10, 0.13, 0.18, 0.94); cairo_paint(cr);
	cairo_set_source_rgb(cr, 0.25, 0.62, 0.96); cairo_set_line_width(cr, 2); cairo_rectangle(cr, 1, 1, w-2, h-2); cairo_stroke(cr);
	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD); cairo_set_font_size(cr, 11.5);
	for (int i = 0; i < n && (pad + (i+1)*cw) <= w; ++i) {
		Window c = g_wm.tab_list[i]; if (!g_wm.by_client.count(c)) continue; auto& wc = g_wm.by_client[c]; int bx = pad + i*cw;
		if (i == g_wm.tab_idx) { cairo_set_source_rgba(cr, 0.24, 0.62, 0.96, 0.35); cairo_rectangle(cr, bx, pad, cw-6, ch); cairo_fill(cr); }
		if (wc.icon_surf) { cairo_save(cr); cairo_translate(cr, bx+(cw-38)/2, pad+14); cairo_scale(cr, 2.0, 2.0); cairo_set_source_surface(cr, wc.icon_surf, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		cairo_set_source_rgb(cr, 0.95, 0.97, 1.0); std::string t = wc.title.substr(0, 16); cairo_move_to(cr, bx+8, pad+ch-12); cairo_show_text(cr, t.c_str());
	} cairo_destroy(cr); cairo_surface_destroy(sf);
}
void wm_apply_geom(WmClient& wc, int x, int y, int w, int h) {
	wc.x = x; wc.y = y; wc.w = std::max(120, w); wc.h = std::max(80, h);
	if (wc.decorated && wc.frame != None) {
		int b = wc.max_h ? 0 : g_wm.bdr, bb = wc.max_v ? 0 : g_wm.bdr;
		XMoveResizeWindow(g_wm.dpy, wc.frame, wc.x, wc.y, wc.w + b * 2, wc.h + g_wm.tb_h + bb);
		XMoveResizeWindow(g_wm.dpy, wc.client, b, g_wm.tb_h, wc.w, wc.h);
		XEvent ce{}; ce.xconfigure.type=ConfigureNotify; ce.xconfigure.event=wc.client; ce.xconfigure.window=wc.client;
		ce.xconfigure.x=wc.x+b; ce.xconfigure.y=wc.y+g_wm.tb_h; ce.xconfigure.width=wc.w; ce.xconfigure.height=wc.h;
		XSendEvent(g_wm.dpy, wc.client, False, StructureNotifyMask, &ce);
		wm_draw_frame(wc);
	} else {
		XMoveResizeWindow(g_wm.dpy, wc.client, wc.x, wc.y, wc.w, wc.h);
	}
}

gboolean wm_anim_tick(gpointer) {
	if (!g_wm.running || g_wm.anims.empty()) { g_wm.anim_tid = 0; return G_SOURCE_REMOVE; }
	for (size_t i = 0; i < g_wm.anims.size();) {
		auto& a = g_wm.anims[i];
		auto it = g_wm.by_client.find(a.c);
		if (it == g_wm.by_client.end()) { g_wm.anims.erase(g_wm.anims.begin() + i); continue; }
		a.step++;
		double t = std::min(1.0, (double)a.step / a.steps);
		double e = 1.0 - std::pow(1.0 - t, 3.0);
		int nx = (int)(a.sx + (a.tx - a.sx) * e), ny = (int)(a.sy + (a.ty - a.sy) * e);
		int nw = (int)(a.sw + (a.tw - a.sw) * e), nh = (int)(a.sh + (a.th - a.sh) * e);
		wm_apply_geom(it->second, nx, ny, nw, nh);
		if (a.step >= a.steps) g_wm.anims.erase(g_wm.anims.begin() + i);
		else ++i;
	}
	XFlush(g_wm.dpy);
	if (g_wm.anims.empty()) { g_wm.anim_tid = 0; return G_SOURCE_REMOVE; }
	return G_SOURCE_CONTINUE;
}

void wm_animate_to(WmClient& wc, int tx, int ty, int tw, int th) {
	for (auto& a : g_wm.anims) if (a.c == wc.client) { a = {wc.client, wc.x, wc.y, wc.w, wc.h, tx, ty, tw, th, 0, 8}; return; }
	g_wm.anims.push_back({wc.client, wc.x, wc.y, wc.w, wc.h, tx, ty, tw, th, 0, 8});
	if (!g_wm.anim_tid) g_wm.anim_tid = g_timeout_add(16, wm_anim_tick, nullptr);
}

void wm_update_snap_preview(int zone) {
	if (zone == g_wm.snap_zone) return;
	g_wm.snap_zone = zone;
	if (zone == 0) { if (g_wm.snap_win != None) XUnmapWindow(g_wm.dpy, g_wm.snap_win); return; }
	int wx = 0, wy = 0, ww = g_wm.sw, wh = g_wm.sh; wm_get_workarea(wx, wy, ww, wh);
	int sx = wx + 6, sy = wy + 6, sw = ww - 12, sh = wh - 12;
	if (zone == 1) sw = ww / 2 - 9;
	else if (zone == 2) { sx = wx + ww / 2 + 3; sw = ww / 2 - 9; }
	if (g_wm.snap_win == None) {
		XSetWindowAttributes sa{}; sa.override_redirect = True; sa.background_pixel = 0x2563eb; sa.border_pixel = 0x60a5fa;
		g_wm.snap_win = XCreateWindow(g_wm.dpy, g_wm.root, sx, sy, sw, sh, 2, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWBorderPixel, &sa);
	} else {
		XMoveResizeWindow(g_wm.dpy, g_wm.snap_win, sx, sy, sw, sh);
	}
	XMapRaised(g_wm.dpy, g_wm.snap_win);
}

void wm_toggle_maximize(WmClient& wc, int snap = 0) {
	int wx = 0, wy = 0, ww = g_wm.sw, wh = g_wm.sh; wm_get_workarea(wx, wy, ww, wh);
	int deco_h = wc.decorated ? g_wm.tb_h : 0;
	if (snap == 0 && (wc.max_h || wc.max_v)) {
		wc.max_h = wc.max_v = false;
		wm_animate_to(wc, wc.rx, wc.ry, wc.rw, wc.rh);
	} else {
		if (!wc.max_h && !wc.max_v) { wc.rx = wc.x; wc.ry = wc.y; wc.rw = wc.w; wc.rh = wc.h; }
		wc.max_h = true; wc.max_v = true;
		if (snap == 1) wm_animate_to(wc, wx, wy, ww / 2, wh - deco_h);
		else if (snap == 2) wm_animate_to(wc, wx + ww / 2, wy, ww - ww / 2, wh - deco_h);
		else wm_animate_to(wc, wx, wy, ww, wh - deco_h);
	}
}

void wm_close_client(Window c, Time ts = CurrentTime) {
	Atom* protos = nullptr; int n = 0; bool has_del = false;
	if (XGetWMProtocols(g_wm.dpy, c, &protos, &n) && protos) {
		for (int i = 0; i < n; ++i) if (protos[i] == g_wm.wm_del) has_del = true;
		XFree(protos);
	}
	if (has_del) {
		XEvent ev{}; ev.xclient.type = ClientMessage; ev.xclient.window = c;
		ev.xclient.message_type = g_wm.wm_protos; ev.xclient.format = 32;
		ev.xclient.data.l[0] = g_wm.wm_del; ev.xclient.data.l[1] = ts;
		XSendEvent(g_wm.dpy, c, False, NoEventMask, &ev);
	} else XKillClient(g_wm.dpy, c);
}

void wm_focus_client(Window c) {
	Window prev = g_wm.active; g_wm.active = c;
	if (prev != None && prev != c && g_wm.by_client.count(prev)) {
		wm_draw_frame(g_wm.by_client[prev]);
		XGrabButton(g_wm.dpy, Button1, AnyModifier, prev, True, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
	}
	auto it = g_wm.by_client.find(c);
	if (it != g_wm.by_client.end()) {
		XRaiseWindow(g_wm.dpy, it->second.frame != None ? it->second.frame : c);
		for (auto& kv : g_wm.by_client) if (kv.second.transient_for == c)
			XRaiseWindow(g_wm.dpy, kv.second.frame != None ? kv.second.frame : kv.first);
		XWindowAttributes fa{};
		if (XGetWindowAttributes(g_wm.dpy, c, &fa) && fa.map_state == IsViewable)
			XUngrabButton(g_wm.dpy, Button1, AnyModifier, c);
		XSetInputFocus(g_wm.dpy, c, RevertToPointerRoot, CurrentTime);
		Atom* pr = nullptr; int np = 0; Atom tf = XInternAtom(g_wm.dpy, "WM_TAKE_FOCUS", False);
		if (XGetWMProtocols(g_wm.dpy, c, &pr, &np) && pr) { for (int i=0;i<np;++i) if (pr[i]==(Atom)tf) {
			XEvent fe{}; fe.xclient.type=ClientMessage; fe.xclient.window=c; fe.xclient.message_type=g_wm.wm_protos;
			fe.xclient.format=32; fe.xclient.data.l[0]=tf; fe.xclient.data.l[1]=CurrentTime;
			XSendEvent(g_wm.dpy, c, False, NoEventMask, &fe); } XFree(pr); }
		wm_draw_frame(it->second);
		auto oit = std::find(g_wm.order.begin(), g_wm.order.end(), c);
		if (oit != g_wm.order.end()) { g_wm.order.erase(oit); g_wm.order.push_back(c); }
	}
	wm_sync_ewmh_lists();
}

void wm_manage_window(Window c) {
	if (c == None || c == g_wm.root || c == g_wm.check_win || c == g_wm.snap_win || g_wm.by_client.count(c) || g_wm.frame_to_client.count(c)) return;
	XWindowAttributes wa{};
	if (!XGetWindowAttributes(g_wm.dpy, c, &wa) || wa.override_redirect || wa.c_class == InputOnly) return;
	Atom act = None; int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
	if (XGetWindowProperty(g_wm.dpy, c, g_wm.net_wtype, 0, 4, False, XA_ATOM, &act, &fmt, &n, &rem, &prop) == Success && prop) {
		Atom wt = *reinterpret_cast<Atom*>(prop); XFree(prop);
		if (wt == g_wm.net_wt_desk) { XLowerWindow(g_wm.dpy, c); return; }
		if (wt == g_wm.net_wt_desk || wt == g_wm.net_wt_dock || wt == g_wm.net_wt_menu || wt == g_wm.net_wt_splash) return;
	}
	WmClient wc; wc.client = c; wc.title = wm_read_title(c); wc.decorated = wm_should_decorate(c);
	int wx = 0, wy = 0, ww = g_wm.sw, wh = g_wm.sh; wm_get_workarea(wx, wy, ww, wh);
	wc.w = std::max(160, std::min(wa.width, ww)); wc.h = std::max(100, std::min(wa.height, wh - g_wm.tb_h));
	Window tr = None; XGetTransientForHint(g_wm.dpy, c, &tr); wc.transient_for = tr;
	if (tr != None && g_wm.by_client.count(tr)) { auto& pw = g_wm.by_client[tr]; wc.x = pw.x + (pw.w - wc.w)/2; wc.y = pw.y + (pw.h - wc.h)/2; }
	else { wc.x = std::max(wx, std::min(wa.x, wx + ww - wc.w)); wc.y = std::max(wy, std::min(wa.y, wy + wh - wc.h - g_wm.tb_h)); }
	wc.rx = wc.x; wc.ry = wc.y; wc.rw = wc.w; wc.rh = wc.h;
	XSelectInput(g_wm.dpy, c, PropertyChangeMask | FocusChangeMask | EnterWindowMask);
	if (wc.decorated) {
		XSetWindowAttributes sa{}; sa.override_redirect = True;
		sa.event_mask = SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | ExposureMask | LeaveWindowMask;
		wc.frame = XCreateWindow(g_wm.dpy, g_wm.root, wc.x, wc.y, wc.w + g_wm.bdr * 2, wc.h + g_wm.tb_h + g_wm.bdr, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWEventMask, &sa);
		XAddToSaveSet(g_wm.dpy, c); XReparentWindow(g_wm.dpy, c, wc.frame, g_wm.bdr, g_wm.tb_h);
		XMapWindow(g_wm.dpy, wc.frame); g_wm.frame_to_client[wc.frame] = c;
	}
	XGrabButton(g_wm.dpy, Button1, AnyModifier, c, True, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
	g_wm.x11_err = false; XMapWindow(g_wm.dpy, c); XSync(g_wm.dpy, False);
	if (g_wm.x11_err) { if (wc.frame) { g_wm.frame_to_client.erase(wc.frame); XDestroyWindow(g_wm.dpy, wc.frame); } return; }
	wc.desk = g_wm.cur_desk; XChangeProperty(g_wm.dpy, c, g_wm.net_wm_d, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&wc.desk, 1);
	g_wm.by_client[c] = wc; g_wm.order.push_back(c);
	wm_apply_geom(g_wm.by_client[c], wc.x, wc.y, wc.w, wc.h); wm_focus_client(c);
}

void wm_unmanage_window(Window c, bool reparent_back = true) {
	auto it = g_wm.by_client.find(c);
	if (it == g_wm.by_client.end()) return;
	WmClient wc = it->second;
	g_wm.by_client.erase(it);
	g_wm.order.erase(std::remove(g_wm.order.begin(), g_wm.order.end(), c), g_wm.order.end());
	if (wc.icon_surf) { cairo_surface_destroy(wc.icon_surf); wc.icon_surf = nullptr; }
	if (wc.frame != None) {
		g_wm.frame_to_client.erase(wc.frame);
		if (reparent_back) { XReparentWindow(g_wm.dpy, c, g_wm.root, wc.x, wc.y); XRemoveFromSaveSet(g_wm.dpy, c); }
		XDestroyWindow(g_wm.dpy, wc.frame);
	}
	if (g_wm.active == c) {
		g_wm.active = None;
		Window nx = None; for (auto it = g_wm.order.rbegin(); it != g_wm.order.rend(); ++it)
			if (g_wm.by_client.count(*it) && !g_wm.by_client[*it].iconic && !g_wm.by_client[*it].hidden_ws) { nx = *it; break; }
		if (nx != None) wm_focus_client(nx);
		else wm_sync_ewmh_lists();
	} else wm_sync_ewmh_lists();
}

int wm_hit_test(const WmClient& wc, int lx, int ly) {
	int fw = wc.w + (wc.max_h ? 0 : g_wm.bdr * 2), fh = wc.h + g_wm.tb_h + (wc.max_v ? 0 : g_wm.bdr);
	if (ly < g_wm.tb_h) {
		int bw = 36, bx0 = fw - bw * 3;
		if (lx >= bx0 + bw * 2) return 103;
		if (lx >= bx0 + bw) return 102;
		if (lx >= bx0) return 101;
		return 1;
	}
	bool L = lx < 6, R = lx >= fw - 6, B = ly >= fh - 6;
	if (B && R) return 5;
	if (B && L) return 4;
	if (R) return 2;
	if (L) return 3;
	if (B) return 6;
	return 0;
}

void wm_handle_client_msg(XClientMessageEvent& cm) {
	if (cm.message_type == g_wm.net_cur_d) {
		g_wm.cur_desk = std::clamp<unsigned long>(cm.data.l[0], 0, 3);
		XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_cur_d, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&g_wm.cur_desk, 1);
		for (auto& kv : g_wm.by_client) { bool show = !kv.second.iconic && (kv.second.desk == g_wm.cur_desk || kv.second.desk == 0xFFFFFFFFUL);
			Window w = kv.second.frame ? kv.second.frame : kv.first; kv.second.hidden_ws = !show; if (show) XMapWindow(g_wm.dpy, w); else XUnmapWindow(g_wm.dpy, w); }
		Window top = None; for (auto it = g_wm.order.rbegin(); it != g_wm.order.rend(); ++it)
			if (g_wm.by_client.count(*it) && !g_wm.by_client[*it].iconic && !g_wm.by_client[*it].hidden_ws) { top = *it; break; }
		if (top != None) wm_focus_client(top); else { g_wm.active = None; wm_sync_ewmh_lists(); }
		return;
	}
	if (cm.message_type == g_wm.net_wm_d && g_wm.by_client.count(cm.window)) {
		auto& wc = g_wm.by_client[cm.window]; wc.desk = (unsigned long)cm.data.l[0];
		XChangeProperty(g_wm.dpy, cm.window, g_wm.net_wm_d, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&wc.desk, 1);
		bool show = !wc.iconic && (wc.desk == g_wm.cur_desk || wc.desk == 0xFFFFFFFFUL); wc.hidden_ws = !show;
		Window w = wc.frame ? wc.frame : cm.window; if (show) XMapWindow(g_wm.dpy, w); else XUnmapWindow(g_wm.dpy, w); return;
	}
	if (cm.message_type == g_wm.net_act) {
		auto it = g_wm.by_client.find(cm.window);
		if (it != g_wm.by_client.end()) {
			if (it->second.iconic) { wm_set_client_state(it->second, false); if (it->second.frame) XMapWindow(g_wm.dpy, it->second.frame); XMapWindow(g_wm.dpy, cm.window); }
			wm_focus_client(cm.window);
		}
	} else if (cm.message_type == g_wm.net_st && g_wm.by_client.count(cm.window)) {
		auto& wc = g_wm.by_client[cm.window];
		Atom a1 = (Atom)cm.data.l[1], a2 = (Atom)cm.data.l[2];
		if (a1 == g_wm.net_st_fs || a2 == g_wm.net_st_fs) {
			wc.full = !wc.full; wm_set_client_state(wc, wc.iconic);
			if (wc.full) { wc.rx=wc.x; wc.ry=wc.y; wc.rw=wc.w; wc.rh=wc.h; wc.x=0; wc.y=0; wc.w=g_wm.sw; wc.h=g_wm.sh;
				if (wc.frame) { XMoveResizeWindow(g_wm.dpy, wc.frame, 0, 0, g_wm.sw, g_wm.sh); XMoveResizeWindow(g_wm.dpy, cm.window, 0, 0, g_wm.sw, g_wm.sh); }
				else XMoveResizeWindow(g_wm.dpy, cm.window, 0, 0, g_wm.sw, g_wm.sh); }
			else wm_apply_geom(wc, wc.rx, wc.ry, wc.rw, wc.rh);
		} else if (a1 == g_wm.net_st_mh || a1 == g_wm.net_st_mv || a2 == g_wm.net_st_mh || a2 == g_wm.net_st_mv) wm_toggle_maximize(wc, 0);
	} else if (cm.message_type == g_wm.wm_ch_state && cm.data.l[0] == IconicState && g_wm.by_client.count(cm.window)) {
		auto& wc = g_wm.by_client[cm.window]; wm_set_client_state(wc, true);
		if (wc.frame) XUnmapWindow(g_wm.dpy, wc.frame);
		XUnmapWindow(g_wm.dpy, cm.window);
	} else if (cm.message_type == g_wm.net_close && g_wm.by_client.count(cm.window)) {
		wm_close_client(cm.window, (Time)cm.data.l[0]);
	} else if (cm.message_type == g_wm.net_mvres && g_wm.by_client.count(cm.window)) {
		auto& wc = g_wm.by_client[cm.window]; g_wm.drag_c = cm.window; g_wm.drag_mode = 1;
		g_wm.drag_rx = (int)cm.data.l[0]; g_wm.drag_ry = (int)cm.data.l[1];
		static const int dm[9]={7,8,9,2,5,6,4,3,1}; long d=cm.data.l[2]; g_wm.drag_mode=(d>=0&&d<=8)?dm[d]:1;
		int wx=0,wy=0,ww=g_wm.sw,wh=g_wm.sh; wm_get_workarea(wx,wy,ww,wh); g_wm.drag_min_y = wy;
		g_wm.drag_wx = wc.x; g_wm.drag_wy = wc.y; g_wm.drag_ww = wc.w; g_wm.drag_wh = wc.h;
		XGrabPointer(g_wm.dpy, g_wm.root, False, PointerMotionMask|ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
	}
}

void wm_on_frame_press(Window f, XButtonEvent& be) {
	auto fit = g_wm.frame_to_client.find(f);
	if (fit == g_wm.frame_to_client.end()) return;
	Window c = fit->second; wm_focus_client(c);
	auto& wc = g_wm.by_client[c];
	int hit = wm_hit_test(wc, be.x, be.y);
	if (hit == 101) { wm_set_client_state(wc, true); XUnmapWindow(g_wm.dpy, wc.frame); XUnmapWindow(g_wm.dpy, c);
		if (g_wm.active == c) { g_wm.active = None; wm_sync_ewmh_lists(); } return; }
	if (hit == 102) { wm_toggle_maximize(wc, 0); return; }
	if (hit == 103) { wm_close_client(c, be.time); return; }
	if (hit == 1 && be.button == Button2) { XLowerWindow(g_wm.dpy, f); return; }
	if (hit == 1 && be.button == Button1) {
		if (be.x < 28 && g_wm.last_tb_win == c && (be.time - g_wm.last_tb_click) < 350) { wm_close_client(c, be.time); return; }
		if (g_wm.last_tb_win == c && (be.time - g_wm.last_tb_click) < 350) { g_wm.last_tb_win = None; wm_toggle_maximize(wc, 0); return; }
		g_wm.last_tb_win = c; g_wm.last_tb_click = be.time;
	}
	if (hit >= 1 && hit <= 6) {
		g_wm.drag_c = c; g_wm.drag_mode = hit; g_wm.drag_rx = be.x_root; g_wm.drag_ry = be.y_root;
		int wx=0,wy=0,ww=g_wm.sw,wh=g_wm.sh; wm_get_workarea(wx,wy,ww,wh); g_wm.drag_min_y = wy;
		g_wm.drag_wx = wc.x; g_wm.drag_wy = wc.y; g_wm.drag_ww = wc.w; g_wm.drag_wh = wc.h;
		XGrabPointer(g_wm.dpy, f, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None, be.time);
	}
}

void wm_on_motion(XMotionEvent& me) {
	if (g_wm.drag_c != None && g_wm.by_client.count(g_wm.drag_c)) {
		while (XCheckTypedWindowEvent(g_wm.dpy, me.window, MotionNotify, reinterpret_cast<XEvent*>(&me))) {}
		auto& wc = g_wm.by_client[g_wm.drag_c];
		int dx = me.x_root - g_wm.drag_rx, dy = me.y_root - g_wm.drag_ry;
		if (g_wm.drag_mode == 1) {
			if (wc.max_h || wc.max_v) { wc.max_h = wc.max_v = false; g_wm.drag_wx = me.x_root - wc.rw / 2; g_wm.drag_wy = me.y_root - 14; g_wm.drag_ww = wc.rw; g_wm.drag_wh = wc.rh; }
			wm_apply_geom(wc, g_wm.drag_wx + dx, std::max(g_wm.drag_min_y, g_wm.drag_wy + dy), g_wm.drag_ww, g_wm.drag_wh);
			int z = (me.x_root <= 8) ? 1 : (me.x_root >= g_wm.sw - 9 ? 2 : (me.y_root <= 6 ? 3 : 0));
			wm_update_snap_preview(z);
		} else {
			int nx = g_wm.drag_wx, ny = g_wm.drag_wy, nw = g_wm.drag_ww, nh = g_wm.drag_wh;
			if (g_wm.drag_mode == 2 || g_wm.drag_mode == 5 || g_wm.drag_mode == 9) nw += dx;
			if (g_wm.drag_mode == 7 || g_wm.drag_mode == 8 || g_wm.drag_mode == 9) { ny += dy; nh -= dy; }
			if (g_wm.drag_mode == 3 || g_wm.drag_mode == 4 || g_wm.drag_mode == 7) { nx += dx; nw -= dx; }
			if (g_wm.drag_mode == 4 || g_wm.drag_mode == 5 || g_wm.drag_mode == 6) nh += dy;
			wm_apply_geom(wc, nx, ny, nw, nh);
		}
		return;
	}
}

void wm_on_hover(XMotionEvent& me) {
	auto fit = g_wm.frame_to_client.find(me.window);
	if (fit == g_wm.frame_to_client.end()) return;
	Window c = fit->second;
	auto cit = g_wm.by_client.find(c);
	if (cit == g_wm.by_client.end()) return;
	int h = wm_hit_test(cit->second, me.x, me.y);
	unsigned int cid = (h==2||h==3)?XC_sb_h_double_arrow:(h==6)?XC_sb_v_double_arrow:(h==4)?XC_bottom_left_corner:(h==5)?XC_bottom_right_corner:XC_left_ptr;
	static std::unordered_map<unsigned int, Cursor> cs;
	auto it = cs.find(cid);
	if (it == cs.end()) it = cs.emplace(cid, XCreateFontCursor(g_wm.dpy, cid)).first;
	XDefineCursor(g_wm.dpy, me.window, it->second);
	int nb = (h >= 101 && h <= 103) ? (h - 100) : 0;
	if (g_wm.hover_c != c || g_wm.hover_btn != nb) {
		Window old_c = g_wm.hover_c; g_wm.hover_c = c; g_wm.hover_btn = nb;
		if (old_c != None && old_c != c && g_wm.by_client.count(old_c)) wm_draw_frame(g_wm.by_client[old_c]);
		wm_draw_frame(g_wm.by_client[c]);
	}
}

void wm_on_release(XButtonEvent& be) {
	if (g_wm.drag_c == None) return;
	Window dc = g_wm.drag_c; int z = g_wm.snap_zone;
	g_wm.drag_c = None; g_wm.drag_mode = 0; wm_update_snap_preview(0);
	XUngrabPointer(g_wm.dpy, be.time);
	if (z > 0 && g_wm.by_client.count(dc)) wm_toggle_maximize(g_wm.by_client[dc], z);
}

GdkFilterReturn wm_gdk_filter(GdkXEvent* gxev, GdkEvent*, gpointer) {
	if (!g_wm.running) return GDK_FILTER_CONTINUE;
	XEvent* ev = static_cast<XEvent*>(gxev);
	if (ev->type == SelectionClear && ev->xselectionclear.selection == g_wm.wm_s0) {
		destroy_desktop_wm(); return GDK_FILTER_REMOVE;
	}
	if (ev->type == MapRequest) { wm_manage_window(ev->xmaprequest.window); return GDK_FILTER_REMOVE; }
	if (ev->type == ConfigureRequest) {
		XConfigureRequestEvent& cr = ev->xconfigurerequest;
		if (g_wm.by_client.count(cr.window)) {
			auto& wc = g_wm.by_client[cr.window];
			if (!wc.max_h && !wc.max_v) wm_apply_geom(wc, (cr.value_mask & CWX) ? cr.x : wc.x, (cr.value_mask & CWY) ? cr.y : wc.y, (cr.value_mask & CWWidth) ? cr.width : wc.w, (cr.value_mask & CWHeight) ? cr.height : wc.h);
		} else {
			XWindowChanges ch{cr.x, cr.y, cr.width, cr.height, cr.border_width, cr.above, cr.detail};
			XConfigureWindow(g_wm.dpy, cr.window, cr.value_mask, &ch);
		}
		return GDK_FILTER_REMOVE;
	}
	if (ev->type == DestroyNotify) { wm_unmanage_window(ev->xdestroywindow.window, false); return GDK_FILTER_CONTINUE; }
	if (ev->type == UnmapNotify && g_wm.by_client.count(ev->xunmap.window) && !g_wm.by_client[ev->xunmap.window].iconic && !g_wm.by_client[ev->xunmap.window].hidden_ws && (ev->xunmap.send_event || ev->xunmap.event == g_wm.by_client[ev->xunmap.window].frame)) {
		wm_unmanage_window(ev->xunmap.window, true); return GDK_FILTER_CONTINUE;
	}
	if (ev->type == KeyRelease && !g_wm.tab_list.empty() && (XLookupKeysym(&ev->xkey,0)==XK_Alt_L||XLookupKeysym(&ev->xkey,0)==XK_Alt_R)) {
		XUngrabKeyboard(g_wm.dpy,CurrentTime); XUnmapWindow(g_wm.dpy,g_wm.tab_win); Window nx=g_wm.tab_list[g_wm.tab_idx]; g_wm.tab_list.clear(); g_wm.tab_idx=0;
		if (g_wm.by_client.count(nx)) { auto& nw=g_wm.by_client[nx]; if (nw.iconic) { wm_set_client_state(nw,false); if (nw.frame) XMapWindow(g_wm.dpy,nw.frame); XMapWindow(g_wm.dpy,nx); } wm_focus_client(nx); } return GDK_FILTER_REMOVE;
	}
	if (ev->type == Expose && ev->xexpose.window == g_wm.tab_win) wm_draw_switcher();
	if (ev->type == Expose && ev->xexpose.count == 0 && g_wm.frame_to_client.count(ev->xexpose.window)) {
		wm_draw_frame(g_wm.by_client[g_wm.frame_to_client[ev->xexpose.window]]); return GDK_FILTER_REMOVE;
	}
	if (ev->type == ButtonPress) {
		if (g_wm.frame_to_client.count(ev->xbutton.window)) { wm_on_frame_press(ev->xbutton.window, ev->xbutton); return GDK_FILTER_REMOVE; }
		if (g_wm.by_client.count(ev->xbutton.window)) { wm_focus_client(ev->xbutton.window); XAllowEvents(g_wm.dpy, ReplayPointer, ev->xbutton.time); return GDK_FILTER_REMOVE; }
		XAllowEvents(g_wm.dpy, ReplayPointer, ev->xbutton.time);
	}
	if (ev->type == MotionNotify) { if (g_wm.drag_c != None) wm_on_motion(ev->xmotion); else wm_on_hover(ev->xmotion); }
	if (ev->type == LeaveNotify && g_wm.frame_to_client.count(ev->xcrossing.window)) {
		Window lc = g_wm.frame_to_client[ev->xcrossing.window];
		if (g_wm.hover_c == lc) { g_wm.hover_c = None; g_wm.hover_btn = 0; wm_draw_frame(g_wm.by_client[lc]); }
	}
	if (ev->type == ButtonRelease) wm_on_release(ev->xbutton);
	if (ev->type == PropertyNotify && ev->xproperty.window != g_wm.root && g_wm.by_client.count(ev->xproperty.window)) {
		if (ev->xproperty.atom == g_wm.net_name || ev->xproperty.atom == XA_WM_NAME) {
			g_wm.by_client[ev->xproperty.window].title = wm_read_title(ev->xproperty.window);
			wm_draw_frame(g_wm.by_client[ev->xproperty.window]);
		}
	}
	if (ev->type == ClientMessage) wm_handle_client_msg(ev->xclient);
	if (ev->type == KeyPress) {
		KeySym ks = XLookupKeysym(&ev->xkey, 0);
		if (ks == XK_F4 && (ev->xkey.state & Mod1Mask) && g_wm.active != None) { wm_close_client(g_wm.active, ev->xkey.time); return GDK_FILTER_REMOVE; }
		if (ks == XK_Tab && (ev->xkey.state & Mod1Mask) && !g_wm.order.empty()) {
			if (g_wm.tab_list.empty()) { for (auto it=g_wm.order.rbegin();it!=g_wm.order.rend();++it) if (g_wm.by_client.count(*it)&&!g_wm.by_client[*it].hidden_ws) g_wm.tab_list.push_back(*it); XGrabKeyboard(g_wm.dpy,g_wm.root,True,GrabModeAsync,GrabModeAsync,CurrentTime); }
			if (!g_wm.tab_list.empty()) { g_wm.tab_idx=(g_wm.tab_idx+1)%(int)g_wm.tab_list.size(); wm_draw_switcher(); } return GDK_FILTER_REMOVE;
		}
		if (0) { Window nx = None; for (Window w : g_wm.order) if (g_wm.by_client.count(w) && !g_wm.by_client[w].hidden_ws && w != g_wm.active) { nx = w; break; }
			if (nx == None) return GDK_FILTER_REMOVE;
			auto& nw = g_wm.by_client[nx];
			if (nw.iconic) { wm_set_client_state(nw, false);
				if (nw.frame) XMapWindow(g_wm.dpy, nw.frame);
				XMapWindow(g_wm.dpy, nx); }
			wm_focus_client(nx); return GDK_FILTER_REMOVE; }
		if ((ev->xkey.state & Mod4Mask) && g_wm.by_client.count(g_wm.active)) {
			auto& wc = g_wm.by_client[g_wm.active];
			if (ks == XK_Left) wm_toggle_maximize(wc, 1);
			else if (ks == XK_Right) wm_toggle_maximize(wc, 2);
			else if (ks == XK_Up) wm_toggle_maximize(wc, 3);
			else if (ks == XK_Down && (wc.max_h || wc.max_v)) wm_toggle_maximize(wc, 0);
		}
	}
	return GDK_FILTER_CONTINUE;
}
} // namespace

bool init_desktop_wm(bool force_wm, bool replace_wm) {
	if (g_wm.running) return true;
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return false;
	g_wm.dpy = GDK_DISPLAY_XDISPLAY(gd);
	g_wm.scr = DefaultScreen(g_wm.dpy);
	g_wm.root = RootWindow(g_wm.dpy, g_wm.scr);
	g_wm.sw = DisplayWidth(g_wm.dpy, g_wm.scr);
	g_wm.sh = DisplayHeight(g_wm.dpy, g_wm.scr);
	g_wm.wm_s0 = XInternAtom(g_wm.dpy, "WM_S0", False);
	Window cur_wm = XGetSelectionOwner(g_wm.dpy, g_wm.wm_s0);
	if (cur_wm != None && !replace_wm) return false;
	if (replace_wm) { int r = system("pkill -TERM -x xfwm4 2>/dev/null; openbox --exit 2>/dev/null"); (void)r; usleep(150000); }
	(void)force_wm;
	g_wm.check_win = XCreateSimpleWindow(g_wm.dpy, g_wm.root, -10, -10, 1, 1, 0, 0, 0);
	XSetSelectionOwner(g_wm.dpy, g_wm.wm_s0, g_wm.check_win, CurrentTime);
	if (XGetSelectionOwner(g_wm.dpy, g_wm.wm_s0) != g_wm.check_win) { XDestroyWindow(g_wm.dpy, g_wm.check_win); g_wm.check_win = None; return false; }
	XEvent sev{}; sev.xclient.type = ClientMessage; sev.xclient.window = g_wm.root;
	sev.xclient.message_type = XInternAtom(g_wm.dpy, "MANAGER", False); sev.xclient.format = 32;
	sev.xclient.data.l[0] = CurrentTime; sev.xclient.data.l[1] = g_wm.wm_s0; sev.xclient.data.l[2] = g_wm.check_win;
	XSendEvent(g_wm.dpy, g_wm.root, False, StructureNotifyMask, &sev);
	g_wm.wm_protos = XInternAtom(g_wm.dpy, "WM_PROTOCOLS", False); g_wm.wm_del = XInternAtom(g_wm.dpy, "WM_DELETE_WINDOW", False);
	g_wm.wm_state = XInternAtom(g_wm.dpy, "WM_STATE", False); g_wm.wm_ch_state = XInternAtom(g_wm.dpy, "WM_CHANGE_STATE", False);
	g_wm.net_sup = XInternAtom(g_wm.dpy, "_NET_SUPPORTED", False); g_wm.net_chk = XInternAtom(g_wm.dpy, "_NET_SUPPORTING_WM_CHECK", False);
	g_wm.net_name = XInternAtom(g_wm.dpy, "_NET_WM_NAME", False); g_wm.net_cls = XInternAtom(g_wm.dpy, "_NET_CLIENT_LIST", False);
	g_wm.net_act = XInternAtom(g_wm.dpy, "_NET_ACTIVE_WINDOW", False); g_wm.net_work = XInternAtom(g_wm.dpy, "_NET_WORKAREA", False);
	g_wm.net_wtype = XInternAtom(g_wm.dpy, "_NET_WM_WINDOW_TYPE", False); g_wm.net_wt_desk = XInternAtom(g_wm.dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	g_wm.net_wt_dock = XInternAtom(g_wm.dpy, "_NET_WM_WINDOW_TYPE_DOCK", False); g_wm.net_wt_menu = XInternAtom(g_wm.dpy, "_NET_WM_WINDOW_TYPE_MENU", False);
	g_wm.net_wt_splash = XInternAtom(g_wm.dpy, "_NET_WM_WINDOW_TYPE_SPLASH", False); g_wm.net_st = XInternAtom(g_wm.dpy, "_NET_WM_STATE", False);
	g_wm.net_st_mh = XInternAtom(g_wm.dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False); g_wm.net_st_mv = XInternAtom(g_wm.dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	g_wm.net_st_fs = XInternAtom(g_wm.dpy, "_NET_WM_STATE_FULLSCREEN", False); g_wm.net_st_hid = XInternAtom(g_wm.dpy, "_NET_WM_STATE_HIDDEN", False);
	g_wm.net_mvres = XInternAtom(g_wm.dpy, "_NET_WM_MOVERESIZE", False); g_wm.net_strut = XInternAtom(g_wm.dpy, "_NET_WM_STRUT", False);
	g_wm.net_strut_p = XInternAtom(g_wm.dpy, "_NET_WM_STRUT_PARTIAL", False); g_wm.motif_hints = XInternAtom(g_wm.dpy, "_MOTIF_WM_HINTS", False);
	g_wm.gtk_ext = XInternAtom(g_wm.dpy, "_GTK_FRAME_EXTENTS", False);
	g_wm.net_close = XInternAtom(g_wm.dpy, "_NET_CLOSE_WINDOW", False);
	g_wm.net_num_d = XInternAtom(g_wm.dpy, "_NET_NUMBER_OF_DESKTOPS", False);
	g_wm.net_cur_d = XInternAtom(g_wm.dpy, "_NET_CURRENT_DESKTOP", False);
	g_wm.net_wm_d = XInternAtom(g_wm.dpy, "_NET_WM_DESKTOP", False);
	long nd = 4, cd = 0; XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_num_d, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&nd, 1);
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_cur_d, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&cd, 1);
	Atom sup[] = { g_wm.net_sup, g_wm.net_chk, g_wm.net_name, g_wm.net_cls, g_wm.net_act, g_wm.net_work, g_wm.net_wtype, g_wm.net_st, g_wm.net_st_mh, g_wm.net_st_mv, g_wm.net_st_fs, g_wm.net_st_hid, g_wm.net_mvres };
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_sup, XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(sup), 13);
	XChangeProperty(g_wm.dpy, g_wm.root, g_wm.net_chk, XA_WINDOW, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&g_wm.check_win), 1);
	XChangeProperty(g_wm.dpy, g_wm.check_win, g_wm.net_chk, XA_WINDOW, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&g_wm.check_win), 1);
	XChangeProperty(g_wm.dpy, g_wm.check_win, g_wm.net_name, XInternAtom(g_wm.dpy, "UTF8_STRING", False), 8, PropModeReplace, reinterpret_cast<const unsigned char*>("Thunar++ WM"), 11);
	XErrorHandler old_eh = XSetErrorHandler(wm_x_err_handler);
	for (int t = 0; t < (replace_wm ? 30 : 1); ++t) {
		g_wm.x11_err = false;
		XSelectInput(g_wm.dpy, g_wm.root, SubstructureRedirectMask | SubstructureNotifyMask | PropertyChangeMask | ButtonPressMask);
		XSync(g_wm.dpy, False);
		if (!g_wm.x11_err) break;
		usleep(50000);
	}
	if (g_wm.x11_err) { XSetErrorHandler(old_eh); XDestroyWindow(g_wm.dpy, g_wm.check_win); g_wm.check_win = None; return false; }
	g_wm.running = true;
	XSetWindowAttributes tsa{}; tsa.override_redirect=True; tsa.event_mask=ExposureMask;
	g_wm.tab_win=XCreateWindow(g_wm.dpy,g_wm.root,0,0,10,10,0,CopyFromParent,InputOutput,CopyFromParent,CWOverrideRedirect|CWEventMask,&tsa);
	gdk_window_add_filter(nullptr, wm_gdk_filter, nullptr);
	unsigned int msks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
	KeySym ksyms[6] = {XK_Tab, XK_F4, XK_Left, XK_Right, XK_Up, XK_Down};
	for (int ki = 0; ki < 6; ++ki) {
		KeyCode kc = XKeysymToKeycode(g_wm.dpy, ksyms[ki]);
		unsigned int mod = (ki <= 1) ? Mod1Mask : Mod4Mask;
		for (unsigned int m : msks) if (kc) XGrabKey(g_wm.dpy, kc, m | mod, g_wm.root, True, GrabModeAsync, GrabModeAsync);
	}
	Window r_ret = None, p_ret = None, *kids = nullptr; unsigned int nk = 0;
	if (XQueryTree(g_wm.dpy, g_wm.root, &r_ret, &p_ret, &kids, &nk) && kids) {
		for (unsigned int i = 0; i < nk; ++i) {
			XWindowAttributes wa{};
			if (XGetWindowAttributes(g_wm.dpy, kids[i], &wa) && wa.map_state == IsViewable) wm_manage_window(kids[i]);
		}
		XFree(kids);
	}
	int wx, wy, ww, wh; wm_get_workarea(wx, wy, ww, wh);
	return true;
}

void destroy_desktop_wm() {
	if (!g_wm.running) return;
	gdk_window_remove_filter(nullptr, wm_gdk_filter, nullptr);
	XSetErrorHandler(nullptr);
	if (g_wm.anim_tid) { g_source_remove(g_wm.anim_tid); g_wm.anim_tid = 0; }
	std::vector<Window> all;
	for (auto& kv : g_wm.by_client) all.push_back(kv.first);
	for (Window c : all) wm_unmanage_window(c, true);
	if (g_wm.snap_win != None) { XDestroyWindow(g_wm.dpy, g_wm.snap_win); g_wm.snap_win = None; }
	if (g_wm.tab_win != None) { XDestroyWindow(g_wm.dpy,g_wm.tab_win); g_wm.tab_win=None; }
	if (g_wm.check_win != None) { XDestroyWindow(g_wm.dpy, g_wm.check_win); g_wm.check_win = None; }
	g_wm.running = false;
}

bool is_desktop_wm_active() { return g_wm.running; }

void set_desktop_wm_dark(bool d) { g_wm.dark_theme = d; if (!g_wm.running) return; for (auto& kv : g_wm.by_client) wm_draw_frame(kv.second); XFlush(g_wm.dpy); }

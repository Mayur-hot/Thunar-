#pragma once
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cstring>

namespace wm_service {

struct ClientFrame {
	Window client = None;
	Window frame = None;
	int x = 60, y = 60, w = 800, h = 540;
	int saved_x = 60, saved_y = 60, saved_w = 800, saved_h = 540;
	bool decorated = true;
	bool maximized = false;
	bool minimized = false;
};

struct Runtime {
	Display* dpy = nullptr;
	Window root = None;
	Window wm_check = None;
	bool active = false;
	bool dark_theme = false;
	int panel_h = 36;
	bool panel_top = false;
	Atom a_wm_s0 = None, a_wm_protocols = None, a_wm_delete = None, a_wm_take_focus = None;
	Atom a_motif_hints = None, a_net_supported = None, a_net_client_list = None;
	Atom a_net_active = None, a_net_workarea = None, a_net_wm_state = None;
	Atom a_net_wm_state_max_h = None, a_net_wm_state_max_v = None, a_net_wm_state_hidden = None;
	Atom a_net_wm_wintype = None, a_net_wm_wintype_dock = None, a_net_wm_wintype_desktop = None;
	Atom a_net_supporting_wm = None, a_net_wm_name = None, a_utf8 = None;
	std::unordered_map<Window, ClientFrame> by_client;
	std::unordered_map<Window, Window> frame_to_client;
	std::vector<Window> order;
	Window drag_frame = None;
	int drag_mode = 0; // 1=move, 2=resize-br
	int drag_sx = 0, drag_sy = 0, drag_fx = 0, drag_fy = 0, drag_fw = 0, drag_fh = 0;
};

inline Runtime& rt() { static Runtime r; return r; }
inline bool is_running() { return rt().active; }

inline bool has_external_wm() {
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return false;
	Display* dpy = GDK_DISPLAY_XDISPLAY(gd);
	Atom sel = XInternAtom(dpy, "WM_S0", False);
	Window owner = XGetSelectionOwner(dpy, sel);
	return owner != None && owner != rt().wm_check;
}

inline void update_ewmh_lists() {
	auto& r = rt();
	if (!r.active || !r.dpy) return;
	XChangeProperty(r.dpy, r.root, r.a_net_client_list, XA_WINDOW, 32, PropModeReplace,
		reinterpret_cast<const unsigned char*>(r.order.data()), static_cast<int>(r.order.size()));
	int sw = DisplayWidth(r.dpy, DefaultScreen(r.dpy));
	int sh = DisplayHeight(r.dpy, DefaultScreen(r.dpy));
	long wa[4] = {0, r.panel_top ? r.panel_h : 0, sw, std::max(100, sh - r.panel_h)};
	XChangeProperty(r.dpy, r.root, r.a_net_workarea, XA_CARDINAL, 32, PropModeReplace,
		reinterpret_cast<const unsigned char*>(wa), 4);
}

constexpr int kTitleH = 26;
constexpr int kBorderW = 3;

inline bool client_wants_decorations(Display* dpy, Window w, Atom a_motif) {
	Atom actual = None; int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
	if (XGetWindowProperty(dpy, w, a_motif, 0, 5, False, AnyPropertyType, &actual, &fmt, &n, &rem, &prop) == Success && prop) {
		bool dec = true;
		if (n >= 3) {
			unsigned long* hints = reinterpret_cast<unsigned long*>(prop);
			if ((hints[0] & 2) && hints[2] == 0) dec = false;
		}
		XFree(prop);
		return dec;
	}
	return true;
}

inline void send_wm_delete(Display* dpy, Window w, Atom a_proto, Atom a_del) {
	XEvent ev{};
	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = a_proto;
	ev.xclient.format = 32;
	ev.xclient.data.l[0] = static_cast<long>(a_del);
	ev.xclient.data.l[1] = CurrentTime;
	if (!XSendEvent(dpy, w, False, NoEventMask, &ev)) XKillClient(dpy, w);
}

inline void paint_frame(const ClientFrame& cf) {
	auto& r = rt();
	if (!r.active || !cf.decorated || cf.frame == None) return;
	GC gc = XCreateGC(r.dpy, cf.frame, 0, nullptr);
	int fw = cf.w + kBorderW * 2;
	int fh = cf.h + kTitleH + kBorderW;
	unsigned long bg = r.dark_theme ? 0x202630 : 0xDCE6F2;
	unsigned long bd = r.dark_theme ? 0x4A607A : 0x7BA3CE;
	unsigned long fg = r.dark_theme ? 0xEEF4FC : 0x102030;
	XSetForeground(r.dpy, gc, bd);
	XFillRectangle(r.dpy, cf.frame, gc, 0, 0, fw, fh);
	XSetForeground(r.dpy, gc, bg);
	XFillRectangle(r.dpy, cf.frame, gc, kBorderW, 1, cf.w, kTitleH - 1);

	XTextProperty tp{};
	std::string title = "Application";
	if (XGetWMName(r.dpy, cf.client, &tp) && tp.value) {
		title.assign(reinterpret_cast<char*>(tp.value), tp.nitems);
		XFree(tp.value);
	}
	XSetForeground(r.dpy, gc, fg);
	XDrawString(r.dpy, cf.frame, gc, kBorderW + 8, 17, title.c_str(), static_cast<int>(std::min<size_t>(title.size(), 90)));

	int bx_close = fw - 26, bx_max = fw - 50, bx_min = fw - 74;
	XSetForeground(r.dpy, gc, 0xC42B1C);
	XFillRectangle(r.dpy, cf.frame, gc, bx_close, 4, 20, 18);
	XSetForeground(r.dpy, gc, 0xFFFFFF);
	XDrawLine(r.dpy, cf.frame, gc, bx_close + 6, 9, bx_close + 14, 17);
	XDrawLine(r.dpy, cf.frame, gc, bx_close + 14, 9, bx_close + 6, 17);

	XSetForeground(r.dpy, gc, fg);
	XDrawRectangle(r.dpy, cf.frame, gc, bx_max + 6, 9, 8, 8);
	XDrawLine(r.dpy, cf.frame, gc, bx_min + 6, 16, bx_min + 14, 16);
	XFreeGC(r.dpy, gc);
}

inline void focus_client(Window c) {
	auto& r = rt();
	auto it = r.by_client.find(c);
	if (it == r.by_client.end()) return;
	if (it->second.minimized) {
		it->second.minimized = false;
		XMapWindow(r.dpy, it->second.frame);
		XMapWindow(r.dpy, c);
	}
	XRaiseWindow(r.dpy, it->second.frame);
	XSetInputFocus(r.dpy, c, RevertToPointerRoot, CurrentTime);
	XChangeProperty(r.dpy, r.root, r.a_net_active, XA_WINDOW, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&c), 1);
}

inline void toggle_maximize_client(ClientFrame& cf) {
	auto& r = rt();
	int sw = DisplayWidth(r.dpy, DefaultScreen(r.dpy));
	int sh = DisplayHeight(r.dpy, DefaultScreen(r.dpy));
	int top_y = r.panel_top ? r.panel_h : 0;
	int avail_h = std::max(120, sh - r.panel_h);
	if (!cf.maximized) {
		cf.saved_x = cf.x; cf.saved_y = cf.y; cf.saved_w = cf.w; cf.saved_h = cf.h;
		cf.maximized = true;
		cf.x = 0; cf.y = top_y;
		cf.w = cf.decorated ? (sw - kBorderW * 2) : sw;
		cf.h = cf.decorated ? (avail_h - kTitleH - kBorderW) : avail_h;
	} else {
		cf.maximized = false;
		cf.x = cf.saved_x; cf.y = cf.saved_y; cf.w = cf.saved_w; cf.h = cf.saved_h;
	}
	int fw = cf.decorated ? (cf.w + kBorderW * 2) : cf.w;
	int fh = cf.decorated ? (cf.h + kTitleH + kBorderW) : cf.h;
	XMoveResizeWindow(r.dpy, cf.frame, cf.x, cf.y, fw, fh);
	XMoveResizeWindow(r.dpy, cf.client, cf.decorated ? kBorderW : 0, cf.decorated ? kTitleH : 0, cf.w, cf.h);
	paint_frame(cf);
}
inline bool is_dock_or_desktop(Display* dpy, Window w, Atom a_type, Atom a_dock, Atom a_desk) {
	Atom actual = None; int fmt = 0; unsigned long n = 0, rem = 0; unsigned char* prop = nullptr;
	if (XGetWindowProperty(dpy, w, a_type, 0, 8, False, XA_ATOM, &actual, &fmt, &n, &rem, &prop) == Success && prop) {
		Atom* atoms = reinterpret_cast<Atom*>(prop);
		bool skip = false;
		for (unsigned long i = 0; i < n; ++i) if (atoms[i] == a_dock || atoms[i] == a_desk) skip = true;
		XFree(prop);
		return skip;
	}
	return false;
}

inline void frame_client(Window c) {
	auto& r = rt();
	if (!r.active || c == None || c == r.wm_check || r.by_client.count(c)) return;
	XWindowAttributes wa{};
	if (!XGetWindowAttributes(r.dpy, c, &wa) || wa.override_redirect) return;
	if (is_dock_or_desktop(r.dpy, c, r.a_net_wm_wintype, r.a_net_wm_wintype_dock, r.a_net_wm_wintype_desktop)) {
		XMapWindow(r.dpy, c);
		return;
	}
	ClientFrame cf{};
	cf.client = c;
	cf.decorated = client_wants_decorations(r.dpy, c, r.a_motif_hints);
	cf.w = std::max(120, wa.width);
	cf.h = std::max(80, wa.height);
	int top_y = r.panel_top ? r.panel_h : 0;
	cf.x = (wa.x <= 0 && wa.y <= 0) ? (40 + static_cast<int>(r.order.size() % 8) * 26) : wa.x;
	cf.y = std::max(top_y, (wa.x <= 0 && wa.y <= 0) ? (top_y + 28 + static_cast<int>(r.order.size() % 8) * 26) : wa.y);
	int fw = cf.decorated ? (cf.w + kBorderW * 2) : cf.w;
	int fh = cf.decorated ? (cf.h + kTitleH + kBorderW) : cf.h;

	cf.frame = XCreateSimpleWindow(r.dpy, r.root, cf.x, cf.y, fw, fh, 0, 0x334455, r.dark_theme ? 0x202630 : 0xDCE6F2);
	XSelectInput(r.dpy, cf.frame, SubstructureRedirectMask | SubstructureNotifyMask | ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask);
	XAddToSaveSet(r.dpy, c);
	XReparentWindow(r.dpy, c, cf.frame, cf.decorated ? kBorderW : 0, cf.decorated ? kTitleH : 0);
	XSelectInput(r.dpy, c, PropertyChangeMask | StructureNotifyMask | FocusChangeMask);
	XMapWindow(r.dpy, cf.frame);
	XMapWindow(r.dpy, c);

	r.by_client[c] = cf;
	r.frame_to_client[cf.frame] = c;
	r.order.push_back(c);
	paint_frame(cf);
	focus_client(c);
	update_ewmh_lists();
}

inline void unframe_client(Window c, bool reparent_back) {
	auto& r = rt();
	auto it = r.by_client.find(c);
	if (it == r.by_client.end()) return;
	ClientFrame cf = it->second;
	r.by_client.erase(it);
	r.frame_to_client.erase(cf.frame);
	r.order.erase(std::remove(r.order.begin(), r.order.end(), c), r.order.end());
	if (cf.frame != None) {
		if (reparent_back) {
			XReparentWindow(r.dpy, c, r.root, cf.x, cf.y);
			XRemoveFromSaveSet(r.dpy, c);
		}
		XDestroyWindow(r.dpy, cf.frame);
	}
	update_ewmh_lists();
}

inline GdkFilterReturn on_x11_event(GdkXEvent* gx, GdkEvent*, gpointer) {
	auto& r = rt();
	if (!r.active) return GDK_FILTER_CONTINUE;
	XEvent* ev = static_cast<XEvent*>(gx);
	if (ev->type == MapRequest) { frame_client(ev->xmaprequest.window); return GDK_FILTER_REMOVE; }
	if (ev->type == ConfigureRequest) {
		XConfigureRequestEvent& cr = ev->xconfigurerequest;
		if (auto it = r.by_client.find(cr.window); it != r.by_client.end()) {
			ClientFrame& cf = it->second;
			if (!cf.maximized) {
				if (cr.value_mask & CWX) cf.x = cr.x;
				if (cr.value_mask & CWY) cf.y = cr.y;
				if (cr.value_mask & CWWidth) cf.w = std::max(120, cr.width);
				if (cr.value_mask & CWHeight) cf.h = std::max(80, cr.height);
				int fw = cf.decorated ? (cf.w + kBorderW * 2) : cf.w, fh = cf.decorated ? (cf.h + kTitleH + kBorderW) : cf.h;
				XMoveResizeWindow(r.dpy, cf.frame, cf.x, cf.y, fw, fh);
				XMoveResizeWindow(r.dpy, cf.client, cf.decorated ? kBorderW : 0, cf.decorated ? kTitleH : 0, cf.w, cf.h);
				paint_frame(cf);
			}
		} else {
			XWindowChanges wc{cr.x, cr.y, cr.width, cr.height, cr.border_width, cr.above, cr.detail};
			XConfigureWindow(r.dpy, cr.window, cr.value_mask, &wc);
		}
		return GDK_FILTER_REMOVE;
	}
	if (ev->type == Expose && r.frame_to_client.count(ev->xexpose.window)) {
		paint_frame(r.by_client[r.frame_to_client[ev->xexpose.window]]);
		return GDK_FILTER_REMOVE;
	}
	if (ev->type == PropertyNotify && r.by_client.count(ev->xproperty.window)) paint_frame(r.by_client[ev->xproperty.window]);
	if (ev->type == DestroyNotify && r.by_client.count(ev->xdestroywindow.window)) { unframe_client(ev->xdestroywindow.window, false); return GDK_FILTER_REMOVE; }
	if (ev->type == UnmapNotify && r.by_client.count(ev->xunmap.window) && !r.by_client[ev->xunmap.window].minimized) { unframe_client(ev->xunmap.window, true); return GDK_FILTER_REMOVE; }
	if (ev->type == ButtonPress && r.frame_to_client.count(ev->xbutton.window)) {
		Window c = r.frame_to_client[ev->xbutton.window];
		ClientFrame& cf = r.by_client[c];
		focus_client(c);
		int fw = cf.w + kBorderW * 2, fh = cf.h + kTitleH + kBorderW, lx = ev->xbutton.x, ly = ev->xbutton.y;
		if (cf.decorated && ly < kTitleH) {
			if (lx >= fw - 26) { send_wm_delete(r.dpy, c, r.a_wm_protocols, r.a_wm_delete); return GDK_FILTER_REMOVE; }
			if (lx >= fw - 50) { toggle_maximize_client(cf); return GDK_FILTER_REMOVE; }
			if (lx >= fw - 74) { cf.minimized = true; XUnmapWindow(r.dpy, cf.frame); return GDK_FILTER_REMOVE; }
			r.drag_frame = cf.frame; r.drag_mode = 1;
		} else if (lx >= fw - 12 && ly >= fh - 12) { r.drag_frame = cf.frame; r.drag_mode = 2; }
		if (r.drag_mode) { r.drag_sx = ev->xbutton.x_root; r.drag_sy = ev->xbutton.y_root; r.drag_fx = cf.x; r.drag_fy = cf.y; r.drag_fw = cf.w; r.drag_fh = cf.h; }
		return GDK_FILTER_REMOVE;
	}
	if (ev->type == MotionNotify && r.drag_frame != None && r.frame_to_client.count(r.drag_frame)) {
		ClientFrame& cf = r.by_client[r.frame_to_client[r.drag_frame]];
		int dx = ev->xmotion.x_root - r.drag_sx, dy = ev->xmotion.y_root - r.drag_sy;
		if (r.drag_mode == 1 && !cf.maximized) {
			cf.x = r.drag_fx + dx; cf.y = std::max(r.panel_top ? r.panel_h : 0, r.drag_fy + dy);
			XMoveWindow(r.dpy, cf.frame, cf.x, cf.y);
		} else if (r.drag_mode == 2 && !cf.maximized) {
			cf.w = std::max(160, r.drag_fw + dx); cf.h = std::max(100, r.drag_fh + dy);
			int fw = cf.decorated ? (cf.w + kBorderW * 2) : cf.w, fh = cf.decorated ? (cf.h + kTitleH + kBorderW) : cf.h;
			XMoveResizeWindow(r.dpy, cf.frame, cf.x, cf.y, fw, fh);
			XMoveResizeWindow(r.dpy, cf.client, cf.decorated ? kBorderW : 0, cf.decorated ? kTitleH : 0, cf.w, cf.h);
			paint_frame(cf);
		}
		return GDK_FILTER_REMOVE;
	}
	if (ev->type == ButtonRelease && r.drag_frame != None) { r.drag_frame = None; r.drag_mode = 0; return GDK_FILTER_REMOVE; }
	if (ev->type == KeyPress) {
		KeySym ks = XLookupKeysym(&ev->xkey, 0);
		if (ks == XK_Tab && (ev->xkey.state & Mod1Mask) && r.order.size() > 1) { std::rotate(r.order.begin(), r.order.begin() + 1, r.order.end()); focus_client(r.order.front()); return GDK_FILTER_REMOVE; }
		if (ks == XK_F4 && (ev->xkey.state & Mod1Mask) && !r.order.empty()) { send_wm_delete(r.dpy, r.order.front(), r.a_wm_protocols, r.a_wm_delete); return GDK_FILTER_REMOVE; }
	}
	return GDK_FILTER_CONTINUE;
}

inline void stop() {
	auto& r = rt();
	if (!r.active) return;
	gdk_window_remove_filter(nullptr, on_x11_event, nullptr);
	std::vector<Window> clients = r.order;
	for (Window c : clients) unframe_client(c, true);
	if (r.dpy && r.root != None) {
		XSelectInput(r.dpy, r.root, PropertyChangeMask | StructureNotifyMask);
		XUngrabKey(r.dpy, AnyKey, AnyModifier, r.root);
		XSetSelectionOwner(r.dpy, r.a_wm_s0, None, CurrentTime);
	}
	if (r.wm_check != None && r.dpy) { XDestroyWindow(r.dpy, r.wm_check); r.wm_check = None; }
	r.active = false;
}

inline bool start(bool dark = false, int panel_h = 36, bool panel_top = false) {
	auto& r = rt();
	r.dark_theme = dark; r.panel_h = panel_h; r.panel_top = panel_top;
	if (r.active) { update_ewmh_lists(); return true; }
	if (has_external_wm()) return false;
	GdkDisplay* gd = gdk_display_get_default();
	if (!gd || !GDK_IS_X11_DISPLAY(gd)) return false;
	r.dpy = GDK_DISPLAY_XDISPLAY(gd);
	r.root = DefaultRootWindow(r.dpy);
	r.a_wm_s0 = XInternAtom(r.dpy, "WM_S0", False);
	r.a_wm_protocols = XInternAtom(r.dpy, "WM_PROTOCOLS", False);
	r.a_wm_delete = XInternAtom(r.dpy, "WM_DELETE_WINDOW", False);
	r.a_wm_take_focus = XInternAtom(r.dpy, "WM_TAKE_FOCUS", False);
	r.a_motif_hints = XInternAtom(r.dpy, "_MOTIF_WM_HINTS", False);
	r.a_net_supported = XInternAtom(r.dpy, "_NET_SUPPORTED", False);
	r.a_net_client_list = XInternAtom(r.dpy, "_NET_CLIENT_LIST", False);
	r.a_net_active = XInternAtom(r.dpy, "_NET_ACTIVE_WINDOW", False);
	r.a_net_workarea = XInternAtom(r.dpy, "_NET_WORKAREA", False);
	r.a_net_wm_state = XInternAtom(r.dpy, "_NET_WM_STATE", False);
	r.a_net_wm_state_max_h = XInternAtom(r.dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
	r.a_net_wm_state_max_v = XInternAtom(r.dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	r.a_net_wm_state_hidden = XInternAtom(r.dpy, "_NET_WM_STATE_HIDDEN", False);
	r.a_net_wm_wintype = XInternAtom(r.dpy, "_NET_WM_WINDOW_TYPE", False);
	r.a_net_wm_wintype_dock = XInternAtom(r.dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
	r.a_net_wm_wintype_desktop = XInternAtom(r.dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	r.a_net_supporting_wm = XInternAtom(r.dpy, "_NET_SUPPORTING_WM_CHECK", False);
	r.a_net_wm_name = XInternAtom(r.dpy, "_NET_WM_NAME", False);
	r.a_utf8 = XInternAtom(r.dpy, "UTF8_STRING", False);

	gdk_x11_display_error_trap_push(gd);
	XSelectInput(r.dpy, r.root, SubstructureRedirectMask | SubstructureNotifyMask | PropertyChangeMask | StructureNotifyMask);
	XSync(r.dpy, False);
	if (gdk_x11_display_error_trap_pop(gd) != 0) return false;

	r.wm_check = XCreateSimpleWindow(r.dpy, r.root, -10, -10, 1, 1, 0, 0, 0);
	XSetSelectionOwner(r.dpy, r.a_wm_s0, r.wm_check, CurrentTime);
	XChangeProperty(r.dpy, r.root, r.a_net_supporting_wm, XA_WINDOW, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&r.wm_check), 1);
	XChangeProperty(r.dpy, r.wm_check, r.a_net_supporting_wm, XA_WINDOW, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&r.wm_check), 1);
	XChangeProperty(r.dpy, r.wm_check, r.a_net_wm_name, r.a_utf8, 8, PropModeReplace, reinterpret_cast<const unsigned char*>("Thunar++ WM"), 11);

	Atom sup[] = {r.a_net_supported, r.a_net_client_list, r.a_net_active, r.a_net_workarea, r.a_net_wm_state, r.a_net_supporting_wm, r.a_net_wm_name};
	XChangeProperty(r.dpy, r.root, r.a_net_supported, XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(sup), 7);

	KeyCode kc_tab = XKeysymToKeycode(r.dpy, XK_Tab), kc_f4 = XKeysymToKeycode(r.dpy, XK_F4);
	for (unsigned int m : {0u, static_cast<unsigned int>(LockMask), static_cast<unsigned int>(Mod2Mask), static_cast<unsigned int>(LockMask | Mod2Mask)}) {
		if (kc_tab) XGrabKey(r.dpy, kc_tab, Mod1Mask | m, r.root, False, GrabModeAsync, GrabModeAsync);
		if (kc_f4) XGrabKey(r.dpy, kc_f4, Mod1Mask | m, r.root, False, GrabModeAsync, GrabModeAsync);
	}

	r.active = true;
	gdk_window_add_filter(nullptr, on_x11_event, nullptr);
	Window q_root = None, q_par = None, *kids = nullptr; unsigned int nkids = 0;
	if (XQueryTree(r.dpy, r.root, &q_root, &q_par, &kids, &nkids) && kids) {
		for (unsigned int i = 0; i < nkids; ++i) {
			XWindowAttributes wa{};
			if (XGetWindowAttributes(r.dpy, kids[i], &wa) && wa.map_state == IsViewable) frame_client(kids[i]);
		}
		XFree(kids);
	}
	update_ewmh_lists();
	return true;
}

} // namespace wm_service

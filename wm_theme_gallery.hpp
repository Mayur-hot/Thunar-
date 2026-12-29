#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <malloc.h>
#include "xfce_integration.hpp"


struct WmThemeEntry {
	std::string label;
	std::string value;
	fs::path theme_file;
};

struct WmDecorColors {
	GdkRGBA title_bg1{0.22, 0.48, 0.82, 1.0};
	GdkRGBA title_bg2{0.15, 0.36, 0.68, 1.0};
	GdkRGBA title_fg{1.0, 1.0, 1.0, 1.0};
	GdkRGBA title_shadow{0.0, 0.0, 0.0, 0.0};
	GdkRGBA unfocus_bg{0.58, 0.62, 0.68, 1.0};
	GdkRGBA unfocus_fg{0.92, 0.94, 0.96, 1.0};
	GdkRGBA border{0.18, 0.32, 0.52, 1.0};
	GdkRGBA unfocus_border{0.45, 0.48, 0.54, 1.0};
	GdkRGBA client_bg{0.94, 0.96, 0.98, 1.0};
	GdkRGBA btn_fg{1.0, 1.0, 1.0, 1.0};
	GdkRGBA btn_bg{1.0, 1.0, 1.0, 0.16};
	GdkRGBA handle_bg{0.22, 0.48, 0.82, 1.0};
	GdkRGBA interlace_col{0.0, 0.0, 0.0, 0.12};
	bool has_title_bg = false, has_bg2 = false, has_unfocus = false, has_unfocus_border = false;
	bool has_handle = false, has_btn_bg = false, has_shadow = false, interlaced = false;
	bool center_title = false, raised = true, sunken = false, split_vert = false, horiz_grad = false, is_dark = false;
	int border_w = 2, handle_h = 3, pad_h = 3;
	fs::path theme_dir, title_pix, title_l_pix, title_r_pix, unfocus_pix;
};

inline bool parse_wm_color_str(std::string raw, GdkRGBA& out) {
	if (size_t bang = raw.find('!'); bang != std::string::npos) raw.resize(bang);
	while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t' || raw.front() == '"' || raw.front() == '\'')) raw.erase(0, 1);
	while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '"' || raw.back() == '\'' || raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
	if (raw.rfind("rgb:", 0) == 0) {
		std::string body = raw.substr(4), hex = "#";
		size_t s1 = body.find('/'), s2 = (s1 == std::string::npos) ? std::string::npos : body.find('/', s1 + 1);
		if (s2 != std::string::npos) {
			std::string ch[3] = {body.substr(0, s1), body.substr(s1 + 1, s2 - s1 - 1), body.substr(s2 + 1)};
			for (auto& c : ch) {
				if (c.size() == 1) hex += c + c;
				else if (c.size() >= 2) hex += c.substr(0, 2);
			}
			return gdk_rgba_parse(&out, hex.c_str()) != FALSE;
		}
	}
	return !raw.empty() && gdk_rgba_parse(&out, raw.c_str()) != FALSE;
}

inline std::string rgba_to_hex(const GdkRGBA& c) {
	char b[16];
	std::snprintf(b, sizeof(b), "#%02X%02X%02X",
		static_cast<int>(c.red * 255.0 + 0.5), static_cast<int>(c.green * 255.0 + 0.5), static_cast<int>(c.blue * 255.0 + 0.5));
	return b;
}

inline std::string get_openbox_title_layout() {
	std::string xml = read_openbox_rc();
	size_t p1 = xml.find("<titleLayout>");
	size_t p2 = (p1 != std::string::npos) ? xml.find("</titleLayout>", p1) : std::string::npos;
	if (p2 != std::string::npos) return xml.substr(p1 + 13, p2 - (p1 + 13));
	return "NLIMC";
}

inline WmDecorColors parse_wm_theme_colors(const fs::path& file) {
	WmDecorColors c;
	c.theme_dir = file.parent_path();
	bool lbl_pr = false, btn_pr = false;
	std::ifstream in(file);
	std::string ln;
	while (std::getline(in, ln)) {
		size_t sep = ln.find_first_of(":=");
		if (sep == std::string::npos) continue;
		std::string raw_k = ln.substr(0, sep);
		while (!raw_k.empty() && (raw_k.front() == ' ' || raw_k.front() == '\t')) raw_k.erase(0, 1);
		if (raw_k.empty() || raw_k[0] == '!' || raw_k[0] == '#') continue;
		std::string k = to_lower(raw_k);
		while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
		std::string v = ln.substr(sep + 1), vlow = to_lower(v);
		if (k == "window.active.label.bg" || k == "window.label.focus") { lbl_pr = (vlow.find("parentrelative") != std::string::npos); continue; }
		if (k == "window.active.button.unpressed.bg" || k == "window.button.focus") {
			btn_pr = (vlow.find("parentrelative") != std::string::npos);
			if (btn_pr) c.has_btn_bg = false;
			continue;
		}
		if (vlow.find("parentrelative") != std::string::npos) continue;
		if (lbl_pr && k.find("label") != std::string::npos && k.find("text") == std::string::npos) continue;
		if (btn_pr && k.find("button") != std::string::npos && k.find("image") == std::string::npos && k.find("pic") == std::string::npos) continue;
		if (k.find("justify") != std::string::npos) { c.center_title = (vlow.find("center") != std::string::npos || vlow.find("50") != std::string::npos); continue; }
		if (k == "border.width" || k == "bordersizex") { c.border_w = std::clamp(std::atoi(v.c_str()), 1, 6); continue; }
		if (k == "padding.height") { c.pad_h = std::clamp(std::atoi(v.c_str()), 1, 10); continue; }
		if (k == "window.handle.width") { c.handle_h = std::clamp(std::atoi(v.c_str()), 0, 8); continue; }
		if (k == "window.active.title.bg" || k == "window.title.focus") {
			c.raised = (vlow.find("raised") != std::string::npos || vlow.find("bevel") != std::string::npos);
			c.sunken = (vlow.find("sunken") != std::string::npos);
			c.split_vert = (vlow.find("splitvertical") != std::string::npos);
			c.horiz_grad = (vlow.find("horizontal") != std::string::npos && !c.split_vert);
			c.interlaced = (vlow.find("interlaced") != std::string::npos);
			continue;
		}
		GdkRGBA col{};
		if (!parse_wm_color_str(v, col)) continue;
		bool is_focus = (k.find("focus") != std::string::npos && k.find("unfocus") == std::string::npos) || k.find("active") != std::string::npos;
		bool is_unfocus = (k.find("unfocus") != std::string::npos || k.find("inactive") != std::string::npos);
		if (k == "window.active.title.bg.color" || k == "window.active.label.bg.color" || k == "coloractivetitlebar" ||
		    (is_focus && k.find("button") == std::string::npos && (k.find("title") != std::string::npos || k.find("label") != std::string::npos) && k.find(".color") != std::string::npos && k.find("colorto") == std::string::npos && k.find("text") == std::string::npos)) {
			c.title_bg1 = col; c.has_title_bg = true; if (!c.has_bg2) c.title_bg2 = col; if (!c.has_handle) c.handle_bg = col;
		} else if (k == "window.active.title.bg.colorto" || (is_focus && (k.find("title") != std::string::npos || k.find("label") != std::string::npos) && k.find("colorto") != std::string::npos)) {
			c.title_bg2 = col; c.has_bg2 = true;
		} else if (k.find("interlacecolor") != std::string::npos) { c.interlace_col = col; }
		else if (k == "window.active.label.text.color" || k == "coloractivetitlebartext" || (is_focus && k.find("textcolor") != std::string::npos)) { c.title_fg = col; }
		else if (k == "coloractivetitlebarshadow") { c.title_shadow = col; c.has_shadow = true; }
		else if (k == "window.inactive.title.bg.color" || k == "colornormaltitlebar" || (is_unfocus && (k.find("title") != std::string::npos || k.find("label") != std::string::npos) && k.find(".color") != std::string::npos && k.find("colorto") == std::string::npos && k.find("text") == std::string::npos)) {
			c.unfocus_bg = col; c.has_unfocus = true;
		} else if (k == "window.inactive.label.text.color" || k == "colornormaltitlebartext" || (is_unfocus && k.find("textcolor") != std::string::npos)) { c.unfocus_fg = col; }
		else if (k == "window.active.border.color" || k == "window.bordercolor" || k == "window.frame.focuscolor" || k == "colornormalborder") { c.border = col; }
		else if (k == "window.inactive.border.color" || k == "window.frame.unfocuscolor") { c.unfocus_border = col; c.has_unfocus_border = true; }
		else if (k == "window.active.handle.bg.color" || k == "window.handle.focus.color") { c.handle_bg = col; c.has_handle = true; }
		else if (k == "window.active.client.color" || k == "colordialog" || k == "menu.frame.color" || k == "toolbar.color") { c.client_bg = col; }
		else if (k == "window.active.button.unpressed.image.color" || (is_focus && k.find("button") != std::string::npos && k.find("piccolor") != std::string::npos)) { c.btn_fg = col; }
		else if (k == "window.active.button.unpressed.bg.color" || (is_focus && k.find("button") != std::string::npos && k.find(".color") != std::string::npos && k.find("piccolor") == std::string::npos && k.find("colorto") == std::string::npos)) {
			c.btn_bg = col; c.has_btn_bg = true;
		}
	}
	auto find_pix = [&](const std::vector<const char*>& names) -> fs::path {
		std::error_code ec;
		for (const fs::path& base : {c.theme_dir, c.theme_dir / "pixmaps"}) {
			if (!fs::is_directory(base, ec)) continue;
			for (const char* nm : names) if (fs::is_regular_file(base / nm, ec)) return base / nm;
		}
		return {};
	};
	c.title_pix = find_pix({"titleAB.xpm", "titleAT.xpm", "titleAM.xpm", "titleAS.xpm", "titleAP.xpm", "tbarf.xpm", "title_focus.xpm"});
	c.title_l_pix = find_pix({"titleAL.xpm"});
	c.title_r_pix = find_pix({"titleAR.xpm"});
	c.unfocus_pix = find_pix({"titleIB.xpm", "titleIT.xpm", "titleIM.xpm", "titleIS.xpm", "tbaru.xpm", "title_unfocus.xpm"});
	if (!c.title_pix.empty() && !c.has_title_bg) {
		if (GdkPixbuf* pb = gdk_pixbuf_new_from_file(c.title_pix.c_str(), nullptr)) {
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), rs = gdk_pixbuf_get_rowstride(pb), nc = gdk_pixbuf_get_n_channels(pb);
			guchar* px = gdk_pixbuf_get_pixels(pb); double sr = 0, sg = 0, sb = 0; int cnt = 0;
			for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
				guchar* p = px + y * rs + x * nc; if (nc == 4 && p[3] < 128) continue;
				sr += p[0]; sg += p[1]; sb += p[2]; ++cnt;
			}
			if (cnt > 0) { c.title_bg1 = c.title_bg2 = {sr / (255.0 * cnt), sg / (255.0 * cnt), sb / (255.0 * cnt), 1.0}; if (!c.has_handle) c.handle_bg = c.title_bg1; }
			g_object_unref(pb);
		}
	}
	if (!c.has_unfocus) c.unfocus_bg = {c.title_bg1.red * 0.65 + 0.25, c.title_bg1.green * 0.65 + 0.25, c.title_bg1.blue * 0.65 + 0.25, 1.0};
	if (!c.has_unfocus_border) c.unfocus_border = c.border;
	c.is_dark = ((0.299 * c.title_bg1.red + 0.587 * c.title_bg1.green + 0.114 * c.title_bg1.blue) < 0.46);
	return c;
}

inline GdkPixbuf* find_wm_asset_pixbuf(const fs::path& dir, const std::vector<const char*>& names, int sz, const GdkRGBA& tint) {
	std::error_code ec;
	for (const fs::path& base : {dir, dir / "pixmaps"}) {
		if (!fs::is_directory(base, ec)) continue;
		for (const char* nm : names) {
			fs::path cand = base / nm;
			if (!fs::is_regular_file(cand, ec)) continue;
			GdkPixbuf* raw = gdk_pixbuf_new_from_file(cand.c_str(), nullptr);
			if (!raw) continue;
			int rw = gdk_pixbuf_get_width(raw), rh = gdk_pixbuf_get_height(raw);
			if (cand.extension() == ".xpm" && rh >= rw * 2 && rw > 0) {
				GdkPixbuf* top = gdk_pixbuf_new_subpixbuf(raw, 0, 0, rw, rh / 2);
				g_object_unref(raw);
				raw = top;
			}
			GdkPixbuf* pb = gdk_pixbuf_scale_simple(raw, sz, sz, GDK_INTERP_BILINEAR);
			g_object_unref(raw);
			if (!pb) continue;
			if (cand.extension() == ".xbm") {
				GdkPixbuf* alpha = gdk_pixbuf_add_alpha(pb, TRUE, 255, 255, 255);
				g_object_unref(pb);
				pb = alpha;
				int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), rs = gdk_pixbuf_get_rowstride(pb);
				guchar* px = gdk_pixbuf_get_pixels(pb);
				for (int y = 0; y < h; ++y) {
					guchar* row = px + y * rs;
					for (int x = 0; x < w; ++x) if (row[x * 4 + 3] > 0) {
						row[x * 4 + 0] = static_cast<guchar>(tint.red * 255.0 + 0.5);
						row[x * 4 + 1] = static_cast<guchar>(tint.green * 255.0 + 0.5);
						row[x * 4 + 2] = static_cast<guchar>(tint.blue * 255.0 + 0.5);
					}
				}
			}
			return pb;
		}
	}
	return nullptr;
}

inline GdkPixbuf* render_wm_decor_preview(const WmDecorColors& c, double sc = 1.0) {
	const int W = static_cast<int>(184 * sc), H = static_cast<int>(116 * sc);
	const double TB = std::clamp(18.0 + c.pad_h * 2.0, 21.0, 30.0) * sc;
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
	cairo_t* cr = cairo_create(surf);

	double ix = 22.0 * sc, iy = 5.0 * sc, iw = W - 27.0 * sc, ih = 72.0 * sc, itb = 19.0 * sc;
	GdkPixbuf* upb = !c.unfocus_pix.empty() ? gdk_pixbuf_new_from_file_at_scale(c.unfocus_pix.c_str(), static_cast<int>(iw), static_cast<int>(itb), FALSE, nullptr) : nullptr;
	if (upb) { gdk_cairo_set_source_pixbuf(cr, upb, ix, iy); cairo_rectangle(cr, ix, iy, iw, itb); cairo_fill(cr); g_object_unref(upb); }
	else { cairo_rectangle(cr, ix, iy, iw, itb); cairo_set_source_rgb(cr, c.unfocus_bg.red, c.unfocus_bg.green, c.unfocus_bg.blue); cairo_fill(cr); }
	cairo_rectangle(cr, ix, iy + itb, iw, ih - itb);
	cairo_set_source_rgba(cr, c.client_bg.red, c.client_bg.green, c.client_bg.blue, 0.92); cairo_fill(cr);
	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 9.0 * sc);
	cairo_set_source_rgb(cr, c.unfocus_fg.red, c.unfocus_fg.green, c.unfocus_fg.blue);
	cairo_move_to(cr, ix + 7.0 * sc, iy + 13.0 * sc); cairo_show_text(cr, "Inactive Window");
	cairo_rectangle(cr, ix + 0.5, iy + 0.5, iw - 1.0, ih - 1.0);
	cairo_set_source_rgba(cr, c.unfocus_border.red, c.unfocus_border.green, c.unfocus_border.blue, 0.85);
	cairo_set_line_width(cr, 1.2 * sc); cairo_stroke(cr);

	const double wx = 5.0 * sc, wy = 24.0 * sc, ww = W - 26.0 * sc, wh = H - 29.0 * sc;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.30); cairo_rectangle(cr, wx + 3.5 * sc, wy + 3.5 * sc, ww, wh); cairo_fill(cr);
	cairo_rectangle(cr, wx, wy, ww, wh); cairo_set_source_rgb(cr, c.client_bg.red, c.client_bg.green, c.client_bg.blue); cairo_fill(cr);
	cairo_rectangle(cr, wx, wy + TB, ww, 11.0 * sc); cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.10); cairo_fill(cr);
	cairo_rectangle(cr, wx + 3.0 * sc, wy + TB + 13.0 * sc, 32.0 * sc, wh - TB - 18.0 * sc);
	cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.13); cairo_fill(cr);
	for (int r = 0; r < 3; ++r) {
		double ry = wy + TB + (16.0 + r * 14.0) * sc;
		cairo_rectangle(cr, wx + 40.0 * sc, ry, ww - (48.0 + r * 16.0) * sc, 8.0 * sc);
		if (r == 0) cairo_set_source_rgba(cr, c.title_bg1.red, c.title_bg1.green, c.title_bg1.blue, 0.38);
		else cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.16);
		cairo_fill(cr);
	}

	GdkPixbuf* tpb = !c.title_pix.empty() ? gdk_pixbuf_new_from_file_at_scale(c.title_pix.c_str(), static_cast<int>(ww), static_cast<int>(TB), FALSE, nullptr) : nullptr;
	if (tpb) {
		gdk_cairo_set_source_pixbuf(cr, tpb, wx, wy); cairo_rectangle(cr, wx, wy, ww, TB); cairo_fill(cr); g_object_unref(tpb);
		if (!c.title_l_pix.empty()) if (GdkPixbuf* lpb = gdk_pixbuf_new_from_file_at_scale(c.title_l_pix.c_str(), static_cast<int>(16 * sc), static_cast<int>(TB), FALSE, nullptr)) {
			gdk_cairo_set_source_pixbuf(cr, lpb, wx, wy); cairo_rectangle(cr, wx, wy, 16 * sc, TB); cairo_fill(cr); g_object_unref(lpb);
		}
		if (!c.title_r_pix.empty()) if (GdkPixbuf* rpb = gdk_pixbuf_new_from_file_at_scale(c.title_r_pix.c_str(), static_cast<int>(48 * sc), static_cast<int>(TB), FALSE, nullptr)) {
			gdk_cairo_set_source_pixbuf(cr, rpb, wx + ww - 48 * sc, wy); cairo_rectangle(cr, wx + ww - 48 * sc, wy, 48 * sc, TB); cairo_fill(cr); g_object_unref(rpb);
		}
	} else {
		cairo_pattern_t* pat = c.horiz_grad ? cairo_pattern_create_linear(wx, 0, wx + ww, 0) : cairo_pattern_create_linear(0, wy, 0, wy + TB);
		if (c.split_vert) {
			cairo_pattern_add_color_stop_rgb(pat, 0.00, std::min(1.0, c.title_bg1.red * 1.12), std::min(1.0, c.title_bg1.green * 1.12), std::min(1.0, c.title_bg1.blue * 1.12));
			cairo_pattern_add_color_stop_rgb(pat, 0.49, c.title_bg1.red, c.title_bg1.green, c.title_bg1.blue);
			cairo_pattern_add_color_stop_rgb(pat, 0.51, c.title_bg2.red, c.title_bg2.green, c.title_bg2.blue);
			cairo_pattern_add_color_stop_rgb(pat, 1.00, std::min(1.0, c.title_bg2.red * 1.08), std::min(1.0, c.title_bg2.green * 1.08), std::min(1.0, c.title_bg2.blue * 1.08));
		} else {
			cairo_pattern_add_color_stop_rgb(pat, 0.0, c.title_bg1.red, c.title_bg1.green, c.title_bg1.blue);
			cairo_pattern_add_color_stop_rgb(pat, 1.0, c.title_bg2.red, c.title_bg2.green, c.title_bg2.blue);
		}
		cairo_rectangle(cr, wx, wy, ww, TB); cairo_set_source(cr, pat); cairo_fill(cr); cairo_pattern_destroy(pat);
		if (c.interlaced) {
			cairo_set_source_rgba(cr, c.interlace_col.red, c.interlace_col.green, c.interlace_col.blue, 0.25);
			cairo_set_line_width(cr, 1.0);
			for (double iy2 = wy + 2.0; iy2 < wy + TB; iy2 += 2.0) { cairo_move_to(cr, wx, iy2); cairo_line_to(cr, wx + ww, iy2); }
			cairo_stroke(cr);
		}
	}
	if (c.raised || c.sunken) {
		double a_top = c.raised ? 0.36 : 0.0, a_bot = c.raised ? 0.34 : 0.0;
		cairo_set_line_width(cr, 1.0 * sc);
		if (c.sunken) { cairo_set_source_rgba(cr, 0, 0, 0, 0.34); cairo_move_to(cr, wx + 1, wy + 1.0 * sc); cairo_line_to(cr, wx + ww - 1, wy + 1.0 * sc); cairo_stroke(cr); }
		else {
			cairo_set_source_rgba(cr, 1, 1, 1, a_top); cairo_move_to(cr, wx + 1, wy + 1.0 * sc); cairo_line_to(cr, wx + ww - 1, wy + 1.0 * sc); cairo_stroke(cr);
			cairo_set_source_rgba(cr, 0, 0, 0, a_bot); cairo_move_to(cr, wx + 1, wy + TB - 0.5 * sc); cairo_line_to(cr, wx + ww - 1, wy + TB - 0.5 * sc); cairo_stroke(cr);
		}
	}
	if (c.handle_h > 0) {
		double hh = std::max(2.0, c.handle_h * 0.75 * sc);
		cairo_rectangle(cr, wx, wy + wh - hh, ww, hh); cairo_set_source_rgb(cr, c.handle_bg.red, c.handle_bg.green, c.handle_bg.blue); cairo_fill(cr);
	}

	std::string layout = get_openbox_title_layout();
	size_t lpos = layout.find('L');
	std::string left_b = (lpos == std::string::npos) ? "" : layout.substr(0, lpos);
	std::string right_b = (lpos == std::string::npos) ? "IMC" : layout.substr(lpos + 1);
	int bsz = std::max(10, static_cast<int>(11 * sc));
	auto draw_btn_char = [&](char code, double bx, double by) {
		if (c.has_btn_bg) {
			cairo_rectangle(cr, bx - 6.5 * sc, by - 6.5 * sc, 13.0 * sc, 13.0 * sc);
			cairo_set_source_rgb(cr, c.btn_bg.red, c.btn_bg.green, c.btn_bg.blue); cairo_fill(cr);
		}
		GdkPixbuf* pb = nullptr;
		if (code == 'C') pb = find_wm_asset_pixbuf(c.theme_dir, {"close.png", "close_focus.xpm", "close.xpm", "closeA.xpm", "close.xbm"}, bsz, c.btn_fg);
		else if (code == 'M') pb = find_wm_asset_pixbuf(c.theme_dir, {"max.png", "maximize_focus.xpm", "max.xpm", "maximizeA.xpm", "max.xbm"}, bsz, c.btn_fg);
		else if (code == 'I') pb = find_wm_asset_pixbuf(c.theme_dir, {"iconify.png", "minimize_focus.xpm", "iconify.xpm", "minimizeA.xpm", "iconify.xbm"}, bsz, c.btn_fg);
		if (pb) { gdk_cairo_set_source_pixbuf(cr, pb, bx - bsz * 0.5, by - bsz * 0.5); cairo_paint(cr); g_object_unref(pb); return; }
		if (!c.has_btn_bg) { cairo_arc(cr, bx, by, 5.8 * sc, 0, 6.2832); cairo_set_source_rgba(cr, c.btn_fg.red, c.btn_fg.green, c.btn_fg.blue, 0.16); cairo_fill(cr); }
		cairo_set_source_rgb(cr, c.btn_fg.red, c.btn_fg.green, c.btn_fg.blue); cairo_set_line_width(cr, 1.3 * sc);
		if (code == 'C') { cairo_move_to(cr, bx - 2.3 * sc, by - 2.3 * sc); cairo_line_to(cr, bx + 2.3 * sc, by + 2.3 * sc); cairo_move_to(cr, bx + 2.3 * sc, by - 2.3 * sc); cairo_line_to(cr, bx - 2.3 * sc, by + 2.3 * sc); }
		else if (code == 'M') { cairo_rectangle(cr, bx - 2.3 * sc, by - 2.3 * sc, 4.6 * sc, 4.6 * sc); }
		else if (code == 'I') { cairo_move_to(cr, bx - 2.5 * sc, by + 2.0 * sc); cairo_line_to(cr, bx + 2.5 * sc, by + 2.0 * sc); }
		else { cairo_arc(cr, bx, by, 2.0 * sc, 0, 6.2832); }
		cairo_stroke(cr);
	};
	double lx = wx + 12.0 * sc, rx = wx + ww - 12.0 * sc, by = wy + TB * 0.5;
	for (char ch : left_b) { if (ch == 'C' || ch == 'M' || ch == 'I' || ch == 'N') { draw_btn_char(ch, lx, by); lx += 15.0 * sc; } }
	for (auto it = right_b.rbegin(); it != right_b.rend(); ++it) { if (*it == 'C' || *it == 'M' || *it == 'I' || *it == 'N') { draw_btn_char(*it, rx, by); rx -= 15.0 * sc; } }

	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 10.5 * sc);
	cairo_text_extents_t ext{}; cairo_text_extents(cr, "Active Window", &ext);
	double tx = c.center_title ? (lx + (rx - lx - ext.width) * 0.5) : (lx + 2.0 * sc);
	double ty = wy + (TB + ext.height) * 0.5 - 1.0 * sc;
	if (c.has_shadow) { cairo_set_source_rgb(cr, c.title_shadow.red, c.title_shadow.green, c.title_shadow.blue); cairo_move_to(cr, tx + 1.0, ty + 1.0); cairo_show_text(cr, "Active Window"); }
	cairo_set_source_rgb(cr, c.title_fg.red, c.title_fg.green, c.title_fg.blue);
	cairo_move_to(cr, std::max(lx, tx), ty); cairo_show_text(cr, "Active Window");

	double bw = std::clamp(c.border_w * 0.85 * sc, 1.0, 4.0);
	cairo_rectangle(cr, wx + bw * 0.5, wy + bw * 0.5, ww - bw, wh - bw);
	cairo_set_source_rgb(cr, c.border.red, c.border.green, c.border.blue);
	cairo_set_line_width(cr, bw); cairo_stroke(cr);

	cairo_destroy(cr);
	GdkPixbuf* pb = gdk_pixbuf_get_from_surface(surf, 0, 0, W, H);
	cairo_surface_destroy(surf);
	return pb;
}

inline void show_wm_theme_gallery_dialog(GtkWindow* parent, const char* title,
                                         std::vector<WmThemeEntry> entries,
                                         const std::string& active_value,
                                         std::function<void(const WmThemeEntry&)> on_select) {
	static GtkWidget* active_gal = nullptr;
	if (active_gal && GTK_IS_WINDOW(active_gal)) { gtk_window_present(GTK_WINDOW(active_gal)); return; }
	GtkWidget* dlg = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, nullptr);
	active_gal = dlg;
	gtk_window_set_default_size(GTK_WINDOW(dlg), 840, 520);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);

	GtkWidget* top_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Search themes by name...");
	GtkWidget* tone_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tone_cb), "All Themes");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tone_cb), "Dark Themes");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tone_cb), "Light Themes");
	gtk_combo_box_set_active(GTK_COMBO_BOX(tone_cb), 0);
	GtkWidget* cnt_lbl = gtk_label_new("");
	gtk_box_pack_start(GTK_BOX(top_bar), search, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(top_bar), tone_cb, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(top_bar), cnt_lbl, FALSE, FALSE, 4);

	GtkListStore* st = gtk_list_store_new(3, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_INT);
	GtkWidget* iv = gtk_icon_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(iv), 0);
	gtk_icon_view_set_text_column(GTK_ICON_VIEW(iv), 1);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(iv), 192);
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(iv), GTK_SELECTION_SINGLE);

	GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_size_request(side, 295, -1);
	gtk_container_set_border_width(GTK_CONTAINER(side), 10);
	GtkWidget* prev_img = gtk_image_new();
	GtkWidget* name_lbl = gtk_label_new(nullptr);
	gtk_label_set_line_wrap(GTK_LABEL(name_lbl), TRUE);
	GtkWidget* meta_lbl = gtk_label_new("");
	gtk_label_set_line_wrap(GTK_LABEL(meta_lbl), TRUE);
	gtk_widget_set_halign(meta_lbl, GTK_ALIGN_START);
	GtkWidget* rev_btn = gtk_button_new_with_label("Revert to Initial Theme");
	gtk_widget_set_sensitive(rev_btn, FALSE);
	gtk_box_pack_start(GTK_BOX(side), prev_img, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(side), name_lbl, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(side), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(side), meta_lbl, FALSE, FALSE, 2);
	gtk_box_pack_end(GTK_BOX(side), rev_btn, FALSE, FALSE, 4);

	struct GalCtx {
		GtkListStore* st; GtkIconView* iv; GtkEntry* search; GtkComboBox* tone; GtkLabel* cnt;
		GtkImage* prev_img; GtkLabel* name_lbl; GtkLabel* meta_lbl; GtkButton* rev_btn;
		std::vector<WmThemeEntry> items; std::vector<WmDecorColors> colors; std::vector<GdkPixbuf*> thumbs;
		std::string init_val, active_val; std::function<void(const WmThemeEntry&)> cb; bool populating = false;
		guint apply_tid = 0; int pending_idx = -1;
	};
	auto* ctx = new GalCtx{st, GTK_ICON_VIEW(iv), GTK_ENTRY(search), GTK_COMBO_BOX(tone_cb), GTK_LABEL(cnt_lbl),
		GTK_IMAGE(prev_img), GTK_LABEL(name_lbl), GTK_LABEL(meta_lbl), GTK_BUTTON(rev_btn),
		std::move(entries), {}, {}, active_value, active_value, std::move(on_select), false, 0, -1};
	for (const auto& e : ctx->items) {
		WmDecorColors col = parse_wm_theme_colors(e.theme_file);
		ctx->thumbs.push_back(render_wm_decor_preview(col, 1.0));
		ctx->colors.push_back(std::move(col));
	}

	auto update_inspector = [](GalCtx* c, int idx) {
		if (idx < 0 || idx >= static_cast<int>(c->items.size())) return;
		if (GdkPixbuf* big = render_wm_decor_preview(c->colors[idx], 1.5)) {
			gtk_image_set_from_pixbuf(c->prev_img, big); g_object_unref(big);
		}
		gchar* esc = g_markup_escape_text(c->items[idx].label.c_str(), -1);
		gchar* mk = g_strdup_printf("<span size='large' weight='bold'>%s</span>", esc);
		gtk_label_set_markup(c->name_lbl, mk); g_free(esc); g_free(mk);
		const auto& col = c->colors[idx];
		std::string info = std::string("Style Tone: ") + (col.is_dark ? "Dark" : "Light") +
			"\nTitlebar: " + rgba_to_hex(col.title_bg1) + (col.has_bg2 ? (" -> " + rgba_to_hex(col.title_bg2)) : "") +
			"\nBorder: " + rgba_to_hex(col.border) + " (" + std::to_string(col.border_w) + "px)" +
			"\nClient Bg: " + rgba_to_hex(col.client_bg) +
			"\nFile: " + c->items[idx].theme_file.string();
		gtk_label_set_text(c->meta_lbl, info.c_str());
		gtk_widget_set_sensitive(GTK_WIDGET(c->rev_btn), !c->init_val.empty() && c->items[idx].value != c->init_val);
	};

	auto refill = [update_inspector](GalCtx* c) {
		c->populating = true;
		std::string q = to_lower(gtk_entry_get_text(c->search));
		int tone = gtk_combo_box_get_active(c->tone);
		gtk_list_store_clear(c->st);
		GtkTreePath* sel_tp = nullptr; int sel_idx = -1, shown = 0;
		for (size_t i = 0; i < c->items.size(); ++i) {
			if (tone == 1 && !c->colors[i].is_dark) continue;
			if (tone == 2 && c->colors[i].is_dark) continue;
			if (!q.empty() && to_lower(c->items[i].label).find(q) == std::string::npos) continue;
			GtkTreeIter it; gtk_list_store_append(c->st, &it);
			gtk_list_store_set(c->st, &it, 0, c->thumbs[i], 1, c->items[i].label.c_str(), 2, static_cast<int>(i), -1);
			++shown;
			if (!c->active_val.empty() && c->items[i].value == c->active_val) { sel_tp = gtk_tree_model_get_path(GTK_TREE_MODEL(c->st), &it); sel_idx = static_cast<int>(i); }
		}
		gtk_label_set_text(c->cnt, (std::to_string(shown) + " / " + std::to_string(c->items.size())).c_str());
		if (sel_tp) { gtk_icon_view_select_path(c->iv, sel_tp); gtk_icon_view_scroll_to_path(c->iv, sel_tp, FALSE, 0.5f, 0.5f); gtk_tree_path_free(sel_tp); update_inspector(c, sel_idx); }
		else if (!c->items.empty()) update_inspector(c, 0);
		else gtk_label_set_text(c->meta_lbl, "No themes found.");
		c->populating = false;
	};
	refill(ctx);

	auto* rfn = new std::function<void()>(std::bind(refill, ctx));
	g_signal_connect_data(search, "search-changed", G_CALLBACK(+[](GtkSearchEntry*, gpointer d){ (*static_cast<std::function<void()>*>(d))(); }), rfn, [](gpointer d, GClosure*){ delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));
	auto* tfn = new std::function<void()>(std::bind(refill, ctx));
	g_signal_connect_data(tone_cb, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer d){ (*static_cast<std::function<void()>*>(d))(); }), tfn, [](gpointer d, GClosure*){ delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));
	auto* ufn = new std::function<void(int)>(std::bind(update_inspector, ctx, std::placeholders::_1));
	g_object_set_data_full(G_OBJECT(dlg), "ufn", ufn, [](gpointer d){ delete static_cast<std::function<void(int)>*>(d); });

	g_signal_connect(iv, "selection-changed", G_CALLBACK((+[](GtkIconView* view, gpointer d) {
		auto* c = static_cast<GalCtx*>(d); if (c->populating) return; GList* sel = gtk_icon_view_get_selected_items(view);
		if (sel) {
			GtkTreeIter it;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(c->st), &it, static_cast<GtkTreePath*>(sel->data))) {
				int idx = -1; gtk_tree_model_get(GTK_TREE_MODEL(c->st), &it, 2, &idx, -1);
				if (idx >= 0 && idx < static_cast<int>(c->items.size())) {
					c->active_val = c->items[idx].value;
					if (auto* fn = static_cast<std::function<void(int)>*>(g_object_get_data(G_OBJECT(gtk_widget_get_toplevel(GTK_WIDGET(view))), "ufn"))) (*fn)(idx);
					c->pending_idx = idx;
					if (c->apply_tid != 0) g_source_remove(c->apply_tid);
					c->apply_tid = g_timeout_add(120, +[](gpointer ptr) -> gboolean {
						auto* g = static_cast<GalCtx*>(ptr);
						g->apply_tid = 0;
						if (g->cb && g->pending_idx >= 0 && g->pending_idx < static_cast<int>(g->items.size()))
							g->cb(g->items[g->pending_idx]);
						return G_SOURCE_REMOVE;
					}, c);
				}
			}
			g_list_free_full(sel, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
		}
	})), ctx);

	g_signal_connect(rev_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = static_cast<GalCtx*>(d);
		for (size_t i = 0; i < c->items.size(); ++i) {
			if (c->items[i].value == c->init_val) {
				c->active_val = c->init_val;
				if (c->cb) c->cb(c->items[i]);
				gtk_widget_set_sensitive(GTK_WIDGET(c->rev_btn), FALSE);
				break;
			}
		}
	})), ctx);

	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sc), iv);
	GtkWidget* split = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(split), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(split), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(split), side, FALSE, FALSE, 0);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
	gtk_box_pack_start(GTK_BOX(vb), top_bar, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), split, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb, TRUE, TRUE, 0);
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (active_gal == w) active_gal = nullptr; }), ctx, [](gpointer d, GClosure*) {
		auto* c = static_cast<GalCtx*>(d); if (c->apply_tid != 0) g_source_remove(c->apply_tid); for (GdkPixbuf* pb : c->thumbs) if (pb) g_object_unref(pb); delete c; malloc_trim(0);
	}, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(dlg);
	gtk_window_present(GTK_WINDOW(dlg));
}

#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

struct WmThemeEntry {
	std::string label;
	std::string value;
	fs::path theme_file;
};

struct WmDecorColors {
	GdkRGBA title_bg1{0.22, 0.48, 0.82, 1.0};
	GdkRGBA title_bg2{0.15, 0.36, 0.68, 1.0};
	GdkRGBA title_fg{1.0, 1.0, 1.0, 1.0};
	GdkRGBA unfocus_bg{0.58, 0.62, 0.68, 1.0};
	GdkRGBA unfocus_fg{0.92, 0.94, 0.96, 1.0};
	GdkRGBA border{0.18, 0.32, 0.52, 1.0};
	GdkRGBA client_bg{0.94, 0.96, 0.98, 1.0};
	GdkRGBA btn_fg{1.0, 1.0, 1.0, 1.0};
	bool has_bg2 = false, has_unfocus = false, center_title = false, raised = true;
	int border_w = 2;
};

inline bool parse_wm_color_str(std::string raw, GdkRGBA& out) {
	while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t' || raw.front() == '"' || raw.front() == '\'')) raw.erase(0, 1);
	while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '"' || raw.back() == '\'' || raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
	if (raw.rfind("rgb:", 0) == 0 && raw.size() >= 12) {
		std::string hex = "#";
		for (size_t i = 4; i < raw.size(); ++i) if (raw[i] != '/' && hex.size() < 7) hex += raw[i];
		return gdk_rgba_parse(&out, hex.c_str()) != FALSE;
	}
	return !raw.empty() && gdk_rgba_parse(&out, raw.c_str()) != FALSE;
}

inline WmDecorColors parse_wm_theme_colors(const fs::path& file) {
	WmDecorColors c;
	std::ifstream in(file);
	std::string ln;
	while (std::getline(in, ln)) {
		size_t sep = ln.find_first_of(":=");
		if (sep == std::string::npos) continue;
		std::string k = to_lower(ln.substr(0, sep));
		while (!k.empty() && (k.front() == ' ' || k.front() == '\t')) k.erase(0, 1);
		while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
		std::string v = ln.substr(sep + 1), vlow = to_lower(v);
		if (k.find("justify") != std::string::npos) { c.center_title = (vlow.find("center") != std::string::npos || vlow.find("50") != std::string::npos); continue; }
		if (k == "border.width" || k == "bordersizex") { c.border_w = std::clamp(std::atoi(v.c_str()), 1, 5); continue; }
		if (k == "window.active.title.bg" || k == "window.title.focus") { if (vlow.find("flat") != std::string::npos) c.raised = false; continue; }
		GdkRGBA col{};
		if (!parse_wm_color_str(v, col)) continue;
		if (k == "window.active.title.bg.color" || k == "window.title.focus.color" || k == "window.label.focus.color" || k == "coloractivetitlebar") {
			c.title_bg1 = col; if (!c.has_bg2) c.title_bg2 = col;
		} else if (k == "window.active.title.bg.colorto" || k == "window.title.focus.colorto") {
			c.title_bg2 = col; c.has_bg2 = true;
		} else if (k == "window.active.label.text.color" || k == "window.label.focus.textcolor" || k == "coloractivetitlebartext") {
			c.title_fg = col;
		} else if (k == "window.inactive.title.bg.color" || k == "window.title.unfocus.color" || k == "colornormaltitlebar") {
			c.unfocus_bg = col; c.has_unfocus = true;
		} else if (k == "window.inactive.label.text.color" || k == "window.label.unfocus.textcolor" || k == "colornormaltitlebartext") {
			c.unfocus_fg = col;
		} else if (k == "window.active.border.color" || k == "window.bordercolor" || k == "colornormalborder") {
			c.border = col;
		} else if (k == "window.active.client.color" || k == "colordialog" || k == "menu.frame.color" || k == "toolbar.color") {
			c.client_bg = col;
		} else if (k == "window.active.button.unpressed.image.color" || k == "window.button.focus.piccolor") {
			c.btn_fg = col;
		}
	}
	if (!c.has_unfocus) {
		c.unfocus_bg = {c.title_bg1.red * 0.65 + 0.25, c.title_bg1.green * 0.65 + 0.25, c.title_bg1.blue * 0.65 + 0.25, 1.0};
	}
	return c;
}

inline GdkPixbuf* render_wm_decor_preview(const WmDecorColors& c) {
	const int W = 160, H = 104, TB = 22;
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
	cairo_t* cr = cairo_create(surf);

	cairo_rectangle(cr, 18, 4, W - 22, 66);
	cairo_set_source_rgb(cr, c.unfocus_bg.red, c.unfocus_bg.green, c.unfocus_bg.blue);
	cairo_fill(cr);
	cairo_rectangle(cr, 19, 4 + 18, W - 24, 47);
	cairo_set_source_rgba(cr, c.client_bg.red, c.client_bg.green, c.client_bg.blue, 0.92);
	cairo_fill(cr);
	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 9.0);
	cairo_set_source_rgb(cr, c.unfocus_fg.red, c.unfocus_fg.green, c.unfocus_fg.blue);
	cairo_move_to(cr, 25, 16);
	cairo_show_text(cr, "Inactive");
	cairo_rectangle(cr, 18.5, 4.5, W - 23.0, 65.0);
	cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.70);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);

	const double wx = 4.0, wy = 22.0, ww = W - 22.0, wh = H - 26.0;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.28);
	cairo_rectangle(cr, wx + 3, wy + 3, ww, wh);
	cairo_fill(cr);

	cairo_rectangle(cr, wx, wy, ww, wh);
	cairo_set_source_rgb(cr, c.client_bg.red, c.client_bg.green, c.client_bg.blue);
	cairo_fill(cr);
	cairo_rectangle(cr, wx + 4, wy + TB + 5, 28, wh - TB - 10);
	cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.12);
	cairo_fill(cr);
	for (int r = 0; r < 3; ++r) {
		cairo_rectangle(cr, wx + 38, wy + TB + 9 + r * 13, ww - 46 - r * 14, 6);
		cairo_set_source_rgba(cr, c.border.red, c.border.green, c.border.blue, 0.16);
		cairo_fill(cr);
	}

	cairo_pattern_t* pat = cairo_pattern_create_linear(0, wy, 0, wy + TB);
	cairo_pattern_add_color_stop_rgb(pat, 0.0, c.title_bg1.red, c.title_bg1.green, c.title_bg1.blue);
	cairo_pattern_add_color_stop_rgb(pat, 1.0, c.title_bg2.red, c.title_bg2.green, c.title_bg2.blue);
	cairo_rectangle(cr, wx, wy, ww, TB);
	cairo_set_source(cr, pat);
	cairo_fill(cr);
	cairo_pattern_destroy(pat);

	if (c.raised) {
		cairo_move_to(cr, wx + 1, wy + 1.5); cairo_line_to(cr, wx + ww - 1, wy + 1.5);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.30); cairo_set_line_width(cr, 1.0); cairo_stroke(cr);
		cairo_move_to(cr, wx + 1, wy + TB - 0.5); cairo_line_to(cr, wx + ww - 1, wy + TB - 0.5);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.32); cairo_stroke(cr);
	}

	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 10.0);
	cairo_text_extents_t ext{};
	cairo_text_extents(cr, "Active Window", &ext);
	double tx = c.center_title ? (wx + (ww - 44.0 - ext.width) * 0.5) : (wx + 8.0);
	cairo_set_source_rgb(cr, c.title_fg.red, c.title_fg.green, c.title_fg.blue);
	cairo_move_to(cr, std::max(wx + 6.0, tx), wy + 15.0);
	cairo_show_text(cr, "Active Window");

	for (int b = 0; b < 3; ++b) {
		double bx = wx + ww - 13.0 - b * 15.0, by = wy + TB * 0.5;
		cairo_arc(cr, bx, by, 5.5, 0, 6.2832);
		if (b == 0) cairo_set_source_rgba(cr, 0.88, 0.24, 0.24, 0.82);
		else cairo_set_source_rgba(cr, 1, 1, 1, 0.18);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, c.btn_fg.red, c.btn_fg.green, c.btn_fg.blue);
		cairo_set_line_width(cr, 1.2);
		if (b == 0) { cairo_move_to(cr, bx - 2.3, by - 2.3); cairo_line_to(cr, bx + 2.3, by + 2.3); cairo_move_to(cr, bx + 2.3, by - 2.3); cairo_line_to(cr, bx - 2.3, by + 2.3); }
		else if (b == 1) { cairo_rectangle(cr, bx - 2.3, by - 2.3, 4.6, 4.6); }
		else { cairo_move_to(cr, bx - 2.5, by + 2.0); cairo_line_to(cr, bx + 2.5, by + 2.0); }
		cairo_stroke(cr);
	}

	double bw = std::clamp(c.border_w * 0.8, 1.0, 3.0);
	cairo_rectangle(cr, wx + bw * 0.5, wy + bw * 0.5, ww - bw, wh - bw);
	cairo_set_source_rgb(cr, c.border.red, c.border.green, c.border.blue);
	cairo_set_line_width(cr, bw);
	cairo_stroke(cr);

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
	gtk_window_set_default_size(GTK_WINDOW(dlg), 700, 480);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
	GtkWidget* search = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Filter window decoration themes...");
	GtkListStore* st = gtk_list_store_new(3, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_INT);
	GtkWidget* iv = gtk_icon_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(iv), 0);
	gtk_icon_view_set_text_column(GTK_ICON_VIEW(iv), 1);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(iv), 172);
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(iv), GTK_SELECTION_SINGLE);
	struct GalCtx { GtkListStore* st; GtkIconView* iv; std::vector<WmThemeEntry> items; std::vector<GdkPixbuf*> thumbs; std::string active_val; std::function<void(const WmThemeEntry&)> cb; bool populating = false; };
	auto* ctx = new GalCtx{st, GTK_ICON_VIEW(iv), std::move(entries), {}, active_value, std::move(on_select), false};
	for (const auto& e : ctx->items) ctx->thumbs.push_back(render_wm_decor_preview(parse_wm_theme_colors(e.theme_file)));
	auto refill = +[](GalCtx* c, const std::string& q_raw) {
		c->populating = true; std::string q = to_lower(q_raw); gtk_list_store_clear(c->st); GtkTreePath* sel_tp = nullptr;
		for (size_t i = 0; i < c->items.size(); ++i) {
			if (!q.empty() && to_lower(c->items[i].label).find(q) == std::string::npos) continue;
			GtkTreeIter it; gtk_list_store_append(c->st, &it);
			gtk_list_store_set(c->st, &it, 0, c->thumbs[i], 1, c->items[i].label.c_str(), 2, static_cast<int>(i), -1);
			if (!c->active_val.empty() && c->items[i].value == c->active_val) sel_tp = gtk_tree_model_get_path(GTK_TREE_MODEL(c->st), &it);
		}
		if (sel_tp) { gtk_icon_view_select_path(c->iv, sel_tp); gtk_icon_view_scroll_to_path(c->iv, sel_tp, FALSE, 0.5f, 0.5f); gtk_tree_path_free(sel_tp); }
		c->populating = false;
	};
	refill(ctx, "");
	g_signal_connect(search, "search-changed", G_CALLBACK((+[](GtkSearchEntry* se, gpointer d) {
		auto* c = static_cast<GalCtx*>(d); c->populating = true; std::string q = to_lower(gtk_entry_get_text(GTK_ENTRY(se))); gtk_list_store_clear(c->st);
		for (size_t i = 0; i < c->items.size(); ++i) {
			if (!q.empty() && to_lower(c->items[i].label).find(q) == std::string::npos) continue;
			GtkTreeIter it; gtk_list_store_append(c->st, &it); gtk_list_store_set(c->st, &it, 0, c->thumbs[i], 1, c->items[i].label.c_str(), 2, static_cast<int>(i), -1);
		}
		c->populating = false;
	})), ctx);
	g_signal_connect(iv, "selection-changed", G_CALLBACK((+[](GtkIconView* view, gpointer d) {
		auto* c = static_cast<GalCtx*>(d); if (c->populating) return; GList* sel = gtk_icon_view_get_selected_items(view);
		if (sel) {
			GtkTreeIter it;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(c->st), &it, static_cast<GtkTreePath*>(sel->data))) {
				int idx = -1; gtk_tree_model_get(GTK_TREE_MODEL(c->st), &it, 2, &idx, -1);
				if (idx >= 0 && idx < static_cast<int>(c->items.size())) { c->active_val = c->items[idx].value; if (c->cb) c->cb(c->items[idx]); }
			}
			g_list_free_full(sel, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
		}
	})), ctx);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sc), iv);
	gtk_box_pack_start(GTK_BOX(vb), search, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb, TRUE, TRUE, 0);
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) {
		gtk_widget_destroy(GTK_WIDGET(d));
	}), nullptr);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (active_gal == w) active_gal = nullptr;
	}), ctx, [](gpointer d, GClosure*) {
		auto* c = static_cast<GalCtx*>(d);
		for (GdkPixbuf* pb : c->thumbs) if (pb) g_object_unref(pb);
		delete c;
	}, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(dlg);
	gtk_window_present(GTK_WINDOW(dlg));
}

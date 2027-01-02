#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cstdlib>
#include <sys/stat.h>
#include <fcntl.h>
#include <dirent.h>
#include <thread>
#include <memory>
#include <malloc.h>
#include "app_state.hpp"
#include "x11_utils.hpp"
#include "drive_view.hpp"
#include "archive_ui.hpp"
void get_desktop_panel_insets(int* top, int* bottom, int* left, int* right);
void get_desktop_panel_visible_insets(int* top, int* bottom, int* left, int* right);

namespace fs = std::filesystem;

GIcon* create_file_gicon(const std::string& full_path, const std::string& filename);
std::string get_freedesktop_thumb_path(const std::string& filepath, bool large);
GdkPixbuf* apply_symlink_emblem(GdkPixbuf* base);
std::string make_icon_label(const std::string& name, int wrap_px = 92);
void show_context_menu(AppState* app, GdkEventButton* event, const std::vector<std::string>& filepaths, bool is_background);
void open_new_window_for_path(const std::string& target_dir);
void launch_local_file_uri(const std::string& path);
bool mount_unmounted_desktop_uri(AppState* app, const std::string& uri, bool open_after);
void perform_delete_paths(AppState* app, const std::vector<std::string>& paths, bool permanent);
void show_rename_dialog(AppState* app, const std::string& filepath);
void change_zoom(AppState* app, int delta);

struct Win7DesktopItem {
	std::string path;
	std::string label;
	bool is_dir = false;
	GdkPixbuf* pixbuf = nullptr;
	int col = -1;
	int row = -1;
	GtkWidget* event_box = nullptr;
};

struct Win7DesktopGrid {
	AppState* app = nullptr;
	GtkWidget* scroll = nullptr;
	GtkWidget* fixed = nullptr;
	std::vector<Win7DesktopItem> items;
	std::unordered_set<std::string> selected;
	std::string last_focused_path;

	int cell_w = 104;
	int cell_h = 118;
	int pad_x = 12;
	int pad_y = 12;
	int max_rows = 6;
	int last_alloc_h = 0;
	guint resize_idle_id = 0;
	GtkWidget* osd_win = nullptr;
	guint osd_timer_id = 0;
	guint hover_select_tid = 0;
	std::string hover_target_path;

	bool drop_active = false;
	bool drop_into_folder = false;
	int drop_col = -1;
	int drop_row = -1;

	bool lock_icons = false;
	bool rb_active = false;
	bool reloading = false;
	bool pending_reload = false;
	uint64_t reload_gen = 0;
	std::shared_ptr<bool> alive = std::make_shared<bool>(true);
	double rb_x0 = 0, rb_y0 = 0, rb_x1 = 0, rb_y1 = 0;

	static fs::path grid_ini_path() {
		return ThunarConfig::get_ini_path().parent_path() / "desktop_grid.ini";
	}

	bool is_safe_mode() const {
		return app && app->window && g_object_get_data(G_OBJECT(app->window), "tpp_safe_mode") != nullptr;
	}

	std::unordered_map<std::string, std::pair<int, int>> load_saved_coords() const {
		std::unordered_map<std::string, std::pair<int, int>> out;
		if (is_safe_mode()) return out;
		bool is_dirty = grid_disk_file().dirty;
		std::string mem_snap = is_dirty ? grid_disk_file().pending : std::string();
		std::istringstream mem_in(std::move(mem_snap));
		std::ifstream file_in;
		if (!is_dirty) file_in.open(grid_ini_path());
		std::istream& in = is_dirty ? static_cast<std::istream&>(mem_in) : static_cast<std::istream&>(file_in);
		std::string line;
		while (std::getline(in, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			size_t t1 = line.find('\t');
			if (t1 == std::string::npos) continue;
			size_t t2 = line.find('\t', t1 + 1);
			if (t2 == std::string::npos) continue;
			int c = std::atoi(line.substr(0, t1).c_str());
			int r = std::atoi(line.substr(t1 + 1, t2 - t1 - 1).c_str());
			std::string p = line.substr(t2 + 1);
			if (c >= 0 && r >= 0 && !p.empty()) out[p] = {c, r};
		}
		return out;
	}

	void forget_coords(const std::vector<std::string>& rm_paths) const {
		auto merged = load_saved_coords();
		bool changed = false;
		for (const auto& rp : rm_paths) if (merged.erase(rp) > 0) changed = true;
		if (!changed) return;
		write_coords_map(merged);
	}

	void move_coord(const std::string& old_path, const std::string& new_path) {
		auto merged = load_saved_coords();
		auto it = merged.find(old_path);
		if (it == merged.end()) return;
		auto pos = it->second;
		merged.erase(it);
		merged[new_path] = pos;
		for (auto& item : items) {
			if (item.path == old_path) {
				item.path = new_path;
				item.col = pos.first;
				item.row = pos.second;
			}
		}
		write_coords_map(merged);
	}

	static DebouncedDiskFile& grid_disk_file() { static DebouncedDiskFile f; return f; }
	static void flush_grid_coords_disk() { grid_disk_file().flush_now(); }
	static void write_coords_map(const std::unordered_map<std::string, std::pair<int, int>>& merged) {
		std::ostringstream out;
		for (const auto& kv : merged) out << kv.second.first << "\t" << kv.second.second << "\t" << kv.first << "\n";
		grid_disk_file().queue(grid_ini_path(), out.str());
	}

	void save_coords() const {
		if (is_safe_mode()) return;
		auto merged = load_saved_coords();
		for (const auto& it : items) if (it.col >= 0 && it.row >= 0) merged[it.path] = {it.col, it.row};
		write_coords_map(merged);
	}

	void compute_grid_metrics() {
		double dpi = (app && app->desktop_dpi >= 48.0) ? app->desktop_dpi : 96.0;
		double sc = std::clamp(dpi / 96.0, 0.75, 2.5);
		int base_ico = app ? app->config.icon_size : 48;
		int ico = std::clamp(static_cast<int>(base_ico * sc + 0.5), 24, 256);
		cell_w = std::max(static_cast<int>(88 * sc), ico + static_cast<int>(54 * sc + 0.5));
		cell_h = std::max(static_cast<int>(114 * sc), ico + static_cast<int>(84 * sc + 0.5));
		int pt = 0, pb = 0, pl = 0, pr = 0;
		get_desktop_panel_insets(&pt, &pb, &pl, &pr);
		int h = (scroll ? gtk_widget_get_allocated_height(scroll) : 0);
		if (h <= 100 && app && app->window) h = gtk_widget_get_allocated_height(app->window);
		if (h <= 100) {
			GdkRectangle mg = get_primary_monitor_rect(false);
			h = mg.height;
		}
		int usable_h = std::max(cell_h, h - pt - pb);
		max_rows = std::max(1, (usable_h - pad_y * 2) / cell_h);
	}

	std::pair<int, int> cell_to_pixel(int col, int row) const {
		int pt = 0, pb = 0, pl = 0, pr = 0;
		get_desktop_panel_insets(&pt, &pb, &pl, &pr);
		int avail_w = (scroll ? gtk_widget_get_allocated_width(scroll) : 0);
		if (avail_w <= 100 && app && app->window) avail_w = gtk_widget_get_allocated_width(app->window);
		if (avail_w <= 100) avail_w = get_primary_monitor_rect(false).width;
		int x0 = pad_x + pl, y0 = pad_y + pt;
		int usable_w = std::max(cell_w, avail_w - pl - pr);
		if (app && app->desktop_align == "right") {
			return {std::max(x0, avail_w - pr - pad_x - (col + 1) * cell_w), y0 + row * cell_h};
		}
		if (app && app->desktop_align == "top") {
			int max_cols = std::max(1, (usable_w - pad_x * 2) / cell_w);
			int idx = col * max_rows + row;
			return {x0 + (idx % max_cols) * cell_w, y0 + (idx / max_cols) * cell_h};
		}
		return {x0 + col * cell_w, y0 + row * cell_h};
	}

	int compute_max_cols() const {
		int avail_w = (scroll ? gtk_widget_get_allocated_width(scroll) : 0);
		if (avail_w <= 100 && app && app->window) avail_w = gtk_widget_get_allocated_width(app->window);
		if (avail_w <= 100) avail_w = get_primary_monitor_rect(false).width;
		return std::max(1, (avail_w - pad_x * 2) / cell_w);
	}

	std::pair<int, int> pixel_to_cell(double px, double py) const {
		int pt = 0, pb = 0, pl = 0, pr = 0;
		get_desktop_panel_insets(&pt, &pb, &pl, &pr);
		int max_cols = compute_max_cols();
		int avail_w = (scroll ? gtk_widget_get_allocated_width(scroll) : 0);
		if (avail_w <= 100 && app && app->window) avail_w = gtk_widget_get_allocated_width(app->window);
		if (avail_w <= 100) avail_w = get_primary_monitor_rect(false).width;
		if (app && app->desktop_align == "top") {
			int tc = std::clamp(static_cast<int>((px - pl - pad_x) / cell_w), 0, max_cols - 1);
			int tr = std::clamp(static_cast<int>((py - pt - pad_y) / cell_h), 0, std::max(0, max_rows - 1));
			int idx = tr * max_cols + tc;
			return {idx / std::max(1, max_rows), idx % std::max(1, max_rows)};
		}
		int r = std::clamp(static_cast<int>((py - pt - pad_y) / cell_h), 0, std::max(0, max_rows - 1));
		int raw_c = (app && app->desktop_align == "right")
			? static_cast<int>((avail_w - pr - pad_x - px) / cell_w)
			: static_cast<int>((px - pl - pad_x) / cell_w);
		int c = std::clamp(raw_c, 0, max_cols - 1);
		return {c, r};
	}

	int find_item_at_cell(int col, int row) const {
		for (size_t i = 0; i < items.size(); ++i) {
			if (items[i].col == col && items[i].row == row) return static_cast<int>(i);
		}
		return -1;
	}

	std::pair<int, int> next_free_cell(const std::unordered_set<uint64_t>& occupied) const {
		for (int c = 0; c < 200; ++c) {
			for (int r = 0; r < max_rows; ++r) {
				uint64_t k = (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 32) | static_cast<uint32_t>(r);
				if (!occupied.count(k)) return {c, r};
			}
		}
		return {0, 0};
	}

	void update_cut_styles(const std::unordered_set<std::string>& cut_set) {
		for (auto& it : items) {
			if (!it.event_box) continue;
			GtkStyleContext* sc = gtk_widget_get_style_context(it.event_box);
			if (cut_set.count(it.path)) gtk_style_context_add_class(sc, "win7-desk-cut");
			else gtk_style_context_remove_class(sc, "win7-desk-cut");
		}
	}

	void update_selection_styles() {
		for (auto& it : items) {
			if (!it.event_box) continue;
			GtkStyleContext* sc = gtk_widget_get_style_context(it.event_box);
			if (selected.count(it.path)) gtk_style_context_add_class(sc, "win7-desk-selected");
			else gtk_style_context_remove_class(sc, "win7-desk-selected");
		}
	}

	void reposition_all_widgets() {
		if (!fixed) return;
		compute_grid_metrics();
		auto cell_key = [](int c, int r) -> uint64_t {
			return (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 32) | static_cast<uint32_t>(r);
		};
		std::unordered_set<uint64_t> occ;
		int max_col_used = 0;
		bool is_top = (app && app->desktop_align == "top");
		for (auto& it : items) {
			if ((!is_top && it.row >= max_rows) || occ.count(cell_key(it.col, it.row))) {
				auto [fc, fr] = next_free_cell(occ);
				it.col = fc;
				it.row = fr;
			}
			occ.insert(cell_key(it.col, it.row));
			max_col_used = std::max(max_col_used, it.col);
			if (it.event_box) {
				auto [px, py] = cell_to_pixel(it.col, it.row);
				gtk_fixed_move(GTK_FIXED(fixed), it.event_box, px, py);
			}
		}
		gtk_widget_set_size_request(fixed, pad_x * 2 + (max_col_used + 1) * cell_w, pad_y * 2 + max_rows * cell_h);
		gtk_widget_queue_draw(fixed);
	}

	void clear_items() {
		if (fixed) {
			GList* ch = gtk_container_get_children(GTK_CONTAINER(fixed));
			for (GList* l = ch; l != nullptr; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
			g_list_free(ch);
		}
		for (auto& it : items) {
			if (it.pixbuf) g_object_unref(it.pixbuf);
		}
		items.clear();
	}

	void sort_and_arrange(SortField field, bool asc) {
		compute_grid_metrics();
		auto rank_of = [this](const Win7DesktopItem& it) -> int {
			if (it.path == "computer:///" || it.path == "/") return 0;
			if (it.path == "trash:///") return 2;
			if (it.path.rfind("unmounted://", 0) == 0) return 3;
			std::error_code ec;
			if (fs::path(it.path).parent_path().string() != (app ? app->desktop_dir : "")) return 1;
			return fs::is_directory(it.path, ec) ? 4 : 5;
		};
		std::stable_sort(items.begin(), items.end(), [&](const Win7DesktopItem& a, const Win7DesktopItem& b) {
			int ra = rank_of(a), rb = rank_of(b);
			if (ra != rb) return ra < rb;
			std::error_code ec;
			int cmp = 0;
			if (field == SortField::SIZE && !a.is_dir && !b.is_dir) {
				auto sa = fs::file_size(a.path, ec), sb = fs::file_size(b.path, ec);
				cmp = (sa < sb) ? -1 : (sa > sb ? 1 : 0);
			} else if (field == SortField::MODIFIED && !a.path.empty() && !b.path.empty() && a.path[0] == '/' && b.path[0] == '/') {
				auto ta = fs::last_write_time(a.path, ec), tb = fs::last_write_time(b.path, ec);
				cmp = (ta < tb) ? -1 : (ta > tb ? 1 : 0);
			}
			if (cmp == 0) cmp = g_ascii_strcasecmp(a.label.c_str(), b.label.c_str());
			return asc ? (cmp < 0) : (cmp > 0);
		});
		int c = 0, r = 0;
		for (auto& it : items) {
			it.col = c;
			it.row = r;
			if (++r >= max_rows) { r = 0; ++c; }
		}
		save_coords();
		reposition_all_widgets();
	}

	void show_osd(const std::string& msg) {
		if (osd_timer_id != 0) { g_source_remove(osd_timer_id); osd_timer_id = 0; }
		if (osd_win && GTK_IS_WIDGET(osd_win)) {
			if (GtkWidget* lbl = gtk_bin_get_child(GTK_BIN(osd_win)); GTK_IS_LABEL(lbl)) {
				gchar* esc = g_markup_escape_text(msg.c_str(), -1);
				gchar* mk = g_strdup_printf("<span foreground='#ffffff' weight='bold'>%s</span>", esc);
				gtk_label_set_markup(GTK_LABEL(lbl), mk);
				g_free(esc); g_free(mk);
				gtk_widget_queue_draw(osd_win);
				osd_timer_id = g_timeout_add(1800, +[](gpointer ptr) -> gboolean {
					auto* g = static_cast<Win7DesktopGrid*>(ptr);
					g->osd_timer_id = 0;
					if (g->osd_win && GTK_IS_WIDGET(g->osd_win)) { gtk_widget_destroy(g->osd_win); g->osd_win = nullptr; }
					return G_SOURCE_REMOVE;
				}, this);
				return;
			}
			gtk_widget_destroy(osd_win); osd_win = nullptr;
		}
		osd_win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
		gtk_window_set_role(GTK_WINDOW(osd_win), "thunarcpp-osd");
		gtk_window_set_decorated(GTK_WINDOW(osd_win), FALSE);
		gtk_window_set_skip_taskbar_hint(GTK_WINDOW(osd_win), TRUE);
		gtk_window_set_skip_pager_hint(GTK_WINDOW(osd_win), TRUE);
		gtk_window_set_type_hint(GTK_WINDOW(osd_win), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
		gtk_window_set_keep_above(GTK_WINDOW(osd_win), TRUE);
		gtk_window_set_accept_focus(GTK_WINDOW(osd_win), FALSE);
		gtk_widget_set_app_paintable(osd_win, TRUE);
		if (GdkScreen* scr = gtk_widget_get_screen(osd_win))
			if (GdkVisual* rgba = gdk_screen_get_rgba_visual(scr)) gtk_widget_set_visual(osd_win, rgba);
		GtkWidget* lbl = gtk_label_new(nullptr);
		gchar* esc = g_markup_escape_text(msg.c_str(), -1);
		gchar* mk = g_strdup_printf("<span foreground='#ffffff' weight='bold'>%s</span>", esc);
		gtk_label_set_markup(GTK_LABEL(lbl), mk);
		g_free(esc); g_free(mk);
		gtk_widget_set_margin_start(lbl, 18); gtk_widget_set_margin_end(lbl, 18);
		gtk_widget_set_margin_top(lbl, 9); gtk_widget_set_margin_bottom(lbl, 9);
		gtk_container_add(GTK_CONTAINER(osd_win), lbl);
		g_signal_connect(osd_win, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
			double bw = gtk_widget_get_allocated_width(w), bh = gtk_widget_get_allocated_height(w), r = bh * 0.5;
			GdkScreen* scr = gtk_widget_get_screen(w);
			bool comp = (scr && gdk_screen_is_composited(scr));
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			if (comp) {
				cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
				cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
				cairo_new_sub_path(cr);
				cairo_arc(cr, bw - r, r, r, -1.5708, 0.0); cairo_arc(cr, bw - r, bh - r, r, 0.0, 1.5708);
				cairo_arc(cr, r, bh - r, r, 1.5708, 3.1416); cairo_arc(cr, r, r, r, 3.1416, 4.7124);
				cairo_close_path(cr);
			} else {
				cairo_rectangle(cr, 0.5, 0.5, bw - 1.0, bh - 1.0);
			}
			cairo_set_source_rgba(cr, 0.08, 0.11, 0.16, comp ? 0.90 : 1.0); cairo_fill_preserve(cr);
			cairo_set_source_rgba(cr, 0.45, 0.72, 1.0, 0.75); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
			return FALSE;
		})), nullptr);
		gtk_window_stick(GTK_WINDOW(osd_win));
		gtk_window_set_gravity(GTK_WINDOW(osd_win), GDK_GRAVITY_STATIC);
		g_signal_connect(osd_win, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
			if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_set_override_redirect(gw, TRUE);
		}), nullptr);
		gtk_widget_show_all(osd_win);
		int nat_w = 0, nat_h = 0;
		gtk_widget_get_preferred_width(osd_win, nullptr, &nat_w);
		gtk_widget_get_preferred_height(osd_win, nullptr, &nat_h);
		GdkRectangle mg = get_primary_monitor_rect(false);
		int pt = 0, pb = 0, pl = 0, pr = 0;
		get_desktop_panel_visible_insets(&pt, &pb, &pl, &pr);
		int uw = std::max(120, mg.width - pl - pr);
		int tx = mg.x + pl + (uw - std::max(nat_w, 120)) / 2;
		int ty = mg.y + mg.height - pb - std::max(nat_h, 36) - 24;
		g_object_set_data(G_OBJECT(osd_win), "osd_tx", GINT_TO_POINTER(tx));
		g_object_set_data(G_OBJECT(osd_win), "osd_ty", GINT_TO_POINTER(ty));
		g_signal_connect(osd_win, "map-event", G_CALLBACK((+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
			int x = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "osd_tx"));
			int y = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "osd_ty"));
			gtk_window_move(GTK_WINDOW(w), x, y);
			if (GdkWindow* gw = gtk_widget_get_window(w)) { gdk_window_move(gw, x, y); gdk_window_raise(gw); }
			return FALSE;
		})), nullptr);
		gtk_window_move(GTK_WINDOW(osd_win), tx, ty);
		osd_timer_id = g_timeout_add(1800, +[](gpointer ptr) -> gboolean {
			auto* g = static_cast<Win7DesktopGrid*>(ptr);
			g->osd_timer_id = 0;
			if (g->osd_win && GTK_IS_WIDGET(g->osd_win)) { gtk_widget_destroy(g->osd_win); g->osd_win = nullptr; }
			return G_SOURCE_REMOVE;
		}, this);
	}

	void navigate_arrow(int dx, int dy, bool extend_sel) {
		if (items.empty()) return;
		if (app && app->desktop_align == "right") dx = -dx;

		int cur_idx = -1;
		if (!last_focused_path.empty()) {
			for (size_t i = 0; i < items.size(); ++i) {
				if (items[i].path == last_focused_path) { cur_idx = static_cast<int>(i); break; }
			}
		}
		if (cur_idx < 0 && !selected.empty()) {
			for (size_t i = 0; i < items.size(); ++i) {
				if (selected.count(items[i].path)) { cur_idx = static_cast<int>(i); break; }
			}
		}
		if (cur_idx < 0) {
			selected.clear();
			selected.insert(items[0].path);
			last_focused_path = items[0].path;
			update_selection_styles();
			return;
		}

		auto [cx, cy] = cell_to_pixel(items[cur_idx].col, items[cur_idx].row);
		int best_idx = -1;
		int best_score = 1 << 30;
		for (size_t i = 0; i < items.size(); ++i) {
			if (static_cast<int>(i) == cur_idx) continue;
			auto [px, py] = cell_to_pixel(items[i].col, items[i].row);
			int vx = px - cx;
			int vy = py - cy;
			if (dx < 0 && vx >= -10) continue;
			if (dx > 0 && vx <= 10) continue;
			if (dy < 0 && vy >= -10) continue;
			if (dy > 0 && vy <= 10) continue;
			int primary = (dx != 0) ? std::abs(vx) : std::abs(vy);
			int cross = (dx != 0) ? std::abs(vy) : std::abs(vx);
			int score = primary + cross * 4 + (cross > 10 ? 500 : 0);
			if (score < best_score) {
				best_score = score;
				best_idx = static_cast<int>(i);
			}
		}
		if (best_idx >= 0) {
			if (!extend_sel) selected.clear();
			selected.insert(items[best_idx].path);
			last_focused_path = items[best_idx].path;
			update_selection_styles();
			if (scroll && GTK_IS_SCROLLED_WINDOW(scroll)) {
				auto [nx, ny] = cell_to_pixel(items[best_idx].col, items[best_idx].row);
				if (GtkAdjustment* ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll))) {
					double v = gtk_adjustment_get_value(ha), pg = gtk_adjustment_get_page_size(ha);
					if (nx < v) gtk_adjustment_set_value(ha, nx);
					else if (nx + cell_w > v + pg) gtk_adjustment_set_value(ha, nx + cell_w - pg);
				}
			}
		}
	}

	void navigate_edge(bool to_end, bool extend_sel) {
		if (items.empty()) return;
		size_t idx = to_end ? (items.size() - 1) : 0;
		if (!extend_sel) selected.clear();
		selected.insert(items[idx].path);
		last_focused_path = items[idx].path;
		update_selection_styles();
		if (scroll && GTK_IS_SCROLLED_WINDOW(scroll)) {
			auto [nx, ny] = cell_to_pixel(items[idx].col, items[idx].row);
			if (GtkAdjustment* ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll))) {
				double v = gtk_adjustment_get_value(ha), pg = gtk_adjustment_get_page_size(ha);
				if (nx < v) gtk_adjustment_set_value(ha, nx);
				else if (nx + cell_w > v + pg) gtk_adjustment_set_value(ha, nx + cell_w - pg);
			}
		}
	}

	void activate_selected() {
		if (app && app->window) pulse_window_launch_cursor(app->window);
		if (selected.empty()) return;
		std::vector<std::string> to_open;
		for (const auto& it : items) {
			if (selected.count(it.path)) to_open.push_back(it.path);
		}
		for (const auto& path : to_open) {
			if (path.rfind("unmounted://", 0) == 0) {
				mount_unmounted_desktop_uri(app, path, true);
			} else {
				std::error_code ec;
				if (path == "computer:///" || path == "trash:///" || fs::is_directory(path, ec)) open_new_window_for_path(path);
				else launch_local_file_uri(path);
			}
		}
	}

	void refresh_trash_icon_in_place();
	void reload();
};

inline Win7DesktopGrid* g_win7_desk = nullptr;

static const GtkTargetEntry win7_desk_dnd_targets[] = {
	{ const_cast<gchar*>("text/uri-list"), 0, 0 }
};

inline void win7_desk_trash_with_confirm(AppState* app, const std::vector<std::string>& paths) {
	if (!app || !app->window || paths.empty()) return;
	std::string msg = (paths.size() == 1)
		? ("Move \"" + fs::path(paths[0]).filename().string() + "\" to Trash?")
		: ("Move " + std::to_string(paths.size()) + " selected items to Trash?");
	GtkWidget* dlg = gtk_message_dialog_new(
		GTK_WINDOW(app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", msg.c_str());
	gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Move to Trash", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gint res = gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
	if (res == GTK_RESPONSE_ACCEPT) {
		perform_delete_paths(app, paths, false);
		if (g_win7_desk) g_win7_desk->reload();
	}
}

inline std::unordered_map<std::string, GdkPixbuf*>& desk_ico_cache_ref() {
	static std::unordered_map<std::string, GdkPixbuf*> c;
	return c;
}
inline void clear_desk_ico_cache() {
	for (auto& kv : desk_ico_cache_ref()) if (kv.second) g_object_unref(kv.second);
	desk_ico_cache_ref().clear();
}

inline void Win7DesktopGrid::refresh_trash_icon_in_place() {
	if (!app || !fixed || !GTK_IS_WIDGET(fixed)) return;
	bool full = false;
	std::error_code ec;
	fs::path tf = fs::path(g_get_user_data_dir()) / "Trash/files";
	if (fs::exists(tf, ec) && fs::is_directory(tf, ec)) {
		auto dit = fs::directory_iterator(tf, ec);
		full = (!ec && dit != fs::directory_iterator());
	}
	double _dpi = (app->desktop_dpi >= 48.0) ? app->desktop_dpi : 96.0;
	int ico_sz = std::clamp(static_cast<int>(app->config.icon_size * std::clamp(_dpi / 96.0, 0.75, 2.5) + 0.5), 24, 256);
	GIcon* gi = g_themed_icon_new_with_default_fallbacks(full ? "user-trash-full" : "user-trash");
	GtkIconInfo* info = gtk_icon_theme_lookup_by_gicon(gtk_icon_theme_get_default(), gi, ico_sz,
		static_cast<GtkIconLookupFlags>(GTK_ICON_LOOKUP_USE_BUILTIN | GTK_ICON_LOOKUP_FORCE_SIZE));
	GdkPixbuf* pb = info ? gtk_icon_info_load_icon(info, nullptr) : nullptr;
	if (info) g_object_unref(info);
	g_object_unref(gi);
	if (!pb) return;
	for (auto& it : items) {
		if (it.path == "trash:///" && it.event_box && GTK_IS_WIDGET(it.event_box)) {
			if (it.pixbuf) g_object_unref(it.pixbuf);
			it.pixbuf = pb;
			if (GtkWidget* vb = gtk_bin_get_child(GTK_BIN(it.event_box)); vb && GTK_IS_CONTAINER(vb)) {
				GList* ch = gtk_container_get_children(GTK_CONTAINER(vb));
				if (ch && GTK_IS_IMAGE(ch->data)) gtk_image_set_from_pixbuf(GTK_IMAGE(ch->data), pb);
				g_list_free(ch);
			}
			return;
		}
	}
	g_object_unref(pb);
}

inline void Win7DesktopGrid::reload() {
	if (!app || !fixed || !GTK_IS_WIDGET(fixed)) return;
	if (reloading || gtk_grab_get_current() != nullptr) {
		if (!pending_reload) {
			pending_reload = true;
			g_timeout_add(180, +[](gpointer) -> gboolean {
				if (!g_win7_desk) return G_SOURCE_REMOVE;
				if (g_win7_desk->reloading || gtk_grab_get_current() != nullptr) return G_SOURCE_CONTINUE;
				g_win7_desk->pending_reload = false;
				g_win7_desk->reload();
				return G_SOURCE_REMOVE;
			}, nullptr);
		}
		return;
	}
	reloading = true;
	pending_reload = false;
	uint64_t cur_gen = ++reload_gen;
	drop_active = false;
	drop_into_folder = false;
	clear_items();
	compute_grid_metrics();

	GtkIconTheme* theme = gtk_icon_theme_get_default();
	double _dpi = (app && app->desktop_dpi >= 48.0) ? app->desktop_dpi : 96.0;
	int ico_sz = std::clamp(static_cast<int>(app->config.icon_size * std::clamp(_dpi / 96.0, 0.75, 2.5) + 0.5), 24, 256);

	auto& desk_ico_cache = desk_ico_cache_ref();
	static int cached_ico_sz = 0;
	static std::string cached_theme_name;
	std::string cur_theme_name;
	if (GtkSettings* gs = gtk_settings_get_default()) {
		gchar* tn = nullptr;
		g_object_get(gs, "gtk-icon-theme-name", &tn, nullptr);
		if (tn) { cur_theme_name = tn; g_free(tn); }
	}
	if (cached_ico_sz != ico_sz || cached_theme_name != cur_theme_name) {
		for (auto& kv : desk_ico_cache) if (kv.second) g_object_unref(kv.second);
		desk_ico_cache.clear();
		cached_ico_sz = ico_sz;
		cached_theme_name = std::move(cur_theme_name);
	}
	auto load_ico = [&](GIcon* gi) -> GdkPixbuf* {
		gchar* gstr = g_icon_to_string(gi);
		std::string key = gstr ? gstr : "";
		g_free(gstr);
		if (!key.empty()) {
			if (auto cit = desk_ico_cache.find(key); cit != desk_ico_cache.end()) {
				g_object_unref(gi);
				return cit->second ? GDK_PIXBUF(g_object_ref(cit->second)) : nullptr;
			}
		}
		GdkPixbuf* pb = nullptr;
		GtkIconInfo* info = gtk_icon_theme_lookup_by_gicon(theme, gi, ico_sz,
			static_cast<GtkIconLookupFlags>(GTK_ICON_LOOKUP_USE_BUILTIN | GTK_ICON_LOOKUP_FORCE_SIZE));
		if (info) { pb = gtk_icon_info_load_icon(info, nullptr); g_object_unref(info); }
		if (pb && (gdk_pixbuf_get_width(pb) != ico_sz || gdk_pixbuf_get_height(pb) != ico_sz)) {
			GdkPixbuf* scaled = gdk_pixbuf_scale_simple(pb, ico_sz, ico_sz, GDK_INTERP_BILINEAR);
			if (scaled) { g_object_unref(pb); pb = scaled; }
		}
		g_object_unref(gi);
		if (!key.empty() && pb && desk_ico_cache.size() < 128)
			desk_ico_cache[key] = GDK_PIXBUF(g_object_ref(pb));
		return pb;
	};

	auto add_entry = [&](const std::string& path, const std::string& label, bool is_dir, GdkPixbuf* pb) {
		Win7DesktopItem it;
		it.path = path;
		it.label = label;
		it.is_dir = is_dir;
		it.pixbuf = pb;
		items.push_back(std::move(it));
	};

	if (app->desktop_show_computer) {
		add_entry("computer:///", "Computer", true, load_ico(g_themed_icon_new_with_default_fallbacks("computer")));
	}
	if (app->desktop_show_user) {
		const char* h = std::getenv("HOME");
		std::string udir = h ? h : "/";
		std::string uname = fs::path(udir).filename().string();
		if (uname.empty()) uname = "Home";
		add_entry(udir, uname, true, load_ico(g_themed_icon_new_with_default_fallbacks("user-home")));
	}
	if (app->desktop_show_trash) {
		bool full = false;
		{
			std::error_code ec;
			fs::path tf = fs::path(g_get_user_data_dir()) / "Trash/files";
			if (fs::exists(tf, ec) && fs::is_directory(tf, ec)) {
				auto dit = fs::directory_iterator(tf, ec);
				full = (!ec && dit != fs::directory_iterator());
			}
		}
		const char* tico = full ? "user-trash-full" : "user-trash";
		add_entry("trash:///", "Trash", true, load_ico(g_themed_icon_new_with_default_fallbacks(tico)));
	}
	if (app->desktop_show_mounted || app->desktop_show_unmounted) {
		GVolumeMonitor* vmon = (app && app->volume_monitor) ? app->volume_monitor : g_volume_monitor_get();
		GList* vols = g_volume_monitor_get_volumes(vmon);
		for (GList* vl = vols; vl != nullptr; vl = vl->next) {
			GVolume* vol = G_VOLUME(vl->data);
			if (is_hidden_gvolume(vol) || is_gvolume_user_hidden(vol, app && app->config.show_hidden_drives)) continue;
			GMount* mnt = g_volume_get_mount(vol);
			char* vn = g_volume_get_name(vol);
			GIcon* vi = g_volume_get_icon(vol);
			if (mnt && app->desktop_show_mounted) {
				GFile* rt = g_mount_get_root(mnt);
				char* mp = g_file_get_path(rt);
				if (mp) {
					GIcon* gi = vi ? G_ICON(g_object_ref(vi)) : g_themed_icon_new_with_default_fallbacks("drive-removable-media");
					add_entry(mp, vn ? vn : "Volume", true, load_ico(gi));
					g_free(mp);
				}
				g_object_unref(rt);
			} else if (!mnt && app->desktop_show_unmounted && g_volume_can_mount(vol)) {
				char* vid = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UUID);
				if (!vid) vid = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
				std::string key = (vid && *vid) ? vid : (vn ? vn : "Volume");
				g_free(vid);
				GIcon* gi = vi ? G_ICON(g_object_ref(vi)) : g_themed_icon_new_with_default_fallbacks("drive-harddisk");
				add_entry("unmounted://" + key, std::string(vn ? vn : "Volume") + " (Unmounted)", true, load_ico(gi));
			}
			if (mnt) g_object_unref(mnt);
			if (vi) g_object_unref(vi);
			g_free(vn);
		}
		g_list_free_full(vols, g_object_unref);
		if (!app || vmon != app->volume_monitor) g_object_unref(vmon);
	}

	if (DIR* dp = !app->desktop_dir.empty() ? opendir(app->desktop_dir.c_str()) : nullptr) {
		int dfd = dirfd(dp);
		std::string base_slash = (app->desktop_dir == "/") ? "/" : (app->desktop_dir + "/");
		struct DeskRawEntry { fs::path path; std::string fn; bool is_dir; bool is_link; };
		std::vector<DeskRawEntry> dentries;
		struct dirent* de = nullptr;
		while ((de = readdir(dp)) != nullptr && dentries.size() < 500) {
			const char* dname = de->d_name;
			if (dname[0] == '.' && (dname[1] == '\0' || (dname[1] == '.' && dname[2] == '\0'))) continue;
			if (!app->config.show_hidden && dname[0] == '.') continue;
			bool is_lnk = (de->d_type == DT_LNK);
			bool is_d = (de->d_type == DT_DIR);
			if (de->d_type != DT_DIR && de->d_type != DT_REG) {
				struct stat lst{};
				if (fstatat(dfd, dname, &lst, AT_SYMLINK_NOFOLLOW) != 0) continue;
				is_lnk = S_ISLNK(lst.st_mode);
				is_d = S_ISDIR(lst.st_mode);
				if (is_lnk) { struct stat st{}; if (fstatat(dfd, dname, &st, 0) == 0) is_d = S_ISDIR(st.st_mode); }
			}
			std::string fn(dname);
			dentries.push_back(DeskRawEntry{fs::path(base_slash + fn), std::move(fn), is_d, is_lnk});
		}
		closedir(dp);
		std::sort(dentries.begin(), dentries.end(), [](const DeskRawEntry& a, const DeskRawEntry& b) {
			if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
			return g_ascii_strcasecmp(a.fn.c_str(), b.fn.c_str()) < 0;
		});
		std::vector<std::string> thumb_jobs;
		for (const auto& de : dentries) {
			std::string fp = de.path.string();
			const std::string& fn = de.fn;
			bool is_d = de.is_dir;
			GdkPixbuf* pb = nullptr;
			if (!is_d && app->show_thumbnails) {
				std::string ext = de.path.extension().string();
				std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
				if (ext == ".svg" || ext == ".svgz" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".gif" || ext == ".webp") {
					std::error_code tec;
					std::string tp = get_freedesktop_thumb_path(fp, ico_sz > 128);
					bool fresh = !tp.empty() && fs::exists(tp, tec) && (fs::last_write_time(tp, tec) >= fs::last_write_time(de.path, tec));
					if (fresh) pb = gdk_pixbuf_new_from_file_at_scale(tp.c_str(), ico_sz, ico_sz, TRUE, nullptr);
					if (!pb) {
						std::error_code sz_ec;
						auto fsz = fs::file_size(de.path, sz_ec);
						if (!sz_ec && fsz <= (8ULL << 20) && thumb_jobs.size() < 64) {
							thumb_jobs.push_back(fp);
						}
					}
				}
			}
			if (!pb) {
				GIcon* gi = is_d ? g_themed_icon_new("folder") : create_file_gicon(fp, fn);
				pb = load_ico(gi);
			}
			if (pb && is_d && folder_color_service::enabled_ref()) {
				if (std::string fc = folder_color_service::get_color(fp); !fc.empty()) {
					if (GdkPixbuf* tpb = folder_color_service::tint_folder_pixbuf(pb, fc)) { g_object_unref(pb); pb = tpb; }
				}
			}
			if (pb && de.is_link) {
				if (GdkPixbuf* copy = apply_symlink_emblem(pb)) { g_object_unref(pb); pb = copy; }
			}
			add_entry(fp, fn, is_d, pb);
		}
		if (!thumb_jobs.empty()) {
			struct DeskThumbBatch { std::shared_ptr<bool> alive; std::vector<std::string> paths; int sz; uint64_t gen; };
			auto* batch = new DeskThumbBatch{alive, std::move(thumb_jobs), ico_sz, cur_gen};
			std::thread([batch]() {
				std::unique_ptr<DeskThumbBatch> b(batch);
				static std::mutex desk_svg_mtx;
				for (const auto& path : b->paths) {
					if (!b->alive || !*b->alive) break;
					bool is_svg = (path.size() > 4 && g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".svg") == 0) ||
					              (path.size() > 5 && g_ascii_strcasecmp(path.c_str() + path.size() - 5, ".svgz") == 0);
					std::unique_lock<std::mutex> svg_lk(desk_svg_mtx, std::defer_lock);
					if (is_svg) svg_lk.lock();
					GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), b->sz, b->sz, TRUE, nullptr);
					if (!pb) continue;
					std::string tp = get_freedesktop_thumb_path(path, b->sz > 128);
					if (!tp.empty()) {
						std::error_code tec;
						fs::create_directories(fs::path(tp).parent_path(), tec);
						std::string tmp_tp = tp + ".tmp." + std::to_string(getpid());
						if (gdk_pixbuf_save(pb, tmp_tp.c_str(), "png", nullptr, nullptr)) {
							fs::rename(tmp_tp, tp, tec);
							if (tec) fs::remove(tmp_tp, tec);
						}
					}
					struct OneRes { std::shared_ptr<bool> alive; std::string path; uint64_t gen; GdkPixbuf* pb; };
					auto* res = new OneRes{b->alive, path, b->gen, pb};
					g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
						std::unique_ptr<OneRes> h(static_cast<OneRes*>(d));
						if (h->pb && h->alive && *h->alive && g_win7_desk && !g_win7_desk->reloading && g_win7_desk->reload_gen == h->gen) {
							for (auto& it : g_win7_desk->items) {
								if (it.path == h->path && it.event_box && GTK_IS_WIDGET(it.event_box)) {
									if (it.pixbuf) g_object_unref(it.pixbuf);
									it.pixbuf = GDK_PIXBUF(g_object_ref(h->pb));
									if (GtkWidget* vb = gtk_bin_get_child(GTK_BIN(it.event_box)); vb && GTK_IS_CONTAINER(vb)) {
										GList* ch = gtk_container_get_children(GTK_CONTAINER(vb));
										if (ch && GTK_IS_IMAGE(ch->data)) gtk_image_set_from_pixbuf(GTK_IMAGE(ch->data), h->pb);
										g_list_free(ch);
									}
									break;
								}
							}
						}
						if (h->pb) g_object_unref(h->pb);
						return G_SOURCE_REMOVE;
					}, res);
				}
			}).detach();
		}
	}

	auto saved = load_saved_coords();
	if (!saved.empty() && app) app->desktop_manual_sort = true;
	auto cell_key = [](int c, int r) -> uint64_t {
		return (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 32) | static_cast<uint32_t>(r);
	};
	std::unordered_set<uint64_t> occupied;
	for (auto& it : items) {
		auto sit = saved.find(it.path);
		if (sit != saved.end()) {
			int c = sit->second.first;
			int r = std::min(sit->second.second, max_rows - 1);
			if (!occupied.count(cell_key(c, r))) {
				it.col = c;
				it.row = r;
				occupied.insert(cell_key(c, r));
			}
		}
	}
	for (auto& it : items) {
		if (it.col < 0 || it.row < 0) {
			auto [fc, fr] = next_free_cell(occupied);
			it.col = fc;
			it.row = fr;
			occupied.insert(cell_key(fc, fr));
		}
	}
	save_coords();

	int max_col_used = 0;
	for (auto& it : items) {
		max_col_used = std::max(max_col_used, it.col);
		GtkWidget* ebox = gtk_event_box_new();
		gtk_event_box_set_visible_window(GTK_EVENT_BOX(ebox), TRUE);
		gtk_widget_set_size_request(ebox, cell_w - 6, cell_h - 6);
		gtk_widget_set_tooltip_text(ebox, it.label.c_str());
		gtk_style_context_add_class(gtk_widget_get_style_context(ebox), "win7-desk-item");

		GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		gtk_container_set_border_width(GTK_CONTAINER(vbox), 4);
		GtkWidget* img = it.pixbuf ? gtk_image_new_from_pixbuf(it.pixbuf) : gtk_image_new_from_icon_name("text-x-generic", GTK_ICON_SIZE_DIALOG);
		gtk_widget_set_size_request(img, ico_sz, ico_sz);

		std::string disp_lbl = make_icon_label(it.label, cell_w - 10);
		GtkWidget* lbl = gtk_label_new(disp_lbl.c_str());
		gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
		gtk_label_set_line_wrap_mode(GTK_LABEL(lbl), PANGO_WRAP_WORD_CHAR);
		gtk_label_set_lines(GTK_LABEL(lbl), 4);
		gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
		gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
		gtk_label_set_xalign(GTK_LABEL(lbl), 0.5f);
		gtk_label_set_yalign(GTK_LABEL(lbl), 0.0f);
		gtk_label_set_max_width_chars(GTK_LABEL(lbl), std::max(8, (cell_w - 14) / 7));
		gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
		gtk_widget_set_valign(lbl, GTK_ALIGN_START);

		gtk_box_pack_start(GTK_BOX(vbox), img, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), lbl, FALSE, FALSE, 0);
		gtk_container_add(GTK_CONTAINER(ebox), vbox);

		g_object_set_data_full(G_OBJECT(ebox), "item_path", g_strdup(it.path.c_str()), g_free);
		gtk_widget_add_events(ebox, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
		g_signal_connect(ebox, "enter-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventCrossing*, gpointer d) -> gboolean {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			if (!grid || !grid->app || !grid->app->config.single_click_to_open) return FALSE;
			gtk_style_context_add_class(gtk_widget_get_style_context(w), "win7-desk-hover-link");
			if (GdkWindow* gw = gtk_widget_get_window(w)) {
				if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "pointer")) { gdk_window_set_cursor(gw, cur); g_object_unref(cur); }
			}
			const char* pstr = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "item_path"));
			grid->hover_target_path = pstr ? pstr : "";
			if (grid->hover_select_tid != 0) g_source_remove(grid->hover_select_tid);
			grid->hover_select_tid = g_timeout_add(220, +[](gpointer ptr) -> gboolean {
				auto* g = static_cast<Win7DesktopGrid*>(ptr);
				g->hover_select_tid = 0;
				if (!g->hover_target_path.empty() && g->app && g->app->config.single_click_to_open) {
					GdkModifierType mods = static_cast<GdkModifierType>(0);
					gtk_get_current_event_state(&mods);
					if ((mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == 0) {
						g->selected.clear();
						g->selected.insert(g->hover_target_path);
						g->last_focused_path = g->hover_target_path;
						g->update_selection_styles();
					}
				}
				return G_SOURCE_REMOVE;
			}, grid);
			return FALSE;
		}), this);
		g_signal_connect(ebox, "leave-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventCrossing*, gpointer d) -> gboolean {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			gtk_style_context_remove_class(gtk_widget_get_style_context(w), "win7-desk-hover-link");
			if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_set_cursor(gw, nullptr);
			if (grid && grid->hover_select_tid != 0) { g_source_remove(grid->hover_select_tid); grid->hover_select_tid = 0; }
			return FALSE;
		}), this);

		g_signal_connect(ebox, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "item_path"));
			if (!p) return FALSE;
			std::string path(p);

			auto cancel_desk_slow_ren = [&]() {
				if (grid->app && grid->app->slow_rename_timer != 0) {
					g_source_remove(grid->app->slow_rename_timer);
					grid->app->slow_rename_timer = 0;
					grid->app->slow_rename_path.clear();
				}
			};
			if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
				cancel_desk_slow_ren();
				if (grid->app && grid->app->window) pulse_window_launch_cursor(grid->app->window, 750);
				if (grid->fixed) pulse_window_launch_cursor(grid->fixed, 750);
				if (path.rfind("unmounted://", 0) == 0) {
					mount_unmounted_desktop_uri(grid->app, path, true);
				} else {
					std::error_code ec;
					if (path == "computer:///" || path == "trash:///" || fs::is_directory(path, ec)) open_new_window_for_path(path);
					else launch_local_file_uri(path);
				}
				return TRUE;
			}
			if (ev->type == GDK_BUTTON_PRESS) {
				if (grid->app && grid->app->window) gtk_window_present(GTK_WINDOW(grid->app->window));
				if (grid->fixed) gtk_widget_grab_focus(grid->fixed);
				bool ctrl = (ev->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
				if (ev->button == 1) {
					bool was_sole_sel = (!ctrl && grid->selected.size() == 1 && grid->selected.count(path) == 1);
					cancel_desk_slow_ren();
					g_object_set_data(G_OBJECT(w), "pending_single_sel", GINT_TO_POINTER((!ctrl && grid->selected.count(path) && grid->selected.size() > 1) ? 1 : 0));
					if (was_sole_sel && grid->app && fs::path(path).parent_path().string() == grid->app->desktop_dir) {
						grid->app->slow_rename_path = path;
						grid->app->slow_rename_timer = g_timeout_add(550, +[](gpointer ad) -> gboolean {
							auto* a = static_cast<AppState*>(ad);
							a->slow_rename_timer = 0;
							std::string target = std::move(a->slow_rename_path);
							a->slow_rename_path.clear();
							if (a->window && !target.empty() && g_win7_desk && g_win7_desk->selected.size() == 1 && g_win7_desk->selected.count(target)) {
								show_rename_dialog(a, target);
							}
							return G_SOURCE_REMOVE;
						}, grid->app);
					}
					if (ctrl) {
						if (grid->selected.count(path)) grid->selected.erase(path);
						else grid->selected.insert(path);
					} else if (!grid->selected.count(path)) {
						grid->selected.clear();
						grid->selected.insert(path);
					}
					grid->last_focused_path = path;
					grid->update_selection_styles();
					return FALSE;
				}
				if (ev->button == 3) {
					grid->last_focused_path = path;
					if (!grid->selected.count(path)) {
						grid->selected.clear();
						grid->selected.insert(path);
						grid->update_selection_styles();
					}
					std::vector<std::string> sel(grid->selected.begin(), grid->selected.end());
					g_object_ref(w);
					show_context_menu(grid->app, ev, sel, false);
					g_object_unref(w);
					return TRUE;
				}
			}
			return FALSE;
		})), this);

		g_signal_connect(ebox, "button-release-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			if (ev->button == 1 && grid->rb_active) {
				grid->rb_active = false;
				gtk_widget_queue_draw(grid->fixed);
				return TRUE;
			}
			if (ev->button == 1 && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "pending_single_sel")) == 1) {
				g_object_set_data(G_OBJECT(w), "pending_single_sel", GINT_TO_POINTER(0));
				const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "item_path"));
				if (p) { grid->selected.clear(); grid->selected.insert(p); grid->update_selection_styles(); }
			}
			if (ev->button == 1 && ((ev->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == 0) &&
			    grid->app && grid->app->config.single_click_to_open) {
				grid->activate_selected();
				return TRUE;
			}
			return FALSE;
		})), this);
		g_signal_connect(ebox, "motion-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			if (!grid->rb_active) {
				g_object_set_data(G_OBJECT(w), "pending_single_sel", GINT_TO_POINTER(0));
				return FALSE;
			}
			gint fx = 0, fy = 0;
			gtk_widget_translate_coordinates(w, grid->fixed, static_cast<gint>(ev->x), static_cast<gint>(ev->y), &fx, &fy);
			GdkEventMotion fwd = *ev;
			fwd.x = fx; fwd.y = fy;
			gboolean ret = FALSE;
			g_signal_emit_by_name(grid->fixed, "motion-notify-event", &fwd, &ret);
			return TRUE;
		})), this);
		gtk_drag_source_set(ebox, GDK_BUTTON1_MASK, win7_desk_dnd_targets, 1, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
		if (it.pixbuf) gtk_drag_source_set_icon_pixbuf(ebox, it.pixbuf);
		g_signal_connect(ebox, "drag-begin", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gpointer d) {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			if (grid->app && grid->app->slow_rename_timer != 0) {
				g_source_remove(grid->app->slow_rename_timer);
				grid->app->slow_rename_timer = 0;
				grid->app->slow_rename_path.clear();
			}
			const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "item_path"));
			size_t cnt = (p && grid->selected.count(p)) ? grid->selected.size() : 1;
			if (cnt > 1) {
				cairo_surface_t* surf = x11_create_drag_badge_surface(cnt);
				gtk_drag_set_icon_surface(ctx, surf);
				cairo_surface_destroy(surf);
			}
		})), this);
		g_signal_connect(ebox, "drag-data-get", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, GtkSelectionData* sel_data, guint, guint, gpointer d) {
			auto* grid = static_cast<Win7DesktopGrid*>(d);
			const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "item_path"));
			std::vector<std::string> to_drag(grid->selected.begin(), grid->selected.end());
			if (p && !grid->selected.count(p)) to_drag = {p};
			std::vector<gchar*> uris;
			for (const auto& s : to_drag) {
				if (s.rfind("trash://", 0) == 0 || s.rfind("unmounted://", 0) == 0) uris.push_back(g_strdup(s.c_str()));
				else if (gchar* u = g_filename_to_uri(s.c_str(), nullptr, nullptr)) uris.push_back(u);
			}
			uris.push_back(nullptr);
			gtk_selection_data_set_uris(sel_data, uris.data());
			for (gchar* u : uris) g_free(u);
		})), this);

		auto [px, py] = cell_to_pixel(it.col, it.row);
		gtk_fixed_put(GTK_FIXED(fixed), ebox, px, py);
		it.event_box = ebox;
	}

	{
		std::unordered_set<std::string> valid_paths;
		for (const auto& it : items) valid_paths.insert(it.path);
		for (auto sit = selected.begin(); sit != selected.end(); ) {
			if (!valid_paths.count(*sit)) sit = selected.erase(sit);
			else ++sit;
		}
	}
	update_selection_styles();
	gtk_widget_set_size_request(fixed, pad_x * 2 + (max_col_used + 1) * cell_w, pad_y * 2 + max_rows * cell_h);
	gtk_widget_show_all(fixed);
	reloading = false;
	malloc_trim(0);
	if (pending_reload) {
		pending_reload = false;
		g_idle_add(+[](gpointer) -> gboolean {
			if (g_win7_desk) g_win7_desk->reload();
			return G_SOURCE_REMOVE;
		}, nullptr);
	}
}

inline GtkWidget* create_win7_desktop_widget(AppState* app) {
	auto* grid = new Win7DesktopGrid();
	grid->app = app;
	g_win7_desk = grid;

	grid->scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_style_context_add_class(gtk_widget_get_style_context(grid->scroll), "tpp-desk-scroll");
	gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(grid->scroll), GTK_SHADOW_NONE);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(grid->scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
	{
		GtkCssProvider* sc_css = gtk_css_provider_new();
		gtk_css_provider_load_from_data(sc_css,
			"scrolledwindow, undershoot, overshoot, junction { background: none; background-image: none; border: none; box-shadow: none; }",
			-1, nullptr);
		gtk_style_context_add_provider(gtk_widget_get_style_context(grid->scroll),
			GTK_STYLE_PROVIDER(sc_css), GTK_STYLE_PROVIDER_PRIORITY_USER + 10);
		g_object_unref(sc_css);
	}

	grid->fixed = gtk_fixed_new();
	gtk_widget_set_has_window(grid->fixed, TRUE);
	g_signal_connect(grid->fixed, "map-event", G_CALLBACK(+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean { gtk_widget_grab_focus(w); return FALSE; }), nullptr);
	g_signal_connect(grid->fixed, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
		if (GdkWindow* gw = gtk_widget_get_window(w)) {
			if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "left_ptr")) {
				gdk_window_set_cursor(gw, cur);
				g_object_unref(cur);
			}
		}
	}), nullptr);
	gtk_widget_set_can_focus(grid->fixed, TRUE);
	gtk_widget_set_app_paintable(grid->fixed, TRUE);
	gtk_widget_add_events(grid->fixed, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
	gtk_container_add(GTK_CONTAINER(grid->scroll), grid->fixed);
	gtk_widget_add_events(grid->scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	gtk_widget_add_events(grid->fixed, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	auto on_desk_scroll = +[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
		if (!(ev->state & GDK_CONTROL_MASK)) return FALSE;
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (!g || !g->app) return FALSE;
		int step = 0;
		if (ev->direction == GDK_SCROLL_UP) step = 16;
		else if (ev->direction == GDK_SCROLL_DOWN) step = -16;
		else if (ev->direction == GDK_SCROLL_SMOOTH) {
			if (ev->delta_y <= -0.25) step = 16;
			else if (ev->delta_y >= 0.25) step = -16;
		}
		if (step == 0) return FALSE;
		static guint64 last_zoom_us = 0;
		guint64 now_us = g_get_monotonic_time();
		if (now_us - last_zoom_us < 120000ULL) return TRUE;
		last_zoom_us = now_us;
		change_zoom(g->app, step);
		return TRUE;
	};
	g_signal_connect(grid->scroll, "scroll-event", G_CALLBACK(on_desk_scroll), grid);
	g_signal_connect(grid->fixed, "scroll-event", G_CALLBACK(on_desk_scroll), grid);

	g_signal_connect(grid->fixed, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		AppState* a = g->app;
		int width = gtk_widget_get_allocated_width(w);
		int height = gtk_widget_get_allocated_height(w);
		if (width <= 0 || height <= 0) return FALSE;
		int scr_w = width, scr_h = height;
		if (a && a->window) {
			int ww = gtk_widget_get_allocated_width(a->window);
			int wh = gtk_widget_get_allocated_height(a->window);
			if (ww > 100 && wh > 100) { scr_w = ww; scr_h = wh; }
		}

		cairo_save(cr);
		GdkRGBA bg_rgba{0.11, 0.14, 0.19, 1.0};
		if (a && a->desktop_wp_mode != "none" && !a->desktop_bg_color.empty())
			gdk_rgba_parse(&bg_rgba, a->desktop_bg_color.c_str());
		cairo_set_source_rgb(cr, bg_rgba.red, bg_rgba.green, bg_rgba.blue);
		cairo_paint(cr);

		static std::string last_mode, last_wp_path;
		if (a && a->desktop_wp_mode != "none" && a->desktop_wp_mode != "color" &&
		    (!a->desktop_wallpaper.empty() || a->desktop_wp_raw || a->desktop_wp_scaled)) {
			if (!a->desktop_wp_scaled || a->desktop_wp_w != scr_w || a->desktop_wp_h != scr_h || last_mode != a->desktop_wp_mode || last_wp_path != a->desktop_wallpaper) {
				if (a->desktop_wp_scaled) { g_object_unref(a->desktop_wp_scaled); a->desktop_wp_scaled = nullptr; }
				if (!a->desktop_wp_raw && !a->desktop_wallpaper.empty()) {
					int max_w = std::max(1920, scr_w), max_h = std::max(1080, scr_h);
					gint iw = 0, ih = 0;
					if (gdk_pixbuf_get_file_info(a->desktop_wallpaper.c_str(), &iw, &ih) && (iw > max_w || ih > max_h))
						a->desktop_wp_raw = gdk_pixbuf_new_from_file_at_scale(a->desktop_wallpaper.c_str(), max_w, max_h, TRUE, nullptr);
					else
						a->desktop_wp_raw = gdk_pixbuf_new_from_file(a->desktop_wallpaper.c_str(), nullptr);
				}
				if (a->desktop_wp_raw) {
					int sw = std::max(1, gdk_pixbuf_get_width(a->desktop_wp_raw));
					int sh = std::max(1, gdk_pixbuf_get_height(a->desktop_wp_raw));
					if (a->desktop_wp_mode == "center") {
						a->desktop_wp_scaled = GDK_PIXBUF(g_object_ref(a->desktop_wp_raw));
					} else if (a->desktop_wp_mode == "stretch") {
						a->desktop_wp_scaled = gdk_pixbuf_scale_simple(a->desktop_wp_raw, scr_w, scr_h, GDK_INTERP_BILINEAR);
					} else {
						double sc = std::min(static_cast<double>(scr_w) / sw, static_cast<double>(scr_h) / sh);
						int nw = std::max(1, static_cast<int>(sw * sc + 0.5));
						int nh = std::max(1, static_cast<int>(sh * sc + 0.5));
						a->desktop_wp_scaled = gdk_pixbuf_scale_simple(a->desktop_wp_raw, nw, nh, GDK_INTERP_BILINEAR);
					}
					g_object_unref(a->desktop_wp_raw);
					a->desktop_wp_raw = nullptr;
					malloc_trim(0);
				}
				a->desktop_wp_w = scr_w;
				a->desktop_wp_h = scr_h;
				last_mode = a->desktop_wp_mode;
				last_wp_path = a->desktop_wallpaper;
			}
			if (a->desktop_wp_scaled) {
				int pw = gdk_pixbuf_get_width(a->desktop_wp_scaled);
				int ph = gdk_pixbuf_get_height(a->desktop_wp_scaled);
				GdkDisplay* gd = gdk_display_get_default();
				int n_mon = gd ? gdk_display_get_n_monitors(gd) : 0;
				if (n_mon > 1) {
					for (int mi = 0; mi < n_mon; ++mi) {
						GdkMonitor* mon = gdk_display_get_monitor(gd, mi);
						GdkRectangle mr{};
						if (mon) gdk_monitor_get_geometry(mon, &mr);
						if (mr.width <= 0 || mr.height <= 0) continue;
						cairo_save(cr);
						cairo_rectangle(cr, mr.x, mr.y, mr.width, mr.height);
						cairo_clip(cr);
						double sc = (a->desktop_wp_mode == "center") ? 1.0
						          : std::min(static_cast<double>(mr.width) / pw, static_cast<double>(mr.height) / ph);
						double dw = pw * sc, dh = ph * sc;
						cairo_translate(cr, mr.x + (mr.width - dw) * 0.5, mr.y + (mr.height - dh) * 0.5);
						cairo_scale(cr, sc, sc);
						gdk_cairo_set_source_pixbuf(cr, a->desktop_wp_scaled, 0, 0);
						cairo_paint(cr);
						cairo_restore(cr);
					}
				} else {
					gdk_cairo_set_source_pixbuf(cr, a->desktop_wp_scaled, (scr_w - pw) / 2, (scr_h - ph) / 2);
					cairo_paint(cr);
				}
			}
		}

		if (g->drop_active && g->drop_col >= 0 && g->drop_row >= 0) {
			int max_cols = std::max(1, (width - g->pad_x * 2) / g->cell_w);
			cairo_set_line_width(cr, 1.0);
			for (int c = 0; c < max_cols; ++c) {
				for (int r = 0; r < g->max_rows; ++r) {
					auto [cx, cy] = g->cell_to_pixel(c, r);
					cairo_rectangle(cr, cx + 1.5, cy + 1.5, g->cell_w - 9.0, g->cell_h - 9.0);
					cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.10);
					cairo_stroke(cr);
				}
			}
			auto [gx, gy] = g->cell_to_pixel(g->drop_col, g->drop_row);
			cairo_rectangle(cr, gx + 1.5, gy + 1.5, g->cell_w - 9.0, g->cell_h - 9.0);
			if (g->drop_into_folder) {
				cairo_set_source_rgba(cr, 0.18, 0.78, 0.52, 0.30);
				cairo_fill_preserve(cr);
				cairo_set_source_rgba(cr, 0.30, 0.95, 0.68, 0.98);
			} else {
				cairo_set_source_rgba(cr, 0.25, 0.65, 1.0, 0.28);
				cairo_fill_preserve(cr);
				cairo_set_source_rgba(cr, 0.50, 0.85, 1.0, 0.98);
			}
			cairo_set_line_width(cr, 2.0);
			cairo_stroke(cr);
		}

		if (g->rb_active) {
			double rx = std::min(g->rb_x0, g->rb_x1);
			double ry = std::min(g->rb_y0, g->rb_y1);
			double rw = std::abs(g->rb_x1 - g->rb_x0);
			double rh = std::abs(g->rb_y1 - g->rb_y0);
			if (rw > 2.0 || rh > 2.0) {
				cairo_rectangle(cr, rx + 0.5, ry + 0.5, rw, rh);
				cairo_set_source_rgba(cr, 0.20, 0.55, 0.95, 0.22);
				cairo_fill_preserve(cr);
				cairo_set_source_rgba(cr, 0.35, 0.72, 1.0, 0.90);
				cairo_set_line_width(cr, 1.0);
				cairo_stroke(cr);
			}
		}

		if (g->is_safe_mode()) {
			int pt = 0, pb = 0, pl = 0, pr = 0;
			get_desktop_panel_insets(&pt, &pb, &pl, &pr);
			const char* wm_txt = "Safe Mode";
			cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
			cairo_set_font_size(cr, 13.0);
			cairo_text_extents_t ext{};
			cairo_text_extents(cr, wm_txt, &ext);
			double tx = scr_w - pr - ext.width - 18.0;
			double ty = scr_h - pb - 16.0;
			cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.65);
			cairo_move_to(cr, tx + 1.0, ty + 1.0);
			cairo_show_text(cr, wm_txt);
			cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.78);
			cairo_move_to(cr, tx, ty);
			cairo_show_text(cr, wm_txt);
		}
		cairo_restore(cr);
		return FALSE;
	})), grid);

	g_signal_connect(grid->fixed, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		if (gtk_get_event_widget(reinterpret_cast<GdkEvent*>(ev)) != w) return FALSE;
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
			gtk_widget_grab_focus(w);
			g->selected.clear();
			g->last_focused_path.clear();
			g->update_selection_styles();
			g->rb_active = true;
			g->rb_x0 = g->rb_x1 = ev->x;
			g->rb_y0 = g->rb_y1 = ev->y;
			gtk_widget_queue_draw(w);
			return TRUE;
		}
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
			g->selected.clear();
			g->update_selection_styles();
			show_context_menu(g->app, ev, {g->app->desktop_dir}, true);
			return TRUE;
		}
		return FALSE;
	})), grid);

	g_signal_connect(grid->fixed, "motion-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (!g->rb_active) return FALSE;
		if ((ev->state & GDK_BUTTON1_MASK) == 0) {
			g->rb_active = false;
			gtk_widget_queue_draw(w);
			return FALSE;
		}
		g->rb_x1 = ev->x;
		g->rb_y1 = ev->y;
		GdkRectangle rbox{
			static_cast<int>(std::min(g->rb_x0, g->rb_x1)),
			static_cast<int>(std::min(g->rb_y0, g->rb_y1)),
			std::max(1, static_cast<int>(std::abs(g->rb_x1 - g->rb_x0))),
			std::max(1, static_cast<int>(std::abs(g->rb_y1 - g->rb_y0)))
		};
		g->selected.clear();
		for (const auto& it : g->items) {
			auto [ix, iy] = g->cell_to_pixel(it.col, it.row);
			GdkRectangle ir{ix, iy, g->cell_w - 6, g->cell_h - 6};
			if (gdk_rectangle_intersect(&rbox, &ir, nullptr)) g->selected.insert(it.path);
		}
		g->update_selection_styles();
		gtk_widget_queue_draw(w);
		return TRUE;
	})), grid);

	g_signal_connect(grid->fixed, "button-release-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (ev->button == 1 && g->rb_active) {
			g->rb_active = false;
			gtk_widget_queue_draw(w);
			return TRUE;
		}
		return FALSE;
	})), grid);

	gtk_drag_dest_set(grid->fixed, GTK_DEST_DEFAULT_DROP, win7_desk_dnd_targets, 1, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));

	g_signal_connect(grid->fixed, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint x, gint y, guint time, gpointer d) -> gboolean {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		auto [c, r] = g->pixel_to_cell(x, y);
		int hit = g->find_item_at_cell(c, r);
		bool into_folder = false;
		if (hit >= 0) {
			const auto& target_item = g->items[hit];
			if (target_item.is_dir && target_item.path != "/" && target_item.path != "computer:///" &&
			    target_item.path != g->app->desktop_dir && target_item.path.rfind("unmounted://", 0) != 0 &&
			    !g->selected.count(target_item.path)) {
				into_folder = true;
			}
		}
		if (!g->drop_active || g->drop_col != c || g->drop_row != r || g->drop_into_folder != into_folder) {
			g->drop_active = true;
			g->drop_col = c;
			g->drop_row = r;
			g->drop_into_folder = into_folder;
			gtk_widget_queue_draw(w);
		}
		GdkDragAction sug = gdk_drag_context_get_suggested_action(ctx);
		gdk_drag_status(ctx, (sug == GDK_ACTION_COPY) ? GDK_ACTION_COPY : GDK_ACTION_MOVE, time);
		return TRUE;
	})), grid);

	g_signal_connect(grid->fixed, "drag-leave", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, guint, gpointer d) {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (g->drop_active) {
			g->drop_active = false;
			gtk_widget_queue_draw(w);
		}
	})), grid);

	g_signal_connect(grid->fixed, "drag-data-received", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint x, gint y, GtkSelectionData* sel_data, guint, guint time, gpointer d) {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		g->drop_active = false;
		gtk_widget_queue_draw(w);

		gchar** uris = gtk_selection_data_get_uris(sel_data);
		if (!uris) { gtk_drag_finish(ctx, FALSE, FALSE, time); return; }

		auto [drop_c, drop_r] = g->pixel_to_cell(x, y);
		int hit_idx = g->find_item_at_cell(drop_c, drop_r);

		std::unordered_set<std::string> desk_set;
		for (const auto& it : g->items) desk_set.insert(it.path);

		std::vector<std::string> paths, arc_uris;
		bool all_on_desktop = true;
		bool all_real_files = true;
		for (int i = 0; uris[i] != nullptr; ++i) {
			std::string u(uris[i]);
			if (u.rfind("archive://", 0) == 0) { arc_uris.push_back(std::move(u)); continue; }
			std::string p;
			if (u.rfind("trash://", 0) == 0 || u.rfind("unmounted://", 0) == 0) p = u;
			else if (gchar* lp = g_filename_from_uri(uris[i], nullptr, nullptr)) { p = lp; g_free(lp); }
			if (p.empty()) continue;
			if (!desk_set.count(p)) all_on_desktop = false;
			if (fs::path(p).parent_path().string() != g->app->desktop_dir) all_real_files = false;
			paths.push_back(std::move(p));
		}
		g_strfreev(uris);
		if (!arc_uris.empty() && g->app && !g->app->desktop_dir.empty()) {
			std::string arc_dest = g->app->desktop_dir;
			if (hit_idx >= 0) {
				const auto& tgt = g->items[hit_idx];
				if (tgt.is_dir && tgt.path != "/" && tgt.path != "trash:///" && tgt.path != "computer:///" && tgt.path.rfind("unmounted://", 0) != 0)
					arc_dest = tgt.path;
			}
			paste_archive_uris_async(g->app, std::move(arc_uris), arc_dest);
			if (paths.empty()) { gtk_drag_finish(ctx, TRUE, FALSE, time); return; }
		}
		if (paths.empty()) { gtk_drag_finish(ctx, FALSE, FALSE, time); return; }

		if (hit_idx >= 0) {
			const auto& target = g->items[hit_idx];
			bool is_self = false;
			for (const auto& sp : paths) {
				if (sp == target.path || target.path.rfind(sp + "/", 0) == 0) { is_self = true; break; }
			}
			if (!is_self && target.is_dir && target.path != "/" && target.path != "computer:///" && target.path.rfind("unmounted://", 0) != 0) {
				if (target.path == "trash:///" && all_real_files) {
					struct TrashReq { AppState* app; GtkWidget* win; std::vector<std::string> p; };
					auto* tr = new TrashReq{g->app, g->app ? g->app->window : nullptr, std::move(paths)};
					if (tr->win) g_object_add_weak_pointer(G_OBJECT(tr->win), reinterpret_cast<gpointer*>(&tr->win));
					g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer ptr) -> gboolean {
						auto* h = static_cast<TrashReq*>(ptr);
						if (h->win && h->app && h->app->window == h->win) win7_desk_trash_with_confirm(h->app, h->p);
						return G_SOURCE_REMOVE;
					}, tr, +[](gpointer ptr) {
						auto* h = static_cast<TrashReq*>(ptr);
						if (h->win) g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
						delete h;
					});
					gtk_drag_finish(ctx, TRUE, FALSE, time);
					return;
				}
				if (target.path != "trash:///") {
					bool is_copy = (gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
					g->app->transfer_mgr.enqueue(GTK_WINDOW(g->app->window), paths, target.path, !is_copy);
					gtk_drag_finish(ctx, TRUE, FALSE, time);
					return;
				}
			}
		}

		if (all_on_desktop) {
			if (g->lock_icons) {
				g->show_osd("Desktop icons are locked");
				gtk_drag_finish(ctx, FALSE, FALSE, time);
				return;
			}
			auto cell_key = [](int c, int r) -> uint64_t {
				return (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 32) | static_cast<uint32_t>(r);
			};
			if (paths.size() == 1 && hit_idx >= 0 && g->items[hit_idx].path != paths[0]) {
				for (auto& it : g->items) {
					if (it.path == paths[0]) {
						std::swap(it.col, g->items[hit_idx].col);
						std::swap(it.row, g->items[hit_idx].row);
						break;
					}
				}
			} else {
				std::unordered_set<std::string> moving(paths.begin(), paths.end());
				std::unordered_set<uint64_t> occ;
				for (const auto& it : g->items) {
					if (!moving.count(it.path)) occ.insert(cell_key(it.col, it.row));
				}
				int cur_c = drop_c, cur_r = drop_r;
				for (auto& it : g->items) {
					if (!moving.count(it.path)) continue;
					int max_c = g->compute_max_cols();
					size_t guard = 0;
					while (occ.count(cell_key(cur_c, cur_r)) && guard++ < 4096) {
						if (++cur_r >= g->max_rows) { cur_r = 0; cur_c = (cur_c + 1) % std::max(1, max_c); }
					}
					it.col = cur_c;
					it.row = cur_r;
					occ.insert(cell_key(cur_c, cur_r));
				}
			}
			if (g->app) g->app->desktop_manual_sort = true;
			g->save_coords();
			g->reposition_all_widgets();
			gtk_drag_finish(ctx, TRUE, FALSE, time);
			return;
		}

		bool is_copy = (gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
		g->app->transfer_mgr.enqueue(GTK_WINDOW(g->app->window), paths, g->app->desktop_dir, !is_copy);
		gtk_drag_finish(ctx, TRUE, FALSE, time);
	})), grid);

	g_signal_connect(grid->scroll, "size-allocate", G_CALLBACK((+[](GtkWidget*, GdkRectangle* alloc, gpointer d) {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		int dim_sig = (alloc ? ((alloc->width << 16) ^ alloc->height) : 0);
		if (!alloc || alloc->height <= 100 || dim_sig == g->last_alloc_h) return;
		g->last_alloc_h = dim_sig;
		if (g->resize_idle_id == 0) {
			g->resize_idle_id = g_idle_add(+[](gpointer ptr) -> gboolean {
				auto* gr = static_cast<Win7DesktopGrid*>(ptr);
				gr->resize_idle_id = 0;
				gr->reposition_all_widgets();
				return G_SOURCE_REMOVE;
			}, g);
		}
	})), grid);

	g_signal_connect(grid->scroll, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		auto* g = static_cast<Win7DesktopGrid*>(d);
		if (g->alive) *g->alive = false;
		Win7DesktopGrid::flush_grid_coords_disk();
		if (g->resize_idle_id != 0) { g_source_remove(g->resize_idle_id); g->resize_idle_id = 0; }
		if (g->osd_timer_id != 0) { g_source_remove(g->osd_timer_id); g->osd_timer_id = 0; }
		if (g->hover_select_tid != 0) { g_source_remove(g->hover_select_tid); g->hover_select_tid = 0; }
		if (g->osd_win && GTK_IS_WIDGET(g->osd_win)) { gtk_widget_destroy(g->osd_win); g->osd_win = nullptr; }
		for (auto& it : g->items) { if (it.pixbuf) { g_object_unref(it.pixbuf); it.pixbuf = nullptr; } }
		clear_desk_ico_cache();
		g->app = nullptr;
		if (g_win7_desk == g) g_win7_desk = nullptr;
		delete g;
	})), grid);

	return grid->scroll;
}

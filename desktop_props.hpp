#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <vector>
#include <string>
#include <sstream>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include "app_state.hpp"
#include "win7_theme.hpp"

namespace fs = std::filesystem;

void set_desktop_wallpaper_live(AppState* app, const std::string& img_path);
void set_desktop_wallpaper_mode_live(AppState* app, const std::string& mode);
void load_desktop_prefs(AppState* app);
void persist_desktop_prefs_and_refresh(AppState* app);

struct XrandrOutputInfo {
	std::string name;
	std::string current_mode;
	std::vector<std::string> modes;
};

inline std::vector<XrandrOutputInfo> query_xrandr_outputs() {
	std::vector<XrandrOutputInfo> out_list;
	gchar* stdout_buf = nullptr;
	gchar* argv[] = { const_cast<gchar*>("xrandr"), const_cast<gchar*>("--query"), nullptr };
	if (!g_spawn_sync(nullptr, argv, nullptr,
	                  static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
	                  nullptr, nullptr, &stdout_buf, nullptr, nullptr, nullptr) || !stdout_buf) {
		g_free(stdout_buf);
		return out_list;
	}

	std::istringstream all_lines(stdout_buf);
	g_free(stdout_buf);
	std::string line;
	XrandrOutputInfo* cur = nullptr;
	while (std::getline(all_lines, line)) {
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
		if (line.empty()) continue;

		if (line[0] != ' ' && line[0] != '\t') {
			size_t sp = line.find(' ');
			if (sp != std::string::npos && line.find(" connected", sp) != std::string::npos) {
				out_list.push_back({line.substr(0, sp), "", {}});
				cur = &out_list.back();
			} else {
				cur = nullptr;
			}
		} else if (cur) {
			std::istringstream iss(line);
			std::string mode_str;
			iss >> mode_str;
			if (mode_str.find('x') != std::string::npos) {
				if (std::find(cur->modes.begin(), cur->modes.end(), mode_str) == cur->modes.end()) {
					cur->modes.push_back(mode_str);
				}
				if (line.find('*') != std::string::npos) {
					cur->current_mode = mode_str;
				}
			}
		}
	}
	return out_list;
}

inline int query_current_dpi() {
	GdkScreen* scr = gdk_screen_get_default();
	if (scr) {
		double r = gdk_screen_get_resolution(scr);
		if (r > 0.0) return static_cast<int>(r + 0.5);
	}
	return 96;
}

inline void apply_display_res_and_dpi(const std::string& output_name, const std::string& mode, int dpi) {
	if (!output_name.empty() && !mode.empty()) {
		gchar* argv[] = {
			const_cast<gchar*>("xrandr"),
			const_cast<gchar*>("--output"), const_cast<gchar*>(output_name.c_str()),
			const_cast<gchar*>("--mode"), const_cast<gchar*>(mode.c_str()),
			nullptr
		};
		g_spawn_sync(nullptr, argv, nullptr,
		             static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
		             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
	}
	if (dpi >= 48 && dpi <= 480) {
		std::string dpi_s = std::to_string(dpi);
		gchar* xr_argv[] = {
			const_cast<gchar*>("xrandr"),
			const_cast<gchar*>("--dpi"), const_cast<gchar*>(dpi_s.c_str()),
			nullptr
		};
		g_spawn_sync(nullptr, xr_argv, nullptr,
		             static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
		             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

	}
}

inline void confirm_resolution_change(
	GtkWindow* parent,
	const std::string& output_name,
	const std::string& prev_mode,
	const std::string& new_mode,
	std::function<void(bool kept)> on_done
) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		"Keep New Resolution?",
		parent,
		GTK_DIALOG_MODAL,
		"_Revert", GTK_RESPONSE_CANCEL,
		"_Keep Resolution", GTK_RESPONSE_ACCEPT,
		nullptr
	);
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);

	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vbox), 14);

	std::string hdr_txt = "Switched " + output_name + " to " + new_mode + ".";
	GtkWidget* hdr_lbl = gtk_label_new(nullptr);
	gchar* esc = g_markup_escape_text(hdr_txt.c_str(), -1);
	gchar* mk = g_strdup_printf("<b>%s</b>", esc);
	gtk_label_set_markup(GTK_LABEL(hdr_lbl), mk);
	gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
	g_free(esc);
	g_free(mk);

	GtkWidget* count_lbl = gtk_label_new("Reverting to previous resolution in 10 seconds...");
	gtk_widget_set_halign(count_lbl, GTK_ALIGN_START);

	gtk_box_pack_start(GTK_BOX(vbox), hdr_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), count_lbl, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(content), vbox);
	gtk_widget_show_all(dlg);

	struct CountdownCtx {
		GtkDialog* dlg;
		GtkLabel* lbl;
		int secs_left = 10;
	};
	CountdownCtx ctx{GTK_DIALOG(dlg), GTK_LABEL(count_lbl), 10};

	guint timer_id = g_timeout_add_seconds(1, +[](gpointer d) -> gboolean {
		auto* c = static_cast<CountdownCtx*>(d);
		c->secs_left--;
		if (c->secs_left <= 0) {
			gtk_dialog_response(c->dlg, GTK_RESPONSE_CANCEL);
			return G_SOURCE_REMOVE;
		}
		std::string msg = "Reverting to previous resolution in " + std::to_string(c->secs_left) +
			(c->secs_left == 1 ? " second..." : " seconds...");
		gtk_label_set_text(c->lbl, msg.c_str());
		return G_SOURCE_CONTINUE;
	}, &ctx);

	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	if (timer_id != 0) g_source_remove(timer_id);
	gtk_widget_destroy(dlg);

	bool kept = (resp == GTK_RESPONSE_ACCEPT);
	if (!kept && !prev_mode.empty()) {
		apply_display_res_and_dpi(output_name, prev_mode, 0);
	}
	if (on_done) on_done(kept);
}

inline void show_desktop_properties_dialog(AppState* app) {
	if (!app) return;
	load_desktop_prefs(app);

	static GtkWidget* active_win = nullptr;
	if (active_win && GTK_IS_WINDOW(active_win)) {
		gtk_window_present(GTK_WINDOW(active_win));
		return;
	}

	GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	active_win = win;
	gtk_window_set_title(GTK_WINDOW(win), "Desktop Properties");
	gtk_window_set_icon_name(GTK_WINDOW(win), "preferences-desktop-wallpaper");
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	gtk_window_set_default_size(GTK_WINDOW(win), 580, 460);

	GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(outer), 10);
	gtk_container_add(GTK_CONTAINER(win), outer);

	GtkWidget* notebook = gtk_notebook_new();
	gtk_box_pack_start(GTK_BOX(outer), notebook, TRUE, TRUE, 0);

	// Tab 1: General Settings (Show/Hide Desktop Icons)
	GtkWidget* gen_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_container_set_border_width(GTK_CONTAINER(gen_vbox), 16);

	GtkWidget* gen_hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(gen_hdr), "<b>Show or Hide Desktop Icons</b>");
	gtk_widget_set_halign(gen_hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(gen_vbox), gen_hdr, FALSE, FALSE, 4);

	auto add_icon_toggle = [&](const char* label, bool* flag_ptr) {
		GtkWidget* chk = gtk_check_button_new_with_label(label);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), *flag_ptr);
		auto* pair = new std::pair<AppState*, bool*>(app, flag_ptr);
		g_signal_connect_data(chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<AppState*, bool*>*>(d);
			*(p->second) = gtk_toggle_button_get_active(b);
			persist_desktop_prefs_and_refresh(p->first);
		})), pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(gen_vbox), chk, FALSE, FALSE, 0);
	};

	add_icon_toggle("Computer", &app->desktop_show_computer);
	add_icon_toggle("User Directory (Home)", &app->desktop_show_user);
	add_icon_toggle("Trash", &app->desktop_show_trash);
	add_icon_toggle("Mounted Volumes", &app->desktop_show_mounted);
	add_icon_toggle("Unmounted Volumes", &app->desktop_show_unmounted);

	gtk_box_pack_start(GTK_BOX(gen_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 8);

	GtkWidget* thm_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	GtkWidget* thm_lbl = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(thm_lbl), "<b>Theme:</b>");
	gtk_widget_set_halign(thm_lbl, GTK_ALIGN_START);

	GtkWidget* thm_combo = gtk_combo_box_text_new();
	const auto& themes = get_classic_themes();
	int active_idx = static_cast<int>(themes.size()) - 1;
	for (size_t i = 0; i < themes.size(); ++i) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(thm_combo), themes[i].label);
		if (app->desktop_theme == themes[i].id) active_idx = static_cast<int>(i);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(thm_combo), active_idx);

	g_signal_connect(thm_combo, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int idx = gtk_combo_box_get_active(cb);
		const auto& list = get_classic_themes();
		if (idx >= 0 && idx < static_cast<int>(list.size())) {
			a->desktop_theme = list[idx].id;
			apply_win7_or_system_theme(a->desktop_theme, a->desktop_mode);
			persist_desktop_prefs_and_refresh(a);
		}
	}), app);

	gtk_box_pack_start(GTK_BOX(thm_hbox), thm_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(thm_hbox), thm_combo, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(gen_vbox), thm_hbox, FALSE, FALSE, 0);


	// Tab 2: Backgrounds (/usr/share/backgrounds + Center / Stretch / Fit) — Viewport-Lazy Thumbnails
	GtkWidget* bg_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(bg_vbox), 12);

	GtkListStore* bg_store = gtk_list_store_new(4, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
	GtkWidget* bg_icon_view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(bg_store));
	gtk_icon_view_set_pixbuf_column(GTK_ICON_VIEW(bg_icon_view), 0);
	gtk_icon_view_set_text_column(GTK_ICON_VIEW(bg_icon_view), 1);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(bg_icon_view), 130);
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(bg_icon_view), GTK_SELECTION_SINGLE);

	GdkPixbuf* placeholder_pb = gtk_icon_theme_load_icon(
		gtk_icon_theme_get_default(), "image-x-generic", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);

	struct BgLoaderCtx {
		GtkListStore* store = nullptr;
		GtkIconView* iv = nullptr;
		GdkPixbuf* placeholder = nullptr;
		std::string current_wp;
		std::vector<fs::path> scan_dirs{"/usr/share/backgrounds", "/usr/share/xfce4/backdrops"};
		size_t dir_idx = 0;
		fs::recursive_directory_iterator dir_it;
		bool scanning_dir = false;
		size_t listed_count = 0;
		std::atomic<bool> alive{true};
		guint idle_id = 0;
		guint scroll_timer_id = 0;
		std::mutex mtx;
		std::condition_variable cv;
		std::vector<std::pair<int, std::string>> pending_jobs;
		uint64_t batch_gen = 0;
		std::thread worker;
	};
	auto bg_ctx = std::make_shared<BgLoaderCtx>();
	bg_ctx->store = bg_store;
	bg_ctx->iv = GTK_ICON_VIEW(bg_icon_view);
	bg_ctx->placeholder = placeholder_pb;
	bg_ctx->current_wp = app->desktop_wallpaper;

	bg_ctx->worker = std::thread([bg_ctx]() {
		while (bg_ctx->alive.load()) {
			std::vector<std::pair<int, std::string>> batch;
			uint64_t gen = 0;
			{
				std::unique_lock<std::mutex> lk(bg_ctx->mtx);
				bg_ctx->cv.wait(lk, [&]() { return !bg_ctx->alive.load() || !bg_ctx->pending_jobs.empty(); });
				if (!bg_ctx->alive.load()) break;
				batch.swap(bg_ctx->pending_jobs);
				gen = bg_ctx->batch_gen;
			}
			for (auto& job : batch) {
				if (!bg_ctx->alive.load()) break;
				{ std::lock_guard<std::mutex> lk(bg_ctx->mtx); if (bg_ctx->batch_gen != gen) break; }
				GdkPixbuf* thumb = gdk_pixbuf_new_from_file_at_scale(job.second.c_str(), 112, 68, TRUE, nullptr);
				struct DecWp { std::shared_ptr<BgLoaderCtx> ctx; int row; std::string fpath; GdkPixbuf* pb; };
				auto* res = new DecWp{bg_ctx, job.first, job.second, thumb};
				g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
					std::unique_ptr<DecWp> h(static_cast<DecWp*>(d));
					if (h->ctx->alive.load() && h->ctx->store) {
						GtkTreeIter it;
						if (gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(h->ctx->store), &it, nullptr, h->row)) {
							gchar* rp = nullptr;
							gtk_tree_model_get(GTK_TREE_MODEL(h->ctx->store), &it, 2, &rp, -1);
							bool same = (rp && h->fpath == rp);
							g_free(rp);
							if (same) {
								if (h->pb) gtk_list_store_set(h->ctx->store, &it, 0, h->pb, 3, TRUE, -1);
								else gtk_list_store_set(h->ctx->store, &it, 3, TRUE, -1);
							}
						}
					}
					if (h->pb) g_object_unref(h->pb);
					return G_SOURCE_REMOVE;
				}, res);
			}
		}
	});

	auto queue_visible_wallpapers = [](const std::shared_ptr<BgLoaderCtx>& c) {
		if (!c || !c->alive.load() || !c->store || !c->iv) return;
		GtkTreeModel* mdl = GTK_TREE_MODEL(c->store);
		int total = gtk_tree_model_iter_n_children(mdl, nullptr);
		if (total <= 0) return;
		int start_idx = 0, end_idx = std::min(total - 1, 20);
		GtkTreePath *p_start = nullptr, *p_end = nullptr;
		if (gtk_icon_view_get_visible_range(c->iv, &p_start, &p_end)) {
			start_idx = std::max(0, gtk_tree_path_get_indices(p_start)[0] - 4);
			end_idx = std::min(total - 1, gtk_tree_path_get_indices(p_end)[0] + 12);
			gtk_tree_path_free(p_start); gtk_tree_path_free(p_end);
		}
		std::vector<std::pair<int, std::string>> jobs;
		GtkTreeIter iter;
		if (!gtk_tree_model_iter_nth_child(mdl, &iter, nullptr, start_idx)) return;
		for (int idx = start_idx; idx <= end_idx; ++idx) {
			gchar* fpath = nullptr; gboolean has_thumb = FALSE;
			gtk_tree_model_get(mdl, &iter, 2, &fpath, 3, &has_thumb, -1);
			if (fpath && !has_thumb) jobs.emplace_back(idx, fpath);
			g_free(fpath);
			if (!gtk_tree_model_iter_next(mdl, &iter)) break;
		}
		if (!jobs.empty()) {
			std::lock_guard<std::mutex> lk(c->mtx);
			c->batch_gen++; c->pending_jobs = std::move(jobs); c->cv.notify_one();
		}
	};

	auto schedule_wp_decode = [queue_visible_wallpapers](const std::shared_ptr<BgLoaderCtx>& c) {
		if (!c || !c->alive.load() || c->scroll_timer_id != 0) return;
		struct TimerWrap { std::shared_ptr<BgLoaderCtx> ctx; decltype(queue_visible_wallpapers) fn; };
		auto* tw = new TimerWrap{c, queue_visible_wallpapers};
		c->scroll_timer_id = g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 40, +[](gpointer d) -> gboolean {
			auto* w = static_cast<TimerWrap*>(d); w->ctx->scroll_timer_id = 0; w->fn(w->ctx); return G_SOURCE_REMOVE;
		}, tw, [](gpointer d) { delete static_cast<TimerWrap*>(d); });
	};

	struct IdleWrap {
		std::shared_ptr<BgLoaderCtx> ctx;
		decltype(schedule_wp_decode) sched;
	};
	auto* bg_idle_holder = new IdleWrap{bg_ctx, schedule_wp_decode};
	bg_ctx->idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer d) -> gboolean {
		auto* w = static_cast<IdleWrap*>(d);
		auto& c = w->ctx;
		if (!c->alive.load() || c->listed_count >= 1000) {
			c->idle_id = 0;
			w->sched(c);
			return G_SOURCE_REMOVE;
		}

		std::error_code ec;
		int steps = 0;
		bool added_any = false;
		while (steps++ < 48 && c->listed_count < 1000) {
			if (!c->scanning_dir) {
				if (c->dir_idx >= c->scan_dirs.size()) {
					c->idle_id = 0;
					w->sched(c);
					return G_SOURCE_REMOVE;
				}
				const fs::path& dir = c->scan_dirs[c->dir_idx++];
				if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) { ec.clear(); continue; }
				c->dir_it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
				if (ec) { ec.clear(); continue; }
				c->scanning_dir = true;
			}

			if (c->dir_it == fs::recursive_directory_iterator()) {
				c->scanning_dir = false;
				continue;
			}

			fs::path fp = c->dir_it->path();
			bool is_reg = c->dir_it->is_regular_file(ec);
			ec.clear();
			c->dir_it.increment(ec);
			if (ec) { ec.clear(); c->scanning_dir = false; }

			if (!is_reg) continue;
			std::string ext = fp.extension().string();
			std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
			if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".bmp" && ext != ".svg") continue;

			std::string fpath = fp.string();
			GtkTreeIter iter;
			gtk_list_store_append(c->store, &iter);
			gtk_list_store_set(c->store, &iter, 0, c->placeholder, 1, fp.filename().c_str(), 2, fpath.c_str(), 3, FALSE, -1);
			c->listed_count++;
			added_any = true;
			if (fpath == c->current_wp) {
				GtkTreePath* tp = gtk_tree_model_get_path(GTK_TREE_MODEL(c->store), &iter);
				gtk_icon_view_select_path(c->iv, tp);
				gtk_icon_view_scroll_to_path(c->iv, tp, FALSE, 0.0f, 0.0f);
				gtk_tree_path_free(tp);
			}
		}
		if (added_any && c->listed_count <= 24) w->sched(c);
		return G_SOURCE_CONTINUE;
	}, bg_idle_holder, [](gpointer d) { delete static_cast<IdleWrap*>(d); });

	g_signal_connect(bg_icon_view, "selection-changed", G_CALLBACK(+[](GtkIconView* iv, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		GList* sel = gtk_icon_view_get_selected_items(iv);
		if (sel) {
			GtkTreeModel* mdl = gtk_icon_view_get_model(iv);
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(mdl, &iter, static_cast<GtkTreePath*>(sel->data))) {
				gchar* wp_path = nullptr;
				gtk_tree_model_get(mdl, &iter, 2, &wp_path, -1);
				if (wp_path) {
					set_desktop_wallpaper_live(a, wp_path);
					g_free(wp_path);
				}
			}
			g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
		}
	}), app);

	GtkWidget* bg_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(bg_scroll), bg_icon_view);

	struct ScrollWrap {
		std::shared_ptr<BgLoaderCtx> ctx;
		decltype(schedule_wp_decode) sched;
	};
	auto* swrap = new ScrollWrap{bg_ctx, schedule_wp_decode};
	g_object_set_data_full(G_OBJECT(bg_scroll), "wp_scroll_wrap", swrap, [](gpointer d) { delete static_cast<ScrollWrap*>(d); });
	if (GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(bg_scroll))) {
		g_signal_connect(vadj, "value-changed", G_CALLBACK(+[](GtkAdjustment*, gpointer d) {
			auto* w = static_cast<ScrollWrap*>(d);
			w->sched(w->ctx);
		}), swrap);
	}
	g_signal_connect(bg_scroll, "size-allocate", G_CALLBACK(+[](GtkWidget*, GdkRectangle*, gpointer d) {
		auto* w = static_cast<ScrollWrap*>(d);
		w->sched(w->ctx);
	}), swrap);
	gtk_box_pack_start(GTK_BOX(bg_vbox), bg_scroll, TRUE, TRUE, 0);

	GtkWidget* bg_ctrl_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), gtk_label_new("Style:"), FALSE, FALSE, 0);

	GtkWidget* mode_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Center");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Stretch");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_combo), "Fit");
	int m_idx = (app->desktop_wp_mode == "center") ? 0 : ((app->desktop_wp_mode == "stretch") ? 1 : 2);
	gtk_combo_box_set_active(GTK_COMBO_BOX(mode_combo), m_idx);
	g_signal_connect(mode_combo, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int idx = gtk_combo_box_get_active(cb);
		const char* m = (idx == 0) ? "center" : ((idx == 1) ? "stretch" : "fit");
		set_desktop_wallpaper_mode_live(a, m);
	}), app);
	gtk_box_pack_start(GTK_BOX(bg_ctrl_hbox), mode_combo, FALSE, FALSE, 0);

	GtkWidget* browse_wp_btn = gtk_button_new_with_label("Browse Other Image...");
	g_signal_connect(browse_wp_btn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
		GtkWidget* fc = gtk_file_chooser_dialog_new("Select Wallpaper Image",
			GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr,
			GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
		GtkFileFilter* flt = gtk_file_filter_new();
		gtk_file_filter_set_name(flt, "Images (PNG, JPG, BMP, SVG)");
		gtk_file_filter_add_pixbuf_formats(flt);
		gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
			if (fn) { set_desktop_wallpaper_live(a, fn); g_free(fn); }
		}
		gtk_widget_destroy(fc);
	}), app);
	gtk_box_pack_end(GTK_BOX(bg_ctrl_hbox), browse_wp_btn, FALSE, FALSE, 0);

	gtk_box_pack_start(GTK_BOX(bg_vbox), bg_ctrl_hbox, FALSE, FALSE, 4);

	// Tab 3: Display (Resolution & DPI)
	GtkWidget* disp_grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(disp_grid), 12);
	gtk_grid_set_column_spacing(GTK_GRID(disp_grid), 12);
	gtk_container_set_border_width(GTK_CONTAINER(disp_grid), 16);

	auto outputs = query_xrandr_outputs();
	GtkWidget* out_combo = gtk_combo_box_text_new();
	GtkWidget* res_combo = gtk_combo_box_text_new();

	for (const auto& o : outputs) {
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(out_combo), o.name.c_str());
	}
	if (!outputs.empty()) {
		gtk_combo_box_set_active(GTK_COMBO_BOX(out_combo), 0);
		int active_res = 0;
		for (size_t i = 0; i < outputs[0].modes.size(); ++i) {
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(res_combo), outputs[0].modes[i].c_str());
			if (outputs[0].modes[i] == outputs[0].current_mode) active_res = static_cast<int>(i);
		}
		if (!outputs[0].modes.empty()) gtk_combo_box_set_active(GTK_COMBO_BOX(res_combo), active_res);
	}

	struct DispCtx {
		std::vector<XrandrOutputInfo> outputs;
		GtkWidget* out_cb;
		GtkWidget* res_cb;
		GtkWidget* dpi_spin;
		bool alive = true;
	};
	auto dctx = std::make_shared<DispCtx>(DispCtx{std::move(outputs), out_combo, res_combo, nullptr, true});

	g_signal_connect(out_combo, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer d) {
		auto* c = static_cast<DispCtx*>(d);
		if (!c->alive) return;
		int idx = gtk_combo_box_get_active(cb);
		gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->res_cb));
		if (idx >= 0 && idx < static_cast<int>(c->outputs.size())) {
			const auto& o = c->outputs[idx];
			int sel = 0;
			for (size_t i = 0; i < o.modes.size(); ++i) {
				gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->res_cb), o.modes[i].c_str());
				if (o.modes[i] == o.current_mode) sel = static_cast<int>(i);
			}
			if (!o.modes.empty()) gtk_combo_box_set_active(GTK_COMBO_BOX(c->res_cb), sel);
		}
	}), dctx.get());

	GtkWidget* dpi_spin = gtk_spin_button_new_with_range(48, 384, 6);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(dpi_spin), query_current_dpi());
	dctx->dpi_spin = dpi_spin;

	GtkWidget* apply_disp_btn = gtk_button_new_with_label("Apply Resolution & DPI");
	auto* dctx_apply = new std::shared_ptr<DispCtx>(dctx);
	g_signal_connect_data(apply_disp_btn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
		auto c = *static_cast<std::shared_ptr<DispCtx>*>(d);
		if (!c || !c->alive) return;
		int out_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(c->out_cb));
		gchar* out_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->out_cb));
		gchar* res_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(c->res_cb));
		std::string out_name = out_raw ? out_raw : "";
		std::string new_mode = res_raw ? res_raw : "";
		g_free(out_raw);
		g_free(res_raw);

		int dpi_val = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->dpi_spin));
		std::string prev_mode;
		if (out_idx >= 0 && out_idx < static_cast<int>(c->outputs.size())) {
			prev_mode = c->outputs[out_idx].current_mode;
		}

		bool res_changed = (!out_name.empty() && !new_mode.empty() && !prev_mode.empty() && new_mode != prev_mode);
		apply_display_res_and_dpi(res_changed ? out_name : "", res_changed ? new_mode : "", dpi_val);

		if (res_changed) {
			GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
			GtkWindow* pwin = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr;
			confirm_resolution_change(pwin, out_name, prev_mode, new_mode, [c, out_idx, prev_mode, new_mode](bool kept) {
				if (!c || !c->alive) return;
				if (out_idx >= 0 && out_idx < static_cast<int>(c->outputs.size())) {
					if (kept) {
						c->outputs[out_idx].current_mode = new_mode;
					} else {
						const auto& modes = c->outputs[out_idx].modes;
						for (size_t i = 0; i < modes.size(); ++i) {
							if (modes[i] == prev_mode) {
								gtk_combo_box_set_active(GTK_COMBO_BOX(c->res_cb), static_cast<int>(i));
								break;
							}
						}
					}
				}
			});
		}
	}), dctx_apply, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DispCtx>*>(d); }, static_cast<GConnectFlags>(0));

	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Display Output:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), out_combo, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Screen Resolution:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), res_combo, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), gtk_label_new("Font / UI DPI (Default 96):"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), dpi_spin, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(disp_grid), apply_disp_btn, 1, 3, 1, 1);

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), bg_vbox, gtk_label_new("Backgrounds"));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), disp_grid, gtk_label_new("Display"));
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), gen_vbox, gtk_label_new("General Settings"));

	// Bottom Close button
	GtkWidget* btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* close_btn = gtk_button_new_with_label("Close");
	g_signal_connect_swapped(close_btn, "clicked", G_CALLBACK(gtk_widget_destroy), win);
	gtk_box_pack_end(GTK_BOX(btn_box), close_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), btn_box, FALSE, FALSE, 0);

	struct WinCleanupCtx {
		std::shared_ptr<BgLoaderCtx> bg;
		std::shared_ptr<DispCtx> disp;
	};
	auto* wclean = new WinCleanupCtx{bg_ctx, dctx};
	g_signal_connect_data(win, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) {
		auto* wc = static_cast<WinCleanupCtx*>(d);
		if (wc->disp) wc->disp->alive = false;
		active_win = nullptr;
		wc->bg->alive.store(false);
		wc->bg->cv.notify_all();
		if (wc->bg->worker.joinable()) wc->bg->worker.join();
		if (wc->bg->idle_id != 0) { g_source_remove(wc->bg->idle_id); wc->bg->idle_id = 0; }
		if (wc->bg->scroll_timer_id != 0) { g_source_remove(wc->bg->scroll_timer_id); wc->bg->scroll_timer_id = 0; }
		if (wc->bg->placeholder) { g_object_unref(wc->bg->placeholder); wc->bg->placeholder = nullptr; }
		g_object_unref(wc->bg->store);
		wc->bg->store = nullptr;
	}), wclean, [](gpointer d, GClosure*) { delete static_cast<WinCleanupCtx*>(d); }, static_cast<GConnectFlags>(0));

	gtk_widget_show_all(win);
	gtk_window_present(GTK_WINDOW(win));
}

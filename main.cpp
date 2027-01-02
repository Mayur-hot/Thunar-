#include "i18n.hpp"
#include <cstdio>
#include <malloc.h>
#include <atomic>
#include <thread>
#include <iomanip>
#include <fstream>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <gio/gio.h>
#include <filesystem>
#include <vector>
#include <list>
#include <string>
#include <sstream>
#include <chrono>
#include <ctime>
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <fnmatch.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/xattr.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <pwd.h>
#include <grp.h>
#include <csignal>
#include <clocale>
#include <glib-unix.h>
#include <execinfo.h>
#include <pthread.h>
#include "metadata.hpp"
#include "bulk_rename.hpp"

namespace fs = std::filesystem;

#include "app_state.hpp"
#include "x11_utils.hpp"
#include "win7_theme.hpp"
#include "desktop_grid.hpp"
#include "desktop_panel.hpp"
#include "unity_service.hpp"
#include "window_snap_service.hpp"
#include "network_service.hpp"
#include "clipboard_service.hpp"
#include "eq_dsp_service.hpp"
#include "wm_switcher_service.hpp"
#include "task_manager_service.hpp"
#include "compositor_service.hpp"
#include "drive_view.hpp"
#include "archive_ui.hpp"
#include "startmenu_service.hpp"

static bool maybe_unlock_encrypted_archive_dir(AppState* app, const std::string& uri) {
	if (!app || !archive_vfs::is_archive_uri(uri)) return false;
	auto [af, inner] = archive_vfs::split_archive_uri(uri);
	if (!inner.empty() || af.empty() || !archive_vfs::get_archive_password(af).empty()) return false;
	std::string low = to_lower(af);
	bool can_enc_hdr = (low.size() > 3 && low.compare(low.size() - 3, 3, ".7z") == 0) ||
	                   (low.size() > 4 && low.compare(low.size() - 4, 4, ".rar") == 0);
	if (!can_enc_hdr) return false;
	GtkWindow* par = (app->window && GTK_IS_WINDOW(app->window)) ? GTK_WINDOW(app->window) : nullptr;
	if (!prompt_archive_password_ui(par, af)) return false;
	archive_vfs::invalidate_archive_cache(af);
	return true;
}

#include "deb_installer.hpp"
#include "disk_monitor.hpp"
#include "session_dialogs.hpp"

GIcon* create_file_gicon(const std::string& full_path, const std::string& filename);
void apply_display_res_and_dpi(const std::string& output_name, const std::string& mode, double dpi);
void persist_desktop_prefs_and_refresh(AppState* app);
void save_and_apply_gtk_appearance(const std::string& gtk_thm, const std::string& ico_thm, const std::string& cur_thm, bool dark_pref);
void apply_wm_decoration_theme(const std::string& preferred, bool dark_fallback = false);

static void sync_active_view_model(TabContext* tab);
static void set_active_pane(AppState* app, GtkWidget* nb_widget, GtkWidget* explicit_page = nullptr);
static void update_empty_folder_overlay(AppState* app, TabContext* tab);
static void rebuild_titlebar_tabs(AppState* app, TabContext* explicit_active = nullptr);
static std::vector<std::string> get_selected_paths(TabContext* tab);
static void restore_selected_paths(AppState* app, TabContext* tab, const std::vector<std::string>& paths, bool scroll_to_first = true);
static void apply_details_column_visibility(AppState* app, TabContext* tab);
static void update_preview_pane(AppState* app, const std::string& filepath);

std::string make_icon_label(const std::string& name, int wrap_px) {
	int cols = std::max(9, (wrap_px - 8) / 8);
	int line = 1, col = 0, word_w = 0;
	const gchar* p = name.c_str();
	const gchar* last_safe = p;
	while (*p) {
		gunichar ch = g_utf8_get_char(p);
		const gchar* next = g_utf8_next_char(p);
		int w = (ch == 'W' || ch == 'M' || ch == '@' || ch == '%' || ch == '&' || ch == '#' || g_unichar_isupper(ch)) ? 2 : 1;
		bool is_brk = (ch == ' ' || ch == '-' || ch == '_' || ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '|' || ch == '+' || ch == '.');
		if (is_brk) {
			if (col + w > cols) { line++; col = (ch == ' ') ? 0 : w; }
			else { col += w; }
			word_w = 0;
		} else {
			word_w += w;
			if (col + w > cols) {
				line++;
				col = (word_w <= cols) ? word_w : w;
			} else {
				col += w;
			}
		}
		if (line < 4 || (line == 4 && col <= cols - 3)) last_safe = next;
		if (line > 4) return std::string(name.c_str(), last_safe - name.c_str()) + "...";
		p = next;
	}
	return name;
}


GdkPixbuf* apply_symlink_emblem(GdkPixbuf* base) {
	return composite_icon_emblem(base, "emblem-symbolic-link", 0.45);
}

static GtkListStore* create_file_list_store() {
	return gtk_list_store_new(NUM_COLS,
		GDK_TYPE_PIXBUF, GDK_TYPE_PIXBUF,
		G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
		G_TYPE_BOOLEAN, G_TYPE_UINT64,
		G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
}

static int get_small_icon_size(int icon_size) {
	return std::clamp(icon_size / 2, 16, 64);
}

static void clear_app_icon_cache(AppState* app) {
	if (!app) return;
	for (auto& kv : app->icon_cache) {
		if (kv.second.first) g_object_unref(kv.second.first);
		if (kv.second.second) g_object_unref(kv.second.second);
	}
	app->icon_cache.clear();
	for (auto& kv : app->thumb_cache) {
		if (kv.second.first) g_object_unref(kv.second.first);
		if (kv.second.second) g_object_unref(kv.second.second);
	}
	app->thumb_cache.clear();
	for (auto& fkv : app->faded_pix_cache) if (fkv.second) g_object_unref(fkv.second);
	app->faded_pix_cache.clear();
	app->icon_cache_size = 0;
	for (auto& entry : app->dir_cache) {
		if (entry.store) g_object_unref(entry.store);
	}
	app->dir_cache.clear();
}

static std::string format_mode_rwx(mode_t m) {
	char buf[11];
	buf[0] = S_ISDIR(m) ? 'd' : (S_ISLNK(m) ? 'l' : '-');
	buf[1] = (m & S_IRUSR) ? 'r' : '-';
	buf[2] = (m & S_IWUSR) ? 'w' : '-';
	buf[3] = (m & S_IXUSR) ? 'x' : '-';
	buf[4] = (m & S_IRGRP) ? 'r' : '-';
	buf[5] = (m & S_IWGRP) ? 'w' : '-';
	buf[6] = (m & S_IXGRP) ? 'x' : '-';
	buf[7] = (m & S_IROTH) ? 'r' : '-';
	buf[8] = (m & S_IWOTH) ? 'w' : '-';
	buf[9] = (m & S_IXOTH) ? 'x' : '-';
	buf[10] = '\0';
	return std::string(buf);
}

std::string to_lower(std::string s);
static void bind_store_to_tab(TabContext* tab, GtkListStore* new_store);
std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);

static void populate_search_results(AppState* app, TabContext* tab, const std::vector<SearchResultItem>& results) {
	GtkListStore* search_store = create_file_list_store();
	g_object_freeze_notify(G_OBJECT(search_store));
	GtkIconTheme* theme = gtk_icon_theme_get_default();

	std::unordered_map<std::string, std::pair<GdkPixbuf*, GdkPixbuf*>> search_icon_cache;
	for (const auto& item : results) {
		std::string ext_key = item.is_dir ? "inode/directory" : detect_file_content_type(item.full_path, item.name, false);
		if (!item.is_dir && ext_key == "application/octet-stream") {
			std::string ext = to_lower(fs::path(item.name).extension().string());
			ext_key += ext.empty() ? (":" + item.name) : ext;
		}
		GdkPixbuf* pix = nullptr;
		GdkPixbuf* small_pix = nullptr;
		auto cit = search_icon_cache.find(ext_key);
		if (cit != search_icon_cache.end()) {
			pix = cit->second.first;
			small_pix = cit->second.second;
		} else {
			GIcon* gicon = item.is_dir ? g_themed_icon_new("folder") : create_file_gicon(item.full_path, item.name);
			GtkIconInfo* info_lg = gtk_icon_theme_lookup_by_gicon(theme, gicon, app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN);
			if (info_lg) { pix = gtk_icon_info_load_icon(info_lg, nullptr); g_object_unref(info_lg); }
			GtkIconInfo* info_sm = gtk_icon_theme_lookup_by_gicon(theme, gicon, get_small_icon_size(app->config.icon_size), GTK_ICON_LOOKUP_USE_BUILTIN);
			if (info_sm) { small_pix = gtk_icon_info_load_icon(info_sm, nullptr); g_object_unref(info_sm); }
			g_object_unref(gicon);
			search_icon_cache[ext_key] = {pix, small_pix};
		}

		std::string size_str = item.is_dir ? "--" : format_compact_file_size(item.size);
		auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
			item.mtime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
		std::time_t cftime = std::chrono::system_clock::to_time_t(sctp);
		char time_buf[64] = "--";
		if (item.has_mtime) { std::string s = format_user_datetime(cftime); std::snprintf(time_buf, sizeof(time_buf), "%s", s.c_str()); }

		GtkTreeIter iter;
		gtk_list_store_insert_with_values(search_store, &iter, -1,
			COL_PIXBUF, pix,
			COL_SMALL_PIXBUF, small_pix,
			COL_NAME, item.name.c_str(),
			COL_ICON_NAME, make_icon_label(item.name).c_str(),
			COL_SIZE_STR, size_str.c_str(),
			COL_DATE_STR, time_buf,
			COL_PATH, item.full_path.c_str(),
			COL_IS_DIR, item.is_dir,
			COL_RAW_SIZE, static_cast<guint64>(item.is_dir ? 0 : item.size),
			COL_TYPE_STR, item.is_dir ? "Folder" : ext_key.c_str(),
			COL_CREATED_STR, "--",
			COL_PERMS_STR, "--",
			COL_OWNER_STR, "--",
			COL_HAS_THUMB, FALSE,
			-1);
	}
	for (auto& kv : search_icon_cache) {
		if (kv.second.first) g_object_unref(kv.second.first);
		if (kv.second.second) g_object_unref(kv.second.second);
	}
	g_object_thaw_notify(G_OBJECT(search_store));
	bind_store_to_tab(tab, search_store);
	g_object_unref(search_store);

	sync_active_view_model(tab);
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	std::string msg = "Found " + std::to_string(results.size()) + " matching item(s) in subfolders";
	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
}

void populate_directory(AppState* app, TabContext* tab, const std::string& path);
TabContext* get_active_tab(AppState* app);
void update_addressbar(AppState* app, const std::string& path);
GtkWidget* add_menu_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data, const char* icon_name);

static bool is_trash_non_empty(bool force_refresh = false) {
	static guint64 last_ts = 0;
	static bool last_val = false;
	guint64 now_us = g_get_monotonic_time();
	if (!force_refresh && last_ts != 0 && (now_us - last_ts) < 500000ULL) return last_val;
	auto finish = [&](bool v) { last_ts = g_get_monotonic_time(); last_val = v; return v; };
	{
		std::string tf_str = std::string(g_get_user_data_dir()) + "/Trash/files";
		if (DIR* dp = opendir(tf_str.c_str())) {
			bool non_empty = false;
			struct dirent* de = nullptr;
			while ((de = readdir(dp)) != nullptr) {
				const char* n = de->d_name;
				if (n[0] == '.' && (n[1] == '\0' || (n[1] == '.' && n[2] == '\0'))) continue;
				non_empty = true; break;
			}
			closedir(dp);
			return finish(non_empty);
		} else if (errno == ENOENT) {
			return finish(false);
		}
	}
	GFile* trash_root = g_file_new_for_uri("trash:///");
	GFileInfo* info = g_file_query_info(trash_root, "trash::item-count", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
	guint32 count = 0;
	if (info) {
		count = g_file_info_get_attribute_uint32(info, "trash::item-count");
		g_object_unref(info);
	}
	g_object_unref(trash_root);
	return finish(count > 0);
}

static const char* get_trash_icon_name(bool full) {
	static const char* cached_full = nullptr;
	static const char* cached_empty = nullptr;
	if (full && cached_full) return cached_full;
	if (!full && cached_empty) return cached_empty;
	GtkIconTheme* theme = gtk_icon_theme_get_default();
	if (full) {
		cached_full = gtk_icon_theme_has_icon(theme, "user-trash-full-symbolic") ? "user-trash-full-symbolic"
		            : (gtk_icon_theme_has_icon(theme, "user-trash-full") ? "user-trash-full" : "user-trash");
		return cached_full;
	}
	cached_empty = gtk_icon_theme_has_icon(theme, "user-trash-symbolic") ? "user-trash-symbolic" : "user-trash";
	return cached_empty;
}

static void update_trash_sidebar_icon(AppState* app, bool force = false) {
	if (!app || !app->trash_icon_widget) return;
	gtk_image_set_from_icon_name(GTK_IMAGE(app->trash_icon_widget), get_trash_icon_name(is_trash_non_empty(force)), GTK_ICON_SIZE_MENU);
}

static void rebuild_dir_tree(AppState* app);
static void sync_dir_tree_selection(AppState* app, const std::string& raw_path);

void sync_sidebar_selection(AppState* app, const std::string& path) {
	if (!app || !app->sidebar_list) return;
	std::string norm_p = path;
	while (norm_p.size() > 1 && norm_p.back() == '/') norm_p.pop_back();
	if (app->config.side_pane_mode == "tree") sync_dir_tree_selection(app, norm_p);
	GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
	GtkListBoxRow* matched = nullptr;
	for (GList* l = rows; l != nullptr; l = l->next) {
		const char* rpath = static_cast<const char*>(g_object_get_data(G_OBJECT(l->data), "path"));
		if (rpath && *rpath) {
			std::string nr(rpath);
			while (nr.size() > 1 && nr.back() == '/') nr.pop_back();
			if (norm_p == nr) { matched = GTK_LIST_BOX_ROW(l->data); break; }
		}
	}
	if (matched) gtk_list_box_select_row(GTK_LIST_BOX(app->sidebar_list), matched);
	else gtk_list_box_unselect_all(GTK_LIST_BOX(app->sidebar_list));
	g_list_free(rows);
}

static void sync_preview_trash_state(AppState* app);

void navigate_to(AppState* app, TabContext* tab, const std::string& path);
void create_new_tab(AppState* app, const std::string& path);
void refresh_sidebar(AppState* app);
static void open_network_uri_in_app(AppState* app, TabContext* tab, const std::string& uri) {
	if (!app) return;
	uint64_t tid = tab ? tab->id : 0;
	GtkWindow* par = app->window ? GTK_WINDOW(app->window) : nullptr;
	network_service::mount_and_open_uri(par, uri, [app, tid](const std::string& lp) {
		auto it = app->tabs_by_id.find(tid);
		if (it != app->tabs_by_id.end()) navigate_to(app, it->second, lp);
		else create_new_tab(app, lp);
		refresh_sidebar(app);
	}, [app](const std::string& msg) {
		if (app->statusbar) {
			gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
			gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
		}
	});
}

static void show_network_connect_dialog_for_app(AppState* app, TabContext* tab) {
	if (!app) return;
	uint64_t tid = tab ? tab->id : 0;
	GtkWindow* par = app->window ? GTK_WINDOW(app->window) : nullptr;
	network_service::show_connect_dialog(par, [app, tid](const std::string& lp) {
		auto it = app->tabs_by_id.find(tid);
		if (it != app->tabs_by_id.end()) navigate_to(app, it->second, lp);
		else create_new_tab(app, lp);
		refresh_sidebar(app);
	}, [app](const std::string& msg) {
		if (app->statusbar) {
			gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
			gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
		}
	});
}

static void populate_network_directory(AppState* app, TabContext* tab) {
	tab->current_path = "network:///";
	if (tab == get_active_tab(app)) { update_addressbar(app, "Network"); sync_preview_trash_state(app); }
	GtkListStore* st = create_file_list_store();
	bind_store_to_tab(tab, st);
	g_object_unref(st);

	GtkIconTheme* theme = gtk_icon_theme_get_default();
	int sm_sz = get_small_icon_size(app->config.icon_size);
	GIcon* cgi = g_themed_icon_new_with_default_fallbacks("network-server");
	GdkPixbuf *cpix = nullptr, *cspix = nullptr;
	if (auto* il = gtk_icon_theme_lookup_by_gicon(theme, cgi, app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN)) { cpix = gtk_icon_info_load_icon(il, nullptr); g_object_unref(il); }
	if (auto* is = gtk_icon_theme_lookup_by_gicon(theme, cgi, sm_sz, GTK_ICON_LOOKUP_USE_BUILTIN)) { cspix = gtk_icon_info_load_icon(is, nullptr); g_object_unref(is); }
	g_object_unref(cgi);
	GtkTreeIter cit;
	gtk_list_store_insert_with_values(tab->store, &cit, -1,
		COL_PIXBUF, cpix, COL_SMALL_PIXBUF, cspix,
		COL_NAME, "Connect to Server...", COL_ICON_NAME, "Connect to Server...",
		COL_SIZE_STR, "--", COL_DATE_STR, "", COL_PATH, "connect://server",
		COL_IS_DIR, TRUE, COL_RAW_SIZE, guint64(0), COL_TYPE_STR, "Network Shortcut", -1);
	if (cpix) g_object_unref(cpix);
	if (cspix) g_object_unref(cspix);

	gtk_widget_hide(tab->empty_box);
	rebuild_titlebar_tabs(app);
	if (tab == get_active_tab(app) && app->statusbar) {
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Scanning local network (SMB / SFTP / DNS-SD)...");
	}

	GFile* net_root = g_file_new_for_uri("network:///");
	struct NetScanCtx { AppState* app; GtkWidget* win; uint64_t tid; };
	auto* nctx = new NetScanCtx{app, app->window, tab->id};
	if (nctx->win) g_object_add_weak_pointer(G_OBJECT(nctx->win), reinterpret_cast<gpointer*>(&nctx->win));
	g_file_enumerate_children_async(net_root, "standard::name,standard::display-name,standard::icon,standard::target-uri",
		G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, nullptr, +[](GObject* src, GAsyncResult* res, gpointer d) {
		std::unique_ptr<NetScanCtx> c(static_cast<NetScanCtx*>(d));
		if (c->win) g_object_remove_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(&c->win));
		GError* err = nullptr;
		GFileEnumerator* en = g_file_enumerate_children_finish(G_FILE(src), res, &err);
		if (!c->win || !c->app || c->app->window != c->win) {
			if (err) g_error_free(err);
			if (en) g_object_unref(en);
			return;
		}
		auto it = c->app->tabs_by_id.find(c->tid);
		TabContext* t = (it != c->app->tabs_by_id.end()) ? it->second : nullptr;
		int found = 0;
		if (en && t && t->current_path == "network:///") {
			GtkIconTheme* th = gtk_icon_theme_get_default();
			int sm_s = get_small_icon_size(c->app->config.icon_size);
			while (GFileInfo* info = g_file_enumerator_next_file(en, nullptr, nullptr)) {
				const char* dname = g_file_info_get_display_name(info);
				const char* raw = g_file_info_get_name(info);
				const char* turi = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_TARGET_URI);
				GFile* ch = g_file_enumerator_get_child(en, info);
				char* curi = (!turi && ch) ? g_file_get_uri(ch) : nullptr;
				std::string target = turi ? turi : (curi ? curi : "");
				g_free(curi);
				if (ch) g_object_unref(ch);
				std::string label = dname ? dname : (raw ? raw : "Network Share");
				if (!target.empty()) {
					GIcon* gi = g_file_info_get_icon(info);
					GdkPixbuf *lg = nullptr, *sm = nullptr;
					if (gi) {
						if (auto* il = gtk_icon_theme_lookup_by_gicon(th, gi, c->app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN)) { lg = gtk_icon_info_load_icon(il, nullptr); g_object_unref(il); }
						if (auto* is = gtk_icon_theme_lookup_by_gicon(th, gi, sm_s, GTK_ICON_LOOKUP_USE_BUILTIN)) { sm = gtk_icon_info_load_icon(is, nullptr); g_object_unref(is); }
					}
					GtkTreeIter row_it;
					gtk_list_store_insert_with_values(t->store, &row_it, -1,
						COL_PIXBUF, lg, COL_SMALL_PIXBUF, sm,
						COL_NAME, label.c_str(), COL_ICON_NAME, make_icon_label(label, std::max(72, c->app->config.icon_size + 44)).c_str(),
						COL_SIZE_STR, "--", COL_DATE_STR, "", COL_PATH, target.c_str(),
						COL_IS_DIR, TRUE, COL_RAW_SIZE, guint64(0), COL_TYPE_STR, "Network Location", -1);
					if (lg) g_object_unref(lg);
					if (sm) g_object_unref(sm);
					++found;
				}
				g_object_unref(info);
			}
		}
		if (en) g_object_unref(en);
		if (t && t == get_active_tab(c->app) && c->app->statusbar) {
			gtk_statusbar_pop(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx);
			std::string msg = err
				? ("Network browsing unavailable (" + std::string(err->message) + " — install gvfs-backends)")
				: (std::to_string(found) + " network location(s) discovered");
			gtk_statusbar_push(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx, msg.c_str());
		}
		if (err) g_error_free(err);
	}, nctx);
	g_object_unref(net_root);
}

static void populate_trash_directory(AppState* app, TabContext* tab) {
	tab->current_path = "trash:///";
	if (tab == get_active_tab(app)) { update_addressbar(app, "Trash"); sync_preview_trash_state(app); }
	if (tab->icon_view) gtk_icon_view_set_model(GTK_ICON_VIEW(tab->icon_view), nullptr);
	if (tab->compact_view) gtk_icon_view_set_model(GTK_ICON_VIEW(tab->compact_view), nullptr);
	if (tab->tree_view) gtk_tree_view_set_model(GTK_TREE_VIEW(tab->tree_view), nullptr);
	GtkListStore* trash_store = create_file_list_store();
	if (tab->store) g_object_unref(tab->store);
	tab->store = trash_store;
	GtkIconTheme* theme = gtk_icon_theme_get_default();
	int sm_sz = get_small_icon_size(app->config.icon_size);
	std::unordered_set<std::string> seen_names;
	std::error_code ec;
	fs::path data_dir(g_get_user_data_dir());
	fs::path tf_dir = data_dir / "Trash/files";
	fs::path ti_dir = data_dir / "Trash/info";
	if (fs::exists(tf_dir, ec) && fs::is_directory(tf_dir, ec)) {
		for (const auto& de : fs::directory_iterator(tf_dir, fs::directory_options::skip_permission_denied, ec)) {
			std::string bname = de.path().filename().string();
			if (bname.empty()) continue;
			seen_names.insert(bname);
			auto st = de.symlink_status(ec);
			bool is_dir = (!ec && st.type() == fs::file_type::directory);
			uintmax_t sz = (!is_dir && !ec && st.type() == fs::file_type::regular) ? de.file_size(ec) : 0;
			if (ec) { sz = 0; ec.clear(); }
			std::string del_date;
			fs::path inf = ti_dir / (bname + ".trashinfo");
			if (fs::exists(inf, ec)) {
				std::ifstream tin(inf); std::string ln;
				while (std::getline(tin, ln)) {
					while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
					if (ln.rfind("DeletionDate=", 0) == 0) { del_date = ln.substr(13); break; }
				}
			}
			GIcon* gicon = is_dir ? g_themed_icon_new("folder") : create_file_gicon(de.path().string(), bname);
			GdkPixbuf* pix = nullptr; GdkPixbuf* small_pix = nullptr;
			if (gicon) {
				GtkIconInfo* il = gtk_icon_theme_lookup_by_gicon(theme, gicon, app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN);
				if (il) { pix = gtk_icon_info_load_icon(il, nullptr); g_object_unref(il); }
				GtkIconInfo* is = gtk_icon_theme_lookup_by_gicon(theme, gicon, sm_sz, GTK_ICON_LOOKUP_USE_BUILTIN);
				if (is) { small_pix = gtk_icon_info_load_icon(is, nullptr); g_object_unref(is); }
				g_object_unref(gicon);
			}
			gchar* esc_name = g_uri_escape_string(bname.c_str(), nullptr, TRUE);
			std::string trash_uri = "trash:///" + std::string(esc_name ? esc_name : bname);
			g_free(esc_name);
			std::string size_str = is_dir ? "--" : format_compact_file_size(sz);
			GtkTreeIter iter;
			gtk_list_store_insert_with_values(tab->store, &iter, -1,
				COL_PIXBUF, pix, COL_SMALL_PIXBUF, small_pix,
				COL_NAME, bname.c_str(), COL_ICON_NAME, make_icon_label(bname, std::max(72, app->config.icon_size + 44)).c_str(),
				COL_SIZE_STR, size_str.c_str(), COL_DATE_STR, del_date.c_str(),
				COL_PATH, trash_uri.c_str(), COL_IS_DIR, is_dir,
				COL_RAW_SIZE, static_cast<guint64>(is_dir ? 0 : sz), -1);
			if (pix) g_object_unref(pix);
			if (small_pix) g_object_unref(small_pix);
		}
	}

	if (seen_names.empty()) {
		GFile* trash_root = g_file_new_for_uri("trash:///");
		struct TrashAsyncCtx { AppState* app; GtkWidget* win; uint64_t tid; };
		auto* tc = new TrashAsyncCtx{app, app->window, tab->id};
		if (tc->win) g_object_add_weak_pointer(G_OBJECT(tc->win), reinterpret_cast<gpointer*>(&tc->win));
		g_file_enumerate_children_async(trash_root, "standard::name,standard::display-name,standard::size,standard::type,standard::icon,trash::*",
			G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, nullptr, +[](GObject* src, GAsyncResult* res, gpointer d) {
			std::unique_ptr<TrashAsyncCtx> h(static_cast<TrashAsyncCtx*>(d));
			if (h->win) g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
			GFileEnumerator* en = g_file_enumerate_children_finish(G_FILE(src), res, nullptr);
			if (!en) return;
			if (!h->win || !h->app || h->app->window != h->win) { g_object_unref(en); return; }
			auto it = h->app->tabs_by_id.find(h->tid);
			TabContext* t = (it != h->app->tabs_by_id.end()) ? it->second : nullptr;
			if (!t || t->current_path != "trash:///") { g_object_unref(en); return; }
			GtkIconTheme* th = gtk_icon_theme_get_default();
			int sm_s = get_small_icon_size(h->app->config.icon_size);
			while (GFileInfo* info = g_file_enumerator_next_file(en, nullptr, nullptr)) {
				const char* raw_name = g_file_info_get_name(info);
				const char* disp_name = g_file_info_get_display_name(info);
				std::string name = disp_name ? disp_name : (raw_name ? raw_name : "Item");
				bool is_dir = (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY);
				goffset sz = g_file_info_get_size(info);
				GFile* child_gf = g_file_enumerator_get_child(en, info);
				char* exact_uri = child_gf ? g_file_get_uri(child_gf) : nullptr;
				std::string trash_uri = exact_uri ? exact_uri : ("trash:///" + std::string(raw_name ? raw_name : ""));
				g_free(exact_uri);
				if (child_gf) g_object_unref(child_gf);
				GIcon* gicon = g_file_info_get_icon(info);
				GdkPixbuf *pix = nullptr, *small_pix = nullptr;
				if (gicon) {
					if (auto* il = gtk_icon_theme_lookup_by_gicon(th, gicon, h->app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN)) { pix = gtk_icon_info_load_icon(il, nullptr); g_object_unref(il); }
					if (auto* is = gtk_icon_theme_lookup_by_gicon(th, gicon, sm_s, GTK_ICON_LOOKUP_USE_BUILTIN)) { small_pix = gtk_icon_info_load_icon(is, nullptr); g_object_unref(is); }
				}
				std::string size_str = is_dir ? "--" : format_compact_file_size(sz);
				const char* del_date = g_file_info_get_attribute_string(info, "trash::deletion-date");
				GtkTreeIter iter;
				gtk_list_store_insert_with_values(t->store, &iter, -1,
					COL_PIXBUF, pix, COL_SMALL_PIXBUF, small_pix,
					COL_NAME, name.c_str(), COL_ICON_NAME, make_icon_label(name, std::max(72, h->app->config.icon_size + 44)).c_str(),
					COL_SIZE_STR, size_str.c_str(), COL_DATE_STR, del_date ? del_date : "",
					COL_PATH, trash_uri.c_str(), COL_IS_DIR, is_dir,
					COL_RAW_SIZE, static_cast<guint64>(is_dir ? 0 : sz), -1);
				if (pix) g_object_unref(pix);
				if (small_pix) g_object_unref(small_pix);
				g_object_unref(info);
			}
			g_object_unref(en);
			update_empty_folder_overlay(h->app, t);
		}, tc);
		g_object_unref(trash_root);
	}

	sync_active_view_model(tab);
	update_empty_folder_overlay(app, tab);
	rebuild_titlebar_tabs(app);
}

static void invalidate_dir_cache_for_path(AppState* app, const std::string& path);
void app_refresh_active_dir(AppState* app);

void restore_trash_items(AppState* app, const std::vector<std::string>& uris) {
	if (!app || uris.empty()) return;
	std::error_code ec;
	const char* hm = std::getenv("HOME");
	fs::path data_dir(g_get_user_data_dir());
	fs::path tf = data_dir / "Trash/files";
	fs::path ti = data_dir / "Trash/info";
	for (const auto& uri : uris) {
		if (uri.rfind("trash:///", 0) != 0) continue;
		std::string rel = uri.substr(9);
		gchar* un = g_uri_unescape_string(rel.c_str(), nullptr);
		std::string bn = un ? un : rel; g_free(un);
		while (!bn.empty() && bn.back() == '/') bn.pop_back();
		if (bn.find('/') != std::string::npos) bn = fs::path(bn).filename().string();
		bool ok_loc = false;
		if (!bn.empty()) {
			fs::path sf = tf / bn, inf = ti / (bn + ".trashinfo"); ec.clear();
			if (fs::symlink_status(sf, ec).type() != fs::file_type::not_found && fs::exists(inf, ec)) {
				std::ifstream f(inf); std::string ln, raw;
				while (std::getline(f, ln)) { while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back(); if (ln.rfind("Path=", 0) == 0) { raw = ln.substr(5); break; } }
				f.close();
				if (!raw.empty()) {
					gchar* uo = g_uri_unescape_string(raw.c_str(), nullptr); std::string os = uo ? uo : raw; g_free(uo);
					while (os.size() > 1 && os.back() == '/') os.pop_back();
					if (!os.empty() && os[0] != '/' && hm) os = std::string(hm) + "/" + os;
					fs::path dp(os);
					ec.clear();
					fs::create_directories(dp.parent_path(), ec);
					ec.clear();
					if (fs::symlink_status(dp, ec).type() != fs::file_type::not_found) dp = make_unique_renamed_path(dp);
					ec.clear();
					fs::rename(sf, dp, ec);
					bool moved_ok = !ec;
					if (!moved_ok) {
						std::error_code copy_ec;
						fs::copy(sf, dp, fs::copy_options::recursive | fs::copy_options::copy_symlinks, copy_ec);
						if (!copy_ec) {
							std::error_code rm_ec;
							fs::remove_all(sf, rm_ec);
							moved_ok = true;
						} else {
							std::error_code clean_ec;
							fs::remove_all(dp, clean_ec);
						}
					}
					if (moved_ok) {
						std::error_code inf_ec;
						fs::remove(inf, inf_ec);
						invalidate_dir_cache_for_path(app, dp.parent_path().string());
						ok_loc = true;
					}
				}
			}
		}
		if (!ok_loc) {
			GFile* gf = g_file_new_for_uri(uri.c_str());
			GError* qerr = nullptr;
			GFileInfo* info = g_file_query_info(gf, "trash::orig-path", G_FILE_QUERY_INFO_NONE, nullptr, &qerr);
			if (qerr) { g_error_free(qerr); qerr = nullptr; }
			if (info) {
				const char* orig = g_file_info_get_attribute_byte_string(info, "trash::orig-path");
				if (orig && *orig) {
					gchar* unesc = g_uri_unescape_string(orig, nullptr); std::string orig_str = unesc ? unesc : orig; g_free(unesc);
					while (orig_str.size() > 1 && orig_str.back() == '/') orig_str.pop_back();
					if (!orig_str.empty() && orig_str[0] != '/' && hm) orig_str = std::string(hm) + "/" + orig_str;
					fs::path dst_p(orig_str); fs::create_directories(dst_p.parent_path(), ec);
					if (fs::symlink_status(dst_p, ec).type() != fs::file_type::not_found) dst_p = make_unique_renamed_path(dst_p);
					GFile* dest = g_file_new_for_path(dst_p.c_str());
					GError* merr = nullptr;
					g_file_move(gf, dest, G_FILE_COPY_NO_FALLBACK_FOR_MOVE, nullptr, nullptr, nullptr, &merr);
					if (merr) g_error_free(merr);
					g_object_unref(dest);
					invalidate_dir_cache_for_path(app, dst_p.parent_path().string());
				}
				g_object_unref(info);
			}
			g_object_unref(gf);
		}
	}
	update_trash_sidebar_icon(app, true);
	auto* tr_p = new std::pair<AppState*, GtkWidget*>(app, app->window);
	if (tr_p->second) g_object_add_weak_pointer(G_OBJECT(tr_p->second), reinterpret_cast<gpointer*>(&tr_p->second));
	g_timeout_add(60, +[](gpointer d) -> gboolean {
		std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(d));
		if (h->second) { g_object_remove_weak_pointer(G_OBJECT(h->second), reinterpret_cast<gpointer*>(&h->second)); if (h->first && h->first->window == h->second) app_refresh_active_dir(h->first); }
		return G_SOURCE_REMOVE;
	}, tr_p);
}

void show_desktop_osd(AppState* app, const std::string& msg);
void show_root_auth_and_run(const std::string& raw_target, GtkWindow* parent);
void empty_trash_bin(AppState* app) {
	if (!app) return;
	GtkWidget* dlg = gtk_message_dialog_new(
		GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL,
		GTK_MESSAGE_WARNING,
		GTK_BUTTONS_NONE,
		"Are you sure you want to permanently erase all items in the Trash?"
	);
	gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Empty Trash", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
	if (GtkWidget* eb = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT))
		gtk_style_context_add_class(gtk_widget_get_style_context(eb), "destructive-action");
	gint res = gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
	if (res != GTK_RESPONSE_ACCEPT) return;

	auto* pair = new std::pair<AppState*, GtkWidget*>(app, app->window);
	if (pair->second) g_object_add_weak_pointer(G_OBJECT(pair->second), reinterpret_cast<gpointer*>(&pair->second));
	std::thread([pair]() {
		std::error_code ec;
		fs::path data_dir(g_get_user_data_dir());
		for (const char* sub : {"Trash/files", "Trash/info"}) {
			fs::path dir = data_dir / sub;
			if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
				for (const auto& de : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
					fs::remove_all(de.path(), ec);
				}
			}
		}
		if (is_trash_non_empty()) {
			GFile* trash_root = g_file_new_for_uri("trash:///");
			GFileEnumerator* enumerator = g_file_enumerate_children(trash_root, "standard::name", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
			if (enumerator) {
				GFileInfo* info = nullptr;
				while ((info = g_file_enumerator_next_file(enumerator, nullptr, nullptr)) != nullptr) {
					GFile* child = g_file_get_child(trash_root, g_file_info_get_name(info));
					g_file_delete(child, nullptr, nullptr);
					g_object_unref(child);
					g_object_unref(info);
				}
				g_object_unref(enumerator);
			}
			g_object_unref(trash_root);
		}
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(d));
			if (h->second && h->first && h->first->window == h->second) {
				g_object_remove_weak_pointer(G_OBJECT(h->second), reinterpret_cast<gpointer*>(&h->second));
				update_trash_sidebar_icon(h->first, true);
				app_refresh_active_dir(h->first);
				show_desktop_osd(h->first, "Trash Emptied");
			}
			return G_SOURCE_REMOVE;
		}, pair);
	}).detach();
}

static void invalidate_dir_cache_for_path(AppState* app, const std::string& path);

static void attach_directory_monitor(AppState* app, TabContext* tab, const std::string& path) {
	if (tab->dir_monitor) {
		g_file_monitor_cancel(tab->dir_monitor);
		g_object_unref(tab->dir_monitor);
		tab->dir_monitor = nullptr;
	}
	if (tab->monitor_timer != 0) {
		g_source_remove(tab->monitor_timer);
		tab->monitor_timer = 0;
	}
	GFile* gf = (path == "trash:///") ? g_file_new_for_uri("trash:///") : g_file_new_for_path(path.c_str());
	tab->dir_monitor = g_file_monitor_directory(gf, G_FILE_MONITOR_NONE, nullptr, nullptr);
	g_object_unref(gf);

	if (tab->dir_monitor) {
		auto* pair = new std::pair<AppState*, TabContext*>(app, tab);
		g_signal_connect_data(
			tab->dir_monitor,
			"changed",
			G_CALLBACK((+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent ev, gpointer d) {
				if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED || ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) return;
				auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
				if (g_get_monotonic_time() - p->second->last_populated_us < 650000ULL) return;
				if (p->second->monitor_timer == 0) {
					auto* mreq = new std::pair<AppState*, uint64_t>(p->first, p->second->id);
					p->second->monitor_timer = g_timeout_add_full(G_PRIORITY_DEFAULT, 450, +[](gpointer td) -> gboolean {
						auto* pr = static_cast<std::pair<AppState*, uint64_t>*>(td);
						if (!pr->first || !pr->first->window) return G_SOURCE_REMOVE;
						auto it = pr->first->tabs_by_id.find(pr->second);
						if (it == pr->first->tabs_by_id.end()) return G_SOURCE_REMOVE;
						TabContext* t = it->second;
						t->monitor_timer = 0;
						invalidate_dir_cache_for_path(pr->first, t->current_path);
						if (gtk_widget_get_mapped(pr->first->window)) {
							populate_directory(pr->first, t, t->current_path);
						}
						update_trash_sidebar_icon(pr->first);
						return G_SOURCE_REMOVE;
					}, mreq, [](gpointer td) { delete static_cast<std::pair<AppState*, uint64_t>*>(td); });
				}
			})),
			pair,
			[](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, TabContext*>*>(d); },
			static_cast<GConnectFlags>(0)
		);
	}
}

void create_new_tab(AppState* app, const std::string& path);
static void update_selection_statusbar(AppState* app, TabContext* tab);

static void remove_paths_from_open_tabs(AppState* app, const std::vector<std::string>& paths) {
	if (!app || paths.empty()) return;
	std::unordered_set<std::string> rm_set(paths.begin(), paths.end());
	std::unordered_set<std::string> parent_dirs;
	for (const auto& fp : paths) {
		parent_dirs.insert(fs::path(fp).parent_path().string());
		if (auto tit = app->thumb_cache.find(fp); tit != app->thumb_cache.end()) {
			if (tit->second.first) g_object_unref(tit->second.first);
			if (tit->second.second) g_object_unref(tit->second.second);
			app->thumb_cache.erase(tit);
		}
	}
	for (const auto& d : parent_dirs) {
		for (auto it = app->dir_cache.begin(); it != app->dir_cache.end(); ) {
			if (it->path == d) { if (it->store) g_object_unref(it->store); it = app->dir_cache.erase(it); }
			else ++it;
		}
	}
	for (auto& kv : app->tabs_by_id) {
		TabContext* t = kv.second;
		if (!t || !t->store || !parent_dirs.count(t->current_path)) continue;
		GtkTreeModel* mdl = GTK_TREE_MODEL(t->store);
		GtkTreeIter iter;
		gboolean valid = gtk_tree_model_get_iter_first(mdl, &iter);
		while (valid) {
			gchar* row_p = nullptr;
			gtk_tree_model_get(mdl, &iter, COL_PATH, &row_p, -1);
			bool hit = (row_p && rm_set.count(row_p) > 0);
			g_free(row_p);
			if (hit) valid = gtk_list_store_remove(t->store, &iter);
			else valid = gtk_tree_model_iter_next(mdl, &iter);
		}
		t->last_populated_us = g_get_monotonic_time();
		if (t->monitor_timer != 0) { g_source_remove(t->monitor_timer); t->monitor_timer = 0; }
		update_empty_folder_overlay(app, t);
		if (t == get_active_tab(app)) update_selection_statusbar(app, t);
	}
}

void perform_delete_paths(AppState* app, const std::vector<std::string>& paths, bool permanent);
bool can_trash_path(const std::string& path);

std::string detect_file_content_type_fd(int dir_fd, const std::string& full_path, const std::string& filename, bool check_magic = true, bool known_reg = false) {
	size_t fn_len = filename.size();
	if ((fn_len >= 3 && g_ascii_strcasecmp(filename.c_str() + fn_len - 3, ".sh") == 0) ||
	    (fn_len >= 5 && g_ascii_strcasecmp(filename.c_str() + fn_len - 5, ".bash") == 0)) {
		return "application/x-shellscript";
	}
	gboolean uncertain = FALSE;
	gchar* ctype = g_content_type_guess(filename.c_str(), nullptr, 0, &uncertain);
	if (ctype && !uncertain && g_strcmp0(ctype, "application/octet-stream") != 0) {
		std::string res(ctype);
		g_free(ctype);
		return res;
	}
	if (!check_magic) {
		std::string res = ctype ? ctype : "text/plain";
		if (ctype) g_free(ctype);
		return res;
	}
	if (ctype) g_free(ctype);

	auto is_virtual_path = [](const std::string& p) {
		return p == "/dev" || p.rfind("/dev/", 0) == 0 ||
		       p == "/proc" || p.rfind("/proc/", 0) == 0 ||
		       p == "/sys" || p.rfind("/sys/", 0) == 0;
	};
	unsigned char hdr[64] = {0};
	size_t nread = 0;
	if (!is_virtual_path(full_path)) {
		bool is_reg = known_reg;
		if (!is_reg && dir_fd < 0) {
			struct stat st{};
			is_reg = (stat(full_path.c_str(), &st) == 0 && S_ISREG(st.st_mode));
		}
		if (is_reg) {
			int fd = (dir_fd >= 0)
				? openat(dir_fd, filename.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)
				: open(full_path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
			if (fd >= 0) {
				ssize_t r = read(fd, hdr, sizeof(hdr));
				if (r > 0) nread = static_cast<size_t>(r);
				close(fd);
			}
		}
	}
	if (nread >= 4 && hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') {
		return "application/x-executable";
	}
	if (nread >= 2 && hdr[0] == '#' && hdr[1] == '!') {
		std::string_view line(reinterpret_cast<const char*>(hdr), nread);
		size_t nl = line.find_first_of("\r\n");
		if (nl != std::string_view::npos) line = line.substr(0, nl);
		if (line.find("python3") != std::string_view::npos) return "text/x-python3";
		if (line.find("python") != std::string_view::npos) return "text/x-python";
		auto next_tok = [&](size_t& pos) -> std::string_view {
			while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
			size_t st = pos;
			while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t') ++pos;
			return line.substr(st, pos - st);
		};
		auto base_of = [](std::string_view sv) -> std::string_view {
			size_t sl = sv.rfind('/');
			return (sl == std::string_view::npos) ? sv : sv.substr(sl + 1);
		};
		size_t pos = 2;
		std::string_view base = base_of(next_tok(pos));
		if (base == "env") {
			std::string_view arg = next_tok(pos);
			if (arg == "-S") arg = next_tok(pos);
			base = base_of(arg);
		}
		if (base == "sh" || base == "bash" || base == "dash" || base == "zsh" || base == "ksh" || base == "ash") {
			return "application/x-shellscript";
		}
	}
	ctype = g_content_type_guess(filename.c_str(), nread > 0 ? hdr : nullptr, nread, &uncertain);
	std::string res = ctype ? ctype : "application/octet-stream";
	if (ctype) g_free(ctype);
	return res;
}

std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic) {
	return detect_file_content_type_fd(-1, full_path, filename, check_magic, false);
}

GIcon* create_file_gicon(const std::string& full_path, const std::string& filename) {
	std::string ctype = detect_file_content_type(full_path, filename);
	if (ctype == "application/x-executable" || ctype == "application/x-sharedlib" || ctype == "application/x-pie-executable") {
		return g_themed_icon_new_with_default_fallbacks("application-x-executable");
	}
	if (ctype == "application/x-shellscript" || ctype == "text/x-shellscript") {
		return g_themed_icon_new_with_default_fallbacks("text-x-script");
	}
	GIcon* gicon = g_content_type_get_icon(ctype.c_str());
	return gicon ? gicon : g_themed_icon_new("text-x-generic");
}

bool is_executable_or_script(const std::string& path) {
	std::error_code ec;
	if (!fs::is_regular_file(path, ec)) return false;
	std::string ctype = detect_file_content_type(path, fs::path(path).filename().string());
	bool is_bin = (ctype == "application/x-executable" || ctype == "application/x-sharedlib" || ctype == "application/x-pie-executable");
	return is_bin && access(path.c_str(), X_OK) == 0;
}

std::string get_default_app_label_for_file(const std::string& path) {
	std::string ctype = detect_file_content_type(path, fs::path(path).filename().string());
	GAppInfo* app_info = g_app_info_get_default_for_type(ctype.c_str(), FALSE);
	if (!app_info) return "Open";
	const char* disp = g_app_info_get_display_name(app_info);
	if (!disp) disp = g_app_info_get_name(app_info);
	std::string res = (disp && *disp) ? ("Open with \"" + std::string(disp) + "\"") : "Open";
	g_object_unref(app_info);
	return res;
}

void execute_local_program(const std::string& path) {
	std::string ctype = detect_file_content_type(path, fs::path(path).filename().string());
	std::string workdir = fs::path(path).parent_path().string();
	if (ctype == "application/x-shellscript" || ctype == "text/x-shellscript") {
		char magic[2] = {0, 0};
		std::ifstream f(path, std::ios::binary);
		bool has_shebang = (f && f.read(magic, 2) && magic[0] == '#' && magic[1] == '!');
		if (has_shebang) {
			gchar* argv_direct[] = { const_cast<gchar*>(path.c_str()), nullptr };
			g_spawn_async(workdir.empty() ? nullptr : workdir.c_str(), argv_direct, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
		} else {
			gchar* argv_sh[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>(path.c_str()), nullptr };
			g_spawn_async(workdir.empty() ? nullptr : workdir.c_str(), argv_sh, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
		}
	} else if (ctype == "text/x-python3" || ctype == "text/x-python") {
		gchar* py_bin = g_find_program_in_path(ctype == "text/x-python3" ? "python3" : "python");
		if (!py_bin) py_bin = g_find_program_in_path("python3");
		if (!py_bin) py_bin = g_find_program_in_path("python");
		if (py_bin) {
			gchar* argv_py[] = { py_bin, const_cast<gchar*>(path.c_str()), nullptr };
			g_spawn_async(workdir.empty() ? nullptr : workdir.c_str(), argv_py, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
			g_free(py_bin);
		}
	} else {
		gchar* argv_exec[] = { const_cast<gchar*>(path.c_str()), nullptr };
		g_spawn_async(workdir.empty() ? nullptr : workdir.c_str(), argv_exec, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
	}
}

void launch_local_file_uri(const std::string& path) {
	if (path.rfind("trash:///", 0) == 0) return;
	std::error_code ec;
	if (fs::is_regular_file(path, ec) && access(path.c_str(), X_OK) == 0) {
		std::string ctype = detect_file_content_type(path, fs::path(path).filename().string());
		if (ctype == "application/x-executable" || ctype == "application/x-sharedlib" || ctype == "application/x-pie-executable") {
			execute_local_program(path);
			return;
		}
	}

	gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
	if (uri) {
		g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
		g_free(uri);
	}
}

void refresh_sidebar(AppState* app);

void set_active_view_mode(AppState* app, const std::string& mode);

void show_context_menu(AppState* app, GdkEventButton* event, const std::vector<std::string>& filepaths, bool is_background);

bool is_supported_image(const std::string& ext) {
	std::string e = to_lower(ext);
	return (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".svg" || e == ".gif" || e == ".webp");
}

bool is_supported_audio(const std::string& ext) {
	std::string e = to_lower(ext);
	return (e == ".wav" || e == ".mp3" || e == ".ogg" || e == ".oga" || e == ".opus" || e == ".flac" || e == ".m4a" || e == ".aac");
}

static bool wildcard_match(const std::string& pat, const std::string& text) {
	return fnmatch(pat.c_str(), text.c_str(), FNM_CASEFOLD) == 0;
}

void navigate_to(AppState* app, TabContext* tab, const std::string& path) {
	std::error_code ec;
	if (!archive_vfs::is_archive_uri(path) && path != "trash:///" && path != "computer:///" && path != "network:///" && (!fs::exists(path, ec) || !fs::is_directory(path, ec))) return;
	app->typeahead_query.clear();
	if (app->typeahead_timer != 0) { g_source_remove(app->typeahead_timer); app->typeahead_timer = 0; }
	if (!tab->current_path.empty() && tab->current_path != path) {
		if (tab->back_history.size() >= 64) tab->back_history.erase(tab->back_history.begin());
		tab->back_history.push_back(tab->current_path);
		tab->forward_history.clear();
	}
	populate_directory(app, tab, path);
}

void go_back(AppState* app, TabContext* tab) {
	if (!tab || tab->back_history.empty()) return;
	std::string prev = tab->back_history.back();
	tab->back_history.pop_back();
	if (!tab->current_path.empty()) tab->forward_history.push_back(tab->current_path);
	populate_directory(app, tab, prev);
}

void go_forward(AppState* app, TabContext* tab) {
	if (!tab || tab->forward_history.empty()) return;
	std::string next = tab->forward_history.back();
	tab->forward_history.pop_back();
	if (!tab->current_path.empty()) tab->back_history.push_back(tab->current_path);
	populate_directory(app, tab, next);
}

static void jump_history_to(AppState* app, TabContext* tab, bool is_back, size_t steps) {
	if (!app || !tab || steps == 0) return;
	auto& src_h = is_back ? tab->back_history : tab->forward_history;
	auto& dst_h = is_back ? tab->forward_history : tab->back_history;
	if (steps > src_h.size()) steps = src_h.size();
	std::string target;
	for (size_t i = 0; i < steps; ++i) {
		if (!tab->current_path.empty()) dst_h.push_back(tab->current_path);
		target = std::move(src_h.back());
		src_h.pop_back();
		tab->current_path = target;
	}
	if (!target.empty()) populate_directory(app, tab, target);
}

static void sync_nav_buttons(AppState* app) {
	if (!app) return;
	TabContext* tab = get_active_tab(app);
	bool can_back = (tab && !tab->back_history.empty());
	bool can_fwd = (tab && !tab->forward_history.empty());
	if (app->back_btn) gtk_widget_set_sensitive(app->back_btn, can_back);
	if (app->back_drop_btn) gtk_widget_set_sensitive(app->back_drop_btn, can_back);
	if (app->fwd_btn) gtk_widget_set_sensitive(app->fwd_btn, can_fwd);
	if (app->fwd_drop_btn) gtk_widget_set_sensitive(app->fwd_drop_btn, can_fwd);
}

static void show_history_popup_menu(AppState* app, GtkWidget* btn, GdkEventButton* ev, bool is_back) {
	TabContext* tab = get_active_tab(app);
	if (!tab) return;
	const auto& hist = is_back ? tab->back_history : tab->forward_history;
	if (hist.empty()) return;
	GtkWidget* menu = create_self_unreffing_menu();
	size_t limit = std::min<size_t>(hist.size(), 15);
	for (size_t step = 1; step <= limit; ++step) {
		const std::string& p_str = hist[hist.size() - step];
		std::string lbl;
		if (archive_vfs::is_archive_uri(p_str)) {
			auto [af, in_p] = archive_vfs::split_archive_uri(p_str);
			lbl = in_p.empty() ? fs::path(af).filename().string() : fs::path(in_p).filename().string();
		} else {
			lbl = (p_str == "/") ? "File System" : (p_str == "trash:///") ? "Trash"
				: (p_str == "computer:///") ? "Computer" : fs::path(p_str).filename().string();
		}
		if (lbl.empty()) lbl = p_str;
		const char* ico = (p_str == "trash:///") ? "user-trash-symbolic"
			: (p_str == "computer:///") ? "computer-symbolic" : "folder-symbolic";
		struct HistJump { AppState* app; uint64_t tid; bool back; size_t steps; };
		auto* hj = new HistJump{app, tab->id, is_back, step};
		GtkWidget* item = add_menu_item(menu, lbl.c_str(), nullptr, nullptr, ico);
		gtk_widget_set_tooltip_text(item, p_str.c_str());
		g_signal_connect_data(item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* h = static_cast<HistJump*>(d);
			auto it = h->app->tabs_by_id.find(h->tid);
			if (it != h->app->tabs_by_id.end()) jump_history_to(h->app, it->second, h->back, h->steps);
		})), hj, [](gpointer d, GClosure*) { delete static_cast<HistJump*>(d); }, static_cast<GConnectFlags>(0));
	}
	gtk_widget_show_all(menu);
	if (ev) safe_popup_menu_at_pointer(menu, ev);
	else gtk_menu_popup_at_widget(GTK_MENU(menu), btn, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, nullptr);
}

static std::atomic<uint64_t> g_path_comp_gen{0};

static void set_addressbar_mode(AppState* app, bool edit_mode) {
	g_path_comp_gen.fetch_add(1);
	if (!app || !app->path_stack) return;
	if (edit_mode) {
		gtk_stack_set_visible_child_name(GTK_STACK(app->path_stack), "entry");
		gtk_widget_grab_focus(app->path_entry);
		gtk_editable_select_region(GTK_EDITABLE(app->path_entry), 0, -1);
	} else if (g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(app->path_stack)), "breadcrumb") != 0) {
		gtk_stack_set_visible_child_name(GTK_STACK(app->path_stack), "breadcrumb");
	}
}

static const GtkTargetEntry crumb_dnd_targets[] = {
	{ const_cast<gchar*>("text/uri-list"), 0, 0 }
};
static void transfer_uris_to_target(AppState* app, gchar** uris, const std::string& dest_dir, bool is_copy);

void update_addressbar(AppState* app, const std::string& path) {
	sync_nav_buttons(app);
	if (!app || !app->path_entry || !app->breadcrumb_box) return;
	app->current_addressbar_path = path;
	if (app->window) {
		std::string title_path = path;
		while (title_path.size() > 1 && title_path.back() == '/') title_path.pop_back();
		std::string title_name;
		if (title_path == "/") title_name = "File System";
		else if (title_path == "trash:///" || title_path == "Trash") title_name = "Trash";
		else if (title_path == "computer:///" || title_path == "Computer") title_name = "Computer";
		else if (title_path == "network:///" || title_path == "Network") title_name = "Network";
		else if (archive_vfs::is_archive_uri(title_path)) {
			auto [af, in_p] = archive_vfs::split_archive_uri(title_path);
			title_name = in_p.empty() ? fs::path(af).filename().string() : fs::path(in_p).filename().string();
		} else if (!title_path.empty()) title_name = fs::path(title_path).filename().string();
		std::string win_title = title_name.empty() ? "Thunar++" : (title_name + " - Thunar++");
		gtk_window_set_title(GTK_WINDOW(app->window), win_title.c_str());
		std::string stamp = (path == "Trash") ? "trash:///" : ((path == "Computer") ? "computer:///" : path);
		g_object_set_data_full(G_OBJECT(app->window), "tpp_launch_uri", g_strdup(stamp.c_str()), g_free);
		if (!stamp.empty()) stamp_x11_launch_uri(app->window, stamp.c_str(), static_cast<int>(stamp.size()));
	}
	if (g_strcmp0(gtk_entry_get_text(GTK_ENTRY(app->path_entry)), path.c_str()) != 0) {
		gtk_entry_set_text(GTK_ENTRY(app->path_entry), path.c_str());
	}

	GList* children = gtk_container_get_children(GTK_CONTAINER(app->breadcrumb_box));
	for (GList* iter = children; iter != nullptr; iter = g_list_next(iter))
		gtk_widget_destroy(GTK_WIDGET(iter->data));
	g_list_free(children);

	if (path.empty()) {
		set_addressbar_mode(app, false);
		return;
	}

	std::string clean_path = path;
	while (clean_path.size() > 1 && clean_path.back() == '/') clean_path.pop_back();
	std::vector<std::pair<std::string, std::string>> segments;
	if (clean_path == "Computer" || clean_path == "computer:///") {
		segments.push_back({"Computer", "computer:///"});
	} else if (clean_path == "Network" || clean_path == "network:///") {
		segments.push_back({"Network", "network:///"});
	} else if (archive_vfs::is_archive_uri(clean_path)) {
		auto [arc_f, inner] = archive_vfs::split_archive_uri(clean_path);
		fs::path accum;
		for (const auto& part : fs::path(arc_f)) {
			std::string l = part.string();
			if (l.empty()) continue;
			accum /= part;
			segments.push_back({l == "/" ? "File System" : l, accum.string()});
		}
		if (!segments.empty()) segments.back().second = archive_vfs::make_archive_uri(arc_f);
		std::string sub_acc;
		for (const auto& part : fs::path(inner)) {
			std::string l = part.string();
			if (l.empty() || l == ".") continue;
			sub_acc = sub_acc.empty() ? l : (sub_acc + "/" + l);
			segments.push_back({l, archive_vfs::make_archive_uri(arc_f, sub_acc)});
		}
	} else {
		fs::path p(clean_path);
		fs::path accum;
		for (const auto& part : p) {
			std::string label = part.string();
			if (label.empty()) continue;
			accum /= part;
			if (label == "/") label = "File System";
			segments.push_back({label, accum.string()});
		}
	}

	auto make_crumb_btn = [&](size_t idx) -> GtkWidget* {
		GtkWidget* btn = gtk_button_new_with_label(segments[idx].first.c_str());
		gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
		if (idx == 0) {
			gtk_button_set_image(GTK_BUTTON(btn), gtk_image_new_from_icon_name("drive-harddisk-symbolic", GTK_ICON_SIZE_MENU));
			gtk_button_set_always_show_image(GTK_BUTTON(btn), TRUE);
		}
		if (idx + 1 == segments.size()) {
			GtkStyleContext* ctx = gtk_widget_get_style_context(btn);
			gtk_style_context_add_class(ctx, "suggested-action");
		}
		auto* cd = new CrumbData{app, segments[idx].second};
		g_signal_connect_data(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* c = static_cast<CrumbData*>(d);
			TabContext* tab = get_active_tab(c->app);
			if (tab) navigate_to(c->app, tab, c->path);
			else create_new_tab(c->app, c->path);
		})), cd, [](gpointer d, GClosure*) { delete static_cast<CrumbData*>(d); }, static_cast<GConnectFlags>(0));
		gtk_widget_add_events(btn, GDK_BUTTON_PRESS_MASK);
		g_signal_connect(btn, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
				auto* c = static_cast<CrumbData*>(d);
				if (c && !c->path.empty()) create_new_tab(c->app, c->path);
				return TRUE;
			}
			return FALSE;
		})), cd);
		gtk_drag_dest_set(btn, GTK_DEST_DEFAULT_ALL, crumb_dnd_targets, 1, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
		g_signal_connect(btn, "drag-data-received", G_CALLBACK((+[](GtkWidget*, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel_data, guint, guint time, gpointer d) {
			auto* c = static_cast<CrumbData*>(d);
			gchar** uris = gtk_selection_data_get_uris(sel_data);
			if (uris && !c->path.empty()) {
				bool is_copy = (gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
				transfer_uris_to_target(c->app, uris, c->path, is_copy);
				gtk_drag_finish(ctx, TRUE, FALSE, time);
			} else {
				gtk_drag_finish(ctx, FALSE, FALSE, time);
			}
			if (uris) g_strfreev(uris);
		})), cd);
		gtk_widget_show_all(btn);
		return btn;
	};

	auto measure_w = [](GtkWidget* w) -> int {
		int min_w = 0, nat_w = 0;
		gtk_widget_get_preferred_width(w, &min_w, &nat_w);
		return std::max(min_w, nat_w);
	};

	int avail_w = app->path_stack ? gtk_widget_get_allocated_width(app->path_stack) : 0;
	if (avail_w < 120) avail_w = std::max(300, app->config.window_width - 360);
	avail_w -= 56; // Reserve space for right-hand Edit button & padding

	std::vector<GtkWidget*> btns(segments.size(), nullptr);
	for (size_t i = 0; i < segments.size(); ++i) {
		btns[i] = make_crumb_btn(i);
	}

	const int sep_w = 16;
	const int overflow_w = 48; // "..." button + separator
	int used_w = measure_w(btns.back());
	size_t first_visible = segments.size() - 1;

	for (size_t i = segments.size() - 1; i > 0; ) {
		--i;
		int w_i = measure_w(btns[i]) + sep_w;
		int reserve_left = (i > 0) ? overflow_w : 0;
		if (used_w + w_i + reserve_left <= avail_w) {
			used_w += w_i;
			first_visible = i;
		} else {
			break;
		}
	}

	auto add_sep = [&]() {
		GtkWidget* sep = gtk_label_new("›");
		gtk_widget_set_opacity(sep, 0.55);
		gtk_box_pack_start(GTK_BOX(app->breadcrumb_box), sep, FALSE, FALSE, 2);
	};

	if (first_visible > 0) {
		GtkWidget* overflow_btn = gtk_menu_button_new();
		gtk_button_set_label(GTK_BUTTON(overflow_btn), "...");
		gtk_button_set_relief(GTK_BUTTON(overflow_btn), GTK_RELIEF_NONE);
		gtk_widget_set_tooltip_text(overflow_btn, "Show hidden parent folders");

		GtkWidget* overflow_menu = gtk_menu_new();
		for (size_t h = 0; h < first_visible; ++h) {
			GtkWidget* mitem = gtk_menu_item_new();
			GtkWidget* mbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			const char* ico = (h == 0) ? "drive-harddisk-symbolic" : "folder-symbolic";
			gtk_box_pack_start(GTK_BOX(mbox), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
			GtkWidget* mlbl = gtk_label_new(segments[h].first.c_str());
			gtk_widget_set_halign(mlbl, GTK_ALIGN_START);
			gtk_box_pack_start(GTK_BOX(mbox), mlbl, TRUE, TRUE, 0);
			gtk_container_add(GTK_CONTAINER(mitem), mbox);

			auto* cd = new CrumbData{app, segments[h].second};
			g_signal_connect_data(mitem, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* c = static_cast<CrumbData*>(d);
				TabContext* tab = get_active_tab(c->app);
				if (tab) navigate_to(c->app, tab, c->path);
				else create_new_tab(c->app, c->path);
			})), cd, [](gpointer d, GClosure*) { delete static_cast<CrumbData*>(d); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(overflow_menu), mitem);
		}
		gtk_widget_show_all(overflow_menu);
		gtk_menu_button_set_popup(GTK_MENU_BUTTON(overflow_btn), overflow_menu);
		gtk_box_pack_start(GTK_BOX(app->breadcrumb_box), overflow_btn, FALSE, FALSE, 0);
		add_sep();
	}

	for (size_t i = 0; i < segments.size(); ++i) {
		if (i < first_visible) {
			gtk_widget_destroy(btns[i]);
			continue;
		}
		gtk_box_pack_start(GTK_BOX(app->breadcrumb_box), btns[i], FALSE, FALSE, 0);
		if (i + 1 < segments.size()) add_sep();
	}

	GtkWidget* edit_btn = gtk_button_new_from_icon_name("document-edit-symbolic", GTK_ICON_SIZE_MENU);
	gtk_button_set_relief(GTK_BUTTON(edit_btn), GTK_RELIEF_NONE);
	gtk_widget_set_tooltip_text(edit_btn, "Edit Location (Ctrl+L)");
	g_signal_connect(edit_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		set_addressbar_mode(static_cast<AppState*>(d), true);
	})), app);
	gtk_box_pack_end(GTK_BOX(app->breadcrumb_box), edit_btn, FALSE, FALSE, 0);

	gtk_widget_show_all(app->breadcrumb_box);
	if (g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(app->path_stack)), "entry") != 0) {
		set_addressbar_mode(app, false);
	}
}

void update_statusbar(AppState* app, const std::string& filepath) {
	if (!app || !app->statusbar) return;
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	if (archive_vfs::is_archive_uri(filepath)) {
		auto [arc_f, inner] = archive_vfs::split_archive_uri(filepath);
		std::string name = inner.empty() ? fs::path(arc_f).filename().string() : fs::path(inner).filename().string();
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, (name + "  |  Archive Item (Read-only)").c_str());
		return;
	}
	fs::path p(filepath);
	std::error_code ec;
	if (!fs::exists(p, ec)) return;

	std::ostringstream status;
	status << p.filename().string();

	if (fs::is_regular_file(p, ec)) {
		auto size = fs::file_size(p, ec);
		if (ec) size = 0;
		status << "  |  Size: " << format_compact_file_size(size);

		struct statx stx{};
		if (statx(AT_FDCWD, filepath.c_str(), 0, STATX_MTIME, &stx) == 0 && (stx.stx_mask & STATX_MTIME)) {
			std::time_t cftime = static_cast<std::time_t>(stx.stx_mtime.tv_sec);
			char time_buf[64];
			std::string s_mod = format_user_datetime(cftime); std::snprintf(time_buf, sizeof(time_buf), "%s", s_mod.c_str());
			status << "  |  Modified: " << time_buf;
		}

		std::string ext = p.extension().string();
		if (is_supported_image(ext) && filepath.find("/gvfs/") == std::string::npos) {
			std::string res = get_image_resolution(filepath);
			if (!res.empty()) status << "  |  Resolution: " << res;
		} else if (is_supported_audio(ext) || detect_file_content_type(filepath, p.filename().string()).rfind("audio/", 0) == 0) {
			std::string dur = get_audio_duration(filepath);
			if (!dur.empty()) status << "  |  Length: " << dur;
		}
	} else if (fs::is_directory(p, ec)) {
		status << "  |  Directory";
	}

	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, status.str().c_str());
}
std::string get_freedesktop_thumb_path(const std::string& filepath, bool large) {
	const char* home = std::getenv("HOME");
	if (!home) return "";
	gchar* uri = g_filename_to_uri(filepath.c_str(), nullptr, nullptr);
	if (!uri) return "";
	gchar* md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	g_free(uri);
	if (!md5) return "";
	std::string dir = large ? "/.cache/thumbnails/large/" : "/.cache/thumbnails/normal/";
	std::string out = std::string(home) + dir + md5 + ".png";
	g_free(md5);
	return out;
}

static bool is_svg_filename(const std::string& path_or_name) {
	std::string low = to_lower(path_or_name);
	return (low.size() > 4 && low.compare(low.size() - 4, 4, ".svg") == 0) ||
	       (low.size() > 5 && low.compare(low.size() - 5, 5, ".svgz") == 0);
}

static bool is_thumbnailable_mime(const std::string& mime, const std::string& path_or_name = "") {
	return mime.rfind("image/", 0) == 0 || is_svg_filename(path_or_name);
}

static void decode_visible_thumbnails(AppState* app, TabContext* tab, int max_decode = 32) {
	if (!app || !tab || !tab->store || !app->show_thumbnails) return;
	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
	int total = gtk_tree_model_iter_n_children(mdl, nullptr);
	if (total <= 0) return;

	int start_idx = 0;
	int end_idx = std::min(total - 1, 60);
	const char* vis = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = vis ? vis : "icon";

	GtkTreePath* p_start = nullptr;
	GtkTreePath* p_end = nullptr;
	if (vname == "details" && tab->tree_view && gtk_tree_view_get_visible_range(GTK_TREE_VIEW(tab->tree_view), &p_start, &p_end)) {
		start_idx = std::max(0, gtk_tree_path_get_indices(p_start)[0] - 8);
		end_idx = std::min(total - 1, gtk_tree_path_get_indices(p_end)[0] + 16);
		gtk_tree_path_free(p_start);
		gtk_tree_path_free(p_end);
	} else {
		GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;
		if (iv && gtk_icon_view_get_visible_range(GTK_ICON_VIEW(iv), &p_start, &p_end)) {
			start_idx = std::max(0, gtk_tree_path_get_indices(p_start)[0] - 8);
			end_idx = std::min(total - 1, gtk_tree_path_get_indices(p_end)[0] + 24);
			gtk_tree_path_free(p_start);
			gtk_tree_path_free(p_end);
		}
	}

	bool large = (app->config.icon_size > 128);
	struct ThumbJob { int row; std::string fp; std::string png_path; std::string mime; };
	std::vector<ThumbJob> jobs;
	GtkTreeIter iter;
	if (!gtk_tree_model_iter_nth_child(mdl, &iter, nullptr, start_idx)) return;

	int svg_uncached = 0;
	bool has_more_svgs = false;
	for (int idx = start_idx; idx <= end_idx && static_cast<int>(jobs.size()) < max_decode; ++idx) {
		gchar* fp = nullptr; gchar* name = nullptr; gchar* ctype_col = nullptr;
		gboolean is_dir = FALSE; gboolean has_thumb = FALSE;
		gtk_tree_model_get(mdl, &iter, COL_PATH, &fp, COL_NAME, &name, COL_TYPE_STR, &ctype_col, COL_IS_DIR, &is_dir, COL_HAS_THUMB, &has_thumb, -1);
		if (fp && !is_dir && !has_thumb) {
			std::string mstr;
			if (ctype_col && strchr(ctype_col, '/') != nullptr) {
				mstr = ctype_col;
			} else if (name) {
				gboolean unc = FALSE;
				if (gchar* ct = g_content_type_guess(name, nullptr, 0, &unc)) {
					if (strchr(ct, '/') != nullptr) mstr = ct;
					else if (gchar* rm = g_content_type_get_mime_type(ct)) { mstr = rm; g_free(rm); }
					g_free(ct);
				}
			}
			if (is_svg_filename(fp) || (!mstr.empty() && is_thumbnailable_mime(mstr, fp))) {
				std::string tpng = get_freedesktop_thumb_path(fp, large);
				if (is_svg_filename(fp)) {
					mstr = "image/svg+xml";
					if (svg_uncached >= 4) { has_more_svgs = true; g_free(fp); g_free(name); g_free(ctype_col); if (!gtk_tree_model_iter_next(mdl, &iter)) break; continue; }
					++svg_uncached;
				}
				jobs.push_back({idx, fp, std::move(tpng), std::move(mstr)});
			}
		}
		g_free(fp); g_free(name); g_free(ctype_col);
		if (!gtk_tree_model_iter_next(mdl, &iter)) break;
	}
	if (jobs.empty()) return;

	static std::unordered_map<AppState*, std::pair<bool, bool>> thumb_state;
	auto& st_pair = thumb_state[app];
	if (st_pair.first) { st_pair.second = true; return; }
	st_pair.first = true;
	st_pair.second = has_more_svgs;
	uint64_t gen = ++app->thumb_gen;
	GtkListStore* store_ref = GTK_LIST_STORE(g_object_ref(tab->store));
	int ico_sz = app->config.icon_size;
	int sm_sz = get_small_icon_size(ico_sz);
	struct DecodedItem { int row; std::string fp; GdkPixbuf* lg; GdkPixbuf* sm; };
	struct ApplyBatch { AppState* app; GtkWidget* win; GtkListStore* store; uint64_t gen; std::vector<DecodedItem> done; };
	auto* ab = new ApplyBatch{app, app->window, store_ref, gen, {}};
	if (ab->win) g_object_add_weak_pointer(G_OBJECT(ab->win), reinterpret_cast<gpointer*>(&ab->win));
	std::thread([ab, ico_sz, sm_sz, jobs = std::move(jobs)]() mutable {
		for (auto& j : jobs) {
			std::error_code tec;
			bool fresh_cache = !j.png_path.empty() && fs::exists(j.png_path, tec) &&
			                   (fs::last_write_time(j.png_path, tec) >= fs::last_write_time(j.fp, tec));
			GdkPixbuf* pix = fresh_cache ? gdk_pixbuf_new_from_file_at_scale(j.png_path.c_str(), ico_sz, ico_sz, TRUE, nullptr) : nullptr;
			if (!pix && (j.mime.rfind("image/", 0) == 0 || is_svg_filename(j.fp)) && j.fp.find("/gvfs/") == std::string::npos) {
				std::error_code ec;
				auto fsz = fs::file_size(j.fp, ec);
				uintmax_t max_sz = is_svg_filename(j.fp) ? (4ULL << 20) : (16ULL << 20);
				if (!ec && fsz > 0 && fsz <= max_sz) {
					int cache_dim = (ico_sz > 128) ? 256 : 128;
					static std::mutex svg_mtx;
					std::unique_lock<std::mutex> svg_lk(svg_mtx, std::defer_lock);
					if (is_svg_filename(j.fp)) svg_lk.lock();
					GdkPixbuf* cached = gdk_pixbuf_new_from_file_at_scale(j.fp.c_str(), cache_dim, cache_dim, TRUE, nullptr);
					if (cached) {
						if (!j.png_path.empty()) {
							fs::create_directories(fs::path(j.png_path).parent_path(), ec);
							std::string tmp_png = j.png_path + ".tmp." + std::to_string(getpid()) + "." + std::to_string(g_get_monotonic_time());
							if (gdk_pixbuf_save(cached, tmp_png.c_str(), "png", nullptr, nullptr)) {
								fs::rename(tmp_png, j.png_path, ec);
								if (ec) fs::remove(tmp_png, ec);
							}
						}
						pix = gdk_pixbuf_scale_simple(cached, std::min(ico_sz, gdk_pixbuf_get_width(cached)),
						                              std::min(ico_sz, gdk_pixbuf_get_height(cached)), GDK_INTERP_BILINEAR);
						g_object_unref(cached);
					}
				}
			}
			if (pix) {
				GdkPixbuf* spix = gdk_pixbuf_scale_simple(pix, sm_sz, sm_sz, GDK_INTERP_BILINEAR);
				ab->done.push_back({j.row, std::move(j.fp), pix, spix});
			}
		}
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<ApplyBatch> h(static_cast<ApplyBatch*>(d));
			bool alive = (h->win != nullptr);
			if (alive) {
				g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
				if (h->app && h->app->window == h->win && h->app->thumb_gen == h->gen) {
				GtkTreeModel* m = GTK_TREE_MODEL(h->store);
				for (auto& it : h->done) {
					GtkTreeIter ti;
					if (gtk_tree_model_iter_nth_child(m, &ti, nullptr, it.row)) {
						gchar* cur_fp = nullptr;
						gtk_tree_model_get(m, &ti, COL_PATH, &cur_fp, -1);
						bool same = (cur_fp && it.fp == cur_fp);
						g_free(cur_fp);
						if (same) {
							struct stat lst{};
							if (lstat(it.fp.c_str(), &lst) == 0 && S_ISLNK(lst.st_mode)) {
								if (GdkPixbuf* slg = apply_symlink_emblem(it.lg)) { g_object_unref(it.lg); it.lg = slg; }
								if (GdkPixbuf* ssm = apply_symlink_emblem(it.sm)) { g_object_unref(it.sm); it.sm = ssm; }
							}
							auto& tc = h->app->thumb_cache;
							if (tc.size() > 128) {
								for (auto& kv : tc) { if (kv.second.first) g_object_unref(kv.second.first); if (kv.second.second) g_object_unref(kv.second.second); }
								tc.clear();
							}
							if (auto old_it = tc.find(it.fp); old_it != tc.end()) {
								if (old_it->second.first) g_object_unref(old_it->second.first);
								if (old_it->second.second) g_object_unref(old_it->second.second);
							}
							tc[it.fp] = {it.lg ? GDK_PIXBUF(g_object_ref(it.lg)) : nullptr, it.sm ? GDK_PIXBUF(g_object_ref(it.sm)) : nullptr};
							gtk_list_store_set(h->store, &ti, COL_PIXBUF, it.lg, COL_SMALL_PIXBUF, it.sm, COL_HAS_THUMB, TRUE, -1);
						}
					}
				}
				}
			}
			for (auto& it : h->done) { if (it.lg) g_object_unref(it.lg); if (it.sm) g_object_unref(it.sm); }
			g_object_unref(h->store);
			if (!alive) { thumb_state.erase(h->app); return G_SOURCE_REMOVE; }
			auto& sp = thumb_state[h->app];
			sp.first = false;
			if (sp.second && h->app && h->app->window) {
				sp.second = false;
				if (TabContext* t = get_active_tab(h->app)) decode_visible_thumbnails(h->app, t, 32);
			}
			return G_SOURCE_REMOVE;
		}, ab);
	}).detach();
}

static void sync_search_datetime_now(AppState* app);

static std::pair<time_t, time_t> search_day_bounds(AppState* app) {
	if (app->search_date_y == 0) sync_search_datetime_now(app);
	struct tm t0{};
	t0.tm_year = app->search_date_y - 1900;
	t0.tm_mon = app->search_date_m;
	t0.tm_mday = app->search_date_d;
	t0.tm_hour = 0;
	t0.tm_min = 0;
	t0.tm_sec = 0;
	t0.tm_isdst = -1;
	time_t start_t = mktime(&t0);
	return {start_t, start_t + 86400};
}

static GtkWidget* get_tab_active_view_widget(TabContext* t) {
	if (!t || !t->stack) return nullptr;
	const char* v = gtk_stack_get_visible_child_name(GTK_STACK(t->stack));
	std::string vn = v ? v : "icon";
	return (vn == "details") ? t->tree_view : ((vn == "compact") ? t->compact_view : t->icon_view);
}

static void schedule_scroll_restore(AppState* app, uint64_t tid, const std::string& vm, double val) {
	struct ScrollRestore { AppState* app; uint64_t tid; std::string vm; double val; int tries; };
	auto* sr = new ScrollRestore{app, tid, vm, val, 0};
	g_timeout_add_full(G_PRIORITY_HIGH_IDLE, 16, +[](gpointer d) -> gboolean {
		auto* h = static_cast<ScrollRestore*>(d);
		if (!h->app || !h->app->window) return G_SOURCE_REMOVE;
		auto it = h->app->tabs_by_id.find(h->tid);
		if (it == h->app->tabs_by_id.end()) return G_SOURCE_REMOVE;
		TabContext* t = it->second;
		std::string vn = h->vm.empty() ? (gtk_stack_get_visible_child_name(GTK_STACK(t->stack)) ?: "icon") : h->vm;
		GtkWidget* sw = (vn == "details") ? t->list_scroll : ((vn == "compact") ? t->compact_scroll : t->icon_scroll);
		if (sw) {
			if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw))) {
				double max_v = gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va);
				if (max_v < h->val && h->tries++ < 8) return G_SOURCE_CONTINUE;
				gtk_adjustment_set_value(va, std::min(h->val, std::max(0.0, max_v)));
			}
		}
		return G_SOURCE_REMOVE;
	}, sr, [](gpointer d) { delete static_cast<ScrollRestore*>(d); });
}

static std::string make_dir_cache_key(AppState* app, const std::string& path) {
	std::ostringstream oss;
	oss << path << "|" << static_cast<int>(app->sort_field) << "|" << app->sort_ascending
	    << "|" << app->config.show_hidden << "|" << app->config.icon_size
	    << "|" << app->show_thumbnails << "|" << app->search_query
	    << "|" << app->search_files << "|" << app->search_dirs << "|" << app->pattern_filter
	    << "|" << app->search_date_mode << "|" << app->search_date_y << "-" << app->search_date_m << "-" << app->search_date_d
	    << "|" << app->search_date_cmp
	    << "|" << app->config.col_show_created << "|" << app->config.col_show_perms << "|" << app->config.col_show_owner;
	return oss.str();
}

static void trim_dir_cache(AppState* app) {
	if (!app) return;
	size_t max_sz = static_cast<size_t>(std::max(0, app->config.dir_cache_max));
	while (app->dir_cache.size() > max_sz) {
		if (app->dir_cache.back().store) g_object_unref(app->dir_cache.back().store);
		app->dir_cache.pop_back();
	}
}

static void evict_thumb_cache_for_dir(AppState* app, const std::string& dir_path) {
	if (!app || dir_path.empty() || app->thumb_cache.empty()) return;
	std::string pref = (dir_path == "/") ? "/" : (dir_path + "/");
	for (auto it = app->thumb_cache.begin(); it != app->thumb_cache.end(); ) {
		if (it->first.rfind(pref, 0) == 0 && it->first.find('/', pref.size()) == std::string::npos) {
			if (it->second.first) g_object_unref(it->second.first);
			if (it->second.second) g_object_unref(it->second.second);
			it = app->thumb_cache.erase(it);
		} else {
			++it;
		}
	}
}

static void invalidate_dir_cache_for_path(AppState* app, const std::string& path) {
	if (!app || path.empty()) return;
	evict_thumb_cache_for_dir(app, path);
	for (auto it = app->dir_cache.begin(); it != app->dir_cache.end(); ) {
		if (it->path == path) {
			if (it->store) g_object_unref(it->store);
			it = app->dir_cache.erase(it);
		} else {
			++it;
		}
	}
}

static GtkListStore* take_cached_dir_store(AppState* app, const std::string& key) {
	for (auto it = app->dir_cache.begin(); it != app->dir_cache.end(); ++it) {
		if (it->key == key) {
			GtkListStore* st = it->store;
			if (it != app->dir_cache.begin()) {
				app->dir_cache.splice(app->dir_cache.begin(), app->dir_cache, it);
			}
			return st;
		}
	}
	return nullptr;
}

static void put_cached_dir_store(AppState* app, const std::string& key, const std::string& path, GtkListStore* store) {
	if (!app || !store) return;
	if (app->config.dir_cache_max <= 0) {
		trim_dir_cache(app);
		return;
	}
	for (auto it = app->dir_cache.begin(); it != app->dir_cache.end(); ) {
		if (it->key == key) {
			if (it->store && it->store != store) g_object_unref(it->store);
			it = app->dir_cache.erase(it);
		} else {
			++it;
		}
	}
	g_object_ref(store);
	app->dir_cache.push_front({key, path, store});
	trim_dir_cache(app);
}

static void update_tree_sort_indicators(AppState* app, TabContext* tab) {
	if (!app || !tab || !tab->col_name || !tab->col_size || !tab->col_date) return;
	GtkSortType order = app->sort_ascending ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING;

	gtk_tree_view_column_set_sort_indicator(tab->col_name, app->sort_field == SortField::NAME);
	if (app->sort_field == SortField::NAME) gtk_tree_view_column_set_sort_order(tab->col_name, order);

	gtk_tree_view_column_set_sort_indicator(tab->col_size, app->sort_field == SortField::SIZE);
	if (app->sort_field == SortField::SIZE) gtk_tree_view_column_set_sort_order(tab->col_size, order);

	gtk_tree_view_column_set_sort_indicator(tab->col_date, app->sort_field == SortField::MODIFIED);
	if (app->sort_field == SortField::MODIFIED) gtk_tree_view_column_set_sort_order(tab->col_date, order);

	if (tab->col_created) {
		gtk_tree_view_column_set_sort_indicator(tab->col_created, app->sort_field == SortField::CREATED);
		if (app->sort_field == SortField::CREATED) gtk_tree_view_column_set_sort_order(tab->col_created, order);
	}
	if (tab->col_type) {
		gtk_tree_view_column_set_sort_indicator(tab->col_type, app->sort_field == SortField::TYPE);
		if (app->sort_field == SortField::TYPE) gtk_tree_view_column_set_sort_order(tab->col_type, order);
	}
	if (tab->col_perms) {
		gtk_tree_view_column_set_sort_indicator(tab->col_perms, app->sort_field == SortField::PERMS);
		if (app->sort_field == SortField::PERMS) gtk_tree_view_column_set_sort_order(tab->col_perms, order);
	}
	if (tab->col_owner) {
		gtk_tree_view_column_set_sort_indicator(tab->col_owner, app->sort_field == SortField::OWNER);
		if (app->sort_field == SortField::OWNER) gtk_tree_view_column_set_sort_order(tab->col_owner, order);
	}
}

static void apply_details_column_visibility(AppState* app, TabContext* tab) {
	if (!app || !tab) return;
	if (tab->col_type) gtk_tree_view_column_set_visible(tab->col_type, app->config.col_show_type);
	if (tab->col_created) gtk_tree_view_column_set_visible(tab->col_created, app->config.col_show_created);
	if (tab->col_perms) gtk_tree_view_column_set_visible(tab->col_perms, app->config.col_show_perms);
	if (tab->col_owner) gtk_tree_view_column_set_visible(tab->col_owner, app->config.col_show_owner);
}

static void update_empty_folder_overlay(AppState* app, TabContext* tab) {
	if (!tab || !tab->empty_box || !tab->empty_lbl || !tab->store) return;
	int count = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(tab->store), nullptr);
	if (count > 0) {
		gtk_widget_hide(tab->empty_box);
		return;
	}
	const char* msg = (tab->current_path == "trash:///") ? tr("Trash is Empty")
		: ((!app->search_query.empty() || !app->pattern_filter.empty() || app->search_date_mode != 0)
			? tr("No Matching Items") : tr("This Folder is Empty"));
	gtk_label_set_text(GTK_LABEL(tab->empty_lbl), msg);
	gtk_widget_show(tab->empty_box);
}

static void sync_active_view_model(TabContext* tab) {
	if (!tab || !tab->store) return;
	const char* vis = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = vis ? vis : "icon";
	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);

	auto set_iv = [](GtkWidget* w, GtkTreeModel* m) {
		if (gtk_icon_view_get_model(GTK_ICON_VIEW(w)) == m) return;
		g_object_freeze_notify(G_OBJECT(w));
		gtk_icon_view_set_model(GTK_ICON_VIEW(w), m);
		g_object_thaw_notify(G_OBJECT(w));
	};
	auto set_tv = [](GtkWidget* w, GtkTreeModel* m) {
		if (gtk_tree_view_get_model(GTK_TREE_VIEW(w)) == m) return;
		g_object_freeze_notify(G_OBJECT(w));
		gtk_tree_view_set_model(GTK_TREE_VIEW(w), m);
		g_object_thaw_notify(G_OBJECT(w));
	};

	if (vname == "details") {
		set_iv(tab->icon_view, nullptr);
		set_iv(tab->compact_view, nullptr);
		set_tv(tab->tree_view, mdl);
	} else if (vname == "compact") {
		set_iv(tab->icon_view, nullptr);
		set_tv(tab->tree_view, nullptr);
		set_iv(tab->compact_view, mdl);
	} else {
		set_iv(tab->compact_view, nullptr);
		set_tv(tab->tree_view, nullptr);
		set_iv(tab->icon_view, mdl);
	}
}

static void bind_store_to_tab(TabContext* tab, GtkListStore* new_store) {
	if (!tab || !new_store) return;
	if (tab->store != new_store) {
		g_object_ref(new_store);
		if (tab->store) g_object_unref(tab->store);
		tab->store = new_store;
	}
	sync_active_view_model(tab);
}

static fs::path get_folder_prefs_path() {
	return ThunarConfig::get_ini_path().parent_path() / "folder_prefs.ini";
}

static void load_folder_prefs(AppState* app) {
	if (!app) return;
	app->folder_prefs.clear();
	std::ifstream in(get_folder_prefs_path());
	std::string line;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		size_t t1 = line.find('\t');
		if (t1 == std::string::npos) continue;
		size_t t2 = line.find('\t', t1 + 1);
		if (t2 == std::string::npos) continue;
		size_t t3 = line.find('\t', t2 + 1);
		if (t3 == std::string::npos) continue;
		std::string vm = line.substr(0, t1);
		int sf = std::atoi(line.substr(t1 + 1, t2 - t1 - 1).c_str());
		bool asc = (line.substr(t2 + 1, t3 - t2 - 1) == "1");
		std::string dir = line.substr(t3 + 1);
		if (!dir.empty() && (vm == "icon" || vm == "details" || vm == "compact")) {
			SortField fld = (sf == 1) ? SortField::SIZE : (sf == 2) ? SortField::MODIFIED : (sf == 3) ? SortField::CREATED : (sf == 4) ? SortField::TYPE : (sf == 5) ? SortField::PERMS : (sf == 6) ? SortField::OWNER : SortField::NAME;
			app->folder_prefs[dir] = {vm, fld, asc};
		}
	}
}

static DebouncedDiskFile& folder_prefs_disk_file() { static DebouncedDiskFile f; return f; }
static void save_folder_prefs(const AppState* app) {
	if (!app || ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	size_t count = 0;
	for (const auto& kv : app->folder_prefs) {
		if (++count > 500) break;
		out << kv.second.view_mode << "\t" << static_cast<int>(kv.second.sort_field) << "\t"
		    << (kv.second.sort_ascending ? "1" : "0") << "\t" << kv.first << "\n";
	}
	folder_prefs_disk_file().queue(get_folder_prefs_path(), out.str());
}

static void record_current_folder_pref(AppState* app, const std::string& dir) {
	if (!app || app->desktop_mode || dir.empty() || dir == "trash:///") return;
	if (app->config.view_mode == app->default_view_mode &&
	    app->sort_field == SortField::NAME &&
	    app->sort_ascending) {
		if (app->folder_prefs.erase(dir) > 0) save_folder_prefs(app);
		return;
	}
	app->folder_prefs[dir] = {app->config.view_mode, app->sort_field, app->sort_ascending};
	save_folder_prefs(app);
}

static void update_filter_banner(AppState* app) {
	if (!app || !app->filter_banner || !app->filter_banner_lbl) return;
	if (app->pattern_filter.empty()) {
		gtk_widget_set_no_show_all(app->filter_banner, TRUE);
		gtk_widget_hide(app->filter_banner);
	} else {
		std::string txt = "Filtered view: \"" + app->pattern_filter + "\"";
		gtk_label_set_text(GTK_LABEL(app->filter_banner_lbl), txt.c_str());
		gtk_widget_set_no_show_all(app->filter_banner, FALSE);
		gtk_widget_show_all(app->filter_banner);
	}
}

static void update_archive_banner(AppState* app, const std::string& path) {
	if (!app || !app->arc_banner || !app->arc_banner_lbl) return;
	if (!archive_vfs::is_archive_uri(path)) {
		app->arc_banner_file.clear();
		gtk_widget_set_no_show_all(app->arc_banner, TRUE);
		gtk_widget_hide(app->arc_banner);
		return;
	}
	auto [arc_f, inner] = archive_vfs::split_archive_uri(path);
	app->arc_banner_file = arc_f;
	bool wr = archive_vfs::is_writable_archive(arc_f);
	std::string msg = std::string(wr ? "Writable Archive: " : "Read-Only Archive: ") + fs::path(arc_f).filename().string();
	gtk_label_set_text(GTK_LABEL(app->arc_banner_lbl), msg.c_str());
	gtk_widget_set_no_show_all(app->arc_banner, FALSE);
	gtk_widget_show_all(app->arc_banner);
	std::string alow = to_lower(fs::path(arc_f).extension().string());
	if (app->arc_install_btn) gtk_widget_set_visible(app->arc_install_btn, alow == ".deb");
	if (GtkWidget* pwb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app->arc_banner), "arc_pw_btn")))
		gtk_widget_set_visible(pwb, alow == ".zip" || alow == ".7z" || alow == ".rar");
}

void open_archive_entry_external(AppState* app, TabContext* tab, const std::string& uri) {
	auto [arc_f, inner] = archive_vfs::split_archive_uri(uri);
	if (inner.empty()) return;
	std::string fn = fs::path(inner).filename().string();
	std::vector<uint8_t> bytes;
	if (!archive_vfs::extract_single_entry(arc_f, inner, bytes)) return;
	std::error_code ec;
	fs::path tmp_dir = fs::temp_directory_path(ec) / ("thunar-cpp-arc-" + std::to_string(getuid()));
	fs::create_directories(tmp_dir, ec);
	std::string h = std::to_string(std::hash<std::string>{}(uri));
	fs::path out_file = tmp_dir / (h + "_" + fn);
	std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
	if (!out) return;
	if (!bytes.empty()) out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	out.close();
	if (tab && archive_vfs::is_browsable_archive(out_file.string())) {
		navigate_to(app, tab, archive_vfs::make_archive_uri(out_file.string()));
	} else {
		launch_local_file_uri(out_file.string());
	}
}

static void render_archive_entries(AppState* app, TabContext* tab, const std::string& arc_file, const std::string&, std::vector<ArchiveEntry> items) {
	GtkListStore* st = create_file_list_store();
	bind_store_to_tab(tab, st);
	g_object_unref(st);
	GtkIconTheme* theme = gtk_icon_theme_get_default();
	int sm_sz = get_small_icon_size(app->config.icon_size);
	std::sort(items.begin(), items.end(), [app](const ArchiveEntry& a, const ArchiveEntry& b) {
		if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
		int c = (app->sort_field == SortField::SIZE) ? ((a.size < b.size) ? -1 : (a.size > b.size))
			: (app->sort_field == SortField::MODIFIED) ? ((a.mtime < b.mtime) ? -1 : (a.mtime > b.mtime))
			: g_ascii_strcasecmp(a.name.c_str(), b.name.c_str());
		return app->sort_ascending ? (c < 0) : (c > 0);
	});
	std::unordered_map<std::string, std::pair<GdkPixbuf*, GdkPixbuf*>> arc_ico_cache;
	for (const auto& e : items) {
		if (!app->config.show_hidden && !e.name.empty() && e.name[0] == '.') continue;
		std::string key = e.is_dir ? "dir" : to_lower(fs::path(e.name).extension().string());
		GdkPixbuf *pix = nullptr, *spix = nullptr;
		auto cit = arc_ico_cache.find(key);
		if (cit != arc_ico_cache.end()) { pix = cit->second.first; spix = cit->second.second; }
		else {
			GIcon* gi = e.is_dir ? g_themed_icon_new("folder") : create_file_gicon("", e.name);
			if (auto* il = gtk_icon_theme_lookup_by_gicon(theme, gi, app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN)) { pix = gtk_icon_info_load_icon(il, nullptr); g_object_unref(il); }
			if (auto* is = gtk_icon_theme_lookup_by_gicon(theme, gi, sm_sz, GTK_ICON_LOOKUP_USE_BUILTIN)) { spix = gtk_icon_info_load_icon(is, nullptr); g_object_unref(is); }
			g_object_unref(gi);
			arc_ico_cache[key] = {pix, spix};
		}
		std::string sz_s = e.is_dir ? "--" : format_compact_file_size(e.size);
		char tbuf[64] = "--";
		if (e.mtime > 0) { std::string s = format_user_datetime(e.mtime); std::snprintf(tbuf, sizeof(tbuf), "%s", s.c_str()); }
		std::string child_uri = archive_vfs::make_archive_uri(arc_file, e.inner_path);
		GtkTreeIter it;
		gtk_list_store_insert_with_values(tab->store, &it, -1, COL_PIXBUF, pix, COL_SMALL_PIXBUF, spix,
			COL_NAME, e.name.c_str(), COL_ICON_NAME, make_icon_label(e.name, std::max(72, app->config.icon_size + 44)).c_str(),
			COL_SIZE_STR, sz_s.c_str(), COL_DATE_STR, tbuf, COL_PATH, child_uri.c_str(), COL_IS_DIR, e.is_dir,
			COL_RAW_SIZE, static_cast<guint64>(e.is_dir ? 0 : e.size), COL_TYPE_STR, e.is_dir ? "Folder" : "Archive Item", -1);
	}
	for (auto& kv : arc_ico_cache) { if (kv.second.first) g_object_unref(kv.second.first); if (kv.second.second) g_object_unref(kv.second.second); }
	update_tree_sort_indicators(app, tab);
	update_empty_folder_overlay(app, tab);
	bool locked_hdr = items.empty() && archive_vfs::get_archive_password(arc_file).empty() &&
	                  (str_ends_with(to_lower(arc_file), ".7z") || str_ends_with(to_lower(arc_file), ".rar"));
	if (locked_hdr && app->arc_banner_lbl)
		gtk_label_set_text(GTK_LABEL(app->arc_banner_lbl), ("Encrypted Archive (Header Locked): " + fs::path(arc_file).filename().string() + " — Click Password...").c_str());
	if (tab == get_active_tab(app) && app->statusbar) {
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		std::string smsg = locked_hdr ? "Archive file names are encrypted — click 'Password...' above to unlock" : (std::to_string(items.size()) + " archive item(s)");
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, smsg.c_str());
	}
	rebuild_titlebar_tabs(app);
}

static void populate_archive_directory(AppState* app, TabContext* tab, const std::string& uri) {
	auto [arc_file, inner_dir] = archive_vfs::split_archive_uri(uri);
	tab->current_path = uri;
	if (tab == get_active_tab(app)) {
		update_addressbar(app, uri);
		update_archive_banner(app, uri);
		sync_sidebar_selection(app, fs::path(arc_file).parent_path().string());
	}
	std::vector<ArchiveEntry> cached_items;
	if (archive_vfs::try_list_cached_folder(arc_file, inner_dir, cached_items)) {
		render_archive_entries(app, tab, arc_file, inner_dir, std::move(cached_items));
		return;
	}
	GtkListStore* empty_st = create_file_list_store();
	bind_store_to_tab(tab, empty_st);
	g_object_unref(empty_st);
	gtk_widget_hide(tab->empty_box);
	rebuild_titlebar_tabs(app);
	if (tab == get_active_tab(app) && app->statusbar) {
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Loading archive contents...");
	}
	uint64_t gen = ++app->archive_load_gen;
	uint64_t tid = tab->id;
	set_window_busy_cursor(app->window, true);
	struct ArcLoadRes { AppState* app; GtkWidget* win; uint64_t gen; uint64_t tid; std::string uri; std::string arc; std::string inner; std::vector<ArchiveEntry> items; };
	auto* res = new ArcLoadRes{app, app->window, gen, tid, uri, arc_file, inner_dir, {}};
	if (res->win) g_object_add_weak_pointer(G_OBJECT(res->win), reinterpret_cast<gpointer*>(&res->win));
	std::thread([res]() {
		res->items = archive_vfs::list_folder_entries(res->arc, res->inner);
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<ArcLoadRes> h(static_cast<ArcLoadRes*>(d));
			if (h->win) {
				set_window_busy_cursor(h->win, false);
				g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
				if (h->app && h->app->window == h->win && h->app->archive_load_gen == h->gen) {
					auto it = h->app->tabs_by_id.find(h->tid);
					if (it != h->app->tabs_by_id.end() && it->second->current_path == h->uri) {
						if (h->items.empty() && maybe_unlock_encrypted_archive_dir(h->app, h->uri)) {
							app_refresh_active_dir(h->app);
							return G_SOURCE_REMOVE;
						}
						render_archive_entries(h->app, it->second, h->arc, h->inner, std::move(h->items));
					}
				}
			}
			return G_SOURCE_REMOVE;
		}, res);
	}).detach();
}

void populate_directory(AppState* app, TabContext* tab, const std::string& path) {
	GtkWidget* busy_win = (app && !app->desktop_mode) ? app->window : nullptr;
	set_window_busy_cursor(busy_win, true);
	struct DirBusyGuard { GtkWidget* w; ~DirBusyGuard() { set_window_busy_cursor(w, false); } } _dbg{busy_win};
	if (path == "computer:///") {
		tab->current_path = "computer:///";
		if (app && app->window) stamp_x11_launch_uri(app->window, "computer:///", 12);
		if (tab->drive_scroll) {
			if (GtkWidget* vp = gtk_bin_get_child(GTK_BIN(tab->drive_scroll))) {
				if (GtkWidget* bx = gtk_bin_get_child(GTK_BIN(vp)); bx && GTK_IS_CONTAINER(bx)) {
					GList* ch = gtk_container_get_children(GTK_CONTAINER(bx));
					for (GList* l = ch; l; l = l->next)
						if (GTK_IS_FLOW_BOX(l->data)) g_object_set_data(G_OBJECT(l->data), "tearing_down", GINT_TO_POINTER(1));
					g_list_free(ch);
				}
			}
			gtk_container_remove(GTK_CONTAINER(tab->stack), tab->drive_scroll);
			tab->drive_scroll = nullptr;
		}
		tab->drive_scroll = build_win7_drive_view(app, tab);
		gtk_stack_add_named(GTK_STACK(tab->stack), tab->drive_scroll, "drives");
		gtk_widget_show_all(tab->drive_scroll);
		gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), "drives");
		gtk_widget_hide(tab->empty_box);
		if (tab == get_active_tab(app)) {
			if (app->view_menu_btn) gtk_widget_set_sensitive(app->view_menu_btn, FALSE);
			update_addressbar(app, "Computer");
			update_archive_banner(app, "computer:///");
			sync_sidebar_selection(app, "computer:///");
			update_preview_pane(app, "");
		}
		rebuild_titlebar_tabs(app);
		return;
	}
	if (tab == get_active_tab(app) && app->view_menu_btn) gtk_widget_set_sensitive(app->view_menu_btn, TRUE);
	if (app->config.view_mode == "drives") app->config.view_mode = app->default_view_mode.empty() ? "icon" : app->default_view_mode;
	if (tab->drive_scroll) {
		if (GtkWidget* vp = gtk_bin_get_child(GTK_BIN(tab->drive_scroll))) {
			if (GtkWidget* bx = gtk_bin_get_child(GTK_BIN(vp)); bx && GTK_IS_CONTAINER(bx)) {
				GList* ch = gtk_container_get_children(GTK_CONTAINER(bx));
				for (GList* l = ch; l; l = l->next)
					if (GTK_IS_FLOW_BOX(l->data)) g_object_set_data(G_OBJECT(l->data), "tearing_down", GINT_TO_POINTER(1));
				g_list_free(ch);
			}
		}
		gtk_container_remove(GTK_CONTAINER(tab->stack), tab->drive_scroll);
		tab->drive_scroll = nullptr;
		gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), app->config.view_mode.c_str());
	}
	if (archive_vfs::is_archive_uri(path)) { populate_archive_directory(app, tab, path); return; }
	if (path == "network:///") {
		populate_network_directory(app, tab);
		if (tab == get_active_tab(app)) { update_archive_banner(app, path); sync_sidebar_selection(app, path); }
		return;
	}
	if (path == "trash:///") {
		bool need_mon = (tab->current_path != path || !tab->dir_monitor);
		populate_trash_directory(app, tab);
		if (need_mon) {
			attach_directory_monitor(app, tab, path);
		}
		if (tab == get_active_tab(app)) { update_archive_banner(app, path); sync_sidebar_selection(app, path); }
		update_trash_sidebar_icon(app, true);
		return;
	}
	std::error_code dir_ec;
	if (!fs::exists(path, dir_ec) || !fs::is_directory(path, dir_ec)) return;
	if (tab->current_path != path || !tab->dir_monitor) {
		attach_directory_monitor(app, tab, path);
	}
	bool same_dir = (tab->current_path == path);
	if (!tab->current_path.empty()) {
		auto cur_sel = get_selected_paths(tab);
		if (!cur_sel.empty()) {
			if (tab->last_selection_by_path.size() > 128) tab->last_selection_by_path.clear();
			tab->last_selection_by_path[tab->current_path] = std::move(cur_sel);
		}
		const char* vis_sc = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
		std::string vname_sc = vis_sc ? vis_sc : "icon";
		GtkWidget* sc_w = (vname_sc == "details") ? tab->list_scroll : ((vname_sc == "compact") ? tab->compact_scroll : tab->icon_scroll);
		if (sc_w) {
			if (GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc_w))) {
				if (tab->last_scroll_by_path.size() > 128) tab->last_scroll_by_path.clear();
				tab->last_scroll_by_path[tab->current_path + "|" + vname_sc] = gtk_adjustment_get_value(vadj);
			}
		}
	}
	if (!same_dir) {
		tab->span_history.clear();
	}
	tab->current_path = path;
	tab->last_populated_us = g_get_monotonic_time();
	if (!same_dir && !app->desktop_mode) {
		auto fpit = app->folder_prefs.find(path);
		std::string want_vm = (fpit != app->folder_prefs.end()) ? fpit->second.view_mode : app->default_view_mode;
		app->sort_field = (fpit != app->folder_prefs.end()) ? fpit->second.sort_field : SortField::NAME;
		app->sort_ascending = (fpit != app->folder_prefs.end()) ? fpit->second.sort_ascending : true;
		if (app->config.view_mode != want_vm) {
			app->config.view_mode = want_vm;
			gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), want_vm.c_str());
			if (tab == get_active_tab(app)) set_active_pane(app, gtk_widget_get_parent(tab->overlay ? tab->overlay : tab->stack));
		}
	}
	if (tab == get_active_tab(app)) {
		update_addressbar(app, path);
		update_archive_banner(app, path);
		sync_sidebar_selection(app, path);
		sync_preview_trash_state(app);
	}

	if (app->search_recursive && (!app->search_query.empty() || app->search_date_mode != 0)) {
		uint64_t tid = tab->id;
		auto bounds = search_day_bounds(app);
		GtkListStore* tmp_st = create_file_list_store();
		bind_store_to_tab(tab, tmp_st);
		g_object_unref(tmp_st);
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		gtk_widget_hide(tab->empty_box);
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Searching subfolders...");
		auto alive_gen = app->search_engine.generation;
		app->search_engine.start_search(path, app->search_query, app->config.show_hidden, app->search_files, app->search_dirs, [app, tid, alive_gen](uint64_t gen, std::vector<SearchResultItem> res) {
			if (!app || !app->window || alive_gen->load() != gen) return;
			auto it = app->tabs_by_id.find(tid);
			if (it != app->tabs_by_id.end() && get_active_tab(app) == it->second) populate_search_results(app, it->second, res);
		}, app->search_date_mode, bounds.first, bounds.second, app->search_date_cmp);
		return;
	} else {
		app->search_engine.cancel();
	}

	std::vector<std::string> prev_sel;
	if (same_dir) {
		prev_sel = get_selected_paths(tab);
	}
	if (prev_sel.empty()) {
		auto sit = tab->last_selection_by_path.find(path);
		if (sit != tab->last_selection_by_path.end()) prev_sel = sit->second;
	}
	std::string cache_key = make_dir_cache_key(app, path);
	if (app->config.dir_cache_max > 0) {
		if (GtkListStore* cached_st = take_cached_dir_store(app, cache_key)) {
			auto hit_t0 = std::chrono::steady_clock::now();
			if (app->config.view_mode == "icon" && !g_object_get_data(G_OBJECT(cached_st), "icon_wrapped")) {
				g_object_set_data(G_OBJECT(cached_st), "icon_wrapped", GINT_TO_POINTER(1));
				GtkTreeModel* cm = GTK_TREE_MODEL(cached_st);
				GtkTreeIter cit;
				int wrap_w = std::max(72, app->config.icon_size + 44);
				g_object_freeze_notify(G_OBJECT(cached_st));
				for (gboolean v = gtk_tree_model_get_iter_first(cm, &cit); v; v = gtk_tree_model_iter_next(cm, &cit)) {
					gchar *nm = nullptr, *inm = nullptr;
					gtk_tree_model_get(cm, &cit, COL_NAME, &nm, COL_ICON_NAME, &inm, -1);
					if (nm && inm && std::strcmp(nm, inm) == 0 && std::strlen(nm) > 10)
						gtk_list_store_set(cached_st, &cit, COL_ICON_NAME, make_icon_label(nm, wrap_w).c_str(), -1);
					g_free(nm); g_free(inm);
				}
				g_object_thaw_notify(G_OBJECT(cached_st));
			}
			bind_store_to_tab(tab, cached_st);
			update_tree_sort_indicators(app, tab);
			const char* cur_v1 = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack)); auto sc_it = tab->last_scroll_by_path.find(path + "|" + (cur_v1 ? cur_v1 : "icon"));
			bool has_saved_scroll = (sc_it != tab->last_scroll_by_path.end());
			if (!prev_sel.empty()) restore_selected_paths(app, tab, prev_sel, !has_saved_scroll);
			else if (tab == get_active_tab(app)) update_preview_pane(app, "");
			if (has_saved_scroll) schedule_scroll_restore(app, tab->id, "", sc_it->second);
			update_empty_folder_overlay(app, tab);
	if (tab == get_active_tab(app) && app->statusbar) {
				double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hit_t0).count();
				int n_items = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(cached_st), nullptr);
				gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
				char sbuf[256];
				if (!app->pattern_filter.empty())
					snprintf(sbuf, sizeof(sbuf), "Filtered view (%s)  •  %d matching items  (%.2f ms)", app->pattern_filter.c_str(), n_items, ms);
				else
					snprintf(sbuf, sizeof(sbuf), "%d items  (instant cache hit: %.2f ms)", n_items, ms);
				gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, sbuf);
			}
			rebuild_titlebar_tabs(app);
			return;
		}
	}

	GtkListStore* fresh_store = create_file_list_store();
	if (tab->store) g_object_unref(tab->store);
	tab->store = fresh_store;
	GtkIconTheme* theme = gtk_icon_theme_get_default();

	struct DirItemMeta {
		std::string full_p;
		std::string name;
		std::string name_low;
		std::string sort_key;
		std::string type_str;
		bool is_dir = false;
		bool is_sym = false;
		bool broken_link = false;
		bool size_ok = false;
		uintmax_t raw_sz = 0;
		time_t mtime_sec = 0;
		uint64_t btime = 0;
		mode_t mode = 0;
		uint32_t uid = 0;
		uint32_t gid = 0;
		bool has_stat = false;
	};
	std::vector<DirItemMeta> entries;
	entries.reserve(128);

	std::string query_lower = to_lower(app->search_query);
	bool has_search = !query_lower.empty();
	bool search_is_glob = has_search && (query_lower.find_first_of("*?[") != std::string::npos);

	auto bench_start = std::chrono::steady_clock::now();
	std::string filter_lower = to_lower(app->pattern_filter);
	bool has_filter = !filter_lower.empty();
	bool filter_is_glob = has_filter && (filter_lower.find_first_of("*?[") != std::string::npos);

	bool need_btime = app->config.col_show_created || (app->search_date_mode == 2) || (app->sort_field == SortField::CREATED);
	unsigned int statx_mask = STATX_BASIC_STATS | (need_btime ? STATX_BTIME : 0);
	int dir_fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR* dp = nullptr;
	if (dir_fd >= 0) {
		dp = fdopendir(dir_fd);
		if (!dp) { close(dir_fd); dir_fd = -1; }
		else dir_fd = dirfd(dp);
	}
	if (!dp) dp = opendir(path.c_str());
	bool is_ntfs_dir = false;
	if (!app->config.show_hidden && dir_fd >= 0) {
		struct statfs sfs{};
		if (fstatfs(dir_fd, &sfs) == 0) {
			uint64_t ft = static_cast<uint64_t>(sfs.f_type);
			if (ft == 0x5346544eULL || ft == 0x65735546ULL) is_ntfs_dir = true;
		}
	}
	auto is_ntfs_hidden_item = [](int, const char* nm, const std::string& fp) -> bool {
		if (g_ascii_strcasecmp(nm, "$RECYCLE.BIN") == 0 ||
		    g_ascii_strcasecmp(nm, "System Volume Information") == 0 ||
		    g_ascii_strcasecmp(nm, "pagefile.sys") == 0 ||
		    g_ascii_strcasecmp(nm, "hiberfil.sys") == 0 ||
		    g_ascii_strcasecmp(nm, "swapfile.sys") == 0 ||
		    g_ascii_strcasecmp(nm, "DumpStack.log.tmp") == 0) return true;
		uint32_t attr_be = 0, attr_le = 0;
		if (lgetxattr(fp.c_str(), "system.ntfs_attrib_be", &attr_be, sizeof(attr_be)) == 4) return (__builtin_bswap32(attr_be) & 0x6U) != 0;
		if (lgetxattr(fp.c_str(), "system.ntfs_attrib", &attr_le, sizeof(attr_le)) == 4) return (attr_le & 0x6U) != 0;
		return false;
	};
	std::string base_slash = (path == "/") ? "/" : (path + "/");
	struct dirent* de = nullptr;
	while (dp && (de = readdir(dp)) != nullptr) {
		const char* dname = de->d_name;
		if (dname[0] == '.' && (dname[1] == '\0' || (dname[1] == '.' && dname[2] == '\0'))) continue;
		if (!app->config.show_hidden && dname[0] == '.') continue;
		if (is_ntfs_dir && is_ntfs_hidden_item(dir_fd, dname, base_slash + dname)) continue;
		std::string name(dname);
		std::string nlow = (has_search || has_filter || app->sort_field != SortField::NAME) ? to_lower(name) : std::string();
		if (has_search) {
			bool smatch = search_is_glob ? wildcard_match(query_lower, nlow) : (nlow.find(query_lower) != std::string::npos);
			if (!smatch) continue;
		}
		if (has_filter) {
			bool fmatch = filter_is_glob ? wildcard_match(filter_lower, nlow) : (nlow.find(filter_lower) != std::string::npos);
			if (!fmatch) continue;
		}
		std::string full_s;
		auto get_full = [&]() -> const std::string& { if (full_s.empty()) full_s = base_slash + name; return full_s; };
		struct statx stx{};
		bool has_st = (dir_fd >= 0)
			? (statx(dir_fd, dname, AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, statx_mask, &stx) == 0)
			: (statx(AT_FDCWD, get_full().c_str(), AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, statx_mask, &stx) == 0);
		bool is_d = (de->d_type == DT_DIR);
		bool sym = (has_st && (stx.stx_mask & STATX_TYPE) && S_ISLNK(stx.stx_mode));
		bool brk = false;
		if (de->d_type == DT_DIR || de->d_type == DT_REG) {
			/* d_type already resolved without extra fstatat */
		} else if (sym) {
			struct stat lst{};
			int rc = (dir_fd >= 0) ? fstatat(dir_fd, dname, &lst, 0) : stat(get_full().c_str(), &lst);
			if (rc == 0) is_d = S_ISDIR(lst.st_mode);
			else brk = true;
		} else if (has_st && (stx.stx_mask & STATX_TYPE)) {
			is_d = S_ISDIR(stx.stx_mode);
		} else {
			std::error_code ec;
			is_d = fs::is_directory(get_full(), ec);
		}
		bool date_active = (app->search_date_mode != 0);
		if ((has_search || date_active) && ((is_d && !app->search_dirs) || (!is_d && !app->search_files))) continue;

		bool sz_ok = (!is_d && has_st && (stx.stx_mask & STATX_SIZE));
		uintmax_t sz = sz_ok ? static_cast<uintmax_t>(stx.stx_size) : 0;
		time_t mt_sec = (has_st && (stx.stx_mask & STATX_MTIME)) ? static_cast<time_t>(stx.stx_mtime.tv_sec) : 0;
		bool has_bt = (has_st && (stx.stx_mask & STATX_BTIME));
		uint64_t bt = has_bt ? static_cast<uint64_t>(stx.stx_btime.tv_sec) : static_cast<uint64_t>(mt_sec);
		if (date_active) {
			auto bounds = search_day_bounds(app);
			time_t ts = (app->search_date_mode == 2) ? (has_bt ? static_cast<time_t>(bt) : 0) : mt_sec;
			if (ts <= 0) continue;
			bool date_ok = (app->search_date_cmp == 0) ? (ts >= bounds.first)
			             : (app->search_date_cmp == 1) ? (ts < bounds.second)
			             : (ts >= bounds.first && ts < bounds.second);
			if (!date_ok) continue;
		}
		mode_t md = (has_st && (stx.stx_mask & (STATX_TYPE | STATX_MODE))) ? stx.stx_mode : 0;
		std::string skey;
		if (app->sort_field == SortField::NAME) {
			bool non_ascii = false;
			for (unsigned char c : name) if (c >= 0x80) { non_ascii = true; break; }
			if (non_ascii) {
				gchar* ckey = g_utf8_collate_key_for_filename(name.c_str(), -1);
				skey = ckey ? ckey : nlow;
				g_free(ckey);
			}
		}
		std::string tstr = is_d ? "Folder" : std::string();
		if (!is_d) {
			std::string nl = to_lower(name);
			for (const char* ce : {".tar.gz",".tar.xz",".tar.bz2",".tar.zst"}) {
				size_t cl = std::strlen(ce);
				if (nl.size() > cl && nl.compare(nl.size()-cl, cl, ce) == 0) {
					tstr = ce; break;
				}
			}
			if (tstr.empty()) {
				size_t edot = nl.rfind('.');
				if (edot != std::string::npos && edot > 0) tstr = nl.substr(edot);
			}
		}
		entries.push_back({full_s.empty() ? (base_slash + name) : std::move(full_s), std::move(name), std::move(nlow), std::move(skey), std::move(tstr), is_d, sym, brk, sz_ok, sz, mt_sec, bt, md, stx.stx_uid, stx.stx_gid, has_st});
	}


	std::sort(entries.begin(), entries.end(), [app](const DirItemMeta& a, const DirItemMeta& b) {
		if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
		int cmp = 0;
		if (app->sort_field == SortField::SIZE) {
			cmp = (a.raw_sz < b.raw_sz) ? -1 : (a.raw_sz > b.raw_sz ? 1 : 0);
		} else if (app->sort_field == SortField::MODIFIED) {
			cmp = (a.mtime_sec < b.mtime_sec) ? -1 : (a.mtime_sec > b.mtime_sec ? 1 : 0);
		} else if (app->sort_field == SortField::CREATED) {
			cmp = (a.btime < b.btime) ? -1 : (a.btime > b.btime ? 1 : 0);
		} else if (app->sort_field == SortField::TYPE) {
			cmp = g_ascii_strcasecmp(a.type_str.c_str(), b.type_str.c_str());
		} else if (app->sort_field == SortField::PERMS) {
			mode_t ma = (a.mode & 07777), mb = (b.mode & 07777);
			cmp = (ma < mb) ? -1 : (ma > mb ? 1 : 0);
		} else if (app->sort_field == SortField::OWNER) {
			if (a.uid != b.uid) cmp = (a.uid < b.uid) ? -1 : 1;
			else if (a.gid != b.gid) cmp = (a.gid < b.gid) ? -1 : 1;
		}
		if (cmp == 0) {
			if (!a.sort_key.empty() || !b.sort_key.empty()) {
				const std::string& sa = a.sort_key.empty() ? a.name_low : a.sort_key;
				const std::string& sb = b.sort_key.empty() ? b.name_low : b.sort_key;
				cmp = sa.compare(sb);
			} else {
				cmp = g_ascii_strcasecmp(a.name.c_str(), b.name.c_str());
				if (cmp == 0) cmp = a.name.compare(b.name);
			}
		}
		return app->sort_ascending ? (cmp < 0) : (cmp > 0);
	});

	/* Keep active view painted until fresh tab->store is ready */

	if (app->icon_cache_size != app->config.icon_size) {
		clear_app_icon_cache(app);
		app->icon_cache_size = app->config.icon_size;
	}
	auto& icon_cache = app->icon_cache;

	auto get_cached_icons = [&](const std::string& ctype) -> std::pair<GdkPixbuf*, GdkPixbuf*> {
		auto it = icon_cache.find(ctype);
		if (it != icon_cache.end()) return it->second;

		GIcon* gicon = nullptr;
		if (ctype == "inode/directory") gicon = g_themed_icon_new("folder");
		else if (ctype == "application/x-executable" || ctype == "application/x-sharedlib" || ctype == "application/x-pie-executable")
			gicon = g_themed_icon_new_with_default_fallbacks("application-x-executable");
		else if (ctype == "application/x-shellscript" || ctype == "text/x-shellscript")
			gicon = g_themed_icon_new_with_default_fallbacks("text-x-script");
		else {
			gicon = g_content_type_get_icon(ctype.c_str());
			if (!gicon) gicon = g_themed_icon_new("text-x-generic");
		}

		GdkPixbuf* lg = nullptr;
		GdkPixbuf* sm = nullptr;
		GtkIconInfo* info_lg = gtk_icon_theme_lookup_by_gicon(theme, gicon, app->config.icon_size, GTK_ICON_LOOKUP_USE_BUILTIN);
		if (info_lg) { lg = gtk_icon_info_load_icon(info_lg, nullptr); g_object_unref(info_lg); }
		GtkIconInfo* info_sm = gtk_icon_theme_lookup_by_gicon(theme, gicon, get_small_icon_size(app->config.icon_size), GTK_ICON_LOOKUP_USE_BUILTIN);
		if (info_sm) { sm = gtk_icon_info_load_icon(info_sm, nullptr); g_object_unref(info_sm); }
		g_object_unref(gicon);
		icon_cache[ctype] = {lg, sm};
		return {lg, sm};
	};

	g_object_freeze_notify(G_OBJECT(tab->store));
	if (app->config.view_mode == "icon") g_object_set_data(G_OBJECT(tab->store), "icon_wrapped", GINT_TO_POINTER(1));
	auto& uid_cache = app->uid_cache;
	auto& gid_cache = app->gid_cache;
	bool is_virtual_dir = (path == "/dev" || path.rfind("/dev/", 0) == 0 ||
	                       path == "/proc" || path.rfind("/proc/", 0) == 0 ||
	                       path == "/sys" || path.rfind("/sys/", 0) == 0);
	static std::unordered_map<std::string, std::string> ext_ctype_cache;
	if (ext_ctype_cache.size() > 512) ext_ctype_cache.clear();
	static std::unordered_map<std::string, std::string> ctype_desc_cache;
	auto get_type_desc = [&](const std::string& ct) -> const std::string& {
		auto dit = ctype_desc_cache.find(ct);
		if (dit != ctype_desc_cache.end()) return dit->second;
		gchar* d = g_content_type_get_description(ct.c_str());
		std::string res = (d && *d) ? d : ct;
		g_free(d);
		if (ctype_desc_cache.size() >= 256) ctype_desc_cache.clear();
		return ctype_desc_cache.emplace(ct, std::move(res)).first->second;
	};

	for (const auto& item : entries) {
		const std::string& name = item.name;
		bool is_dir = item.is_dir;
		const std::string& full_p = item.full_p;
		bool is_sym = item.is_sym;
		bool is_reg = (item.has_stat && S_ISREG(item.mode));
		size_t dot_pos = name.rfind('.');
		bool no_ext = (dot_pos == std::string::npos || dot_pos == 0);
		bool can_exec = (!is_virtual_dir && is_reg && no_ext && (item.mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
		std::string ctype;
		bool broken_link = item.broken_link;
		if (broken_link) ctype = "inode/x-corruptedsymlink";
		if (!broken_link) {
			if (is_dir) ctype = "inode/directory";
			else if (item.has_stat && (S_ISCHR(item.mode) || S_ISBLK(item.mode) ||
			         S_ISFIFO(item.mode) || S_ISSOCK(item.mode)))
				ctype = "application/octet-stream";
			else if (!can_exec && !item.type_str.empty()) {
				auto ecit = ext_ctype_cache.find(item.type_str);
				if (ecit != ext_ctype_cache.end()) ctype = ecit->second;
				else {
					ctype = detect_file_content_type_fd(dir_fd, full_p, name, false, is_reg);
					ext_ctype_cache.emplace(item.type_str, ctype);
				}
			} else {
				bool sniff = !is_virtual_dir && is_reg;
				ctype = detect_file_content_type_fd(dir_fd, full_p, name, sniff, is_reg);
			}
		}
		auto cached_pair = get_cached_icons(ctype);
		GdkPixbuf* pix = cached_pair.first;
		GdkPixbuf* small_pix = cached_pair.second;
		bool own_pix = false;
		bool has_cached_thumb = false;
		if (!is_dir && app->show_thumbnails) {
			if (auto tit = app->thumb_cache.find(full_p); tit != app->thumb_cache.end() && tit->second.first) {
				pix = tit->second.first;
				small_pix = tit->second.second ? tit->second.second : small_pix;
				has_cached_thumb = true;
			}
		}
		if (is_dir && folder_color_service::enabled_ref()) {
			if (std::string fc = folder_color_service::get_color(full_p); !fc.empty()) {
				GdkPixbuf* tp1 = folder_color_service::tint_folder_pixbuf(pix, fc);
				GdkPixbuf* tp2 = folder_color_service::tint_folder_pixbuf(small_pix, fc);
				if (tp1) pix = tp1;
				if (tp2) small_pix = tp2;
				own_pix = (tp1 != nullptr || tp2 != nullptr);
			}
		}
		if (is_sym && !has_cached_thumb) {
			GdkPixbuf* sp1 = (app->config.view_mode == "icon") ? apply_symlink_emblem(pix) : nullptr;
			GdkPixbuf* sp2 = apply_symlink_emblem(small_pix);
			if (sp1) pix = sp1;
			if (sp2) small_pix = sp2;
			own_pix = (sp1 != nullptr || sp2 != nullptr);
		}

		uintmax_t raw_sz = item.raw_sz;
		std::string size_str = item.size_ok ? format_compact_file_size(raw_sz) : "--";
		char time_buf[64] = "";
		if (item.mtime_sec > 0) {
			std::string fmt_m = format_user_datetime(item.mtime_sec);
			snprintf(time_buf, sizeof(time_buf), "%s", fmt_m.c_str());
		}

		std::string type_str = broken_link ? "Broken Link" : (is_dir ? "Folder" : (app->config.col_show_type ? get_type_desc(ctype) : ctype));
		std::string created_str = "--";
		if (app->config.col_show_created && item.btime > 0) {
			created_str = format_user_datetime(static_cast<time_t>(item.btime));
		}
		std::string perms_str = "--";
		std::string owner_str = "--";
		if (item.has_stat) {
			if (app->config.col_show_perms) perms_str = format_mode_rwx(item.mode);
			if (app->config.col_show_owner) {
				if (uid_cache.size() > 256) uid_cache.clear();
				if (gid_cache.size() > 256) gid_cache.clear();
				auto uit = uid_cache.find(item.uid);
				if (uit == uid_cache.end()) {
					struct passwd* pw = getpwuid(item.uid);
					uit = uid_cache.emplace(item.uid, pw ? pw->pw_name : std::to_string(item.uid)).first;
				}
				auto git = gid_cache.find(item.gid);
				if (git == gid_cache.end()) {
					struct group* gr = getgrgid(item.gid);
					git = gid_cache.emplace(item.gid, gr ? gr->gr_name : std::to_string(item.gid)).first;
				}
				owner_str = uit->second + ":" + git->second;
			}
		}

		bool need_icon_lbl = (app->config.view_mode == "icon");
		std::string icon_lbl = need_icon_lbl ? make_icon_label(name, std::max(72, app->config.icon_size + 44)) : std::string();
		GtkTreeIter iter;
		gtk_list_store_insert_with_values(tab->store, &iter, -1,
			COL_PIXBUF, pix,
			COL_SMALL_PIXBUF, small_pix,
			COL_NAME, name.c_str(),
			COL_ICON_NAME, need_icon_lbl ? icon_lbl.c_str() : name.c_str(),
			COL_SIZE_STR, size_str.c_str(),
			COL_DATE_STR, time_buf,
			COL_PATH, full_p.c_str(),
			COL_IS_DIR, is_dir,
			COL_RAW_SIZE, static_cast<guint64>(raw_sz),
			COL_TYPE_STR, type_str.c_str(),
			COL_CREATED_STR, created_str.c_str(),
			COL_PERMS_STR, perms_str.c_str(),
			COL_OWNER_STR, owner_str.c_str(),
			COL_HAS_THUMB, (own_pix || has_cached_thumb),
			-1);
		if (own_pix) {
			if (pix) g_object_unref(pix);
			if (small_pix) g_object_unref(small_pix);
		}
	}

	g_object_thaw_notify(G_OBJECT(tab->store));
	if (dp) closedir(dp);
	else if (dir_fd >= 0) close(dir_fd);

	sync_active_view_model(tab);
	if (app->show_thumbnails) {
		if (app->thumb_refresh_timer != 0) g_source_remove(app->thumb_refresh_timer);
		app->thumb_refresh_timer = g_timeout_add(35, +[](gpointer td) -> gboolean {
			auto* ap = static_cast<AppState*>(td);
			ap->thumb_refresh_timer = 0;
			if (TabContext* t = get_active_tab(ap)) decode_visible_thumbnails(ap, t, 32);
			return G_SOURCE_REMOVE;
		}, app);
	}
	update_tree_sort_indicators(app, tab);
	const char* cur_v2 = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack)); auto fresh_sc_it = tab->last_scroll_by_path.find(path + "|" + (cur_v2 ? cur_v2 : "icon"));
	bool has_fresh_scroll = (fresh_sc_it != tab->last_scroll_by_path.end());
	if (!prev_sel.empty()) restore_selected_paths(app, tab, prev_sel, !has_fresh_scroll);
	else if (tab == get_active_tab(app)) update_preview_pane(app, "");
	if (has_fresh_scroll) schedule_scroll_restore(app, tab->id, "", fresh_sc_it->second);
	put_cached_dir_store(app, cache_key, path, tab->store);
	update_empty_folder_overlay(app, tab);
	if (tab == get_active_tab(app) && app->statusbar) {
		double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bench_start).count();
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		char sbuf[256];
		if (!app->pattern_filter.empty())
			snprintf(sbuf, sizeof(sbuf), "Filtered view (%s)  •  %zu matching items  (%.1f ms)", app->pattern_filter.c_str(), entries.size(), ms);
		else
			snprintf(sbuf, sizeof(sbuf), "%zu items  (loaded in %.1f ms)", entries.size(), ms);
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, sbuf);
	}

	rebuild_titlebar_tabs(app);
}

static std::unordered_set<std::string> g_cut_paths_set;

static GdkPixbuf* get_faded_pixbuf(AppState* app, GdkPixbuf* src) {
	if (!src || !app) return src;
	auto& cache = app->faded_pix_cache;
	auto it = cache.find(src);
	if (it != cache.end()) return it->second;
	int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
	GdkPixbuf* out = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, w, h);
	if (!out) return src;
	gdk_pixbuf_fill(out, 0x00000000);
	gdk_pixbuf_composite(src, out, 0, 0, w, h, 0, 0, 1.0, 1.0, GDK_INTERP_NEAREST, 115);
	if (cache.size() > 256) {
		for (auto& kv : cache) if (kv.second) g_object_unref(kv.second);
		cache.clear();
	}
	cache[src] = out;
	return out;
}

static void redraw_all_tabs_cut_state(AppState* app) {
	if (app && g_cut_paths_set.empty() && !app->faded_pix_cache.empty()) {
		for (auto& fkv : app->faded_pix_cache) if (fkv.second) g_object_unref(fkv.second);
		app->faded_pix_cache.clear();
	}
	if (g_win7_desk) g_win7_desk->update_cut_styles(g_cut_paths_set);
	if (!app) return;
	for (auto& kv : app->tabs_by_id) {
		TabContext* t = kv.second;
		if (!t) continue;
		if (t->icon_view) gtk_widget_queue_draw(t->icon_view);
		if (t->compact_view) gtk_widget_queue_draw(t->compact_view);
		if (t->tree_view) gtk_widget_queue_draw(t->tree_view);
	}
}

void set_system_file_clipboard(AppState* app, const std::vector<std::string>& paths, bool is_cut) {
	if (app) { app->clipboard_paths = paths; app->clipboard_is_cut = is_cut; }
	g_cut_paths_set.clear();
	if (is_cut) g_cut_paths_set.insert(paths.begin(), paths.end());
	redraw_all_tabs_cut_state(app);
	if (paths.empty()) return;
	std::string gnome_buf = is_cut ? "cut" : "copy";
	std::string plain_buf;
	for (size_t i = 0; i < paths.size(); ++i) {
		if (i > 0) plain_buf += "\n";
		plain_buf += paths[i];
		if (archive_vfs::is_archive_uri(paths[i])) gnome_buf += "\n" + paths[i];
		else if (gchar* u = g_filename_to_uri(paths[i].c_str(), nullptr, nullptr)) { gnome_buf += "\n" + std::string(u); g_free(u); }
	}
	struct ClipData { std::string gnome; std::string plain; };
	auto* cd = new ClipData{std::move(gnome_buf), std::move(plain_buf)};
	static const GtkTargetEntry tgs[] = {
		{ const_cast<gchar*>("x-special/gnome-copied-files"), 0, 1 },
		{ const_cast<gchar*>("text/uri-list"), 0, 2 },
		{ const_cast<gchar*>("UTF8_STRING"), 0, 3 }
	};
	gtk_clipboard_set_with_data(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), tgs, 3,
		+[](GtkClipboard*, GtkSelectionData* sd, guint info, gpointer d) {
			auto* c = static_cast<ClipData*>(d);
			if (info == 1) gtk_selection_data_set(sd, gdk_atom_intern_static_string("x-special/gnome-copied-files"), 8, reinterpret_cast<const guchar*>(c->gnome.data()), c->gnome.size());
			else if (info == 2) { size_t nl = c->gnome.find('\n'); std::string u = (nl == std::string::npos) ? "" : c->gnome.substr(nl + 1) + "\r\n"; gtk_selection_data_set(sd, gdk_atom_intern_static_string("text/uri-list"), 8, reinterpret_cast<const guchar*>(u.data()), u.size()); }
			else gtk_selection_data_set_text(sd, c->plain.c_str(), c->plain.size());
		}, +[](GtkClipboard*, gpointer d) { delete static_cast<ClipData*>(d); }, cd);
}

static bool load_clipboard_into_app(AppState* app) {
	if (!app) return false;
	GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
	GdkAtom gnome_atom = gdk_atom_intern_static_string("x-special/gnome-copied-files");
	GtkSelectionData* sd = gtk_clipboard_wait_is_target_available(cb, gnome_atom)
		? gtk_clipboard_wait_for_contents(cb, gnome_atom) : nullptr;
	if (sd && gtk_selection_data_get_length(sd) > 0) {
		app->clipboard_paths.clear();
		std::string raw(reinterpret_cast<const char*>(gtk_selection_data_get_data(sd)), gtk_selection_data_get_length(sd));
		gtk_selection_data_free(sd);
		std::istringstream iss(raw); std::string ln; bool first = true;
		while (std::getline(iss, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (first) { app->clipboard_is_cut = (ln == "cut"); first = false; continue; }
			if (archive_vfs::is_archive_uri(ln)) app->clipboard_paths.push_back(ln);
			else if (gchar* lp = g_filename_from_uri(ln.c_str(), nullptr, nullptr)) { app->clipboard_paths.emplace_back(lp); g_free(lp); }
		}
		return !app->clipboard_paths.empty();
	}
	if (sd) gtk_selection_data_free(sd);
	if (gchar** uris = gtk_clipboard_wait_for_uris(cb)) {
		app->clipboard_paths.clear();
		app->clipboard_is_cut = false;
		for (int i = 0; uris[i] != nullptr; ++i) {
			std::string u(uris[i]);
			while (!u.empty() && (u.back() == '\r' || u.back() == '\n' || u.back() == ' ')) u.pop_back();
			if (archive_vfs::is_archive_uri(u)) app->clipboard_paths.push_back(std::move(u));
			else if (gchar* lp = g_filename_from_uri(u.c_str(), nullptr, nullptr)) { app->clipboard_paths.emplace_back(lp); g_free(lp); }
		}
		g_strfreev(uris);
	}
	return !app->clipboard_paths.empty();
}

void do_paste(AppState* app) {
	if (!app || !load_clipboard_into_app(app)) return;
	std::string dest_dir;
	if (app->desktop_mode) {
		dest_dir = app->desktop_dir;
	} else {
		TabContext* tab = get_active_tab(app);
		if (!tab || tab->current_path == "trash:///" || tab->current_path == "computer:///") return;
		dest_dir = tab->current_path;
	}
	if (dest_dir.empty()) return;
	if (archive_vfs::is_archive_uri(dest_dir)) {
		std::vector<std::string> local_srcs;
		for (const auto& sp : app->clipboard_paths) if (!archive_vfs::is_archive_uri(sp)) local_srcs.push_back(sp);
		if (!local_srcs.empty()) {
			app->clipboard_is_cut = false;
			add_files_to_archive_async(app, dest_dir, std::move(local_srcs));
		}
		return;
	}

	std::vector<std::string> normal_srcs, arc_srcs;
	for (const auto& s : app->clipboard_paths) (archive_vfs::is_archive_uri(s) ? arc_srcs : normal_srcs).push_back(s);
	bool is_move = app->clipboard_is_cut;
	if (is_move) { app->clipboard_paths.clear(); g_cut_paths_set.clear(); redraw_all_tabs_cut_state(app); gtk_clipboard_clear(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD)); }
	if (!arc_srcs.empty()) paste_archive_uris_async(app, std::move(arc_srcs), dest_dir, [app](const std::string& d) { invalidate_dir_cache_for_path(app, d); });
	if (!normal_srcs.empty()) app->transfer_mgr.enqueue(GTK_WINDOW(app->window), normal_srcs, dest_dir, is_move);
}

void show_rename_dialog(AppState* app, const std::string& filepath) {
	if (!app || filepath.empty() || filepath == "/" || filepath == "trash:///" || filepath == "computer:///" ||
	    filepath.rfind("unmounted://", 0) == 0 || filepath.rfind("archive://", 0) == 0) return;
	fs::path p(filepath);
	std::error_code ec;
	if (!fs::exists(p, ec) && !fs::is_symlink(p, ec)) return;
	std::string fname = p.filename().string();

	GtkWidget* anchor = nullptr;
	GdkRectangle rect{0, 0, 120, 32};
	bool has_rect = false;

	if (app->desktop_mode && g_win7_desk) {
		GtkWidget* dlg = gtk_dialog_new_with_buttons("Rename", GTK_WINDOW(app->window),
			GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Rename", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
		gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
		GtkWidget* ent = gtk_entry_new();
		gtk_entry_set_text(GTK_ENTRY(ent), fname.c_str());
		gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
		gtk_entry_set_width_chars(GTK_ENTRY(ent), std::clamp(static_cast<int>(fname.size()) + 6, 22, 44));
		GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
		gtk_container_set_border_width(GTK_CONTAINER(box), 10);
		gtk_box_pack_start(GTK_BOX(box), ent, FALSE, FALSE, 0);
		gtk_widget_show_all(dlg);
		gtk_widget_grab_focus(ent);
		size_t dot = (!fs::is_directory(p, ec)) ? fname.rfind('.') : std::string::npos;
		gtk_editable_select_region(GTK_EDITABLE(ent), 0, (dot != std::string::npos && dot > 0) ? static_cast<int>(dot) : -1);
		if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
			std::string new_name = gtk_entry_get_text(GTK_ENTRY(ent));
			if (!new_name.empty() && new_name != fname && new_name != "." && new_name != ".." && new_name.find('/') == std::string::npos) {
				fs::path dst_p = p.parent_path() / new_name;
				std::error_code lec;
				auto dst_st = fs::symlink_status(dst_p, lec);
				if (dst_st.type() != fs::file_type::not_found && (!lec || lec == std::errc::no_such_file_or_directory)) {
					GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
						"Cannot rename \"%s\": an item named \"%s\" already exists.", fname.c_str(), new_name.c_str());
					gtk_dialog_run(GTK_DIALOG(md)); gtk_widget_destroy(md);
				} else {
					lec.clear(); fs::rename(p, dst_p, lec);
					if (lec) {
						GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
							"Cannot rename \"%s\": %s", fname.c_str(), lec.message().c_str());
						gtk_dialog_run(GTK_DIALOG(md)); gtk_widget_destroy(md);
					} else {
						if (dst_p.extension() == ".desktop") {
							GKeyFile* kf = g_key_file_new();
							if (g_key_file_load_from_file(kf, dst_p.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr)) {
								g_key_file_set_string(kf, "Desktop Entry", "Name", dst_p.stem().c_str());
								g_key_file_save_to_file(kf, dst_p.c_str(), nullptr);
							}
							g_key_file_free(kf);
						}
						g_win7_desk->move_coord(p.string(), dst_p.string());
						app_refresh_active_dir(app);
					}
				}
			}
		}
		gtk_widget_destroy(dlg);
		return;
	} else if (TabContext* tab = get_active_tab(app)) {
		const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
		std::string vname = view ? view : "icon";
		GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
		GtkTreeIter iter;
		for (gboolean v = gtk_tree_model_get_iter_first(mdl, &iter); v; v = gtk_tree_model_iter_next(mdl, &iter)) {
			gchar* fp = nullptr;
			gtk_tree_model_get(mdl, &iter, COL_PATH, &fp, -1);
			bool match = (fp && filepath == fp);
			g_free(fp);
			if (match) {
				GtkTreePath* tp = gtk_tree_model_get_path(mdl, &iter);
				if (vname == "details" && tab->tree_view) {
					anchor = tab->tree_view;
					gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(tab->tree_view), tp, nullptr, FALSE, 0.0f, 0.0f);
					gtk_tree_view_get_cell_area(GTK_TREE_VIEW(tab->tree_view), tp, tab->col_name, &rect);
					int wx = 0, wy = 0;
					gtk_tree_view_convert_bin_window_to_widget_coords(GTK_TREE_VIEW(tab->tree_view), rect.x, rect.y, &wx, &wy);
					rect.x = std::max(0, wx); rect.y = std::max(0, wy);
					rect.width = std::min(rect.width, 260);
					has_rect = true;
				} else {
					GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;
					anchor = iv;
					if (iv) {
						gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(iv), tp, FALSE, 0.0f, 0.0f);
						if (gtk_icon_view_get_cell_rect(GTK_ICON_VIEW(iv), tp, nullptr, &rect)) has_rect = true;
					}
				}
				gtk_tree_path_free(tp);
				break;
			}
		}
	}

	if (!anchor) anchor = app->window;
	GtkWidget* pop = gtk_popover_new(anchor);
	gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
	if (has_rect) gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);

	GtkWidget* entry = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(entry), fname.c_str());
	gtk_entry_set_width_chars(GTK_ENTRY(entry), std::clamp(static_cast<int>(fname.size()) + 4, 18, 42));
	gtk_widget_set_margin_start(entry, 6);
	gtk_widget_set_margin_end(entry, 6);
	gtk_widget_set_margin_top(entry, 6);
	gtk_widget_set_margin_bottom(entry, 6);
	gtk_container_add(GTK_CONTAINER(pop), entry);

	struct InlineRenameCtx {
		AppState* app;
		fs::path orig_path;
		std::string orig_name;
		GtkWidget* pop;
		bool committed = false;
	};
	auto* rctx = new InlineRenameCtx{app, p, fname, pop, false};
	g_object_set_data_full(G_OBJECT(pop), "rctx", rctx, [](gpointer d) { delete static_cast<InlineRenameCtx*>(d); });

	g_signal_connect(entry, "activate", G_CALLBACK((+[](GtkEntry* ent, gpointer d) {
		auto* c = static_cast<InlineRenameCtx*>(d);
		if (c->committed) return;
		c->committed = true;
		std::string new_name = gtk_entry_get_text(ent);
		AppState* ap = c->app;
		fs::path orig = c->orig_path;
		std::string old_n = c->orig_name;
		gtk_widget_destroy(c->pop);
		if (!new_name.empty() && new_name != old_n && new_name != "." && new_name != ".." && new_name.find('/') == std::string::npos) {
			std::error_code lec;
			fs::path dst_p = orig.parent_path() / new_name;
			auto dst_st = fs::symlink_status(dst_p, lec);
			if (dst_st.type() != fs::file_type::not_found && (!lec || lec == std::errc::no_such_file_or_directory)) {
				GtkWidget* md = gtk_message_dialog_new(ap && ap->window ? GTK_WINDOW(ap->window) : nullptr,
					GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Cannot rename \"%s\": an item named \"%s\" already exists.", old_n.c_str(), new_name.c_str());
				gtk_dialog_run(GTK_DIALOG(md));
				gtk_widget_destroy(md);
				return;
			}
			lec.clear();
			fs::rename(orig, dst_p, lec);
			if (lec) {
				GtkWidget* md = gtk_message_dialog_new(ap && ap->window ? GTK_WINDOW(ap->window) : nullptr,
					GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Cannot rename \"%s\": %s", old_n.c_str(), lec.message().c_str());
				gtk_dialog_run(GTK_DIALOG(md)); gtk_widget_destroy(md);
				return;
			}
			app_refresh_active_dir(ap);
			if (TabContext* t = get_active_tab(ap)) restore_selected_paths(ap, t, {dst_p.string()}, true);
		}
	})), rctx);

	g_signal_connect(entry, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) {
			auto* c = static_cast<InlineRenameCtx*>(d);
			c->committed = true;
			gtk_widget_destroy(c->pop);
			return TRUE;
		}
		return FALSE;
	})), rctx);

	g_signal_connect(pop, "closed", G_CALLBACK((+[](GtkPopover* p_wid, gpointer) {
		gtk_widget_destroy(GTK_WIDGET(p_wid));
	})), nullptr);

	int sel_end = -1;
	if (!fs::is_directory(p, ec)) {
		size_t dot = fname.rfind('.');
		if (dot != std::string::npos && dot > 4 && fname.compare(dot - 4, 4, ".tar") == 0) dot -= 4;
		if (dot != std::string::npos && dot > 0) sel_end = static_cast<int>(dot);
	}
gtk_widget_show_all(pop);
	g_object_ref(pop);
	g_idle_add(+[](gpointer d) -> gboolean {
		GtkWidget* p = GTK_WIDGET(d);
		if (GTK_IS_POPOVER(p) && gtk_widget_get_parent(p)) {
			gtk_popover_popup(GTK_POPOVER(p));
			if (GtkWidget* ch = gtk_bin_get_child(GTK_BIN(p))) {
				gtk_widget_grab_focus(ch);
				gtk_editable_select_region(GTK_EDITABLE(ch), 0, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(ch), "sel_end")));
			}
		}
		g_object_unref(p);
		return G_SOURCE_REMOVE;
	}, pop);
	g_object_set_data(G_OBJECT(entry), "sel_end", GINT_TO_POINTER(sel_end));
}

static std::string get_active_target_dir(AppState* app) {
	if (!app) return "";
	if (app->desktop_mode && !app->desktop_dir.empty()) return app->desktop_dir;
	TabContext* tab = get_active_tab(app);
	return tab ? tab->current_path : "";
}

static void schedule_inline_rename(AppState* app, const std::string& path) {
	struct DeferRen { AppState* app; GtkWidget* win; std::string path; };
	auto* dr = new DeferRen{app, app->window, path};
	if (dr->win) g_object_add_weak_pointer(G_OBJECT(dr->win), reinterpret_cast<gpointer*>(&dr->win));
	g_timeout_add(30, +[](gpointer d) -> gboolean {
		std::unique_ptr<DeferRen> h(static_cast<DeferRen*>(d));
		if (h->win) { g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win)); if (h->app && h->app->window == h->win) show_rename_dialog(h->app, h->path); }
		return G_SOURCE_REMOVE;
	}, dr);
}

void create_folder_and_rename(AppState* app) {
	std::string cur_dir = get_active_target_dir(app);
	if (cur_dir.empty() || cur_dir == "trash:///" || cur_dir == "computer:///") return;
	if (archive_vfs::is_archive_uri(cur_dir)) { create_folder_in_archive_prompt(app, cur_dir); return; }
	std::error_code ec;
	fs::path target = make_unique_renamed_path(fs::path(cur_dir) / "New Folder", true);
	if (fs::create_directory(target, ec)) {
		app_refresh_active_dir(app);
		schedule_inline_rename(app, target.string());
	}
}

void create_blank_file_and_rename(AppState* app) {
	std::string cur_dir = get_active_target_dir(app);
	if (cur_dir.empty() || cur_dir == "trash:///" || cur_dir == "computer:///" || archive_vfs::is_archive_uri(cur_dir)) return;
	std::error_code ec;
	fs::path target = make_unique_renamed_path(fs::path(cur_dir) / "New File");
	std::ofstream out(target, std::ios::binary);
	if (out) {
		out.close();
		app_refresh_active_dir(app);
		schedule_inline_rename(app, target.string());
	}
}

void create_from_template_and_rename(AppState* app, const std::string& template_path) {
	std::string cur_dir = get_active_target_dir(app);
	if (cur_dir.empty() || cur_dir == "trash:///" || cur_dir == "computer:///" || archive_vfs::is_archive_uri(cur_dir)) return;
	std::error_code ec;
	fs::path src(template_path);
	if (!fs::exists(src, ec)) return;
	fs::path target = make_unique_renamed_path(fs::path(cur_dir) / src.filename());
	fs::copy_file(src, target, fs::copy_options::none, ec);
	if (!ec) {
		app_refresh_active_dir(app);
		schedule_inline_rename(app, target.string());
	}
}
void show_multi_properties_dialog_win(GtkWindow* parent, AppState* app, const std::vector<std::string>& paths);

void app_append_property_pages(AppState* app, GtkNotebook* notebook, const std::vector<std::string>& paths) {
	app->thunarx_host.append_property_pages(notebook, paths);
}

void show_multi_properties_dialog(AppState* app, const std::vector<std::string>& paths) {
	if (!app || !app->window) return;
	show_multi_properties_dialog_win(GTK_WINDOW(app->window), app, paths);
}

void show_select_by_pattern_dialog(AppState* app) {
	TabContext* tab = get_active_tab(app);
	if (!tab && !(app && app->desktop_mode && g_win7_desk)) return;

	GtkWidget* dialog = gtk_dialog_new_with_buttons("Select by Pattern", GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(hbox, 12);
	gtk_widget_set_margin_end(hbox, 12);
	gtk_widget_set_margin_top(hbox, 12);
	gtk_widget_set_margin_bottom(hbox, 12);

	GtkWidget* lbl = gtk_label_new("Pattern (e.g. *.jpg, *.zip):");
	GtkWidget* entry = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(entry), "*");
	gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);

	gtk_box_pack_start(GTK_BOX(hbox), lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), entry, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(content), hbox);
	gtk_widget_show_all(dialog);

	if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
		std::string pat = gtk_entry_get_text(GTK_ENTRY(entry));
		if (!pat.empty() && app->desktop_mode && g_win7_desk) {
			g_win7_desk->selected.clear();
			for (const auto& it : g_win7_desk->items) {
				if (wildcard_match(pat, it.label)) g_win7_desk->selected.insert(it.path);
			}
			g_win7_desk->update_selection_styles();
		} else if (!pat.empty() && tab) {
			gtk_icon_view_unselect_all(GTK_ICON_VIEW(tab->icon_view));
			gtk_icon_view_unselect_all(GTK_ICON_VIEW(tab->compact_view));
			GtkTreeSelection* tsel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view));
			gtk_tree_selection_unselect_all(tsel);

			GtkTreeIter iter;
			gboolean valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(tab->store), &iter);
			int matches = 0;
			while (valid) {
				gchar* name = nullptr;
				gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_NAME, &name, -1);
				if (name && wildcard_match(pat, name)) {
					GtkTreePath* tp = gtk_tree_model_get_path(GTK_TREE_MODEL(tab->store), &iter);
					gtk_icon_view_select_path(GTK_ICON_VIEW(tab->icon_view), tp);
					gtk_icon_view_select_path(GTK_ICON_VIEW(tab->compact_view), tp);
					gtk_tree_selection_select_path(tsel, tp);
					gtk_tree_path_free(tp);
					matches++;
				}
				g_free(name);
				valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(tab->store), &iter);
			}
			gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
			std::string msg = "Selected " + std::to_string(matches) + " item(s) matching \"" + pat + "\"";
			gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
		}
	}
	gtk_widget_destroy(dialog);
}

void show_filter_by_pattern_dialog(AppState* app) {
	TabContext* tab = get_active_tab(app);
	if (!tab) return;

	GtkWidget* dialog = gtk_dialog_new_with_buttons("Filter by Pattern", GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Filter", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(hbox, 12);
	gtk_widget_set_margin_end(hbox, 12);
	gtk_widget_set_margin_top(hbox, 12);
	gtk_widget_set_margin_bottom(hbox, 12);

	GtkWidget* lbl = gtk_label_new("Filter Pattern (e.g. *.png, *.zip):");
	GtkWidget* entry = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(entry), app->pattern_filter.empty() ? "*" : app->pattern_filter.c_str());
	gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);

	gtk_box_pack_start(GTK_BOX(hbox), lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), entry, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(content), hbox);
	gtk_widget_show_all(dialog);

	if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
		std::string pat = gtk_entry_get_text(GTK_ENTRY(entry));
		app->pattern_filter = (pat == "*") ? "" : pat;
		update_filter_banner(app);
		populate_directory(app, tab, tab->current_path);
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		if (!app->pattern_filter.empty()) {
			std::string msg = "Filter active: \"" + app->pattern_filter + "\" (Right-click -> Clear Filter to reset)";
			gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
		}
	}
	gtk_widget_destroy(dialog);
}

void clear_pattern_filter(AppState* app) {
	app->pattern_filter.clear();
	update_filter_banner(app);
	TabContext* tab = get_active_tab(app);
	if (tab) populate_directory(app, tab, tab->current_path);
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Filter cleared");
}

static void sync_search_datetime_now(AppState* app) {
	if (!app) return;
	time_t now_t = time(nullptr);
	struct tm now_tm{};
	localtime_r(&now_t, &now_tm);
	app->search_date_y = now_tm.tm_year + 1900;
	app->search_date_m = now_tm.tm_mon;
	app->search_date_d = now_tm.tm_mday;
	if (app->search_date_btn) {
		char b[32];
		snprintf(b, sizeof(b), "%04d-%02d-%02d", app->search_date_y, app->search_date_m + 1, app->search_date_d);
		gtk_button_set_label(GTK_BUTTON(app->search_date_btn), b);
	}
	if (app->search_calendar) {
		gtk_calendar_select_month(GTK_CALENDAR(app->search_calendar), app->search_date_m, app->search_date_y);
		gtk_calendar_select_day(GTK_CALENDAR(app->search_calendar), app->search_date_d);
	}

}

void toggle_search_bar(AppState* app, bool show) {
	if (!app->search_bar) return;
	if (show) { TabContext* t = get_active_tab(app); if (t && (t->current_path == "trash:///" || t->current_path == "computer:///" || archive_vfs::is_archive_uri(t->current_path))) return; }
	gtk_revealer_set_reveal_child(GTK_REVEALER(app->search_bar), show);
	if (app->search_btn) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->search_btn), show);
	if (show) {
		if (app->search_date_mode == 0) sync_search_datetime_now(app);
		gtk_widget_grab_focus(app->search_entry);
	} else {
		app->search_engine.cancel();
		gtk_entry_set_text(GTK_ENTRY(app->search_entry), "");
		app->search_query.clear();
		app->search_date_mode = 0;
		if (app->search_date_combo) gtk_combo_box_set_active(GTK_COMBO_BOX(app->search_date_combo), 0);
		if (app->search_date_btn) gtk_widget_set_sensitive(app->search_date_btn, FALSE);
		if (app->search_date_cmp_combo) gtk_widget_set_sensitive(app->search_date_cmp_combo, FALSE);
		TabContext* tab = get_active_tab(app);
		if (tab) populate_directory(app, tab, tab->current_path);
	}
}

void change_zoom(AppState* app, int delta) {
	int next_size = (delta == 0) ? 48 : std::clamp(app->config.icon_size + delta, 24, 256);
	app->config.icon_size = next_size;
	if (app->desktop_mode && g_win7_desk) {
		persist_desktop_prefs_and_refresh(app);
		show_desktop_osd(app, "Icon Size: " + std::to_string(next_size) + "px");
		return;
	}
	int sm_size = get_small_icon_size(next_size);
	int new_iw = std::max(72, next_size + 44);
	for (auto& kv : app->tabs_by_id) {
		TabContext* t = kv.second;
		if (!t) continue;
		gtk_icon_view_set_item_width(GTK_ICON_VIEW(t->icon_view), new_iw);
		if (auto* pr = static_cast<GtkCellRenderer*>(g_object_get_data(G_OBJECT(t->icon_view), "iv_pix")))
			gtk_cell_renderer_set_fixed_size(pr, next_size, next_size);
		if (auto* tr = static_cast<GtkCellRenderer*>(g_object_get_data(G_OBJECT(t->icon_view), "iv_txt"))) {
			g_object_set(tr, "wrap-width", new_iw, nullptr);
			gtk_cell_renderer_set_fixed_size(tr, new_iw, 76);
		}
		gtk_icon_view_set_item_width(GTK_ICON_VIEW(t->compact_view), std::max(160, sm_size + 150));
		if (auto* cpr = static_cast<GtkCellRenderer*>(g_object_get_data(G_OBJECT(t->compact_view), "cv_pix")))
			gtk_cell_renderer_set_fixed_size(cpr, sm_size, sm_size);
	}
	TabContext* tab = get_active_tab(app);
	if (tab) {
		populate_directory(app, tab, tab->current_path);
		if (tab->tree_view) gtk_tree_view_columns_autosize(GTK_TREE_VIEW(tab->tree_view));
	}
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	std::string msg = "Zoom: " + std::to_string(next_size) + "px (List/Compact: " + std::to_string(sm_size) + "px)";
	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
}

static gboolean on_scroll_zoom(GtkWidget*, GdkEventScroll* event, gpointer data) {
	if (event->state & GDK_CONTROL_MASK) {
		auto* app = static_cast<AppState*>(data);
		if (event->direction == GDK_SCROLL_UP || (event->direction == GDK_SCROLL_SMOOTH && event->delta_y < 0)) {
			change_zoom(app, 16);
			return TRUE;
		}
		if (event->direction == GDK_SCROLL_DOWN || (event->direction == GDK_SCROLL_SMOOTH && event->delta_y > 0)) {
			change_zoom(app, -16);
			return TRUE;
		}
	}
	return FALSE;
}

void toggle_hidden_files(AppState* app) {
	app->config.show_hidden = !app->config.show_hidden;
	app->config.save();
	if (app->desktop_mode && g_win7_desk) {
		g_win7_desk->reload();
		show_desktop_osd(app, app->config.show_hidden ? "Showing Hidden Files" : "Hiding Hidden Files");
		return;
	}
	if (app->hidden_btn) {
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->hidden_btn), app->config.show_hidden);
	}
	rebuild_dir_tree(app);
	TabContext* tab = get_active_tab(app);
	if (tab) {
		populate_directory(app, tab, tab->current_path);
		if (app->config.side_pane_mode == "tree") sync_dir_tree_selection(app, tab->current_path);
	}
}

bool should_show_menu_icons() {
	static int cached = -1;
	if (cached != -1) return cached == 1;

	gboolean gtk_show = FALSE;
	g_object_get(gtk_settings_get_default(), "gtk-menu-images", &gtk_show, nullptr);
	cached = gtk_show ? 1 : 0;
	return cached == 1;
}

static std::string assign_menu_mnemonic(GtkWidget* menu, const char* raw_lbl) {
	std::string raw = raw_lbl ? raw_lbl : "";
	if (raw.empty()) return raw;
	std::string s;
	for (char c : raw) { if (c == '_') s += "__"; else s += c; }
	auto* used = static_cast<std::unordered_set<char>*>(g_object_get_data(G_OBJECT(menu), "used_mnem"));
	if (!used) {
		used = new std::unordered_set<char>();
		g_object_set_data_full(G_OBJECT(menu), "used_mnem", used, [](gpointer d) { delete static_cast<std::unordered_set<char>*>(d); });
	}
	auto try_pos = [&](size_t idx) -> bool {
		if (idx >= s.size() || !g_ascii_isalnum(s[idx])) return false;
		char key = static_cast<char>(g_ascii_tolower(s[idx]));
		if (used->count(key)) return false;
		used->insert(key);
		s.insert(idx, 1, '_');
		return true;
	};
	// Classic Windows / Thunar preferred keys
	if (s == "Cut" && try_pos(2)) return s;
	if (s.rfind("Properties", 0) == 0 && try_pos(1)) return s;
	if (s == "Open in New Tab" && try_pos(12)) return s;
	if (s == "Open in New Window" && try_pos(12)) return s;
	if (s == "Open Terminal Here" && try_pos(5)) return s;
	if (s == "Extract Here" && try_pos(8)) return s;
	if (s == "Extract To..." && try_pos(0)) return s;
	if (s == "Create Archive..." && try_pos(7)) return s;
	if (s == "Move to Trash" && try_pos(8)) return s;
	// Pass 1: word-initial letters
	for (size_t i = 0; i < s.size(); ++i)
		if ((i == 0 || s[i - 1] == ' ') && try_pos(i)) return s;
	// Pass 2: any unused alphanumeric letter
	for (size_t i = 0; i < s.size(); ++i)
		if (try_pos(i)) return s;
	return s;
}

GtkWidget* add_menu_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data, const char* icon_name = nullptr) {
	GtkWidget* item = gtk_menu_item_new();
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	if (icon_name && should_show_menu_icons()) {
		GtkWidget* img = gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_MENU);
		gtk_box_pack_start(GTK_BOX(hbox), img, FALSE, FALSE, 0);
	}
	std::string mnem = assign_menu_mnemonic(menu, label);
	GtkWidget* lbl = gtk_label_new(nullptr);
	gtk_label_set_mnemonic_widget(GTK_LABEL(lbl), item);
	gchar* mk = g_markup_escape_text(mnem.c_str(), -1);
	gtk_label_set_markup_with_mnemonic(GTK_LABEL(lbl), mk);
	g_free(mk);
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(item), hbox);
	if (cb) g_signal_connect(item, "activate", cb, data);
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
	return item;
}

void create_symlinks_for_paths(AppState* app, const std::vector<std::string>& paths);
void extract_archive_win(AppState* app, GtkStatusbar* statusbar, guint status_ctx,
                         const std::string& archive_path, const std::string& target_dir);
void show_extract_to_dialog_win(AppState* app, GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx,
                                const std::string& archive_path);
void show_compress_dialog_win(AppState* app, GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx,
                              const std::vector<std::string>& paths);

void show_desktop_osd(AppState* app, const std::string& msg) {
	if (!app || !app->desktop_mode || !g_win7_desk) return;
	if (msg.empty()) {
		if (g_win7_desk->osd_timer_id) { g_source_remove(g_win7_desk->osd_timer_id); g_win7_desk->osd_timer_id = 0; }
		if (g_win7_desk->osd_win && GTK_IS_WIDGET(g_win7_desk->osd_win)) { gtk_widget_destroy(g_win7_desk->osd_win); g_win7_desk->osd_win = nullptr; }
		return;
	}
	g_win7_desk->show_osd(msg);
}

void set_desktop_wallpaper_live(AppState* app, const std::string& img_path);
void app_refresh_active_dir(AppState* app) {
	if (!app) return;
	if (app->desktop_mode && g_win7_desk) {
		static guint desk_ref_tid = 0;
		static fs::file_time_type last_wp_mt{};
		if (desk_ref_tid != 0) g_source_remove(desk_ref_tid);
		desk_ref_tid = g_timeout_add(60, +[](gpointer d) -> gboolean {
			desk_ref_tid = 0;
			auto* a = static_cast<AppState*>(d);
			if (a && a->window && g_win7_desk) {
				x11_clear_icon_cache();
				clear_app_icon_cache(a);
				if (!a->desktop_wallpaper.empty()) {
					std::error_code ec;
					auto mt = fs::last_write_time(a->desktop_wallpaper, ec);
					if (!ec && (!a->desktop_wp_scaled || mt != last_wp_mt)) {
						last_wp_mt = mt;
						set_desktop_wallpaper_live(a, a->desktop_wallpaper);
					}
				}
				g_win7_desk->reload();
				g_win7_desk->update_cut_styles(g_cut_paths_set);
			}
			return G_SOURCE_REMOVE;
		}, app);
		return;
	}
	clear_app_icon_cache(app);
	TabContext* tab = get_active_tab(app);
	if (tab) {
		invalidate_dir_cache_for_path(app, tab->current_path);
		populate_directory(app, tab, tab->current_path);
		if (app->config.side_pane_mode == "tree") {
			rebuild_dir_tree(app);
			sync_dir_tree_selection(app, tab->current_path);
		}
	}
	malloc_trim(0);
}


static void update_selection_statusbar(AppState* app, TabContext* tab);
static void on_icon_selection_changed(GtkIconView*, gpointer data);
static void on_tree_selection_changed(GtkTreeSelection*, gpointer data);

static void select_all_in_tab(AppState* app, TabContext* tab) {
	GtkWidget* vw = get_tab_active_view_widget(tab);
	if (!vw) return;
	if (GTK_IS_TREE_VIEW(vw)) {
		GtkTreeSelection* tsel = gtk_tree_view_get_selection(GTK_TREE_VIEW(vw));
		g_signal_handlers_block_matched(tsel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
		gtk_tree_selection_select_all(tsel);
		g_signal_handlers_unblock_matched(tsel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
	} else {
		g_signal_handlers_block_matched(vw, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
		gtk_icon_view_select_all(GTK_ICON_VIEW(vw));
		g_object_set_data(G_OBJECT(vw), "shift_anchor", GINT_TO_POINTER(1));
		g_signal_handlers_unblock_matched(vw, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
	}
	update_selection_statusbar(app, tab);
}

static std::vector<int> get_selected_indices(TabContext* tab) {
	std::vector<int> indices;
	if (!tab || !tab->stack) return indices;
	const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = view ? view : "icon";

	auto collect = [&](GList* list) {
		for (GList* l = list; l != nullptr; l = l->next) {
			auto* tp = static_cast<GtkTreePath*>(l->data);
			if (tp && gtk_tree_path_get_depth(tp) >= 1) {
				indices.push_back(gtk_tree_path_get_indices(tp)[0]);
			}
		}
	};

	if (vname == "details") {
		GtkTreeSelection* tsel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view));
		GtkTreeModel* model = nullptr;
		GList* rows = gtk_tree_selection_get_selected_rows(tsel, &model);
		collect(rows);
		g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
	} else {
		GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;
		GList* sel = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(iv));
		collect(sel);
		g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
	}
	std::sort(indices.begin(), indices.end());
	indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
	return indices;
}

static void update_sel_span_sensitivity(AppState* app, TabContext* tab) {
	if (!app || !app->sel_span_btn || !GTK_IS_WIDGET(app->sel_span_btn)) return;
	auto indices = get_selected_indices(tab);
	bool can_span = (indices.size() >= 2 && indices.front() != indices.back());
	gtk_widget_set_sensitive(app->sel_span_btn, can_span);
}

static std::vector<std::string> sorted_unique_paths(std::vector<std::string> paths) {
	std::sort(paths.begin(), paths.end());
	paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
	return paths;
}

static std::vector<std::string> paths_in_index_range(TabContext* tab, int min_idx, int max_idx) {
	std::vector<std::string> out;
	if (!tab || !tab->store || min_idx < 0 || max_idx < min_idx) return out;
	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
	for (int i = min_idx; i <= max_idx; ++i) {
		GtkTreeIter iter;
		if (gtk_tree_model_iter_nth_child(mdl, &iter, nullptr, i)) {
			gchar* fp = nullptr;
			gtk_tree_model_get(mdl, &iter, COL_PATH, &fp, -1);
			if (fp) {
				out.emplace_back(fp);
				g_free(fp);
			}
		}
	}
	return sorted_unique_paths(std::move(out));
}

static void show_sel_span_status(AppState* app, const std::string& msg) {
	if (!app || !app->statusbar) return;
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
	if (app->sel_span_status_timer != 0) {
		g_source_remove(app->sel_span_status_timer);
		app->sel_span_status_timer = 0;
	}
	app->sel_span_status_timer = g_timeout_add(2500, +[](gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		a->sel_span_status_timer = 0;
		if (!a->window) return G_SOURCE_REMOVE;
		if (TabContext* cur = get_active_tab(a)) {
			update_selection_statusbar(a, cur);
		}
		return G_SOURCE_REMOVE;
	}, app);
}

bool can_select_between_endpoints(TabContext* tab) {
	auto indices = get_selected_indices(tab);
	return (indices.size() >= 2 && indices.front() != indices.back());
}

void select_between_endpoints(AppState* app, TabContext* tab) {
	if (!app || !tab || !tab->store) return;
	auto cur_paths = sorted_unique_paths(get_selected_paths(tab));
	if (!tab->span_history.empty() && cur_paths == tab->span_history.back().second) {
		auto prev = std::move(tab->span_history.back().first);
		tab->span_history.pop_back();
		restore_selected_paths(app, tab, prev, false);
		update_selection_statusbar(app, tab);
		show_sel_span_status(app, "⇄ Reverted last range");
		return;
	}
	std::unordered_set<std::string> already_filled;
	if (!tab->span_history.empty())
		for (const auto& p : tab->span_history.back().second) already_filled.insert(p);
	std::vector<int> all_idx = get_selected_indices(tab), new_idx;
	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
	for (int idx : all_idx) {
		GtkTreeIter it;
		if (gtk_tree_model_iter_nth_child(mdl, &it, nullptr, idx)) {
			gchar* fp = nullptr; gtk_tree_model_get(mdl, &it, COL_PATH, &fp, -1);
			if (fp && !already_filled.count(fp)) new_idx.push_back(idx);
			g_free(fp);
		}
	}
	const auto& target = (new_idx.size() >= 2) ? new_idx : all_idx;
	if (target.size() < 2 || target.front() == target.back()) {
		show_sel_span_status(app, "Select 2 items to fill between them");
		return;
	}
	int lo = target.front(), hi = target.back();
	auto added_paths = paths_in_index_range(tab, lo, hi);
	std::vector<std::string> merged = cur_paths;
	merged.insert(merged.end(), added_paths.begin(), added_paths.end());
	merged = sorted_unique_paths(std::move(merged));
	if (tab->span_history.size() >= 32) tab->span_history.erase(tab->span_history.begin());
	tab->span_history.push_back({cur_paths, merged});
	restore_selected_paths(app, tab, merged, false);
	update_selection_statusbar(app, tab);
	show_sel_span_status(app, "⇄ Selected " + std::to_string(merged.size()) + " item(s)");
}


void app_open_bulk_rename(AppState* app, const std::vector<std::string>& paths) {
	std::vector<std::pair<std::string, std::string>> renamed;
	if (show_bulk_rename_dialog(GTK_WINDOW(app->window), paths, &app->thunarx_host, &renamed)) {
		if (app && app->desktop_mode && g_win7_desk) {
			for (const auto& kv : renamed) g_win7_desk->move_coord(kv.first, kv.second);
		}
		app_refresh_active_dir(app);
	}
}

static std::vector<std::string> get_selected_paths(TabContext* tab) {
	std::vector<std::string> result;
	if (!tab) return result;
	const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = view ? view : "icon";

	if (vname == "details") {
		GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view));
		GtkTreeModel* model = nullptr;
		GList* rows = gtk_tree_selection_get_selected_rows(sel, &model);
		for (GList* l = rows; l != nullptr; l = l->next) {
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(model, &iter, static_cast<GtkTreePath*>(l->data))) {
				gchar* fp = nullptr;
				gtk_tree_model_get(model, &iter, COL_PATH, &fp, -1);
				if (fp) { result.emplace_back(fp); g_free(fp); }
			}
		}
		g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
	} else {
		GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;
		GList* sel = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(iv));
		for (GList* l = sel; l != nullptr; l = l->next) {
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(tab->store), &iter, static_cast<GtkTreePath*>(l->data))) {
				gchar* fp = nullptr;
				gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_PATH, &fp, -1);
				if (fp) { result.emplace_back(fp); g_free(fp); }
			}
		}
		g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
	}
	return result;
}

static void restore_selected_paths(AppState* app, TabContext* tab, const std::vector<std::string>& paths, bool scroll_to_first) {
	if (!app || !tab || !tab->store || paths.empty()) return;
	std::unordered_set<std::string> want(paths.begin(), paths.end());
	const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = view ? view : "icon";

	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
	GtkTreeIter iter;
	gboolean valid = gtk_tree_model_get_iter_first(mdl, &iter);
	GtkTreeSelection* tsel = (vname == "details") ? gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view)) : nullptr;
	GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;

	if (tsel) gtk_tree_selection_unselect_all(tsel);
	else gtk_icon_view_unselect_all(GTK_ICON_VIEW(iv));

	GtkTreePath* first_tp = nullptr;
	while (valid) {
		gchar* fp = nullptr;
		gtk_tree_model_get(mdl, &iter, COL_PATH, &fp, -1);
		if (fp) {
			if (want.count(fp)) {
				GtkTreePath* tp = gtk_tree_model_get_path(mdl, &iter);
				if (!first_tp) {
					first_tp = gtk_tree_path_copy(tp);
					if (scroll_to_first) {
						if (tsel) gtk_tree_view_set_cursor(GTK_TREE_VIEW(tab->tree_view), tp, nullptr, FALSE);
						else gtk_icon_view_set_cursor(GTK_ICON_VIEW(iv), tp, nullptr, FALSE);
					}
				}
				if (tsel) gtk_tree_selection_select_path(tsel, tp);
				else gtk_icon_view_select_path(GTK_ICON_VIEW(iv), tp);
				gtk_tree_path_free(tp);
			}
			g_free(fp);
		}
		valid = gtk_tree_model_iter_next(mdl, &iter);
	}
	if (first_tp) {
		if (scroll_to_first) {
			if (tsel) gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(tab->tree_view), first_tp, nullptr, FALSE, 0.0f, 0.0f);
			else gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(iv), first_tp, FALSE, 0.0f, 0.0f);
		}
		gtk_tree_path_free(first_tp);
	}
}

static void sync_preview_trash_state(AppState* app) {
	if (!app) return;
	TabContext* tab = get_active_tab(app);
	bool in_trash = (tab && tab->current_path == "trash:///");
	if (app->pane_chk_preview) gtk_widget_set_sensitive(app->pane_chk_preview, !in_trash);
	if (app->preview_revealer) {
		bool vis = !in_trash && app->config.show_preview_pane;
		if (!vis) app->media_player.stop();
		gtk_widget_set_size_request(app->preview_revealer, vis ? 180 : 0, -1);
		gtk_revealer_set_reveal_child(GTK_REVEALER(app->preview_revealer), vis);
		gtk_widget_set_visible(app->preview_revealer, vis);
	}
	if (app->search_btn) gtk_widget_set_sensitive(app->search_btn, !in_trash);
	if (in_trash && app->search_bar && GTK_IS_REVEALER(app->search_bar) && gtk_revealer_get_reveal_child(GTK_REVEALER(app->search_bar))) {
		app->search_engine.cancel();
		gtk_revealer_set_reveal_child(GTK_REVEALER(app->search_bar), FALSE);
		if (app->search_btn) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->search_btn), FALSE);
	}
}

void set_preview_pixbuf(AppState* app, GdkPixbuf* pb) {
	if (!app) return;
	if (app->preview_raw_pixbuf) { g_object_unref(app->preview_raw_pixbuf); app->preview_raw_pixbuf = nullptr; }
	if (pb) app->preview_raw_pixbuf = GDK_PIXBUF(g_object_ref(pb));
	if (app->preview_image) {
		int pw = app->preview_raw_pixbuf ? gdk_pixbuf_get_width(app->preview_raw_pixbuf) : 0;
		int ph = app->preview_raw_pixbuf ? gdk_pixbuf_get_height(app->preview_raw_pixbuf) : 0;
		int cur_w = app->preview_revealer ? gtk_widget_get_allocated_width(app->preview_revealer) : app->config.preview_width;
		if (cur_w < 160) cur_w = app->config.preview_width;
		int target_w = std::clamp(cur_w - 28, 140, 1200);
		int h = (pw > 0 && ph > 0) ? std::clamp((ph * target_w) / pw, 80, std::max(180, static_cast<int>(target_w * 0.85))) : 64;
		gtk_widget_set_size_request(app->preview_image, -1, h);
		gtk_widget_queue_draw(app->preview_image);
	}
}

void set_preview_icon(AppState* app, const char* icon_name) {
	if (!app) return;
	if (app->preview_raw_pixbuf) { g_object_unref(app->preview_raw_pixbuf); app->preview_raw_pixbuf = nullptr; }
	if (icon_name && *icon_name) {
		app->preview_raw_pixbuf = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), icon_name, 64, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);
	}
	if (app->preview_image) {
		gtk_widget_set_size_request(app->preview_image, -1, app->preview_raw_pixbuf ? 64 : 16);
		gtk_widget_queue_draw(app->preview_image);
	}
}


static void set_preview_gicon(AppState* app, GIcon* gi) {
	if (!app || !gi) { set_preview_icon(app, "text-x-generic"); return; }
	GtkIconInfo* info = gtk_icon_theme_lookup_by_gicon(gtk_icon_theme_get_default(), gi, 64, GTK_ICON_LOOKUP_USE_BUILTIN);
	if (info) {
		if (GdkPixbuf* pb = gtk_icon_info_load_icon(info, nullptr)) {
			set_preview_pixbuf(app, pb);
			g_object_unref(pb);
			g_object_unref(info);
			return;
		}
		g_object_unref(info);
	}
	set_preview_icon(app, "text-x-generic");
}

static void update_preview_pane(AppState* app, const std::string& filepath) {
	sync_preview_trash_state(app);
	if (!app) return;
	if (!app->preview_revealer || !GTK_IS_REVEALER(app->preview_revealer) || !gtk_revealer_get_reveal_child(GTK_REVEALER(app->preview_revealer))) return;
	bool sync_sel = (g_object_get_data(G_OBJECT(app->window), "mpv_sync_sel") != nullptr);
	gtk_widget_hide(app->preview_text_scroll);
	if (!sync_sel) { app->media_player.stop(); gtk_widget_show(app->preview_image); set_preview_icon(app, nullptr); }
	if (archive_vfs::is_archive_uri(filepath)) {
		auto [arc_f, inner] = archive_vfs::split_archive_uri(filepath);
		std::string fn = fs::path(inner).filename().string();
		gtk_label_set_text(GTK_LABEL(app->preview_title), fn.c_str());
		bool is_arc_dir = inner.empty();
		if (!is_arc_dir) {
			if (TabContext* t = get_active_tab(app); t && t->store) {
				GtkTreeIter it;
				for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(t->store), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(t->store), &it)) {
					gchar* mp = nullptr; gboolean d = FALSE;
					gtk_tree_model_get(GTK_TREE_MODEL(t->store), &it, COL_PATH, &mp, COL_IS_DIR, &d, -1);
					bool m = (mp && filepath == mp); g_free(mp);
					if (m) { is_arc_dir = d; break; }
				}
			}
		}
		std::vector<uint8_t> bytes;
		std::error_code aec;
		uintmax_t arc_disk_sz = fs::file_size(arc_f, aec);
		if (!is_arc_dir && !aec && arc_disk_sz <= (64ULL << 20) && archive_vfs::extract_single_entry(arc_f, inner, bytes)) {
			std::string ext = fs::path(fn).extension().string();
			std::ostringstream m; m << "Archive item (" << (bytes.size() / 1024) << " KB)";
			if (is_supported_image(ext) && !bytes.empty()) {
				GInputStream* gis = g_memory_input_stream_new_from_data(bytes.data(), bytes.size(), nullptr);
				if (GdkPixbuf* pb = gdk_pixbuf_new_from_stream_at_scale(gis, 1200, 1200, TRUE, nullptr, nullptr)) {
					set_preview_pixbuf(app, pb); g_object_unref(pb);
				}
				g_object_unref(gis);
			} else {
				GIcon* gi = create_file_gicon("", fn);
				set_preview_gicon(app, gi); g_object_unref(gi);
				size_t n = std::min<size_t>(bytes.size(), 4096);
				const char* raw = reinterpret_cast<const char*>(bytes.data());
				if (n > 0 && std::memchr(raw, '\0', n) == nullptr) {
					const gchar* end_v = nullptr;
					g_utf8_validate(raw, static_cast<gssize>(n), &end_v);
					gsize vlen = end_v ? static_cast<gsize>(end_v - raw) : 0;
					if (vlen > 0 && (vlen + 4 >= n)) {
						size_t lines = 1; bool non_ascii = false;
						for (gsize i = 0; i < vlen; ++i) {
							if (raw[i] == '\n') ++lines;
							if (static_cast<unsigned char>(raw[i]) >= 0x80) non_ascii = true;
						}
						if (raw[vlen - 1] == '\n' && lines > 1) --lines;
						m << "\nEncoding: " << (non_ascii ? "UTF-8" : "ASCII")
						  << "  •  Lines: " << lines << (bytes.size() > n ? "+" : "");
						std::string disp_txt(raw, vlen);
						if (bytes.size() > n) disp_txt += "\n\n─── Preview truncated at 4 KB (double-click to open full file) ───";
						gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->preview_text_view)), disp_txt.c_str(), static_cast<gint>(disp_txt.size()));
						gtk_widget_show_all(app->preview_text_scroll);
					}
				}
			}
			gtk_label_set_text(GTK_LABEL(app->preview_meta), m.str().c_str());
		} else {
			set_preview_icon(app, "folder");
			gtk_label_set_text(GTK_LABEL(app->preview_meta), "Archive Folder (Read-only)");
		}
		return;
	}
	if (filepath.empty() || filepath == "trash:///" || filepath.rfind("unmounted://", 0) == 0) {
		TabContext* cur_t = get_active_tab(app);
		std::string dir_p = cur_t ? cur_t->current_path : "";
		int total_items = (cur_t && cur_t->store) ? gtk_tree_model_iter_n_children(GTK_TREE_MODEL(cur_t->store), nullptr) : 0;
		if (dir_p == "computer:///") {
			set_preview_icon(app, "computer");
			gtk_label_set_text(GTK_LABEL(app->preview_title), "Computer");
			gtk_label_set_text(GTK_LABEL(app->preview_meta), "Select a drive or partition to view disk usage.");
			return;
		}
		if (archive_vfs::is_archive_uri(dir_p)) {
			auto [af, in_p] = archive_vfs::split_archive_uri(dir_p);
			std::string aname = in_p.empty() ? fs::path(af).filename().string() : fs::path(in_p).filename().string();
			set_preview_icon(app, "package-x-generic");
			gtk_label_set_text(GTK_LABEL(app->preview_title), aname.c_str());
			std::ostringstream am;
			am << "Archive Folder\nItems: " << total_items;
			gtk_label_set_text(GTK_LABEL(app->preview_meta), am.str().c_str());
			return;
		}
		if (!dir_p.empty() && dir_p[0] == '/') {
			std::string dname = (dir_p == "/") ? "File System" : fs::path(dir_p).filename().string();
			set_preview_icon(app, (dir_p == g_get_home_dir()) ? "user-home" : "folder");
			gtk_label_set_text(GTK_LABEL(app->preview_title), dname.c_str());
			std::ostringstream dm;
			dm << "Folder\nItems: " << total_items;
			struct statvfs sv{};
			if (query_real_statvfs(dir_p, sv)) {
				uintmax_t tot = static_cast<uintmax_t>(sv.f_blocks) * sv.f_frsize;
				uintmax_t fb = static_cast<uintmax_t>(sv.f_bavail) * sv.f_frsize;
				dm << "\nFree space: " << fmt_drive_gb(fb) << "\nCapacity: " << fmt_drive_gb(tot);
			}
			gtk_label_set_text(GTK_LABEL(app->preview_meta), dm.str().c_str());
			return;
		}
		set_preview_icon(app, "folder");
		gtk_label_set_text(GTK_LABEL(app->preview_title), tr("No file selected"));
		gtk_label_set_text(GTK_LABEL(app->preview_meta), "Select a single file or folder to preview.");
		return;
	}
	fs::path p(filepath);
	std::error_code ec;
	if (!fs::exists(p, ec)) return;
	std::string fname = p.filename().string();
	if (fname.empty()) fname = filepath;
	gtk_label_set_text(GTK_LABEL(app->preview_title), fname.c_str());

	bool is_dir = fs::is_directory(p, ec);
	std::string ext = p.extension().string();
	std::ostringstream meta;
	if (is_dir) {
		std::vector<std::string> tracks;
		if (media_preview_service::is_ready()) {
			for (const auto& de : fs::directory_iterator(p, fs::directory_options::skip_permission_denied, ec)) {
				if (de.is_regular_file(ec) && is_mpv_media_ext(de.path().extension().string())) tracks.push_back(de.path().string());
			}
		}
		std::sort(tracks.begin(), tracks.end());
		if (!tracks.empty()) {
			gtk_widget_hide(app->preview_image);
			app->media_player.playlist = std::move(tracks);
			app->media_player.play_track(0);
			meta << "Media Playlist (" << app->media_player.playlist.size() << " tracks)";
		} else {
			set_preview_icon(app, "folder");
			meta << "Folder";
		}
	} else {
		uintmax_t sz = fs::is_regular_file(p, ec) ? fs::file_size(p, ec) : 0;
		if (ec) { sz = 0; ec.clear(); }
		std::string ctype = detect_file_content_type(filepath, fname);
		meta << ctype << "\nSize: ";
		if (sz >= 1024 * 1024) meta << std::fixed << std::setprecision(1) << (sz / (1024.0 * 1024.0)) << " MB";
		else if (sz >= 1024) meta << (sz / 1024) << " KB";
		else meta << sz << " B";

		bool is_img_preview = is_supported_image(ext) || (ctype.rfind("image/", 0) == 0);
		if (is_img_preview) {
			std::string res = get_image_resolution(filepath);
			if (!res.empty()) meta << "\nResolution: " << res;
			std::string lext = to_lower(ext);
			if (lext == ".jpg" || lext == ".jpeg" || ctype == "image/jpeg") {
				std::string exif = get_jpeg_exif_info(filepath);
				if (!exif.empty()) meta << "\n" << exif;
			}
			GdkPixbuf* pb = (sz <= (16ULL << 20)) ? gdk_pixbuf_new_from_file_at_scale(filepath.c_str(), 1200, 1200, TRUE, nullptr) : nullptr;
			if (pb) {
				set_preview_pixbuf(app, pb);
				g_object_unref(pb);
			} else {
				GIcon* gi = create_file_gicon(filepath, fname);
				set_preview_gicon(app, gi);
				g_object_unref(gi);
			}
		} else {
			GIcon* gi = create_file_gicon(filepath, fname);
			set_preview_gicon(app, gi);
			g_object_unref(gi);
			if (media_preview_service::is_ready() && is_mpv_media_ext(ext)) {
				gtk_widget_hide(app->preview_image);
				if (!sync_sel) {
					std::vector<std::string> sibs;
					int start_i = 0;
					if (TabContext* t = get_active_tab(app); t && t->store) {
						GtkTreeIter it;
						for (gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(t->store), &it); ok; ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(t->store), &it)) {
							gchar* rp = nullptr; gboolean isd = FALSE;
							gtk_tree_model_get(GTK_TREE_MODEL(t->store), &it, COL_PATH, &rp, COL_IS_DIR, &isd, -1);
							if (rp && !isd && is_mpv_media_ext(fs::path(rp).extension().string())) sibs.emplace_back(rp);
							g_free(rp);
						}
					}
					for (size_t k = 0; k < sibs.size(); ++k) if (sibs[k] == filepath) { start_i = static_cast<int>(k); break; }
					app->media_player.playlist = sibs.empty() ? std::vector<std::string>{filepath} : std::move(sibs);
					g_object_set_data(G_OBJECT(app->window), "mpv_cancel_deb", nullptr);
					guint old_tid = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(app->window), "mpv_deb_tid"));
					if (old_tid != 0) { g_source_remove(old_tid); g_object_set_data(G_OBJECT(app->window), "mpv_deb_tid", nullptr); }
					static guint mpv_deb_tid = 0;
					if (mpv_deb_tid != 0) { g_source_remove(mpv_deb_tid); mpv_deb_tid = 0; }
					struct MpvStartReq { AppState* app; GtkWidget* win; std::string fp; int idx; };
					auto* req = new MpvStartReq{app, app->window, filepath, start_i};
					if (req->win) g_object_add_weak_pointer(G_OBJECT(req->win), reinterpret_cast<gpointer*>(&req->win));
					mpv_deb_tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 420, +[](gpointer d) -> gboolean {
						auto* h = static_cast<MpvStartReq*>(d);
						mpv_deb_tid = 0;
						if (h->win && h->app && h->app->window == h->win && !g_object_get_data(G_OBJECT(h->win), "mpv_cancel_deb") &&
						    h->app->preview_revealer && gtk_revealer_get_reveal_child(GTK_REVEALER(h->app->preview_revealer))) {
							TabContext* ct = get_active_tab(h->app);
							auto sel = ct ? get_selected_paths(ct) : std::vector<std::string>{};
							if (sel.size() == 1 && sel[0] == h->fp) h->app->media_player.play_track(h->idx);
						}
						return G_SOURCE_REMOVE;
					}, req, +[](gpointer d) {
						auto* h = static_cast<MpvStartReq*>(d);
						if (h->win) g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
						delete h;
					});
				}
			}
			static std::atomic<uint64_t> prev_gen{0};
			uint64_t my_gen = prev_gen.fetch_add(1) + 1;
			bool is_aud = is_supported_audio(ext) || ctype.rfind("audio/", 0) == 0;
			bool is_vid = is_mpv_video_ext(ext) || ctype.rfind("video/", 0) == 0;
			bool is_media = is_aud || is_vid || is_mpv_media_ext(ext);
			bool skip_text = is_media || sz == 0 || sz > (64ULL << 20) || filepath.find("/gvfs/") != std::string::npos ||
			                 ctype == "application/x-executable" || ctype == "application/x-sharedlib" ||
			                 ctype == "application/x-pie-executable" || archive_vfs::is_browsable_archive(filepath);
			if (is_media || !skip_text) {
				struct AsyncPrev { AppState* app; GtkWidget* win; uint64_t gen; std::string fp; std::string ext; std::string base_meta; uintmax_t sz; bool media; bool aud; bool want_art; std::string extra_meta; std::string disp_txt; GdkPixbuf* art_pb = nullptr; };
				auto* ap = new AsyncPrev{app, app->window, my_gen, filepath, ext, meta.str(), sz, is_media, is_aud, app->preview_album_art, {}, {}, nullptr};
				if (ap->win) g_object_add_weak_pointer(G_OBJECT(ap->win), reinterpret_cast<gpointer*>(&ap->win));
				std::thread([ap]() {
					if (ap->media) {
						ap->extra_meta = ap->aud ? get_audio_tags_and_info(ap->fp) : get_video_info(ap->fp);
						if (ap->aud && ap->want_art && !media_preview_service::is_ready()) {
							ap->art_pb = MpvPreviewPlayer::extract_embedded_art(ap->fp, 240);
							if (!ap->art_pb) {
								fs::path dir = fs::path(ap->fp).parent_path();
								std::error_code aec;
								for (const char* nm : {"cover.jpg", "cover.png", "folder.jpg", "folder.png", "front.jpg", "album.jpg", "Cover.jpg", "Folder.jpg"}) {
									fs::path cand = dir / nm;
									if (fs::is_regular_file(cand, aec)) {
										ap->art_pb = gdk_pixbuf_new_from_file_at_scale(cand.c_str(), 240, 240, TRUE, nullptr);
										if (ap->art_pb) break;
									}
								}
							}
						}
					} else {
						std::ifstream in(ap->fp, std::ios::binary); char buf[4096]; in.read(buf, sizeof(buf)); std::streamsize n = in.gcount();
						if (n > 0 && std::memchr(buf, '\0', static_cast<size_t>(n)) == nullptr) {
							const gchar* ev = nullptr; g_utf8_validate(buf, static_cast<gssize>(n), &ev);
							gsize vl = ev ? static_cast<gsize>(ev - buf) : 0;
							if (vl > 0 && (vl + 4 >= static_cast<gsize>(n))) {
								size_t lines = 1; bool non_ascii = false;
								for (gsize i = 0; i < vl; ++i) { if (buf[i] == '\n') ++lines; if (static_cast<unsigned char>(buf[i]) >= 0x80) non_ascii = true; }
								if (buf[vl - 1] == '\n' && lines > 1) --lines;
								ap->extra_meta = std::string("Encoding: ") + (non_ascii ? "UTF-8" : "ASCII") + "  •  Lines: " + std::to_string(lines) + (ap->sz > static_cast<uintmax_t>(n) ? "+" : "");
								ap->disp_txt.assign(buf, vl);
								if (ap->sz > static_cast<uintmax_t>(n)) ap->disp_txt += "\n\n─── Preview truncated at 4 KB (double-click to open full file) ───";
							}
						}
					}
					g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
						std::unique_ptr<AsyncPrev> h(static_cast<AsyncPrev*>(d));
						if (h->win) {
							g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
							if (h->app && h->app->window == h->win && prev_gen.load() == h->gen && h->app->preview_revealer && gtk_revealer_get_reveal_child(GTK_REVEALER(h->app->preview_revealer))) {
								if (h->art_pb) set_preview_pixbuf(h->app, h->art_pb);
								if (!h->extra_meta.empty()) gtk_label_set_text(GTK_LABEL(h->app->preview_meta), (h->base_meta + "\n" + h->extra_meta).c_str());
								if (!h->disp_txt.empty()) {
									gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(h->app->preview_text_view)), h->disp_txt.c_str(), static_cast<gint>(h->disp_txt.size()));
									gtk_widget_show_all(h->app->preview_text_scroll);
								}
							}
						}
						if (h->art_pb) g_object_unref(h->art_pb);
						return G_SOURCE_REMOVE;
					}, ap);
				}).detach();
			}
		}
	}
	gtk_label_set_text(GTK_LABEL(app->preview_meta), meta.str().c_str());
}

static void sync_pane_menu_ui(AppState* app) {
	if (!app || app->syncing_pane_ui) return;
	app->syncing_pane_ui = true;
	const std::string& m = app->config.side_pane_mode;
	if (app->pane_radio_places) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->pane_radio_places), m == "places");
	if (app->pane_radio_tree) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->pane_radio_tree), m == "tree");
	if (app->pane_radio_hidden) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->pane_radio_hidden), m == "hidden");
	if (app->pane_chk_preview) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->pane_chk_preview), app->config.show_preview_pane);
	app->syncing_pane_ui = false;
}

static void toggle_preview_pane(AppState* app, bool show, bool persist = true) {
	if (!app || !app->preview_revealer) return;
	TabContext* cur = get_active_tab(app);
	bool in_trash = (cur && cur->current_path == "trash:///");
	if (in_trash && show) return;
	app->config.show_preview_pane = show;
	if (persist) ThunarConfig::set_ini_bool("/misc-show-preview-pane", show);
	bool vis = !in_trash && show;
	if (!vis) app->media_player.stop();
	gtk_widget_set_size_request(app->preview_revealer, vis ? 180 : 0, -1);
	gtk_revealer_set_reveal_child(GTK_REVEALER(app->preview_revealer), vis);
	gtk_widget_set_visible(app->preview_revealer, vis);
	if (vis && app->right_paned) {
		int rw = gtk_widget_get_allocated_width(app->right_paned);
		if (rw > 300) gtk_paned_set_position(GTK_PANED(app->right_paned), std::max(200, rw - app->config.preview_width));
	}
	sync_pane_menu_ui(app);
	if (!in_trash && show) {
		TabContext* tab = get_active_tab(app);
		auto sel = tab ? get_selected_paths(tab) : std::vector<std::string>{};
		update_preview_pane(app, sel.size() == 1 ? sel[0] : "");
	}
}

static void update_selection_statusbar(AppState* app, TabContext* tab) {
	if (!app || !app->statusbar || !tab) return;
	const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = view ? view : "icon";

	size_t count = 0;
	guint64 total_bytes = 0;
	std::string single_path;

	if (vname == "details") {
		GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view));
		GtkTreeModel* model = nullptr;
		GList* rows = gtk_tree_selection_get_selected_rows(sel, &model);
		for (GList* l = rows; l != nullptr; l = l->next) {
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(model, &iter, static_cast<GtkTreePath*>(l->data))) {
				guint64 sz = 0;
				gtk_tree_model_get(model, &iter, COL_RAW_SIZE, &sz, -1);
				total_bytes += sz;
				if (count == 0) {
					gchar* fp = nullptr;
					gtk_tree_model_get(model, &iter, COL_PATH, &fp, -1);
					if (fp) { single_path = fp; g_free(fp); }
				}
				count++;
			}
		}
		g_list_free_full(rows, (GDestroyNotify)gtk_tree_path_free);
	} else {
		GtkWidget* iv = (vname == "compact") ? tab->compact_view : tab->icon_view;
		GList* sel = gtk_icon_view_get_selected_items(GTK_ICON_VIEW(iv));
		for (GList* l = sel; l != nullptr; l = l->next) {
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(tab->store), &iter, static_cast<GtkTreePath*>(l->data))) {
				guint64 sz = 0;
				gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_RAW_SIZE, &sz, -1);
				total_bytes += sz;
				if (count == 0) {
					gchar* fp = nullptr;
					gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_PATH, &fp, -1);
					if (fp) { single_path = fp; g_free(fp); }
				}
				count++;
			}
		}
		g_list_free_full(sel, (GDestroyNotify)gtk_tree_path_free);
	}

	update_sel_span_sensitivity(app, tab);

	if (count == 0) {
		update_preview_pane(app, "");
		int total_items = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(tab->store), nullptr);
		std::string free_suffix;
		if (!tab->current_path.empty() && tab->current_path[0] == '/') {
			struct statvfs sv{};
			if (query_real_statvfs(tab->current_path, sv)) {
				free_suffix = "  |  Free space: " + fmt_drive_gb(static_cast<uintmax_t>(sv.f_bavail) * sv.f_frsize);
			}
		}
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		std::string msg = std::to_string(total_items) + " item(s)" + free_suffix;
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
		return;
	}
	if (count == 1 && !single_path.empty()) {
		update_preview_pane(app, single_path);
		update_statusbar(app, single_path);
		return;
	}
	if (app->preview_revealer && GTK_IS_REVEALER(app->preview_revealer) && gtk_revealer_get_reveal_child(GTK_REVEALER(app->preview_revealer))) {
		gtk_widget_hide(app->preview_text_scroll);
		set_preview_icon(app, "document-multiple");
		gtk_label_set_text(GTK_LABEL(app->preview_title), (std::to_string(count) + " items selected").c_str());
		gtk_label_set_text(GTK_LABEL(app->preview_meta), ("Total Size: " + fmt_drive_gb(total_bytes)).c_str());
	}
	gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
	std::ostringstream oss;
	oss << count << " items selected  |  Total Size: " << format_compact_file_size(total_bytes);
	gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, oss.str().c_str());
}

static gboolean on_view_draw_rubberband(GtkWidget* widget, cairo_t* cr, gpointer user_data) {
	auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(user_data);
	const auto& rb = pair->second->rb;
	if (!rb.active) return FALSE;

	double x = std::min(rb.start_x, rb.cur_x);
	double y = std::min(rb.start_y, rb.cur_y);
	double w = std::abs(rb.cur_x - rb.start_x);
	double h = std::abs(rb.cur_y - rb.start_y);
	if (w < 2.0 && h < 2.0) return FALSE;

	GtkStyleContext* sctx = gtk_widget_get_style_context(widget);
	GdkRGBA sel_col = {0.20, 0.52, 0.89, 1.0};
	gtk_style_context_lookup_color(sctx, "theme_selected_bg_color", &sel_col);

	cairo_save(cr);
	cairo_rectangle(cr, x + 0.5, y + 0.5, w, h);
	cairo_set_source_rgba(cr, sel_col.red, sel_col.green, sel_col.blue, 0.22);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, sel_col.red, sel_col.green, sel_col.blue, 0.85);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);
	cairo_restore(cr);
	return FALSE;
}

static void update_rubberband_selection(GtkWidget* widget, TabContext* tab) {
	double x1 = std::min(tab->rb.start_x, tab->rb.cur_x);
	double y1 = std::min(tab->rb.start_y, tab->rb.cur_y);
	double x2 = std::max(tab->rb.start_x, tab->rb.cur_x);
	double y2 = std::max(tab->rb.start_y, tab->rb.cur_y);
	GdkRectangle box = { static_cast<int>(x1), static_cast<int>(y1),
		std::max(1, static_cast<int>(x2 - x1)), std::max(1, static_cast<int>(y2 - y1)) };

	int total_rows = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(tab->store), nullptr);
	if (total_rows <= 0) return;
	int first_idx = 0, last_idx = total_rows - 1;
	int alloc_h = gtk_widget_get_allocated_height(widget);
	if (y1 >= 0.0 && y2 <= static_cast<double>(alloc_h)) {
		GtkTreePath *vp_start = nullptr, *vp_end = nullptr;
		if (GTK_IS_ICON_VIEW(widget) && gtk_icon_view_get_visible_range(GTK_ICON_VIEW(widget), &vp_start, &vp_end)) {
			first_idx = std::max(0, gtk_tree_path_get_indices(vp_start)[0] - 16);
			last_idx = std::min(total_rows - 1, gtk_tree_path_get_indices(vp_end)[0] + 16);
			gtk_tree_path_free(vp_start); gtk_tree_path_free(vp_end);
		} else if (GTK_IS_TREE_VIEW(widget) && gtk_tree_view_get_visible_range(GTK_TREE_VIEW(widget), &vp_start, &vp_end)) {
			first_idx = std::max(0, gtk_tree_path_get_indices(vp_start)[0] - 8);
			last_idx = std::min(total_rows - 1, gtk_tree_path_get_indices(vp_end)[0] + 8);
			gtk_tree_path_free(vp_start); gtk_tree_path_free(vp_end);
		}
	}
	GtkTreePath* tp = gtk_tree_path_new_from_indices(first_idx, -1);

	if (GTK_IS_ICON_VIEW(widget)) {
		GtkIconView* iv = GTK_ICON_VIEW(widget);
		g_signal_handlers_block_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
		gtk_icon_view_unselect_all(iv);
		for (int idx = first_idx; idx <= last_idx; ++idx) {
			GdkRectangle cell_rect;
			if (gtk_icon_view_get_cell_rect(iv, tp, nullptr, &cell_rect) && gdk_rectangle_intersect(&box, &cell_rect, nullptr)) {
				gtk_icon_view_select_path(iv, tp);
			}
			gtk_tree_path_next(tp);
		}
		g_signal_handlers_unblock_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
	} else if (GTK_IS_TREE_VIEW(widget)) {
		GtkTreeView* tv = GTK_TREE_VIEW(widget);
		GtkTreeSelection* sel = gtk_tree_view_get_selection(tv);
		g_signal_handlers_block_matched(sel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
		gtk_tree_selection_unselect_all(sel);
		GtkTreeViewColumn* first_col = gtk_tree_view_get_column(tv, 0);
		int tv_w = gtk_widget_get_allocated_width(widget);
		for (int idx = first_idx; idx <= last_idx; ++idx) {
			GdkRectangle cell_rect{};
			gtk_tree_view_get_background_area(tv, tp, first_col, &cell_rect);
			int bx = 0, by = 0;
			gtk_tree_view_convert_bin_window_to_widget_coords(tv, 0, cell_rect.y, &bx, &by);
			cell_rect.x = 0;
			cell_rect.y = by;
			cell_rect.width = std::max(1, tv_w);
			if (cell_rect.height > 0 && gdk_rectangle_intersect(&box, &cell_rect, nullptr)) {
				gtk_tree_selection_select_path(sel, tp);
			}
			gtk_tree_path_next(tp);
		}
		g_signal_handlers_unblock_matched(sel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
	}
	gtk_tree_path_free(tp);
}

static void on_up_clicked(GtkButton*, gpointer data);
static void attach_rubberband_gesture(GtkWidget* vw, std::pair<AppState*, TabContext*>* ctx_pair) {
	GtkGesture* drag = gtk_gesture_drag_new(vw);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
	g_object_set_data_full(G_OBJECT(vw), "rb_drag_gesture", drag, g_object_unref);

	g_signal_connect(drag, "drag-begin", G_CALLBACK((+[](GtkGestureDrag* g, gdouble sx, gdouble sy, gpointer d) {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
		bool on_item = false;
		if (GTK_IS_ICON_VIEW(w)) {
			GtkTreePath* tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(w), static_cast<gint>(sx), static_cast<gint>(sy));
			if (tp) {
				GdkModifierType mods = static_cast<GdkModifierType>(0);
				gtk_get_current_event_state(&mods);
				bool has_mod = (mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) != 0;
				GdkRectangle cr{};
				if (!has_mod && w == p->second->icon_view && gtk_icon_view_get_cell_rect(GTK_ICON_VIEW(w), tp, nullptr, &cr)) {
					int ico = p->first->config.icon_size;
					int ix0 = cr.x + (cr.width - ico) / 2 - 4;
					bool in_icon = (sx >= ix0 && sx <= ix0 + ico + 8 && sy <= cr.y + ico + 6);
					bool in_text = (sy > cr.y + ico + 4);
					on_item = (in_icon || in_text);
				} else {
					on_item = true;
				}
				gtk_tree_path_free(tp);
			}
		} else if (GTK_IS_TREE_VIEW(w)) {
			int bx = 0, by = 0;
			gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(w), static_cast<gint>(sx), static_cast<gint>(sy), &bx, &by);
			if (by < 0) { on_item = true; } // Header click
			else {
				GtkTreePath* tp = nullptr;
				if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), bx, by, &tp, nullptr, nullptr, nullptr)) {
					on_item = true;
					gtk_tree_path_free(tp);
				}
			}
		}
		if (on_item) {
			p->second->rb.active = false;
			gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED);
			return;
		}
		GdkModifierType rb_mods = static_cast<GdkModifierType>(0);
		gtk_get_current_event_state(&rb_mods);
		gint dbl_ms = 400;
		if (GtkSettings* gs = gtk_settings_get_default()) g_object_get(gs, "gtk-double-click-time", &dbl_ms, nullptr);
		guint64 now_us = g_get_monotonic_time();
		auto* prev_us_ptr = static_cast<guint64*>(g_object_get_data(G_OBJECT(w), "rb_empty_press_us"));
		guint64 prev_us = prev_us_ptr ? *prev_us_ptr : 0;
		bool is_dbl = (prev_us != 0 && (now_us - prev_us) <= static_cast<guint64>(dbl_ms) * 1000ULL);
		if (!prev_us_ptr) {
			prev_us_ptr = new guint64(0);
			g_object_set_data_full(G_OBJECT(w), "rb_empty_press_us", prev_us_ptr, [](gpointer ptr){ delete static_cast<guint64*>(ptr); });
		}
		*prev_us_ptr = is_dbl ? 0 : now_us;
		if (is_dbl) {
			p->second->rb.active = false;
			gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED);
			if ((rb_mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_MOD1_MASK)) == 0 &&
			    p->first->config.double_click_empty_go_up &&
			    g_get_monotonic_time() - p->second->last_populated_us >= 350000ULL) {
				GtkWidget* pg = p->second->overlay ? p->second->overlay : p->second->stack;
				if (GtkWidget* nb = pg ? gtk_widget_get_parent(pg) : nullptr; nb && GTK_IS_NOTEBOOK(nb))
					set_active_pane(p->first, nb, pg);
				on_up_clicked(nullptr, p->first);
			}
			return;
		}
		gtk_widget_grab_focus(w);
		if ((rb_mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == 0) {
			if (GTK_IS_ICON_VIEW(w)) gtk_icon_view_unselect_all(GTK_ICON_VIEW(w));
			else if (GTK_IS_TREE_VIEW(w)) gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)));
		}
		p->second->rb = {true, sx, sy, sx, sy};
		gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
		gtk_widget_queue_draw(w);
	})), ctx_pair);

	g_signal_connect(drag, "drag-update", G_CALLBACK((+[](GtkGestureDrag* g, gdouble ox, gdouble oy, gpointer d) {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		if (!p->second->rb.active) return;
		GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
		p->second->rb.cur_x = p->second->rb.start_x + ox;
		p->second->rb.cur_y = p->second->rb.start_y + oy;
		update_rubberband_selection(w, p->second);
		gtk_widget_queue_draw(w);
	})), ctx_pair);

	g_signal_connect(drag, "drag-end", G_CALLBACK((+[](GtkGestureDrag* g, gdouble, gdouble, gpointer d) {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		if (p->second->rb.active) {
			p->second->rb.active = false;
			GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
			auto idxs = get_selected_indices(p->second);
			if (!idxs.empty()) {
				auto sel_paths = get_selected_paths(p->second);
				GtkTreePath* ftp = gtk_tree_path_new_from_indices(idxs.front(), -1);
				if (GTK_IS_ICON_VIEW(w)) gtk_icon_view_set_cursor(GTK_ICON_VIEW(w), ftp, nullptr, FALSE);
				else if (GTK_IS_TREE_VIEW(w)) gtk_tree_view_set_cursor(GTK_TREE_VIEW(w), ftp, nullptr, FALSE);
				gtk_tree_path_free(ftp);
				if (sel_paths.size() > 1) restore_selected_paths(p->first, p->second, sel_paths, false);
			}
			update_selection_statusbar(p->first, p->second);
			gtk_widget_queue_draw(w);
		}
	})), ctx_pair);
	g_signal_connect(drag, "cancel", G_CALLBACK((+[](GtkGesture* g, GdkEventSequence*, gpointer d) {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		if (p->second->rb.active) {
			p->second->rb.active = false;
			gtk_widget_queue_draw(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)));
		}
	})), ctx_pair);

	g_signal_connect_after(vw, "draw", G_CALLBACK(on_view_draw_rubberband), ctx_pair);
}

static void open_model_path_in_new_tab_if_dir(AppState* app, TabContext* tab, GtkTreePath* tp) {
	if (!app || !tab || !tab->store || !tp || app->desktop_mode) return;
	GtkTreeIter iter;
	if (gtk_tree_model_get_iter(GTK_TREE_MODEL(tab->store), &iter, tp)) {
		gchar* fp = nullptr;
		gboolean is_dir = FALSE;
		gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_PATH, &fp, COL_IS_DIR, &is_dir, -1);
		if (fp && is_dir) create_new_tab(app, fp);
		g_free(fp);
	}
}

static void cancel_slow_rename(AppState* app) {
	if (app && app->slow_rename_timer != 0) {
		g_source_remove(app->slow_rename_timer);
		app->slow_rename_timer = 0;
		app->slow_rename_path.clear();
	}
}

static void schedule_slow_rename(AppState* app, const std::string& path) {
	cancel_slow_rename(app);
	if (!app || app->config.single_click_to_open || path.empty() || path == "trash:///") return;
	app->slow_rename_path = path;
	app->slow_rename_timer = g_timeout_add(550, +[](gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		a->slow_rename_timer = 0;
		std::string target = std::move(a->slow_rename_path);
		a->slow_rename_path.clear();
		TabContext* t = get_active_tab(a);
		if (a->window && t && t->current_path != "trash:///" && !target.empty()) {
			auto sel = get_selected_paths(t);
			if (sel.size() == 1 && sel[0] == target) show_rename_dialog(a, target);
		}
		return G_SOURCE_REMOVE;
	}, app);
}

static void on_up_clicked(GtkButton*, gpointer data);
static gboolean on_icon_button_press(GtkWidget* widget, GdkEventButton* event, gpointer user_data) {
	auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(user_data);
	if (event->type == GDK_2BUTTON_PRESS && event->button == 1) {
		cancel_slow_rename(pair->first);
		pair->second->rb.active = false;
		if ((event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_MOD1_MASK)) != 0) return FALSE;
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y));
		if (!tp) {
			if (pair->first->config.double_click_empty_go_up) {
				GtkWidget* pg = pair->second->overlay ? pair->second->overlay : pair->second->stack;
				if (GtkWidget* nb = pg ? gtk_widget_get_parent(pg) : nullptr; nb && GTK_IS_NOTEBOOK(nb))
					set_active_pane(pair->first, nb, pg);
				on_up_clicked(nullptr, pair->first);
				return TRUE;
			}
			return FALSE;
		}
		gtk_tree_path_free(tp);
		return FALSE;
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 1 && !(event->state & GDK_SHIFT_MASK)) {
		if (GtkTreePath* anc_tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y))) {
			g_object_set_data(G_OBJECT(widget), "shift_anchor", GINT_TO_POINTER(gtk_tree_path_get_indices(anc_tp)[0] + 1));
			gtk_tree_path_free(anc_tp);
		}
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 1) {
		bool has_ctrl = (event->state & GDK_CONTROL_MASK) != 0;
		bool has_shift = (event->state & GDK_SHIFT_MASK) != 0;
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y));
		auto cur_sel = get_selected_paths(pair->second);
		if (tp && cur_sel.size() > 1 && gtk_icon_view_path_is_selected(GTK_ICON_VIEW(widget), tp)) {
			cancel_slow_rename(pair->first);
			auto* keep = new std::vector<std::string>(std::move(cur_sel));
			g_object_set_data_full(G_OBJECT(widget), "multi_drag_paths", keep, [](gpointer d){ delete static_cast<std::vector<std::string>*>(d); });
			g_object_set_data_full(G_OBJECT(widget), "multi_drag_tp", gtk_tree_path_copy(tp), reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
			g_object_set_data(G_OBJECT(widget), "multi_drag_ctrl", GINT_TO_POINTER(has_ctrl ? 1 : 0));
			g_object_set_data(G_OBJECT(widget), "multi_drag_shift", GINT_TO_POINTER(has_shift ? 1 : 0));
		} else {
			g_object_set_data(G_OBJECT(widget), "multi_drag_paths", nullptr);
			g_object_set_data(G_OBJECT(widget), "multi_drag_tp", nullptr);
			if (tp && cur_sel.size() == 1 && gtk_icon_view_path_is_selected(GTK_ICON_VIEW(widget), tp)) schedule_slow_rename(pair->first, cur_sel[0]);
			else cancel_slow_rename(pair->first);
		}
		if (tp) gtk_tree_path_free(tp);
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 2) {
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y));
		if (tp) {
			open_model_path_in_new_tab_if_dir(pair->first, pair->second, tp);
			gtk_tree_path_free(tp);
			return TRUE;
		}
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
		cancel_slow_rename(pair->first);
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), event->x, event->y);
		if (tp) {
			if (!gtk_icon_view_path_is_selected(GTK_ICON_VIEW(widget), tp)) {
				gtk_icon_view_unselect_all(GTK_ICON_VIEW(widget));
				gtk_icon_view_select_path(GTK_ICON_VIEW(widget), tp);
			}
			gtk_tree_path_free(tp);
			auto paths = get_selected_paths(pair->second);
			show_context_menu(pair->first, event, paths, false);
		} else {
			show_context_menu(pair->first, event, {pair->second->current_path}, true);
		}
		return TRUE;
	}
	return FALSE;
}

static void on_icon_selection_changed(GtkIconView* iv, gpointer data) {
	auto* p = static_cast<std::pair<AppState*, TabContext*>*>(data);
	if (auto* keep = static_cast<std::vector<std::string>*>(g_object_get_data(G_OBJECT(iv), "multi_drag_paths"))) {
		std::vector<std::string> copy = *keep;
		g_signal_handlers_block_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
		restore_selected_paths(p->first, p->second, copy, false);
		g_signal_handlers_unblock_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
	}
	update_selection_statusbar(p->first, p->second);
}

void open_new_window_for_path(const std::string& target_dir);
static void mount_volume_and_open(AppState* app, GVolume* vol, bool open_new_tab_flag);

bool mount_unmounted_desktop_uri(AppState* app, const std::string& uri, bool open_after) {
	if (!app || uri.rfind("unmounted://", 0) != 0) return false;
	std::string target_key = uri.substr(12);
	GVolumeMonitor* vmon = (app->volume_monitor) ? G_VOLUME_MONITOR(g_object_ref(app->volume_monitor)) : g_volume_monitor_get();
	GList* vols = g_volume_monitor_get_volumes(vmon);
	GVolume* matched = nullptr;
	for (GList* vl = vols; vl != nullptr; vl = vl->next) {
		GVolume* vol = G_VOLUME(vl->data);
		GMount* mnt = g_volume_get_mount(vol);
		if (mnt) { g_object_unref(mnt); continue; }
		if (!g_volume_can_mount(vol)) continue;
		char* vid = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UUID);
		if (!vid) vid = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
		char* vn = g_volume_get_name(vol);
		std::string key = (vid && *vid) ? vid : (vn ? vn : "Volume");
		g_free(vid);
		g_free(vn);
		if (key == target_key) {
			matched = G_VOLUME(g_object_ref(vol));
			break;
		}
	}
	g_list_free_full(vols, g_object_unref);
	g_object_unref(vmon);
	if (!matched) return false;
	mount_volume_and_open(app, matched, open_after);
	g_object_unref(matched);
	return true;
}

static void activate_model_item_at_path(AppState* app, TabContext* tab, GtkTreePath* tp) {
	GtkTreeIter iter;
	if (!gtk_tree_model_get_iter(GTK_TREE_MODEL(tab->store), &iter, tp)) return;
	gchar* filepath = nullptr;
	gboolean is_dir = FALSE;
	gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &iter, COL_PATH, &filepath, COL_IS_DIR, &is_dir, -1);
	if (filepath && filepath[0] != '\0') {
		std::string fp_str(filepath);
		if (fp_str == "connect://server") {
			show_network_connect_dialog_for_app(app, tab);
		} else if (fp_str.find("://") != std::string::npos && fp_str.rfind("file://", 0) != 0 && fp_str.rfind("trash://", 0) != 0 && fp_str.rfind("computer://", 0) != 0 && fp_str.rfind("unmounted://", 0) != 0 && !archive_vfs::is_archive_uri(fp_str)) {
			open_network_uri_in_app(app, tab, fp_str);
		} else if (fp_str.rfind("unmounted://", 0) == 0) {
			mount_unmounted_desktop_uri(app, fp_str, true);
		} else if (is_dir) {
			if (app->desktop_mode) open_new_window_for_path(fp_str);
			else navigate_to(app, tab, fp_str);
		} else if (archive_vfs::is_archive_uri(fp_str)) {
			if (app) pulse_window_launch_cursor(app->window);
			open_archive_entry_external(app, tab, fp_str);
		} else if (!app->desktop_mode && archive_vfs::is_browsable_archive(fp_str)) {
			navigate_to(app, tab, archive_vfs::make_archive_uri(fp_str));
		} else {
			if (app) {
				pulse_window_launch_cursor(app->window);
				g_object_set_data(G_OBJECT(app->window), "mpv_cancel_deb", GINT_TO_POINTER(1));
				if (guint t = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(app->window), "mpv_deb_tid"))) { g_source_remove(t); g_object_set_data(G_OBJECT(app->window), "mpv_deb_tid", nullptr); }
				app->media_player.stop();
			}
			launch_local_file_uri(fp_str);
		}
	}
	g_free(filepath);
}

static void on_icon_item_activated(GtkIconView*, GtkTreePath* tp, gpointer data) {
	auto* p = static_cast<std::pair<AppState*, TabContext*>*>(data);
	activate_model_item_at_path(p->first, p->second, tp);
}

static void show_column_chooser_menu(AppState* app, TabContext* tab, GdkEventButton* event) {
	GtkWidget* menu = create_self_unreffing_menu();

	auto add_col_chk = [&](const char* label, bool* flag_ptr, const char* xf_prop) {
		GtkWidget* item = gtk_check_menu_item_new_with_label(label);
		gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), *flag_ptr);
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
		struct ColToggleCtx { AppState* app; TabContext* tab; bool* flag; std::string prop; };
		auto* ctc = new ColToggleCtx{app, tab, flag_ptr, xf_prop};
		g_signal_connect_data(item, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
			auto* c = static_cast<ColToggleCtx*>(d);
			*c->flag = gtk_check_menu_item_get_active(ci);
			ThunarConfig::set_ini_bool(c->prop, *c->flag);
			apply_details_column_visibility(c->app, c->tab);
			invalidate_dir_cache_for_path(c->app, c->tab->current_path);
			populate_directory(c->app, c->tab, c->tab->current_path);
		})), ctc, [](gpointer d, GClosure*) { delete static_cast<ColToggleCtx*>(d); }, static_cast<GConnectFlags>(0));
	};

	add_col_chk("Type", &app->config.col_show_type, "/misc-col-type");
	add_col_chk("Date Created", &app->config.col_show_created, "/misc-col-created");
	add_col_chk("Permissions", &app->config.col_show_perms, "/misc-col-perms");
	add_col_chk("Owner", &app->config.col_show_owner, "/misc-col-owner");

	gtk_widget_show_all(menu);
	safe_popup_menu_at_pointer(menu, event);
}

static gboolean on_tree_button_press(GtkWidget* widget, GdkEventButton* event, gpointer user_data) {
	auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(user_data);
	if (event->type == GDK_2BUTTON_PRESS && event->button == 1) {
		cancel_slow_rename(pair->first);
		pair->second->rb.active = false;
		if ((event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_MOD1_MASK)) != 0) return FALSE;
		if (g_get_monotonic_time() - pair->second->last_populated_us < 350000ULL) return TRUE;
		bool first_was_empty = (g_object_get_data(G_OBJECT(widget), "dbl_empty_ok") != nullptr);
		g_object_set_data(G_OBJECT(widget), "dbl_empty_ok", nullptr);
		if (!first_was_empty) return FALSE;
		GtkTreeView* tv = GTK_TREE_VIEW(widget);
		GdkWindow* bin_win = gtk_tree_view_get_bin_window(tv);
		int bx = static_cast<gint>(event->x), by = static_cast<gint>(event->y);
		if (event->window != bin_win) {
			gtk_tree_view_convert_widget_to_bin_window_coords(tv, bx, by, &bx, &by);
		}
		if (by < 0) return FALSE;
		GtkTreePath* tp = nullptr;
		if (!gtk_tree_view_get_path_at_pos(tv, bx, by, &tp, nullptr, nullptr, nullptr)) {
			if (pair->first->config.double_click_empty_go_up) {
				GtkWidget* pg = pair->second->overlay ? pair->second->overlay : pair->second->stack;
				if (GtkWidget* nb = pg ? gtk_widget_get_parent(pg) : nullptr; nb && GTK_IS_NOTEBOOK(nb))
					set_active_pane(pair->first, nb, pg);
				on_up_clicked(nullptr, pair->first);
				return TRUE;
			}
			return FALSE;
		}
		if (tp) gtk_tree_path_free(tp);
		return FALSE;
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 1) {
		GtkTreeView* tv = GTK_TREE_VIEW(widget);
		GdkWindow* bin_win = gtk_tree_view_get_bin_window(tv);
		int bx = static_cast<gint>(event->x), by = static_cast<gint>(event->y);
		if (event->window != bin_win) {
			gtk_tree_view_convert_widget_to_bin_window_coords(tv, bx, by, &bx, &by);
		}
		GtkTreePath* chk_tp = nullptr;
		bool is_empty_click = (by >= 0 && !gtk_tree_view_get_path_at_pos(tv, bx, by, &chk_tp, nullptr, nullptr, nullptr));
		if (chk_tp) gtk_tree_path_free(chk_tp);
		g_object_set_data(G_OBJECT(widget), "dbl_empty_ok", is_empty_click ? GINT_TO_POINTER(1) : nullptr);
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 1) {
		bool has_ctrl = (event->state & GDK_CONTROL_MASK) != 0;
		bool has_shift = (event->state & GDK_SHIFT_MASK) != 0;
		int bx = 0, by = 0;
		gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y), &bx, &by);
		GtkTreePath* tp = nullptr;
		auto cur_sel = get_selected_paths(pair->second);
		GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(widget));
		if (by >= 0 && gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), bx, by, &tp, nullptr, nullptr, nullptr)) {
			if (cur_sel.size() > 1 && gtk_tree_selection_path_is_selected(sel, tp)) {
				cancel_slow_rename(pair->first);
				auto* keep = new std::vector<std::string>(std::move(cur_sel));
				g_object_set_data_full(G_OBJECT(widget), "multi_drag_paths", keep, [](gpointer d){ delete static_cast<std::vector<std::string>*>(d); });
				g_object_set_data_full(G_OBJECT(widget), "multi_drag_tp", tp, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
				g_object_set_data(G_OBJECT(widget), "multi_drag_ctrl", GINT_TO_POINTER(has_ctrl ? 1 : 0));
				g_object_set_data(G_OBJECT(widget), "multi_drag_shift", GINT_TO_POINTER(has_shift ? 1 : 0));
			} else {
				g_object_set_data(G_OBJECT(widget), "multi_drag_paths", nullptr);
				g_object_set_data(G_OBJECT(widget), "multi_drag_tp", nullptr);
				if (cur_sel.size() == 1 && gtk_tree_selection_path_is_selected(sel, tp)) schedule_slow_rename(pair->first, cur_sel[0]);
				else cancel_slow_rename(pair->first);
				gtk_tree_path_free(tp);
			}
		} else {
			g_object_set_data(G_OBJECT(widget), "multi_drag_paths", nullptr);
			g_object_set_data(G_OBJECT(widget), "multi_drag_tp", nullptr);
			cancel_slow_rename(pair->first);
		}
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 2) {
		int bx = 0, by = 0;
		gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(widget), static_cast<gint>(event->x), static_cast<gint>(event->y), &bx, &by);
		GtkTreePath* tp = nullptr;
		if (by >= 0 && gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), bx, by, &tp, nullptr, nullptr, nullptr)) {
			GtkTreeIter it;
			gboolean is_d = FALSE;
			if (pair->second->store && gtk_tree_model_get_iter(GTK_TREE_MODEL(pair->second->store), &it, tp))
				gtk_tree_model_get(GTK_TREE_MODEL(pair->second->store), &it, COL_IS_DIR, &is_d, -1);
			if (is_d) open_model_path_in_new_tab_if_dir(pair->first, pair->second, tp);
			gtk_tree_path_free(tp);
			return is_d ? TRUE : FALSE;
		}
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
		cancel_slow_rename(pair->first);
		GtkTreeView* tv = GTK_TREE_VIEW(widget);
		GdkWindow* bin_win = gtk_tree_view_get_bin_window(tv);
		int bx = static_cast<gint>(event->x), by = static_cast<gint>(event->y);
		if (gtk_widget_get_window(widget) == event->window)
			gtk_tree_view_convert_widget_to_bin_window_coords(tv, bx, by, &bx, &by);
		if (event->window != bin_win || by < 0) {
			show_column_chooser_menu(pair->first, pair->second, event);
			return TRUE;
		}
		GtkTreePath* tp = nullptr;
		if (gtk_tree_view_get_path_at_pos(tv, bx, by, &tp, nullptr, nullptr, nullptr)) {
			GtkTreeSelection* sel = gtk_tree_view_get_selection(tv);
			if (!gtk_tree_selection_path_is_selected(sel, tp)) {
				gtk_tree_selection_unselect_all(sel);
				gtk_tree_selection_select_path(sel, tp);
				gtk_tree_view_set_cursor(tv, tp, nullptr, FALSE);
			}
			gtk_tree_path_free(tp);
			auto paths = get_selected_paths(pair->second);
			show_context_menu(pair->first, event, paths, false);
		} else {
			show_context_menu(pair->first, event, {pair->second->current_path}, true);
		}
		return TRUE;
	}
	return FALSE;
}

static void on_tree_selection_changed(GtkTreeSelection* tsel, gpointer data) {
	auto* p = static_cast<std::pair<AppState*, TabContext*>*>(data);
	GtkWidget* tv = GTK_WIDGET(gtk_tree_selection_get_tree_view(tsel));
	if (tv) if (auto* keep = static_cast<std::vector<std::string>*>(g_object_get_data(G_OBJECT(tv), "multi_drag_paths"))) {
		std::vector<std::string> copy = *keep;
		g_signal_handlers_block_matched(tsel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
		restore_selected_paths(p->first, p->second, copy, false);
		g_signal_handlers_unblock_matched(tsel, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_tree_selection_changed, nullptr);
	}
	update_selection_statusbar(p->first, p->second);
}

static void on_tree_row_activated(GtkTreeView*, GtkTreePath* tp, GtkTreeViewColumn*, gpointer data) {
	auto* p = static_cast<std::pair<AppState*, TabContext*>*>(data);
	activate_model_item_at_path(p->first, p->second, tp);
}

static GtkNotebook* get_current_notebook(AppState* app) {
	if (app->active_notebook && GTK_IS_NOTEBOOK(app->active_notebook) && gtk_widget_get_visible(app->active_notebook)) {
		return GTK_NOTEBOOK(app->active_notebook);
	}
	return GTK_NOTEBOOK(app->notebook);
}

static GtkNotebook* get_other_notebook(AppState* app) {
	if (!app->secondary_notebook || !gtk_widget_get_visible(app->secondary_notebook)) return nullptr;
	GtkNotebook* cur = get_current_notebook(app);
	return (cur == GTK_NOTEBOOK(app->notebook))
		? GTK_NOTEBOOK(app->secondary_notebook)
		: GTK_NOTEBOOK(app->notebook);
}

static TabContext* get_tab_for_notebook(GtkNotebook* nb) {
	if (!nb) return nullptr;
	int idx = gtk_notebook_get_current_page(nb);
	if (idx < 0) return nullptr;
	GtkWidget* page = gtk_notebook_get_nth_page(nb, idx);
	return static_cast<TabContext*>(g_object_get_data(G_OBJECT(page), "tab_ctx"));
}

static void set_active_pane(AppState* app, GtkWidget* nb_widget, GtkWidget* explicit_page) {
	if (!app || !nb_widget) return;
	app->active_notebook = nb_widget;

	if (app->notebook && app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook)) {
		gtk_widget_set_opacity(app->notebook, (nb_widget == app->notebook) ? 1.0 : 0.80);
		gtk_widget_set_opacity(app->secondary_notebook, (nb_widget == app->secondary_notebook) ? 1.0 : 0.80);
	} else if (app->notebook) {
		gtk_widget_set_opacity(app->notebook, 1.0);
	}
	TabContext* t = explicit_page
		? static_cast<TabContext*>(g_object_get_data(G_OBJECT(explicit_page), "tab_ctx"))
		: get_tab_for_notebook(GTK_NOTEBOOK(nb_widget));
	rebuild_titlebar_tabs(app, t);
	if (app->view_menu_btn) gtk_widget_set_sensitive(app->view_menu_btn, !(t && t->current_path == "computer:///"));
	sync_nav_buttons(app);
	sync_preview_trash_state(app);
	update_sel_span_sensitivity(app, t);
	if (t) update_selection_statusbar(app, t);
	update_archive_banner(app, t ? t->current_path : "");
	if (t && !t->current_path.empty()) {
		update_addressbar(app, t->current_path == "trash:///" ? "Trash" : t->current_path);
		sync_sidebar_selection(app, t->current_path);
		const char* vis = gtk_stack_get_visible_child_name(GTK_STACK(t->stack));
		if (vis && std::string(vis) != "drives" && !app->syncing_view_ui) {
			app->syncing_view_ui = true;
			std::string mode(vis);
			app->config.view_mode = mode;
			if (app->view_menu_btn) {
				const char* btn_ico = (mode == "details") ? "view-list-symbolic"
					: ((mode == "compact") ? "view-column-symbolic" : "view-grid-symbolic");
				GtkWidget* cur_img = gtk_button_get_image(GTK_BUTTON(app->view_menu_btn));
				if (cur_img && GTK_IS_IMAGE(cur_img))
					gtk_image_set_from_icon_name(GTK_IMAGE(cur_img), btn_ico, GTK_ICON_SIZE_BUTTON);
			}
			if (app->view_radio_icon) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_icon), mode == "icon");
			if (app->view_radio_details) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_details), mode == "details");
			if (app->view_radio_compact) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_compact), mode == "compact");
			app->syncing_view_ui = false;
		}
	}
}

void create_new_tab_in_notebook(AppState* app, GtkNotebook* target_nb, const std::string& path);

static void toggle_split_view(AppState* app, bool enable) {
	if (!app->secondary_notebook || !app->split_paned) return;
	if (app->split_btn && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(app->split_btn)) != enable) {
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->split_btn), enable);
	}

	if (enable) {
		TabContext* cur = get_active_tab(app);
		const char* home = std::getenv("HOME");
		std::string target_p = (cur && !cur->current_path.empty() && cur->current_path != "trash:///")
			? cur->current_path : (home ? home : "/");
		gtk_widget_set_no_show_all(app->secondary_notebook, FALSE);
		while (gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->secondary_notebook)) > 0) {
			gtk_notebook_remove_page(GTK_NOTEBOOK(app->secondary_notebook), 0);
		}
		create_new_tab_in_notebook(app, GTK_NOTEBOOK(app->secondary_notebook), target_p);
		gtk_widget_show_all(app->secondary_notebook);
		g_idle_add([](gpointer d) -> gboolean {
			auto* a = static_cast<AppState*>(d);
			if (a->split_paned && a->secondary_notebook && gtk_widget_get_visible(a->secondary_notebook)) {
				int total_w = gtk_widget_get_allocated_width(a->split_paned);
				if (total_w > 100) gtk_paned_set_position(GTK_PANED(a->split_paned), total_w / 2);
			}
			return G_SOURCE_REMOVE;
		}, app);
		set_active_pane(app, app->secondary_notebook);
	} else {
		GtkNotebook* pri = GTK_NOTEBOOK(app->notebook);
		GtkNotebook* sec = GTK_NOTEBOOK(app->secondary_notebook);
		bool right_was_active = (app->active_notebook == app->secondary_notebook);
		GtkWidget* keep_pg = nullptr;
		if (right_was_active && gtk_notebook_get_n_pages(sec) > 0) {
			keep_pg = gtk_notebook_get_nth_page(sec, gtk_notebook_get_current_page(sec));
			int i = 0;
			while (i < gtk_notebook_get_n_pages(pri)) {
				GtkWidget* pg = gtk_notebook_get_nth_page(pri, i);
				auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
				if (tc && tc->pinned) ++i;
				else gtk_notebook_remove_page(pri, i);
			}
		}
		while (gtk_notebook_get_n_pages(sec) > 0) {
			GtkWidget* pg = gtk_notebook_get_nth_page(sec, 0);
			auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
			GtkWidget* lbl = gtk_notebook_get_tab_label(sec, pg);
			g_object_ref(pg);
			if (lbl) g_object_ref(lbl);
			gtk_notebook_remove_page(sec, 0);
			int dst = (tc && tc->pinned) ? 0 : -1;
			gtk_notebook_insert_page(pri, pg, lbl, dst);
			gtk_notebook_set_tab_reorderable(pri, pg, TRUE);
			gtk_notebook_set_tab_detachable(pri, pg, TRUE);
			g_object_unref(pg);
			if (lbl) g_object_unref(lbl);
		}
		gtk_widget_set_no_show_all(app->secondary_notebook, TRUE);
		gtk_widget_hide(app->secondary_notebook);
		if (keep_pg) {
			int idx = gtk_notebook_page_num(pri, keep_pg);
			if (idx >= 0) gtk_notebook_set_current_page(pri, idx);
		}
		set_active_pane(app, app->notebook);
		rebuild_titlebar_tabs(app);
	}
}

static void transfer_to_other_pane(AppState* app, bool is_move) {
	GtkNotebook* other_nb = get_other_notebook(app);
	if (!other_nb) return;
	TabContext* src_tab = get_active_tab(app);
	TabContext* dst_tab = get_tab_for_notebook(other_nb);
	if (!src_tab || !dst_tab || dst_tab->current_path.empty() || dst_tab->current_path == "trash:///") return;

	auto paths = get_selected_paths(src_tab);
	if (paths.empty()) return;
	app->transfer_mgr.enqueue(GTK_WINDOW(app->window), paths, dst_tab->current_path, is_move);
}

TabContext* get_active_tab(AppState* app) {
	return get_tab_for_notebook(get_current_notebook(app));
}

static void destroy_tab_context(AppState* app, TabContext* tab) {
	if (!tab) return;
	if (app) app->tabs_by_id.erase(tab->id);
	if (tab->monitor_timer != 0) { g_source_remove(tab->monitor_timer); tab->monitor_timer = 0; }
	if (tab->dir_monitor) { g_file_monitor_cancel(tab->dir_monitor); g_object_unref(tab->dir_monitor); tab->dir_monitor = nullptr; }
	if (tab->store) { g_object_unref(tab->store); tab->store = nullptr; }
	delete tab;
}

static bool g_restoring_session = false;
static DebouncedDiskFile& session_disk_file() { static DebouncedDiskFile f; return f; }
static void save_session_tabs_now(AppState* a, bool immediate = false) {
	if (!a || a->desktop_mode || ThunarConfig::safe_mode_ref() || g_restoring_session) return;
	std::ostringstream sout;
	bool split_vis = (a->secondary_notebook && gtk_widget_get_visible(a->secondary_notebook));
	int act0 = (a->notebook && GTK_IS_NOTEBOOK(a->notebook)) ? gtk_notebook_get_current_page(GTK_NOTEBOOK(a->notebook)) : 0;
	int act1 = (split_vis && GTK_IS_NOTEBOOK(a->secondary_notebook)) ? gtk_notebook_get_current_page(GTK_NOTEBOOK(a->secondary_notebook)) : 0;
	int total_tabs = 0, total_pinned = 0;
	for (int p_idx = 0; p_idx < 2; ++p_idx) {
		GtkWidget* nb_w = (p_idx == 0) ? a->notebook : (split_vis ? a->secondary_notebook : nullptr);
		if (!nb_w || !GTK_IS_NOTEBOOK(nb_w)) continue;
		int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb_w));
		for (int i = 0; i < n; ++i) {
			GtkWidget* pg = gtk_notebook_get_nth_page(GTK_NOTEBOOK(nb_w), i);
			auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
			if (tc && !tc->current_path.empty()) {
				++total_tabs;
				if (tc->pinned) ++total_pinned;
				sout << (tc->pinned ? "1\t" : "0\t") << p_idx << "\t" << tc->current_path << "\n";
			}
		}
	}
	if (g_object_get_data(G_OBJECT(a->window), "tpp_cli_win") && total_tabs <= 1 && total_pinned == 0) return;
	sout << "#active\t" << std::max(0, act0) << "\t" << std::max(0, act1) << "\n";
	session_disk_file().queue(ThunarConfig::get_ini_path().parent_path() / "session.ini", sout.str());
	if (immediate) DebouncedDiskFile::flush_all();
}

static void set_tab_pinned(AppState* app, GtkWidget* page_widget, bool pin) {
	if (!app || !page_widget) return;
	TabContext* tab = static_cast<TabContext*>(g_object_get_data(G_OBJECT(page_widget), "tab_ctx"));
	GtkWidget* nb = gtk_widget_get_parent(page_widget);
	if (!tab || !nb || !GTK_IS_NOTEBOOK(nb)) return;
	tab->pinned = pin;

	if (pin) {
		int target_pos = 0;
		int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb));
		for (int i = 0; i < n; ++i) {
			GtkWidget* pg = gtk_notebook_get_nth_page(GTK_NOTEBOOK(nb), i);
			if (pg == page_widget) break;
			auto* t = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
			if (t && t->pinned) target_pos++;
		}
		gtk_notebook_reorder_child(GTK_NOTEBOOK(nb), page_widget, target_pos);
	}
	save_session_tabs_now(app);
	rebuild_titlebar_tabs(app);
}

static void close_tab_widget(AppState* app, GtkWidget* page_widget) {
    GtkWidget* parent_nb = gtk_widget_get_parent(page_widget);
    if (!parent_nb || !GTK_IS_NOTEBOOK(parent_nb)) parent_nb = app->notebook;
    int idx = gtk_notebook_page_num(GTK_NOTEBOOK(parent_nb), page_widget);
    if (idx < 0) return;
    if (auto* tctx = static_cast<TabContext*>(g_object_get_data(G_OBJECT(page_widget), "tab_ctx")); tctx && tctx->pinned) {
        if (app->statusbar) {
            gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
            gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Tab is pinned (Right-click tab -> Unpin Tab to close)");
        }
        return;
    }

    int primary_n = app->notebook ? gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->notebook)) : 0;
    int secondary_n = (app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook))
        ? gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->secondary_notebook)) : 0;

    if (primary_n + secondary_n <= 1) {
        if (app->config.close_window_on_last_tab) {
            gtk_window_close(GTK_WINDOW(app->window));
            return;
        }
        if (app->statusbar) {
            gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
            gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Cannot close last tab");
        }
        return;
    }

    if (auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(page_widget), "tab_ctx")); tc && !tc->current_path.empty()) {
        if (app->closed_tabs_history.size() >= 20) app->closed_tabs_history.erase(app->closed_tabs_history.begin());
        app->closed_tabs_history.push_back(tc->current_path);
    }
    app->search_engine.cancel();
    gtk_notebook_remove_page(GTK_NOTEBOOK(parent_nb), idx);
    rebuild_titlebar_tabs(app);
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(parent_nb)) == 0) {
        if (parent_nb == app->secondary_notebook) {
            toggle_split_view(app, false);
        } else if (parent_nb == app->notebook && app->secondary_notebook &&
                    gtk_widget_get_visible(app->secondary_notebook) &&
                    gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->secondary_notebook)) > 0) {
            GtkNotebook* sec = GTK_NOTEBOOK(app->secondary_notebook);
            GtkNotebook* pri = GTK_NOTEBOOK(app->notebook);
            while (gtk_notebook_get_n_pages(sec) > 0) {
                GtkWidget* pg = gtk_notebook_get_nth_page(sec, 0);
                GtkWidget* lbl = gtk_notebook_get_tab_label(sec, pg);
                g_object_ref(pg);
                if (lbl) g_object_ref(lbl);
                gtk_notebook_remove_page(sec, 0);
                gtk_notebook_append_page(pri, pg, lbl);
                gtk_notebook_set_tab_reorderable(pri, pg, TRUE);
                gtk_notebook_set_tab_detachable(pri, pg, TRUE);
                g_object_unref(pg);
                if (lbl) g_object_unref(lbl);
            }
            toggle_split_view(app, false);
        }
    }
}

static void on_tab_close_this(GtkMenuItem*, gpointer d) {
	auto* td = static_cast<TabHeaderData*>(d);
	close_tab_widget(td->app, td->page_widget);
}

static void on_tab_close_all(GtkMenuItem*, gpointer d) {
	auto* td = static_cast<TabHeaderData*>(d);
	AppState* app = td->app;
	GtkWidget* nb = td->page_widget ? gtk_widget_get_parent(td->page_widget) : nullptr;
	if (!nb || !GTK_IS_NOTEBOOK(nb)) nb = app->notebook;
	int i = 0;
	while (app->window && GTK_IS_NOTEBOOK(nb) && i < gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb))) {
		GtkWidget* pg = gtk_notebook_get_nth_page(GTK_NOTEBOOK(nb), i);
		auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
		if (tc && tc->pinned) { ++i; continue; }
		int before = gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb));
		close_tab_widget(app, pg);
		if (!app->window || !GTK_IS_NOTEBOOK(nb) || gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb)) >= before) ++i;
	}
}

static void on_tab_close_others(GtkMenuItem*, gpointer d) {
	auto* td = static_cast<TabHeaderData*>(d);
	AppState* app = td->app;
	GtkWidget* keep = td->page_widget;
	GtkWidget* nb = keep ? gtk_widget_get_parent(keep) : nullptr;
	if (!nb || !GTK_IS_NOTEBOOK(nb)) nb = app->notebook;
	int i = 0;
	while (i < gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb))) {
		GtkWidget* pg = gtk_notebook_get_nth_page(GTK_NOTEBOOK(nb), i);
		auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
		if (pg == keep || (tc && tc->pinned)) { ++i; continue; }
		int before = gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb));
		close_tab_widget(app, pg);
		if (!app->window || gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb)) >= before) ++i;
	}
}

static gboolean on_tab_header_button_press(GtkWidget*, GdkEventButton* event, gpointer d) {
	if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
		auto* td = static_cast<TabHeaderData*>(d);
		GtkWidget* menu = gtk_menu_new();
		g_object_ref_sink(menu);
		g_signal_connect(menu, "deactivate", G_CALLBACK((+[](GtkMenuShell* m, gpointer) {
			g_idle_add(+[](gpointer ptr) -> gboolean { g_object_unref(ptr); return G_SOURCE_REMOVE; }, m);
		})), nullptr);
		auto* tctx = static_cast<TabContext*>(g_object_get_data(G_OBJECT(td->page_widget), "tab_ctx"));
		bool is_pinned = (tctx && tctx->pinned);
		add_menu_item(menu, is_pinned ? tr("Unpin Tab") : tr("Pin Tab"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(data->page_widget), "tab_ctx"));
			set_tab_pinned(data->app, data->page_widget, !(tc && tc->pinned));
		})), td, "view-pin-symbolic");
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		for (const auto& gc : std::vector<std::pair<const char*, const char*>>{{"Group: Blue","blue"},{"Group: Green","green"},{"Group: Orange","orange"},{"Group: Purple","purple"},{"Group: Red","red"},{"Group: None",""}}) {
			struct GrpCtx { AppState* app; GtkWidget* pg; std::string col; };
			auto* gd = new GrpCtx{td->app, td->page_widget, gc.second};
			GtkWidget* gi = add_menu_item(menu, gc.first, nullptr, nullptr, nullptr);
			g_signal_connect_data(gi, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
				auto* x = static_cast<GrpCtx*>(p);
				if (GTK_IS_WIDGET(x->pg)) {
					if (auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(x->pg), "tab_ctx"))) tc->group_color = x->col;
				}
				rebuild_titlebar_tabs(x->app);
			})), gd, [](gpointer p, GClosure*) { delete static_cast<GrpCtx*>(p); }, static_cast<GConnectFlags>(0));
		}
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		add_menu_item(menu, "Close", G_CALLBACK(on_tab_close_this), td, "window-close-symbolic");
		add_menu_item(menu, tr("Close All"), G_CALLBACK(on_tab_close_all), td, "window-close-symbolic");
		add_menu_item(menu, tr("Close All Except This"), G_CALLBACK(on_tab_close_others), td, "window-close-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return TRUE;
	}
	return FALSE;
}

static const GtkTargetEntry title_tab_dnd_targets[] = {
	{ const_cast<gchar*>("thunar-tab-pill"), GTK_TARGET_SAME_APP, 1 },
	{ const_cast<gchar*>("text/uri-list"), 0, 2 }
};
static void on_new_tab_clicked(GtkButton*, gpointer data);
static void rebuild_titlebar_tabs(AppState* app, TabContext* explicit_active) {
	if (!app || !app->title_tab_box || !app->notebook) return;
	TabContext* active_tc = explicit_active ? explicit_active : get_active_tab(app);
	gtk_notebook_set_show_tabs(GTK_NOTEBOOK(app->notebook), FALSE);
	if (app->secondary_notebook) gtk_notebook_set_show_tabs(GTK_NOTEBOOK(app->secondary_notebook), FALSE);
	GtkWidget* sc = gtk_widget_get_parent(app->title_tab_box);
	if (sc) gtk_widget_set_visible(gtk_widget_get_parent(sc) ? gtk_widget_get_parent(sc) : sc, TRUE);

	bool split = (app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook));
	GtkNotebook* nb = get_current_notebook(app);
	if (!nb) return;
	int n = gtk_notebook_get_n_pages(nb);

	GList* ch = gtk_container_get_children(GTK_CONTAINER(app->title_tab_box));
	guint expected_len = static_cast<guint>(n + (split ? 1 : 0) + 1);
	bool can_reuse = (g_list_length(ch) == expected_len);
	if (can_reuse) {
		GList* it = ch;
		if (split) {
			if (!GTK_IS_BUTTON(it->data)) can_reuse = false;
			it = it->next;
		}
		for (int i = 0; can_reuse && i < n; ++i, it = it->next) {
			auto* td = static_cast<TabHeaderData*>(g_object_get_data(G_OBJECT(it->data), "td"));
			if (!td || td->page_widget != gtk_notebook_get_nth_page(nb, i)) can_reuse = false;
		}
	}
	if (can_reuse) {
		GList* it = ch;
		if (split) {
			bool is_right = (GTK_WIDGET(nb) == app->secondary_notebook);
			gtk_button_set_label(GTK_BUTTON(it->data), is_right ? "Pane 2 ⇄" : "Pane 1 ⇄");
			it = it->next;
		}
		for (int i = 0; i < n; ++i, it = it->next) {
			GtkWidget* pg = gtk_notebook_get_nth_page(nb, i);
			auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
			GtkStyleContext* psc = gtk_widget_get_style_context(GTK_WIDGET(it->data));
			if (tc == active_tc) gtk_style_context_add_class(psc, "active");
			else gtk_style_context_remove_class(psc, "active");
			for (const char* gc : {"tab-grp-blue", "tab-grp-green", "tab-grp-orange", "tab-grp-purple", "tab-grp-red"})
				gtk_style_context_remove_class(psc, gc);
			if (tc && !tc->group_color.empty())
				gtk_style_context_add_class(psc, ("tab-grp-" + tc->group_color).c_str());
			gtk_widget_queue_draw(GTK_WIDGET(it->data));
			std::string title = "Tab";
			if (tc && !tc->current_path.empty()) {
				if (tc->current_path == "trash:///") title = "Trash";
				else if (tc->current_path == "computer:///") title = "Computer";
				else if (archive_vfs::is_archive_uri(tc->current_path)) {
					auto [af, in_p] = archive_vfs::split_archive_uri(tc->current_path);
					title = in_p.empty() ? fs::path(af).filename().string() : fs::path(in_p).filename().string();
				} else title = fs::path(tc->current_path).filename().string();
			}
			if (title.empty()) title = "/";
			GList* pc = gtk_container_get_children(GTK_CONTAINER(it->data));
			if (pc && GTK_IS_TOGGLE_BUTTON(pc->data)) {
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pc->data), tc == active_tc);
				if (GtkWidget* lbl = gtk_bin_get_child(GTK_BIN(pc->data)); lbl && GTK_IS_LABEL(lbl))
					gtk_label_set_text(GTK_LABEL(lbl), title.c_str());
			}
			if (pc && pc->next && GTK_IS_BUTTON(pc->next->data)) {
				gtk_widget_set_tooltip_text(GTK_WIDGET(pc->next->data), (tc && tc->pinned) ? tr("Unpin Tab") : "Close Tab");
				if (GtkWidget* img = gtk_bin_get_child(GTK_BIN(pc->next->data)); img && GTK_IS_IMAGE(img))
					gtk_image_set_from_icon_name(GTK_IMAGE(img), (tc && tc->pinned) ? "view-pin-symbolic" : "window-close-symbolic", GTK_ICON_SIZE_MENU);
			}
			if (pc) g_list_free(pc);
		}
		g_list_free(ch);
		return;
	}
	for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
	g_list_free(ch);
	if (split) {
		bool is_right = (GTK_WIDGET(nb) == app->secondary_notebook);
		GtkWidget* pbadge = gtk_button_new_with_label(is_right ? "Pane 2 ⇄" : "Pane 1 ⇄");
		gtk_button_set_relief(GTK_BUTTON(pbadge), GTK_RELIEF_NONE);
		gtk_widget_set_tooltip_text(pbadge, "Switch Active Split Pane");
		g_signal_connect(pbadge, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			set_active_pane(a, (a->active_notebook == a->notebook) ? a->secondary_notebook : a->notebook);
		})), app);
		gtk_box_pack_start(GTK_BOX(app->title_tab_box), pbadge, FALSE, FALSE, 2);
	}
	for (int i = 0; i < n; ++i) {
		GtkWidget* pg = gtk_notebook_get_nth_page(nb, i);
		auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
		std::string title = "Tab";
		if (tc && !tc->current_path.empty()) {
			if (tc->current_path == "trash:///") title = "Trash";
			else if (tc->current_path == "computer:///") title = "Computer";
			else if (archive_vfs::is_archive_uri(tc->current_path)) {
				auto [af, in_p] = archive_vfs::split_archive_uri(tc->current_path);
				title = in_p.empty() ? fs::path(af).filename().string() : fs::path(in_p).filename().string();
			} else title = fs::path(tc->current_path).filename().string();
		}
		if (title.empty()) title = "/";
		GtkWidget* pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
		GtkStyleContext* psc = gtk_widget_get_style_context(pill);
		gtk_style_context_add_class(psc, "chrome-tab");
		if (tc == active_tc) gtk_style_context_add_class(psc, "active");
		if (tc && !tc->group_color.empty()) gtk_style_context_add_class(psc, ("tab-grp-" + tc->group_color).c_str());
		g_signal_connect_after(pill, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer) -> gboolean {
			GtkStyleContext* sc = gtk_widget_get_style_context(w);
			double r = 0.0, g = 0.0, b = 0.0;
			bool has = true;
			if (gtk_style_context_has_class(sc, "tab-grp-blue")) { r = 0.21; g = 0.52; b = 0.89; }
			else if (gtk_style_context_has_class(sc, "tab-grp-green")) { r = 0.18; g = 0.76; b = 0.49; }
			else if (gtk_style_context_has_class(sc, "tab-grp-orange")) { r = 1.00; g = 0.47; b = 0.00; }
			else if (gtk_style_context_has_class(sc, "tab-grp-purple")) { r = 0.57; g = 0.25; b = 0.67; }
			else if (gtk_style_context_has_class(sc, "tab-grp-red")) { r = 0.88; g = 0.11; b = 0.14; }
			else has = false;
			if (!has) return FALSE;
			double aw = gtk_widget_get_allocated_width(w);
			if (aw <= 6.0) return FALSE;
			cairo_save(cr);
			cairo_set_source_rgb(cr, r, g, b);
			cairo_rectangle(cr, 3.0, 0.0, aw - 6.0, 3.0);
			cairo_fill(cr);
			cairo_restore(cr);
			return FALSE;
		})), nullptr);
		GtkWidget* btn = gtk_toggle_button_new();
		gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(btn), tc == active_tc);
		GtkWidget* lbl = gtk_label_new(title.c_str());
		gtk_label_set_max_width_chars(GTK_LABEL(lbl), 18);
		gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
		gtk_container_add(GTK_CONTAINER(btn), lbl);
		GtkWidget* cbtn = gtk_button_new();
		GtkWidget* cimg = gtk_image_new_from_icon_name((tc && tc->pinned) ? "view-pin-symbolic" : "window-close-symbolic", GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(cimg), 12);
		gtk_container_add(GTK_CONTAINER(cbtn), cimg);
		gtk_widget_set_valign(cbtn, GTK_ALIGN_CENTER);
		gtk_widget_set_size_request(cbtn, 16, 16);
		gtk_button_set_relief(GTK_BUTTON(cbtn), GTK_RELIEF_NONE);
		gtk_style_context_add_class(gtk_widget_get_style_context(cbtn), "chrome-tab-close");
		auto* td = new TabHeaderData{app, pg};
		g_object_set_data_full(G_OBJECT(pill), "td", td, [](gpointer d) { delete static_cast<TabHeaderData*>(d); });
		gtk_widget_add_events(btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
		g_signal_connect(btn, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) { close_tab_widget(static_cast<TabHeaderData*>(d)->app, static_cast<TabHeaderData*>(d)->page_widget); return TRUE; }
			return on_tab_header_button_press(w, ev, d);
		})), td);
		g_signal_connect(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			GtkWidget* pnb = gtk_widget_get_parent(data->page_widget);
			if (pnb && GTK_IS_NOTEBOOK(pnb)) {
				int idx = gtk_notebook_page_num(GTK_NOTEBOOK(pnb), data->page_widget);
				if (idx >= 0) gtk_notebook_set_current_page(GTK_NOTEBOOK(pnb), idx);
			}
		})), td);
		g_signal_connect(cbtn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			auto* t = static_cast<TabContext*>(g_object_get_data(G_OBJECT(data->page_widget), "tab_ctx"));
			if (t && t->pinned) set_tab_pinned(data->app, data->page_widget, false);
			else close_tab_widget(data->app, data->page_widget);
		})), td);
		gtk_drag_source_set(btn, GDK_BUTTON1_MASK, title_tab_dnd_targets, 1, GDK_ACTION_MOVE);
		g_signal_connect(btn, "drag-data-get", G_CALLBACK((+[](GtkWidget*, GdkDragContext*, GtkSelectionData* sel, guint, guint, gpointer d) {
			gtk_selection_data_set(sel, gdk_atom_intern_static_string("thunar-tab-pill"), 8, reinterpret_cast<const guchar*>(&static_cast<TabHeaderData*>(d)->page_widget), sizeof(GtkWidget*));
		})), td);
		gtk_drag_dest_set(pill, GTK_DEST_DEFAULT_ALL, title_tab_dnd_targets, 2, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
		g_signal_connect(pill, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint, gpointer d) -> gboolean {
			if (gtk_drag_dest_find_target(w, ctx, nullptr) == gdk_atom_intern_static_string("text/uri-list") && !g_object_get_data(G_OBJECT(w), "hover_tid")) {
				struct HoverCtx { GtkWidget* w; TabHeaderData* d; }; auto* pr = new HoverCtx{w, static_cast<TabHeaderData*>(d)};
				guint tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 450, +[](gpointer p) -> gboolean {
					auto* x = static_cast<HoverCtx*>(p);
					g_object_steal_data(G_OBJECT(x->w), "hover_tid");
					GtkWidget* pnb = gtk_widget_get_parent(x->d->page_widget);
					if (pnb && GTK_IS_NOTEBOOK(pnb)) {
						int idx = gtk_notebook_page_num(GTK_NOTEBOOK(pnb), x->d->page_widget);
						if (idx >= 0) gtk_notebook_set_current_page(GTK_NOTEBOOK(pnb), idx);
					}
					return G_SOURCE_REMOVE;
				}, pr, [](gpointer p) { delete static_cast<HoverCtx*>(p); });
				g_object_set_data_full(G_OBJECT(w), "hover_tid", GUINT_TO_POINTER(tid), [](gpointer p) { if (p) g_source_remove(GPOINTER_TO_UINT(p)); });
			}
			return FALSE;
		})), td);
		g_signal_connect(pill, "drag-leave", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, guint, gpointer) { g_object_set_data(G_OBJECT(w), "hover_tid", nullptr); })), nullptr);
		g_signal_connect(pill, "drag-data-received", G_CALLBACK((+[](GtkWidget*, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel, guint info, guint time, gpointer d) {
			auto* dst = static_cast<TabHeaderData*>(d);
			if (info == 1 && gtk_selection_data_get_length(sel) == sizeof(GtkWidget*)) {
				GtkWidget* sp = *reinterpret_cast<GtkWidget* const*>(gtk_selection_data_get_data(sel));
				GtkWidget* pnb = gtk_widget_get_parent(dst->page_widget);
				if (pnb && GTK_IS_NOTEBOOK(pnb) && gtk_widget_get_parent(sp) == pnb) {
					int di = gtk_notebook_page_num(GTK_NOTEBOOK(pnb), dst->page_widget);
					if (sp && sp != dst->page_widget && di >= 0) { gtk_notebook_reorder_child(GTK_NOTEBOOK(pnb), sp, di); rebuild_titlebar_tabs(dst->app); }
				}
				gtk_drag_finish(ctx, TRUE, FALSE, time);
			} else if (info == 2) {
				gchar** uris = gtk_selection_data_get_uris(sel);
				auto* tt = static_cast<TabContext*>(g_object_get_data(G_OBJECT(dst->page_widget), "tab_ctx"));
				if (uris && tt && !tt->current_path.empty()) { transfer_uris_to_target(dst->app, uris, tt->current_path, gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY); gtk_drag_finish(ctx, TRUE, FALSE, time); }
				else gtk_drag_finish(ctx, FALSE, FALSE, time);
				if (uris) g_strfreev(uris);
			} else gtk_drag_finish(ctx, FALSE, FALSE, time);
		})), td);
		gtk_box_pack_start(GTK_BOX(pill), btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(pill), cbtn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(app->title_tab_box), pill, FALSE, FALSE, 0);
	}
	GtkWidget* plus_btn = gtk_button_new();
	GtkWidget* plus_ico = gtk_image_new_from_icon_name("list-add-symbolic", GTK_ICON_SIZE_MENU);
	gtk_image_set_pixel_size(GTK_IMAGE(plus_ico), 14);
	gtk_container_add(GTK_CONTAINER(plus_btn), plus_ico);
	gtk_widget_set_valign(plus_btn, GTK_ALIGN_CENTER);
	gtk_widget_set_size_request(plus_btn, 24, 24);
	gtk_style_context_add_class(gtk_widget_get_style_context(plus_btn), "chrome-new-tab");
	gtk_button_set_relief(GTK_BUTTON(plus_btn), GTK_RELIEF_NONE);
	gtk_widget_set_tooltip_text(plus_btn, "New Tab (Ctrl+T)");
	g_signal_connect(plus_btn, "clicked", G_CALLBACK(on_new_tab_clicked), app);
	gtk_box_pack_start(GTK_BOX(app->title_tab_box), plus_btn, FALSE, FALSE, 2);
	gtk_widget_show_all(app->title_tab_box);
	if (app->config.restore_session_tabs) save_session_tabs_now(app);
	g_idle_add(+[](gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		if (!a->window || !a->title_tab_box) return G_SOURCE_REMOVE;
		GtkWidget* sw = gtk_widget_get_parent(a->title_tab_box);
		if (sw && GTK_IS_VIEWPORT(sw)) sw = gtk_widget_get_parent(sw);
		if (sw && GTK_IS_SCROLLED_WINDOW(sw)) {
			GtkAdjustment* ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sw));
			GList* ch = gtk_container_get_children(GTK_CONTAINER(a->title_tab_box));
			for (GList* l = ch; l; l = l->next) {
				GList* pc = gtk_container_get_children(GTK_CONTAINER(l->data));
				if (pc && GTK_IS_TOGGLE_BUTTON(pc->data) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(pc->data))) {
					GtkAllocation al{}; gtk_widget_get_allocation(GTK_WIDGET(l->data), &al);
					double cur = gtk_adjustment_get_value(ha), pg = gtk_adjustment_get_page_size(ha);
					if (al.x < cur) gtk_adjustment_set_value(ha, al.x);
					else if (al.x + al.width > cur + pg) gtk_adjustment_set_value(ha, al.x + al.width - pg);
				}
				if (pc) g_list_free(pc);
			}
			if (ch) g_list_free(ch);
		}
		return G_SOURCE_REMOVE;
	}, app);
}

static const GtkTargetEntry dnd_targets[] = {
	{ const_cast<gchar*>("text/uri-list"), 0, 0 }
};

void apply_desktop_icon_alignment(AppState* app, const std::string& align);
static void transfer_uris_to_target(AppState* app, gchar** uris, const std::string& dest_dir, bool is_copy) {
	if (!uris || dest_dir.empty()) return;

	std::vector<std::string> sources, arc_sources;
	for (int i = 0; uris[i] != nullptr; ++i) {
		if (archive_vfs::is_archive_uri(uris[i])) {
			arc_sources.emplace_back(uris[i]);
			continue;
		}
		gchar* local_p = g_filename_from_uri(uris[i], nullptr, nullptr);
		if (!local_p) continue;
		sources.emplace_back(local_p);
		g_free(local_p);
	}
	if (!arc_sources.empty() && dest_dir != "trash:///" && dest_dir != "computer:///" && !archive_vfs::is_archive_uri(dest_dir)) {
		paste_archive_uris_async(app, std::move(arc_sources), dest_dir);
	}
	if (sources.empty()) return;

	if (dest_dir == "trash:///") {
		struct DeferTrash {
			AppState* app;
			std::vector<std::string> paths;
		};
		auto* dt = new DeferTrash{app, std::move(sources)};
		g_idle_add(+[](gpointer d) -> gboolean {
			std::unique_ptr<DeferTrash> h(static_cast<DeferTrash*>(d));
			if (h->paths.empty()) return G_SOURCE_REMOVE;
			bool all_can_trash = true;
			for (const auto& p : h->paths) if (!can_trash_path(p)) { all_can_trash = false; break; }
			if (h->app && h->app->desktop_mode && all_can_trash) {
				std::string msg = (h->paths.size() == 1)
					? ("Move \"" + fs::path(h->paths[0]).filename().string() + "\" to Trash?")
					: ("Move " + std::to_string(h->paths.size()) + " selected items to Trash?");
				GtkWidget* dlg = gtk_message_dialog_new(
					GTK_WINDOW(h->app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
					"%s", msg.c_str()
				);
				gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Move to Trash", GTK_RESPONSE_ACCEPT, nullptr);
				gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
				gint res = gtk_dialog_run(GTK_DIALOG(dlg));
				gtk_widget_destroy(dlg);
				if (res != GTK_RESPONSE_ACCEPT) return G_SOURCE_REMOVE;
			}
			perform_delete_paths(h->app, h->paths, false);
			if (h->app && h->app->desktop_mode) apply_desktop_icon_alignment(h->app, h->app->desktop_align);
			return G_SOURCE_REMOVE;
		}, dt);
		return;
	}

	std::error_code ec;
	if (!fs::exists(dest_dir, ec) || !fs::is_directory(dest_dir, ec)) return;
	app->transfer_mgr.enqueue(GTK_WINDOW(app->window), sources, dest_dir, !is_copy);
}

static void on_view_drag_data_get(GtkWidget*, GdkDragContext*, GtkSelectionData* sel_data, guint, guint, gpointer user_data) {
	auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(user_data);
	auto paths = get_selected_paths(pair->second);
	if (paths.empty()) return;

	std::vector<gchar*> uri_vec;
	for (const auto& p : paths) {
		if (p.rfind("trash://", 0) == 0 || p.rfind("unmounted://", 0) == 0 || archive_vfs::is_archive_uri(p)) {
			uri_vec.push_back(g_strdup(p.c_str()));
		} else {
			gchar* u = g_filename_to_uri(p.c_str(), nullptr, nullptr);
			if (u) uri_vec.push_back(u);
		}
	}
	uri_vec.push_back(nullptr);

	gtk_selection_data_set_uris(sel_data, uri_vec.data());
	for (gchar* u : uri_vec) g_free(u);
}

static void handle_view_uri_drop(std::pair<AppState*, TabContext*>* pair, GtkTreePath* tp, GdkDragContext* ctx, GtkSelectionData* sel_data, guint time) {
	if (!ctx || gdk_drag_context_get_selected_action(ctx) == static_cast<GdkDragAction>(0)) { if (tp) gtk_tree_path_free(tp); gtk_drag_finish(ctx, FALSE, FALSE, time); return; }
	gchar** uris = gtk_selection_data_get_uris(sel_data);
	if (!uris) { if (tp) gtk_tree_path_free(tp); gtk_drag_finish(ctx, FALSE, FALSE, time); return; }
	if (archive_vfs::is_archive_uri(pair->second->current_path)) {
		if (tp) gtk_tree_path_free(tp);
		std::vector<std::string> local_srcs;
		for (int i = 0; uris[i] != nullptr; ++i)
			if (gchar* lp = g_filename_from_uri(uris[i], nullptr, nullptr)) { local_srcs.emplace_back(lp); g_free(lp); }
		g_strfreev(uris);
		auto [af, _] = archive_vfs::split_archive_uri(pair->second->current_path);
		if (!local_srcs.empty() && archive_vfs::is_writable_archive(af)) {
			add_files_to_archive_async(pair->first, pair->second->current_path, std::move(local_srcs));
			gtk_drag_finish(ctx, TRUE, FALSE, time);
		} else gtk_drag_finish(ctx, FALSE, FALSE, time);
		return;
	}
	std::string target_dir = pair->second->current_path;
	if (tp) {
		GtkTreeIter iter;
		if (gtk_tree_model_get_iter(GTK_TREE_MODEL(pair->second->store), &iter, tp)) {
			gchar* fp = nullptr; gboolean is_dir = FALSE;
			gtk_tree_model_get(GTK_TREE_MODEL(pair->second->store), &iter, COL_PATH, &fp, COL_IS_DIR, &is_dir, -1);
			if (is_dir && fp) {
				std::string fps(fp);
				if (fps.rfind("unmounted://", 0) == 0 || (pair->first->desktop_mode && fps == "/")) {
					g_free(fp); gtk_tree_path_free(tp); g_strfreev(uris); gtk_drag_finish(ctx, FALSE, FALSE, time); return;
				}
				target_dir = fps;
			}
			g_free(fp);
		}
		gtk_tree_path_free(tp);
	}
	for (int i = 0; uris[i] != nullptr; ++i) {
		if (gchar* lp = g_filename_from_uri(uris[i], nullptr, nullptr)) {
			std::string sp(lp); g_free(lp);
			if (sp == target_dir || target_dir.rfind(sp + "/", 0) == 0 || fs::path(sp).parent_path().string() == target_dir) {
				g_strfreev(uris); gtk_drag_finish(ctx, FALSE, FALSE, time); return;
			}
		}
	}
	transfer_uris_to_target(pair->first, uris, target_dir, gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
	g_strfreev(uris);
	gtk_drag_finish(ctx, TRUE, FALSE, time);
}

static void on_icon_drag_data_received(GtkWidget* widget, GdkDragContext* ctx, gint x, gint y, GtkSelectionData* sel_data, guint, guint time, gpointer user_data) {
	handle_view_uri_drop(static_cast<std::pair<AppState*, TabContext*>*>(user_data), gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(widget), x, y), ctx, sel_data, time);
}

static void on_tree_drag_data_received(GtkWidget* widget, GdkDragContext* ctx, gint x, gint y, GtkSelectionData* sel_data, guint, guint time, gpointer user_data) {
	GtkTreePath* tp = nullptr;
	int bx = 0, by = 0;
	gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(widget), x, y, &bx, &by);
	if (by >= 0) gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), bx, by, &tp, nullptr, nullptr, nullptr);
	handle_view_uri_drop(static_cast<std::pair<AppState*, TabContext*>*>(user_data), tp, ctx, sel_data, time);
}

static void apply_tab_click_mode(AppState* app, TabContext* tab) {
	if (!app || !tab) return;
	bool sc = app->config.single_click_to_open;
	for (GtkWidget* iv : {tab->icon_view, tab->compact_view}) {
		if (!iv) continue;
		gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(iv), sc);
		const char* rkey = (iv == tab->icon_view) ? "iv_txt" : "cv_txt";
		if (auto* tr = static_cast<GtkCellRenderer*>(g_object_get_data(G_OBJECT(iv), rkey))) {
			g_object_set(tr, "underline", PANGO_UNDERLINE_NONE, nullptr);
		}
		g_object_set_data(G_OBJECT(iv), "hover_row_idx", GINT_TO_POINTER(-1));
	}
	if (tab->tree_view) {
		gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(tab->tree_view), sc);
		gtk_tree_view_set_hover_selection(GTK_TREE_VIEW(tab->tree_view), FALSE);
		g_object_set_data(G_OBJECT(tab->tree_view), "hover_row_idx", GINT_TO_POINTER(-1));
		gtk_widget_queue_draw(tab->tree_view);
	}
}

static GtkWidget* create_tab_header() {
	return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
}

static DebouncedDiskFile& desktop_prefs_disk_file() { static DebouncedDiskFile f; return f; }
static void save_desktop_prefs(AppState* app) {
	if (!app || ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	out << "wallpaper=" << app->desktop_wallpaper << "\n"
	    << "wp_mode=" << app->desktop_wp_mode << "\n"
	    << "bg_color=" << app->desktop_bg_color << "\n"
	    << "align=" << app->desktop_align << "\n"
	    << "theme=" << app->desktop_theme << "\n"
	    << "prefer_dark=" << (app->desktop_prefer_dark ? "true" : "false") << "\n"
	    << "overlay_scrollbars=" << (app->desktop_overlay_scrollbars ? "true" : "false") << "\n";
	if (!app->desktop_cursor_theme.empty()) out << "cursor_theme=" << app->desktop_cursor_theme << "\n";
	if (!app->desktop_ob_theme.empty()) out << "openbox_theme=" << app->desktop_ob_theme << "\n";
	if (!app->desktop_gtk_theme.empty()) out << "gtk_theme=" << app->desktop_gtk_theme << "\n";
	if (!app->desktop_icon_theme.empty()) out << "icon_theme=" << app->desktop_icon_theme << "\n";
	out << "show_computer=" << (app->desktop_show_computer ? "true" : "false") << "\n"
	    << "show_user=" << (app->desktop_show_user ? "true" : "false") << "\n"
	    << "show_trash=" << (app->desktop_show_trash ? "true" : "false") << "\n"
	    << "show_mounted=" << (app->desktop_show_mounted ? "true" : "false") << "\n"
	    << "show_unmounted=" << (app->desktop_show_unmounted ? "true" : "false") << "\n";
	out << "service_libunity=" << (app->service_libunity ? "true" : "false") << "\n"
	    << "service_window_snap=" << (app->service_window_snap ? "true" : "false") << "\n"
	    << "service_window_snap_keys=" << (app->service_window_snap_keys ? "true" : "false") << "\n"
	    << "service_folder_colors=" << (app->service_folder_colors ? "true" : "false") << "\n";
	out << "service_clipboard=" << (app->service_clipboard ? "true" : "false") << "\n"
	    << "service_equalizer=" << (app->service_equalizer ? "true" : "false") << "\n"
	    << "service_media_preview=" << (app->service_media_preview ? "true" : "false") << "\n"
	    << "preview_album_art=" << (app->preview_album_art ? "true" : "false") << "\n"
	    << "service_media_backend=" << app->service_media_backend << "\n"
	    << "service_media_keys=" << (app->service_media_keys ? "true" : "false") << "\n"
	    << "service_filemanager1=" << (app->service_filemanager1 ? "true" : "false") << "\n"
	    << "service_window_manager=" << app->service_window_manager << "\n"
	    << "service_task_manager=" << app->service_task_manager << "\n"
	    << "service_task_manager_cmd=" << app->service_task_manager_cmd << "\n"
	    << "service_sysmon_monitors=" << (app->service_sysmon_monitors ? "true" : "false") << "\n"
	    << "service_compositor=" << (app->service_compositor ? "true" : "false") << "\n"
	    << "service_compositor_backend=" << app->service_compositor_backend << "\n"
	    << "service_compositor_preset=" << app->service_compositor_preset << "\n"
	    << "service_compositor_cmd=" << app->service_compositor_cmd << "\n"
	    << "service_network=" << (app->service_network ? "true" : "false") << "\n"
	    << "service_thunarx=" << (app->service_thunarx ? "true" : "false") << "\n"
	    << "service_spotlight=" << (app->service_spotlight ? "true" : "false") << "\n"
	    << "service_startmenu=" << (app->service_startmenu ? "true" : "false") << "\n"
	    << "service_sm_notes=" << (app->service_sm_notes ? "true" : "false") << "\n"
	    << "service_sm_calc=" << (app->service_sm_calc ? "true" : "false") << "\n"
	    << "service_sm_alarm=" << (app->service_sm_alarm ? "true" : "false") << "\n"
	    << "service_sm_alarm_actions=" << (app->service_sm_alarm_actions ? "true" : "false") << "\n"
	    << "service_sm_timer=" << (app->service_sm_timer ? "true" : "false") << "\n"
	    << "service_sm_android=" << (app->service_sm_android ? "true" : "false") << "\n"
	    << "service_sm_web=" << (app->service_sm_web ? "true" : "false") << "\n"
	    << "service_sm_web_engine=" << app->service_sm_web_engine << "\n"
	    << "service_sm_worldclock=" << (app->service_sm_worldclock ? "true" : "false") << "\n"
	    << "service_sm_translator=" << (app->service_sm_translator ? "true" : "false") << "\n"
	    << "our_desktop_polkit=" << (app->our_desktop_polkit ? "true" : "false") << "\n"
	    << "service_spotlight_source=" << app->service_spotlight_source << "\n"
	    << "service_spotlight_custom_url=" << app->service_spotlight_custom_url << "\n"
	    << "service_spotlight_custom_url2=" << app->service_spotlight_custom_url2 << "\n"
	    << "service_spotlight_cache_max=" << app->service_spotlight_cache_max << "\n"
	    << "spotlight_last_change_ts=" << app->spotlight_last_change_ts << "\n"
	    << "bluetooth_enabled=" << (app->bluetooth_enabled ? "true" : "false") << "\n";
	if (!app->desktop_output.empty()) out << "display_output=" << app->desktop_output << "\n";
	if (!app->desktop_res_mode.empty()) out << "display_mode=" << app->desktop_res_mode << "\n";
	if (app->desktop_dpi >= 48.0 && app->desktop_dpi <= 480.0) out << "display_dpi=" << app->desktop_dpi << "\n";
	out << "icon_size=" << app->config.icon_size << "\n";
	desktop_prefs_disk_file().queue(ThunarConfig::get_ini_path().parent_path() / "desktop.ini", out.str());
	desktop_prefs_disk_file().flush_now();
}

void load_desktop_prefs(AppState* app) {
	if (!app) return;
	fs::path cfg = ThunarConfig::get_ini_path().parent_path() / "desktop.ini";
	std::ifstream in(cfg);
	std::string line;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		if (line.rfind("wallpaper=", 0) == 0 && app->desktop_wallpaper.empty()) {
			app->desktop_wallpaper = line.substr(10);
		} else if (line.rfind("wp_mode=", 0) == 0) {
			std::string wm = line.substr(8);
			if (wm == "spotlight") { app->service_spotlight = true; }
			else if (wm == "center" || wm == "stretch" || wm == "fit" || wm == "color" || wm == "none") app->desktop_wp_mode = wm;
		} else if (line.rfind("bg_color=", 0) == 0 && !line.substr(9).empty()) {
			app->desktop_bg_color = line.substr(9);
		} else if (line.rfind("align=", 0) == 0) {
			std::string al = line.substr(6);
			if (al == "left" || al == "top" || al == "right") app->desktop_align = al;
		} else if (line.rfind("cursor_theme=", 0) == 0) {
			app->desktop_cursor_theme = line.substr(13);
		} else if (line.rfind("openbox_theme=", 0) == 0) {
			app->desktop_ob_theme = line.substr(14);
		} else if (line.rfind("gtk_theme=", 0) == 0) {
			app->desktop_gtk_theme = line.substr(10);
		} else if (line.rfind("icon_theme=", 0) == 0) {
			app->desktop_icon_theme = line.substr(11);
		} else if (line.rfind("theme=", 0) == 0) {
			std::string th = line.substr(6);
			if (th == "win7" || th == "win7_dark" || th == "system") app->desktop_theme = th;
		} else if (line.rfind("prefer_dark=", 0) == 0) {
			app->desktop_prefer_dark = (line.substr(12) == "true");
		} else if (line.rfind("overlay_scrollbars=", 0) == 0) {
			app->desktop_overlay_scrollbars = (line.substr(19) == "true");
		} else if (line.rfind("show_computer=", 0) == 0) {
			app->desktop_show_computer = (line.substr(14) == "true");
		} else if (line.rfind("show_user=", 0) == 0) {
			app->desktop_show_user = (line.substr(10) == "true");
		} else if (line.rfind("show_trash=", 0) == 0) {
			app->desktop_show_trash = (line.substr(11) == "true");
		} else if (line.rfind("show_mounted=", 0) == 0) {
			app->desktop_show_mounted = (line.substr(13) == "true");
		} else if (line.rfind("show_unmounted=", 0) == 0) {
			app->desktop_show_unmounted = (line.substr(15) == "true");
		} else if (line.rfind("service_libunity=", 0) == 0) {
			app->service_libunity = (line.substr(17) == "true");
		} else if (line.rfind("service_window_snap=", 0) == 0) {
			app->service_window_snap = (line.substr(20) == "true");
		} else if (line.rfind("service_window_snap_keys=", 0) == 0) {
			app->service_window_snap_keys = (line.substr(25) == "true");
		} else if (line.rfind("service_folder_colors=", 0) == 0) {
			app->service_folder_colors = (line.substr(22) == "true");
		} else if (line.rfind("service_clipboard=", 0) == 0) {
			app->service_clipboard = (line.substr(18) == "true");
		} else if (line.rfind("service_equalizer=", 0) == 0) {
			app->service_equalizer = (line.substr(18) == "true");
		} else if (line.rfind("service_media_preview=", 0) == 0) {
			app->service_media_preview = (line.substr(22) == "true");
		} else if (line.rfind("preview_album_art=", 0) == 0) {
			app->preview_album_art = (line.substr(18) == "true");
		} else if (line.rfind("service_media_backend=", 0) == 0) {
			std::string b = line.substr(22); if (b == "mpv" || b == "vlc") app->service_media_backend = b;
		} else if (line.rfind("service_media_keys=", 0) == 0) {
			app->service_media_keys = (line.substr(19) == "true");
		} else if (line.rfind("service_filemanager1=", 0) == 0) {
			app->service_filemanager1 = (line.substr(21) == "true");
		} else if (line.rfind("service_window_manager=", 0) == 0) {
			std::string wm = line.substr(23);
			if (wm == "auto" || wm == "openbox" || wm == "icewm" || wm == "fluxbox") app->service_window_manager = wm;
		} else if (line.rfind("service_task_manager=", 0) == 0) {
			app->service_task_manager = line.substr(21);
		} else if (line.rfind("service_task_manager_cmd=", 0) == 0) {
			app->service_task_manager_cmd = line.substr(25);
		} else if (line.rfind("service_sysmon_monitors=", 0) == 0) {
			app->service_sysmon_monitors = (line.substr(24) == "true");
		} else if (line.rfind("service_compositor=", 0) == 0) {
			app->service_compositor = (line.substr(19) == "true");
		} else if (line.rfind("service_compositor_backend=", 0) == 0) {
			app->service_compositor_backend = line.substr(27);
		} else if (line.rfind("service_compositor_preset=", 0) == 0) {
			app->service_compositor_preset = line.substr(26);
		} else if (line.rfind("service_compositor_cmd=", 0) == 0) {
			app->service_compositor_cmd = line.substr(23);
		} else if (line.rfind("service_network=", 0) == 0) {
			app->service_network = (line.substr(16) == "true");
		} else if (line.rfind("service_thunarx=", 0) == 0) {
			app->service_thunarx = (line.substr(16) == "true");
		} else if (line.rfind("service_spotlight=", 0) == 0) {
			app->service_spotlight = (line.substr(18) == "true");
		} else if (line.rfind("service_startmenu=", 0) == 0) { app->service_startmenu = (line.substr(18) == "true");
		} else if (line.rfind("service_sm_notes=", 0) == 0) { app->service_sm_notes = (line.substr(17) == "true");
		} else if (line.rfind("service_sm_calc=", 0) == 0) { app->service_sm_calc = (line.substr(16) == "true");
		} else if (line.rfind("service_sm_alarm=", 0) == 0) { app->service_sm_alarm = (line.substr(17) == "true");
		} else if (line.rfind("service_sm_alarm_actions=", 0) == 0) { app->service_sm_alarm_actions = (line.substr(25) == "true");
		} else if (line.rfind("service_sm_timer=", 0) == 0) { app->service_sm_timer = (line.substr(17) == "true");
		} else if (line.rfind("service_sm_android=", 0) == 0) { app->service_sm_android = (line.substr(19) == "true");
		} else if (line.rfind("service_sm_web=", 0) == 0) { app->service_sm_web = (line.substr(15) == "true");
		} else if (line.rfind("service_sm_web_engine=", 0) == 0) { std::string we = line.substr(22); if (!we.empty()) app->service_sm_web_engine = we;
		} else if (line.rfind("service_sm_worldclock=", 0) == 0) { app->service_sm_worldclock = (line.substr(22) == "true");
		} else if (line.rfind("service_sm_translator=", 0) == 0) { app->service_sm_translator = (line.substr(22) == "true");
		} else if (line.rfind("our_desktop_polkit=", 0) == 0) {
			app->our_desktop_polkit = (line.substr(19) == "true");
		} else if (line.rfind("service_spotlight_source=", 0) == 0) {
			std::string ss = line.substr(25);
			if (ss == "local" || ss == "bing" || ss == "spotlight" || ss == "custom" || ss == "custom1" || ss == "custom2" || ss == "mix") app->service_spotlight_source = ss;
			} else if (line.rfind("service_spotlight_custom_url2=", 0) == 0) {
				app->service_spotlight_custom_url2 = line.substr(30);
			} else if (line.rfind("service_spotlight_custom_url=", 0) == 0) {
				app->service_spotlight_custom_url = line.substr(29);
		} else if (line.rfind("spotlight_last_change_ts=", 0) == 0) {
			app->spotlight_last_change_ts = std::atoll(line.substr(25).c_str());
		} else if (line.rfind("service_spotlight_cache_max=", 0) == 0) {
			int mv = std::atoi(line.substr(28).c_str());
			if (mv >= 5 && mv <= 50) app->service_spotlight_cache_max = std::min(mv, 50);
		} else if (line.rfind("bluetooth_enabled=", 0) == 0) {
			app->bluetooth_enabled = (line.substr(18) == "true");
		} else if (line.rfind("display_output=", 0) == 0) {
			app->desktop_output = line.substr(15);
		} else if (line.rfind("display_mode=", 0) == 0) {
			app->desktop_res_mode = line.substr(13);
		} else if (line.rfind("icon_size=", 0) == 0) {
			int iv = std::atoi(line.substr(10).c_str());
			if (iv >= 24 && iv <= 256) app->config.icon_size = iv;
		} else if (line.rfind("display_dpi=", 0) == 0) {
			double dv = std::atof(line.substr(12).c_str());
			if (dv >= 48.0 && dv <= 480.0) app->desktop_dpi = dv;
		}
	}
}

void set_desktop_wallpaper_live(AppState* app, const std::string& img_path) {
	if (!app) return;
	app->desktop_wallpaper = img_path;
	if (app->desktop_wp_raw) { g_object_unref(app->desktop_wp_raw); app->desktop_wp_raw = nullptr; }
	if (app->desktop_wp_scaled) { g_object_unref(app->desktop_wp_scaled); app->desktop_wp_scaled = nullptr; }
	app->desktop_wp_w = 0;
	app->desktop_wp_h = 0;
	// Lazy-decoded and immediately released on draw in desktop_grid.hpp (avoids duplicate full-screen pixbuf in RSS)
	(void)img_path;
	save_desktop_prefs(app);
	if (g_win7_desk && g_win7_desk->fixed) gtk_widget_queue_draw(g_win7_desk->fixed);
	if (TabContext* tab = get_active_tab(app)) {
		if (tab->stack) gtk_widget_queue_draw(tab->stack);
	}
}

void set_desktop_bg_color_live(AppState* app, const std::string& hex_col) {
	if (!app) return;
	app->desktop_bg_color = hex_col;
	save_desktop_prefs(app);
	if (g_win7_desk && g_win7_desk->fixed) gtk_widget_queue_draw(g_win7_desk->fixed);
}

fs::path spotlight_prefs_ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "spotlight_prefs.ini";
}

std::unordered_map<std::string, char>& spotlight_prefs_map() {
	static std::unordered_map<std::string, char> m;
	static bool loaded = false;
	if (!loaded) {
		loaded = true;
		std::ifstream in(spotlight_prefs_ini_path());
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.size() >= 3 && (ln[0] == 'L' || ln[0] == 'D') && ln[1] == ' ')
				m[ln.substr(2)] = ln[0];
		}
	}
	return m;
}

char get_spotlight_pref(const std::string& path) {
	auto& m = spotlight_prefs_map();
	auto it = m.find(path);
	if (it != m.end()) return it->second;
	std::string fn = fs::path(path).filename().string();
	auto it2 = m.find(fn);
	return (it2 != m.end()) ? it2->second : 0;
}

void set_spotlight_pref(const std::string& path, char vote) {
	if (path.empty()) return;
	auto& m = spotlight_prefs_map();
	std::string fn = fs::path(path).filename().string();
	bool is_cache = (path.find("/thunar-cpp/spotlight/") != std::string::npos);
	if (vote == 0) { m.erase(path); if (is_cache) m.erase(fn); }
	else { m[path] = vote; if (is_cache && !fn.empty()) m[fn] = vote; }
	if (!ThunarConfig::safe_mode_ref()) {
		std::ostringstream out;
		out << "# Thunar++ Spotlight Wallpaper Preferences (L = Like, D = Dislike)\n";
		for (const auto& kv : m) out << kv.second << " " << kv.first << "\n";
		atomic_write_file(spotlight_prefs_ini_path(), out.str());
	}
}

std::string pick_random_spotlight_wallpaper(const std::string& exclude_path, const std::string& source = "local") {
	GdkRectangle mon = get_primary_monitor_rect(false);
	bool want_portrait = (mon.height > mon.width);
	std::vector<std::string> bing_pool, local_pool;
	std::error_code ec;
	fs::path cache_dir = fs::path(g_get_user_cache_dir()) / "thunar-cpp";
	fs::path bcache = cache_dir / "spotlight";
	if (fs::is_directory(bcache, ec)) {
		std::vector<std::string> all_c;
		for (const auto& de : fs::directory_iterator(bcache, ec)) {
			if (!de.is_regular_file(ec)) continue;
			std::string fp = de.path().string(), fn = de.path().filename().string();
			gint iw = 0, ih = 0;
			if (de.file_size(ec) <= 4096 || !gdk_pixbuf_get_file_info(fp.c_str(), &iw, &ih) || iw <= 0 || ih <= 0) {
				fs::remove(de.path(), ec);
				continue;
			}
			if (get_spotlight_pref(fp) == 'D') continue;
			all_c.push_back(fp);
			if ((source == "bing" && fn.rfind("bing_", 0) == 0) || (source == "spotlight" && fn.rfind("spot_", 0) == 0) || ((source == "custom" || source == "custom1") && fn.rfind("cust1_", 0) == 0) || (source == "custom2" && fn.rfind("cust2_", 0) == 0))
				bing_pool.push_back(fp);
		}
		if (bing_pool.empty()) bing_pool = std::move(all_c);
	}
	if (source == "local" || source == "mix" || bing_pool.empty()) {
		std::ifstream idx_in(cache_dir / "spotlight_local_index.txt");
		std::string ln;
		while (std::getline(idx_in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (!ln.empty() && get_spotlight_pref(ln) != 'D' && fs::is_regular_file(ln, ec))
				local_pool.push_back(std::move(ln));
		}
	}
	std::vector<std::string> raw_pool;
	if ((source == "bing" || source == "spotlight" || source == "custom" || source == "custom1" || source == "custom2") && !bing_pool.empty()) raw_pool = std::move(bing_pool);
	else if (source == "mix") {
		raw_pool = std::move(bing_pool);
		raw_pool.insert(raw_pool.end(), local_pool.begin(), local_pool.end());
	} else raw_pool = std::move(local_pool);
	if (raw_pool.empty()) return exclude_path;
	if (raw_pool.size() > 1 && !exclude_path.empty())
		raw_pool.erase(std::remove(raw_pool.begin(), raw_pool.end(), exclude_path), raw_pool.end());
	std::vector<std::string> pool;
	pool.reserve(raw_pool.size() * 2);
	for (const auto& item : raw_pool) {
		pool.push_back(item);
		if (get_spotlight_pref(item) == 'L') { pool.push_back(item); pool.push_back(item); }
	}
	std::vector<std::string> hd_matched;
	hd_matched.reserve(pool.size());
	for (const auto& cand : pool) {
		gint iw = 0, ih = 0;
		if (!gdk_pixbuf_get_file_info(cand.c_str(), &iw, &ih) || iw <= 0 || ih <= 0) continue;
		bool is_square = (std::abs(iw - ih) * 10 <= std::max(iw, ih));
		bool orient_ok = want_portrait ? (ih > iw && ih >= 1280) : (iw > ih && iw >= 1280);
		if (!is_square && orient_ok) {
			hd_matched.push_back(cand);
		} else if (cand.find("/thunar-cpp/spotlight/") != std::string::npos) {
			fs::remove(cand, ec);
		}
	}
	size_t base_idx = static_cast<size_t>(g_get_real_time() ^ getpid());
	if (!hd_matched.empty()) return hd_matched[base_idx % hd_matched.size()];
	return pool[base_idx % pool.size()];
}

void spotlight_push_and_apply(AppState* app, const std::string& wp, bool show_osd = true) {
	if (!app || wp.empty()) return;
	if (app->spotlight_hist_idx >= 0 && app->spotlight_hist_idx + 1 < static_cast<int>(app->spotlight_history.size()))
		app->spotlight_history.resize(app->spotlight_hist_idx + 1);
	if (app->spotlight_history.empty() || app->spotlight_history.back() != wp) {
		if (app->spotlight_history.size() >= 30) app->spotlight_history.erase(app->spotlight_history.begin());
		app->spotlight_history.push_back(wp);
	}
	app->spotlight_hist_idx = static_cast<int>(app->spotlight_history.size()) - 1;
	app->spotlight_last_change_ts = static_cast<long long>(std::time(nullptr));
	set_desktop_wallpaper_live(app, wp);
	if (show_osd) show_desktop_osd(app, "Spotlight: " + fs::path(wp).filename().string());
}

void spotlight_prev_wallpaper(AppState* app) {
	if (!app) return;
	std::error_code ec;
	while (app->spotlight_hist_idx > 0) {
		app->spotlight_hist_idx--;
		const std::string& wp = app->spotlight_history[app->spotlight_hist_idx];
		if (fs::is_regular_file(wp, ec)) {
			set_desktop_wallpaper_live(app, wp);
			show_desktop_osd(app, "Spotlight: " + fs::path(wp).filename().string());
			return;
		}
	}
}

static std::string build_spotlight_fetch_cmd(const std::string& src, int cache_max, const std::string& custom_url = "", const std::string& custom_url2 = "") {
	GdkRectangle mon = get_primary_monitor_rect(false);
	bool want_uhd = (mon.width > 1920 || mon.height > 1200);
	bool want_port = (mon.height > mon.width);
	std::string sp_res = want_port ? "1080x1920" : (want_uhd ? "3840x2160" : "1920x1080");
	std::string sp_fb = want_port ? "1080x1920" : "1920x1080";
	std::string prefs_q = shell_quote_arg(spotlight_prefs_ini_path().string());
	std::string skip_chk = "PREFS=" + prefs_q + R"SH(; is_disliked() { [ -f "$PREFS" ] && grep -Fqx "D $1" "$PREFS"; }; )SH";
	std::string keep = std::to_string(std::clamp(cache_max, 5, 50) + 1);
	std::string bg_host = "https://bing.com";
	std::string bg_uhd = want_uhd ? "1" : "0";
	std::string bg = skip_chk + "WANT_UHD=" + bg_uhd + R"SH(; CACHE="$HOME/.cache/thunar-cpp/spotlight"; mkdir -p "$CACHE"; j1=$(curl -fsSL -A "Mozilla/5.0" --max-time 8 ")SH" + bg_host + R"SH(/HPImageArchive.aspx?format=js&idx=0&n=8&mkt=en-IN" 2>/dev/null || wget -qO- -T 8 ")SH" + bg_host + R"SH(/HPImageArchive.aspx?format=js&idx=0&n=8&mkt=en-IN" 2>/dev/null); j2=$(curl -fsSL -A "Mozilla/5.0" --max-time 8 ")SH" + bg_host + R"SH(/HPImageArchive.aspx?format=js&idx=8&n=8&mkt=en-IN" 2>/dev/null || wget -qO- -T 8 ")SH" + bg_host + R"SH(/HPImageArchive.aspx?format=js&idx=8&n=8&mkt=en-IN" 2>/dev/null); pairs=$(printf "%s\n%s" "$j1" "$j2" | grep -o '"url":"[^"]*"[^}]*"hsh":"[^"]*"' | sed -E 's/.*"url":"([^"]*)".*"hsh":"([^"]*)".*/\2|\1/'); for item in $(printf "%s\n" "$pairs" | shuf); do h="${item%%|*}"; u="${item#*|}"; out="$CACHE/bing_${h}.jpg"; [ -n "$h" ] && [ ! -s "$out" ] && ! is_disliked "bing_${h}.jpg" || continue; dl_u="$u"; [ "$WANT_UHD" = "1" ] && dl_u=$(printf "%s" "$u" | sed 's/_1920x1080\.jpg/_UHD.jpg/'); if (curl -fsSL -A "Mozilla/5.0" --max-time 12 ")SH" + bg_host + R"SH($dl_u" -o "$out.tmp" 2>/dev/null || wget -q -T 12 ")SH" + bg_host + R"SH($dl_u" -O "$out.tmp" 2>/dev/null || curl -fsSL -A "Mozilla/5.0" --max-time 12 ")SH" + bg_host + R"SH($u" -o "$out.tmp" 2>/dev/null) && [ -s "$out.tmp" ]; then mv -f "$out.tmp" "$out"; break; else rm -f "$out.tmp"; fi; done; ls -1t "$CACHE"/*.jpg "$CACHE"/*.png 2>/dev/null | tail -n +)SH" + keep + R"SH( | xargs -r rm -f)SH";
	auto mk_custom = [&](const std::string& url, const char* pfx) {
		return skip_chk + "CACHE=\"$HOME/.cache/thunar-cpp/spotlight\"; mkdir -p \"$CACHE\"; URL=" + shell_quote_arg(url) + "; PFX=" + std::string(pfx) + R"SH(; CT=$(curl -fsSL -L -A "Mozilla/5.0" -r 0-0 -o /dev/null -w "%{content_type}" --max-time 8 "$URL" 2>/dev/null || true); if printf "%s" "$CT" | grep -qi "^image/"; then H=$(printf "%s" "$URL" | md5sum | cut -d" " -f1); OUT="$CACHE/${PFX}_${H}.jpg"; { [ -s "$OUT" ] || is_disliked "${PFX}_${H}.jpg"; } && exit 0; if (curl -fsSL -L -A "Mozilla/5.0" --max-time 15 "$URL" -o "$OUT.tmp" 2>/dev/null || wget -q -T 15 "$URL" -O "$OUT.tmp" 2>/dev/null) && [ -s "$OUT.tmp" ]; then mv -f "$OUT.tmp" "$OUT"; else rm -f "$OUT.tmp"; fi; else BODY=$(curl -fsSL -L -A "Mozilla/5.0" --max-time 10 "$URL" 2>/dev/null || wget -qO- -T 10 "$URL" 2>/dev/null); URLS=$(printf "%s" "$BODY" | sed 's#\\/#/#g' | grep -oE 'https?://[^"<> ]+\.(jpg|jpeg|png|webp)' | sort -u); for U in $(printf "%s\n" "$URLS" | shuf); do H=$(printf "%s" "$U" | md5sum | cut -d" " -f1); OUT="$CACHE/${PFX}_${H}.jpg"; { [ -s "$OUT" ] || is_disliked "${PFX}_${H}.jpg"; } && continue; if (curl -fsSL -L -A "Mozilla/5.0" --max-time 14 "$U" -o "$OUT.tmp" 2>/dev/null || wget -q -T 14 "$U" -O "$OUT.tmp" 2>/dev/null) && [ -s "$OUT.tmp" ]; then if python3 -c 'import sys; from gi.repository import GdkPixbuf; f,w,h=GdkPixbuf.Pixbuf.get_file_info(sys.argv[1]); p=(sys.argv[2]=="1080x1920"); sys.exit(0 if (f and abs(w-h)*10>max(w,h) and ((h>w and h>=1280) if p else (w>h and w>=1280))) else 1)' "$OUT.tmp" "$SP_RES" 2>/dev/null; then mv -f "$OUT.tmp" "$OUT"; break; else rm -f "$OUT.tmp"; fi; else rm -f "$OUT.tmp"; fi; done; fi; ls -1t "$CACHE"/*.jpg "$CACHE"/*.png 2>/dev/null | tail -n +)SH" + keep + R"SH( | xargs -r rm -f)SH";
	};
	if ((src == "custom" || src == "custom1") && !custom_url.empty()) return mk_custom(custom_url, "cust1");
	if (src == "custom2" && !custom_url2.empty()) return mk_custom(custom_url2, "cust2");
	std::string sp_api = tpp_base64_decode("aHR0cHM6Ly9mZC5hcGkuaXJpcy5taWNyb3NvZnQuY29tL3Y0L2FwaS9zZWxlY3Rpb24/cGxhY2VtZW50PTg4MDAwODIwJmJjbnQ9NCZjb3VudHJ5PVVTJmxvY2FsZT1lbi1VUyZmbXQ9anNvbg==");
	std::string sp = skip_chk + "SP_RES=" + sp_res + "; SP_FB=" + sp_fb + R"SH(; CACHE="$HOME/.cache/thunar-cpp/spotlight"; mkdir -p "$CACHE"; sj=$(curl -fsSL -A "Mozilla/5.0" --max-time 10 ")SH" + sp_api + R"SH(" 2>/dev/null || wget -qO- -T 10 ")SH" + sp_api + R"SH(" 2>/dev/null); clean=$(printf "%s" "$sj" | sed 's#\\/#/#g; s#\\u0026#\&#g; s#\\"# "#g'); EXCL_RE='thumb|icon|logo|360x|768x|1080x1920|720x1280|portrait|mobile|vertical'; [ "$SP_RES" = "1080x1920" ] && EXCL_RE='thumb|icon|logo|360x|1920x1080|3840x2160|landscape'; urls=$(printf "%s" "$clean" | grep -oE "https://[^\" <>]+${SP_RES}[^\" <>]*\.jpg" | grep -viE "$EXCL_RE" | sort -u); [ -z "$urls" ] && urls=$(printf "%s" "$clean" | grep -oE "https://[^\" <>]+${SP_FB}[^\" <>]*\.jpg" | grep -viE "$EXCL_RE" | sort -u); [ -z "$urls" ] && urls=$(printf "%s" "$clean" | grep -oE 'https://[^" <>]+\.(jpg|jpeg)' | grep -viE "$EXCL_RE" | sort -u); for U in $(printf "%s\n" "$urls" | shuf); do H=$(printf "%s" "$U" | md5sum | cut -d" " -f1); OUT="$CACHE/spot_${H}.jpg"; { [ -s "$OUT" ] || is_disliked "spot_${H}.jpg"; } && continue; if (curl -fsSL -A "Mozilla/5.0" --max-time 14 "$U" -o "$OUT.tmp" 2>/dev/null || wget -q -T 14 "$U" -O "$OUT.tmp" 2>/dev/null) && [ -s "$OUT.tmp" ]; then mv -f "$OUT.tmp" "$OUT"; break; else rm -f "$OUT.tmp"; fi; done; ls -1t "$CACHE"/*.jpg "$CACHE"/*.png 2>/dev/null | tail -n +)SH" + keep + R"SH( | xargs -r rm -f)SH";
	if (src == "spotlight") return sp;
	if (src == "mix") {
		std::vector<std::string> cmds = {bg, sp};
		if (!custom_url.empty()) cmds.push_back(mk_custom(custom_url, "cust1"));
		if (!custom_url2.empty()) cmds.push_back(mk_custom(custom_url2, "cust2"));
		return cmds[static_cast<size_t>(g_get_monotonic_time()) % cmds.size()];
	}
	return bg;
}

static size_t count_cached_spotlight_for_source(const std::string& source) {
	std::error_code ec;
	fs::path bcache = fs::path(g_get_user_cache_dir()) / "thunar-cpp/spotlight";
	if (!fs::is_directory(bcache, ec)) return 0;
	size_t cnt = 0;
	for (const auto& de : fs::directory_iterator(bcache, ec)) {
		if (!de.is_regular_file(ec) || de.file_size(ec) <= 4096) continue;
		std::string fn = de.path().filename().string();
		if (source == "mix" || (source == "bing" && fn.rfind("bing_", 0) == 0) || (source == "spotlight" && fn.rfind("spot_", 0) == 0) ||
		    ((source == "custom" || source == "custom1") && fn.rfind("cust1_", 0) == 0) || (source == "custom2" && fn.rfind("cust2_", 0) == 0)) ++cnt;
	}
	return cnt;
}

void spotlight_next_wallpaper(AppState* app) {
	if (!app) return;
	std::error_code hec;
	while (app->spotlight_hist_idx >= 0 && app->spotlight_hist_idx + 1 < static_cast<int>(app->spotlight_history.size())) {
		app->spotlight_hist_idx++;
		const std::string& wp = app->spotlight_history[app->spotlight_hist_idx];
		if (fs::is_regular_file(wp, hec)) {
			set_desktop_wallpaper_live(app, wp);
			show_desktop_osd(app, "Spotlight: " + fs::path(wp).filename().string());
			return;
		}
	}
	if (!app->desktop_wallpaper.empty() && app->spotlight_history.empty()) {
		app->spotlight_history.push_back(app->desktop_wallpaper);
		app->spotlight_hist_idx = 0;
	}
	std::string src = app->service_spotlight_source;
	if (src == "bing" || src == "spotlight" || src == "custom" || src == "custom1" || src == "custom2" || src == "mix") {
		std::string cached_pick = pick_random_spotlight_wallpaper(app->desktop_wallpaper, src);
		if (!cached_pick.empty() && cached_pick != app->desktop_wallpaper && count_cached_spotlight_for_source(src) >= 2) {
			spotlight_push_and_apply(app, cached_pick, true);
			return;
		}
		show_desktop_osd(app, "Fetching Spotlight Wallpaper...");
		struct BingFetchRes { AppState* app; GtkWidget* win; std::string src; };
		auto* res = new BingFetchRes{app, app->window, src};
		if (res->win) g_object_add_weak_pointer(G_OBJECT(res->win), reinterpret_cast<gpointer*>(&res->win));
		int cache_max = app->service_spotlight_cache_max;
		std::string cust_url = app->service_spotlight_custom_url, cust_url2 = app->service_spotlight_custom_url2;
		std::thread([res, cache_max, cust_url, cust_url2]() {
			std::string bcmd = build_spotlight_fetch_cmd(res->src, cache_max, cust_url, cust_url2);
			g_spawn_command_line_sync(("/bin/sh -c " + shell_quote_arg(bcmd)).c_str(), nullptr, nullptr, nullptr, nullptr);
			g_idle_add(+[](gpointer d) -> gboolean {
				std::unique_ptr<BingFetchRes> h(static_cast<BingFetchRes*>(d));
				if (h->win) {
					g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
					if (h->app && h->app->window == h->win) {
						std::string nw = pick_random_spotlight_wallpaper(h->app->desktop_wallpaper, h->src);
						spotlight_push_and_apply(h->app, nw, true);
					}
				}
				return G_SOURCE_REMOVE;
			}, res);
		}).detach();
	} else {
		std::string nw = pick_random_spotlight_wallpaper(app->desktop_wallpaper, src);
		spotlight_push_and_apply(app, nw, true);
	}
}

void set_desktop_wallpaper_mode_live(AppState* app, const std::string& mode) {
	if (!app) return;
	if (mode == "spotlight") {
		app->service_spotlight = true;
		if (app->desktop_wp_mode == "color" || app->desktop_wp_mode == "none" || app->desktop_wp_mode == "spotlight")
			app->desktop_wp_mode = "stretch";
	} else {
		app->desktop_wp_mode = mode;
	}
	app->desktop_wp_w = 0;
	app->desktop_wp_h = 0;
	save_desktop_prefs(app);
	if (g_win7_desk && g_win7_desk->fixed) gtk_widget_queue_draw(g_win7_desk->fixed);
	if (TabContext* tab = get_active_tab(app)) {
		if (tab->stack) gtk_widget_queue_draw(tab->stack);
	}
}
void apply_desktop_icon_alignment(AppState* app, const std::string& align) {
	if (!app) return;
	app->desktop_align = align;
	save_desktop_prefs(app);
	if (g_win7_desk) {
		g_win7_desk->reposition_all_widgets();
	}
}

void create_new_tab(AppState* app, const std::string& path) {
	create_new_tab_in_notebook(app, get_current_notebook(app), path);
}

void create_new_tab_in_notebook(AppState* app, GtkNotebook* target_nb, const std::string& path) {
	auto render_cut_pix = [](GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, int col) {
		GdkPixbuf* pb = nullptr;
		if (g_cut_paths_set.empty()) {
			gtk_tree_model_get(m, it, col, &pb, -1);
			g_object_set(r, "pixbuf", pb, nullptr);
			if (pb) g_object_unref(pb);
			return;
		}
		gchar* fp = nullptr;
		gtk_tree_model_get(m, it, col, &pb, COL_PATH, &fp, -1);
		bool is_cut = (fp && g_cut_paths_set.count(fp) > 0);
		auto* a = static_cast<AppState*>(g_object_get_data(G_OBJECT(r), "app_ptr"));
		g_object_set(r, "pixbuf", is_cut ? get_faded_pixbuf(a, pb) : pb, nullptr);
		if (pb) g_object_unref(pb);
		g_free(fp);
	};
	auto* tab = new TabContext();
	tab->id = app->next_tab_id++;
	app->tabs_by_id[tab->id] = tab;
	tab->store = create_file_list_store();

	tab->icon_view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(tab->store));
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(tab->icon_view), GTK_SELECTION_MULTIPLE);
	{
		int iw = std::max(72, app->config.icon_size + 44);
		GtkCellRenderer* iv_pix = gtk_cell_renderer_pixbuf_new();
		g_object_set_data(G_OBJECT(iv_pix), "app_ptr", app);
		gtk_cell_renderer_set_fixed_size(iv_pix, app->config.icon_size, app->config.icon_size);
		gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(tab->icon_view), iv_pix, FALSE);
		gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(tab->icon_view), iv_pix,
			+[](GtkCellLayout*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer d) {
				reinterpret_cast<void(*)(GtkCellRenderer*, GtkTreeModel*, GtkTreeIter*, int)>(d)(r, m, it, COL_PIXBUF);
			}, reinterpret_cast<gpointer>(+render_cut_pix), nullptr);
		GtkCellRenderer* iv_txt = gtk_cell_renderer_text_new();
		g_object_set(iv_txt, "wrap-mode", PANGO_WRAP_WORD_CHAR, "wrap-width", iw, "alignment", PANGO_ALIGN_CENTER, "xalign", 0.5f, "yalign", 0.0f, nullptr);
		gtk_cell_renderer_set_fixed_size(iv_txt, iw, 76);
		gtk_cell_layout_pack_end(GTK_CELL_LAYOUT(tab->icon_view), iv_txt, FALSE);
		gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(tab->icon_view), iv_txt, "text", COL_ICON_NAME, nullptr);
		g_object_set_data(G_OBJECT(tab->icon_view), "iv_pix", iv_pix);
		g_object_set_data(G_OBJECT(tab->icon_view), "iv_txt", iv_txt);
		gtk_icon_view_set_item_width(GTK_ICON_VIEW(tab->icon_view), iw);
	}
	gtk_icon_view_set_tooltip_column(GTK_ICON_VIEW(tab->icon_view), COL_NAME);
	gtk_icon_view_set_item_padding(GTK_ICON_VIEW(tab->icon_view), 2);
	gtk_icon_view_set_row_spacing(GTK_ICON_VIEW(tab->icon_view), 5);
	gtk_icon_view_set_column_spacing(GTK_ICON_VIEW(tab->icon_view), 5);
	gtk_icon_view_set_margin(GTK_ICON_VIEW(tab->icon_view), 10);

	tab->icon_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(tab->icon_scroll), tab->icon_view);

	tab->tree_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(tab->store));
	gtk_tree_view_set_headers_clickable(GTK_TREE_VIEW(tab->tree_view), TRUE);

	GtkTreeViewColumn* name_col = gtk_tree_view_column_new();
	gtk_tree_view_column_set_title(name_col, "Name");
	gtk_tree_view_column_set_expand(name_col, TRUE);
	gtk_tree_view_column_set_resizable(name_col, TRUE);
	gtk_tree_view_column_set_clickable(name_col, TRUE);
	GtkCellRenderer* pix_renderer = gtk_cell_renderer_pixbuf_new();
	g_object_set_data(G_OBJECT(pix_renderer), "app_ptr", app);
	GtkCellRenderer* text_renderer = gtk_cell_renderer_text_new();
	g_object_set(text_renderer, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
	gtk_tree_view_column_pack_start(name_col, pix_renderer, FALSE);
	gtk_tree_view_column_set_cell_data_func(name_col, pix_renderer,
		+[](GtkTreeViewColumn*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer d) {
			reinterpret_cast<void(*)(GtkCellRenderer*, GtkTreeModel*, GtkTreeIter*, int)>(d)(r, m, it, COL_SMALL_PIXBUF);
		}, reinterpret_cast<gpointer>(+render_cut_pix), nullptr);
	gtk_tree_view_column_pack_start(name_col, text_renderer, TRUE);
	gtk_tree_view_column_set_cell_data_func(name_col, text_renderer,
		+[](GtkTreeViewColumn*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer) {
			gchar* nm = nullptr;
			if (g_cut_paths_set.empty()) {
				gtk_tree_model_get(m, it, COL_NAME, &nm, -1);
				g_object_set(r, "text", nm ? nm : "", "sensitive", TRUE, nullptr);
				g_free(nm);
				return;
			}
			gchar* fp = nullptr;
			gtk_tree_model_get(m, it, COL_NAME, &nm, COL_PATH, &fp, -1);
			bool is_cut = (fp && g_cut_paths_set.count(fp) > 0);
			g_object_set(r, "text", nm ? nm : "", "sensitive", !is_cut, nullptr);
			g_free(nm); g_free(fp);
		}, nullptr, nullptr);
	gtk_tree_view_column_set_sizing(name_col, GTK_TREE_VIEW_COLUMN_FIXED);
	gtk_tree_view_column_set_fixed_width(name_col, app->config.col_w_name);
	gtk_tree_view_column_set_min_width(name_col, 120);
	gtk_tree_view_append_column(GTK_TREE_VIEW(tab->tree_view), name_col);
	tab->col_name = name_col;

	auto make_detail_col = [&](const char* title, int model_col, int width, int min_w, bool sortable) -> GtkTreeViewColumn* {
		GtkCellRenderer* r = gtk_cell_renderer_text_new();
		g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
		GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(title, r, "text", model_col, nullptr);
		gtk_tree_view_column_set_cell_data_func(c, r,
			+[](GtkTreeViewColumn*, GtkCellRenderer* rend, GtkTreeModel* m, GtkTreeIter* it, gpointer) {
				if (g_cut_paths_set.empty()) { g_object_set(rend, "sensitive", TRUE, nullptr); return; }
				gchar* fp = nullptr;
				gtk_tree_model_get(m, it, COL_PATH, &fp, -1);
				bool is_cut = (fp && g_cut_paths_set.count(fp) > 0);
				g_object_set(rend, "sensitive", !is_cut, nullptr);
				g_free(fp);
			}, nullptr, nullptr);
		gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED);
		gtk_tree_view_column_set_fixed_width(c, width);
		gtk_tree_view_column_set_min_width(c, min_w);
		gtk_tree_view_column_set_resizable(c, TRUE);
		gtk_tree_view_column_set_clickable(c, sortable);
		gtk_tree_view_append_column(GTK_TREE_VIEW(tab->tree_view), c);
		return c;
	};

	GtkTreeViewColumn* size_col = make_detail_col("Size", COL_SIZE_STR, app->config.col_w_size, 50, true);
	tab->col_size = size_col;

	GtkTreeViewColumn* date_col = make_detail_col("Date Modified", COL_DATE_STR, app->config.col_w_date, 80, true);
	tab->col_date = date_col;

	auto connect_col_sort = [&](GtkTreeViewColumn* col, SortField field) {
		struct ColSortData { AppState* app; TabContext* tab; SortField field; };
		auto* csd = new ColSortData{app, tab, field};
		g_signal_connect_data(col, "clicked", G_CALLBACK((+[](GtkTreeViewColumn*, gpointer d) {
			auto* c = static_cast<ColSortData*>(d);
			if (c->app->sort_field == c->field) {
				c->app->sort_ascending = !c->app->sort_ascending;
			} else {
				c->app->sort_field = c->field;
				c->app->sort_ascending = true;
			}
			record_current_folder_pref(c->app, c->tab->current_path);
			populate_directory(c->app, c->tab, c->tab->current_path);
		})), csd, [](gpointer d, GClosure*) { delete static_cast<ColSortData*>(d); }, static_cast<GConnectFlags>(0));
	};
	auto make_extra_col = [&](const char* title, int model_col, int width, bool sortable = true) -> GtkTreeViewColumn* {
		return make_detail_col(title, model_col, width, 60, sortable);
	};

	tab->col_type = make_extra_col("Type", COL_TYPE_STR, app->config.col_w_type, true);
	tab->col_created = make_extra_col("Date Created", COL_CREATED_STR, app->config.col_w_created, true);
	tab->col_perms = make_extra_col("Permissions", COL_PERMS_STR, app->config.col_w_perms, true);
	tab->col_owner = make_extra_col("Owner", COL_OWNER_STR, app->config.col_w_owner, true);

	connect_col_sort(name_col, SortField::NAME);
	connect_col_sort(size_col, SortField::SIZE);
	connect_col_sort(date_col, SortField::MODIFIED);
	connect_col_sort(tab->col_created, SortField::CREATED);
	connect_col_sort(tab->col_type, SortField::TYPE);
	connect_col_sort(tab->col_perms, SortField::PERMS);
	connect_col_sort(tab->col_owner, SortField::OWNER);

	auto track_col_width = [&](GtkTreeViewColumn* col, int* cfg_w, const char* ini_key) {
		struct ColWidthCtx { AppState* app; int* dst; const char* key; };
		auto* cw = new ColWidthCtx{app, cfg_w, ini_key};
		g_signal_connect_data(col, "notify::width", G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer d) {
			auto* c = static_cast<ColWidthCtx*>(d);
			GtkTreeViewColumn* tc = GTK_TREE_VIEW_COLUMN(obj);
			if (!gtk_tree_view_column_get_visible(tc)) return;
			int w = gtk_tree_view_column_get_width(tc);
			if (w > 40 && *c->dst != w) {
				*c->dst = w;
				ThunarConfig::set_ini_int(c->key, w);
			}
		}), cw, [](gpointer d, GClosure*) { delete static_cast<ColWidthCtx*>(d); }, static_cast<GConnectFlags>(0));
	};
	track_col_width(tab->col_name, &app->config.col_w_name, "/misc-col-w-name");
	track_col_width(tab->col_size, &app->config.col_w_size, "/misc-col-w-size");
	track_col_width(tab->col_date, &app->config.col_w_date, "/misc-col-w-date");
	track_col_width(tab->col_type, &app->config.col_w_type, "/misc-col-w-type");
	track_col_width(tab->col_created, &app->config.col_w_created, "/misc-col-w-created");
	track_col_width(tab->col_perms, &app->config.col_w_perms, "/misc-col-w-perms");
	track_col_width(tab->col_owner, &app->config.col_w_owner, "/misc-col-w-owner");
	apply_details_column_visibility(app, tab);
	update_tree_sort_indicators(app, tab);

	gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(tab->icon_view), app->config.single_click_to_open);
	gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(tab->tree_view), app->config.single_click_to_open);
	gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(tab->tree_view), TRUE);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(tab->tree_view), FALSE);
	tab->list_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(tab->list_scroll), tab->tree_view);

	tab->compact_view = gtk_icon_view_new_with_model(GTK_TREE_MODEL(tab->store));
	gtk_icon_view_set_selection_mode(GTK_ICON_VIEW(tab->compact_view), GTK_SELECTION_MULTIPLE);
	{
		GtkCellRenderer* cv_pix = gtk_cell_renderer_pixbuf_new();
		g_object_set_data(G_OBJECT(cv_pix), "app_ptr", app);
		int sm0 = get_small_icon_size(app->config.icon_size);
		gtk_cell_renderer_set_fixed_size(cv_pix, sm0, sm0);
		gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(tab->compact_view), cv_pix, FALSE);
		gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(tab->compact_view), cv_pix,
			+[](GtkCellLayout*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer d) {
				reinterpret_cast<void(*)(GtkCellRenderer*, GtkTreeModel*, GtkTreeIter*, int)>(d)(r, m, it, COL_SMALL_PIXBUF);
			}, reinterpret_cast<gpointer>(+render_cut_pix), nullptr);
		g_object_set_data(G_OBJECT(tab->compact_view), "cv_pix", cv_pix);
	}
	{
		GtkCellRenderer* cv_txt = gtk_cell_renderer_text_new();
		g_object_set(cv_txt, "ellipsize", PANGO_ELLIPSIZE_END, "single-paragraph-mode", TRUE, "xalign", 0.0f, nullptr);
		gtk_cell_layout_pack_end(GTK_CELL_LAYOUT(tab->compact_view), cv_txt, TRUE);
		gtk_cell_layout_set_attributes(GTK_CELL_LAYOUT(tab->compact_view), cv_txt, "text", COL_NAME, nullptr);
		g_object_set_data(G_OBJECT(tab->compact_view), "cv_txt", cv_txt);
	}
	gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(tab->compact_view), app->config.single_click_to_open);
	gtk_icon_view_set_tooltip_column(GTK_ICON_VIEW(tab->compact_view), COL_NAME);
	gtk_icon_view_set_item_orientation(GTK_ICON_VIEW(tab->compact_view), GTK_ORIENTATION_HORIZONTAL);
	gtk_icon_view_set_item_width(GTK_ICON_VIEW(tab->compact_view), std::max(160, get_small_icon_size(app->config.icon_size) + 150));
	tab->compact_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(tab->compact_scroll), tab->compact_view);

	tab->overlay = gtk_overlay_new();
	tab->empty_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_widget_set_halign(tab->empty_box, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(tab->empty_box, GTK_ALIGN_CENTER);
	gtk_widget_set_sensitive(tab->empty_box, FALSE);
	gtk_widget_set_opacity(tab->empty_box, 0.55);
	GtkWidget* eico = gtk_image_new_from_icon_name("folder-open-symbolic", GTK_ICON_SIZE_DIALOG);
	gtk_image_set_pixel_size(GTK_IMAGE(eico), 48);
	tab->empty_lbl = gtk_label_new(tr("This Folder is Empty"));
	gtk_widget_show(eico);
	gtk_widget_show(tab->empty_lbl);
	gtk_box_pack_start(GTK_BOX(tab->empty_box), eico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(tab->empty_box), tab->empty_lbl, FALSE, FALSE, 0);
	tab->stack = gtk_stack_new();
	gtk_container_add(GTK_CONTAINER(tab->overlay), tab->stack);
	gtk_overlay_add_overlay(GTK_OVERLAY(tab->overlay), tab->empty_box);
	gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(tab->overlay), tab->empty_box, TRUE);
	gtk_widget_set_no_show_all(tab->empty_box, TRUE);
	gtk_widget_add_events(tab->icon_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	gtk_widget_add_events(tab->list_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	gtk_widget_add_events(tab->compact_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	g_signal_connect(tab->icon_scroll, "scroll-event", G_CALLBACK(on_scroll_zoom), app);
	g_signal_connect(tab->list_scroll, "scroll-event", G_CALLBACK(on_scroll_zoom), app);
	g_signal_connect(tab->compact_scroll, "scroll-event", G_CALLBACK(on_scroll_zoom), app);

	auto connect_lazy_scroll = [&](GtkWidget* sc) {
		GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc));
		if (!vadj) return;
		g_signal_connect(vadj, "value-changed", G_CALLBACK((+[](GtkAdjustment*, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			if (a->thumb_refresh_timer == 0) {
				a->thumb_refresh_timer = g_timeout_add(45, +[](gpointer td) -> gboolean {
					auto* ap = static_cast<AppState*>(td);
					ap->thumb_refresh_timer = 0;
					if (TabContext* t = get_active_tab(ap)) decode_visible_thumbnails(ap, t, 24);
					return G_SOURCE_REMOVE;
				}, a);
			}
		})), app);
	};
	connect_lazy_scroll(tab->icon_scroll);
	connect_lazy_scroll(tab->list_scroll);
	connect_lazy_scroll(tab->compact_scroll);

	gtk_stack_add_named(GTK_STACK(tab->stack), tab->icon_scroll, "icon");
	gtk_stack_add_named(GTK_STACK(tab->stack), tab->list_scroll, "details");
	gtk_stack_add_named(GTK_STACK(tab->stack), tab->compact_scroll, "compact");
	gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), app->config.view_mode.c_str());
	auto* tab_own = new std::pair<AppState*, TabContext*>(app, tab);
	g_object_set_data_full(G_OBJECT(tab->overlay), "tab_ctx", tab, nullptr);
	g_object_set_data_full(G_OBJECT(tab->stack), "tab_ctx", tab, nullptr);
	g_object_set_data_full(G_OBJECT(tab->stack), "tab_own", tab_own, [](gpointer d) {
		auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(d);
		destroy_tab_context(pair->first, pair->second);
		delete pair;
	});

	auto* ctx_pair = new std::pair<AppState*, TabContext*>(app, tab);
	g_object_set_data_full(G_OBJECT(tab->stack), "ctx_pair", ctx_pair, [](gpointer d) {
		delete static_cast<std::pair<AppState*, TabContext*>*>(d);
	});

	g_signal_connect(tab->icon_view, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer d) -> gboolean {
		if ((ev->state & GDK_MOD1_MASK) != 0) return FALSE;
		bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
		bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
		bool is_r = (ev->keyval == GDK_KEY_Right || ev->keyval == GDK_KEY_KP_Right);
		bool is_l = (ev->keyval == GDK_KEY_Left || ev->keyval == GDK_KEY_KP_Left);
		GtkIconView* iv = GTK_ICON_VIEW(w);
		GtkTreeModel* mdl = gtk_icon_view_get_model(iv);
		if (!mdl) return FALSE;
		int total = gtk_tree_model_iter_n_children(mdl, nullptr);
		if (total <= 0) return FALSE;
		GtkTreePath* cur = nullptr;
		int idx = -1;
		if (gtk_icon_view_get_cursor(iv, &cur, nullptr) && cur) {
			idx = gtk_tree_path_get_indices(cur)[0];
		} else if (total > 0) {
			idx = 0;
		}
		if (!shift && idx >= 0) {
			g_object_set_data(G_OBJECT(iv), "shift_anchor", GINT_TO_POINTER(idx + 1));
		}
		if ((!is_r && !is_l) || total <= 1 || idx < 0) {
			if (cur) gtk_tree_path_free(cur);
			return FALSE;
		}
		int col = cur ? gtk_icon_view_get_item_column(iv, cur) : 0;
		int row = cur ? gtk_icon_view_get_item_row(iv, cur) : 0;
		if (cur) gtk_tree_path_free(cur);
		bool rtl = (gtk_widget_get_direction(w) == GTK_TEXT_DIR_RTL);
		int step = (is_r != rtl) ? 1 : -1;
		int nxt = idx + step;
		if (nxt < 0 || nxt >= total) return TRUE;
		bool at_edge = false;
		if (step < 0) {
			at_edge = (col == 0);
		} else {
			GtkTreePath* ntp = gtk_tree_path_new_from_indices(nxt, -1);
			at_edge = (gtk_icon_view_get_item_row(iv, ntp) != row);
			gtk_tree_path_free(ntp);
		}
		if (!at_edge) return FALSE;
		GtkTreePath* target_tp = gtk_tree_path_new_from_indices(nxt, -1);
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		if (shift) {
			int raw_anc = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(iv), "shift_anchor"));
			int anc = (raw_anc > 0 && raw_anc - 1 < total) ? (raw_anc - 1) : idx;
			if (raw_anc == 0) g_object_set_data(G_OBJECT(iv), "shift_anchor", GINT_TO_POINTER(anc + 1));
			int lo = std::min(anc, nxt), hi = std::max(anc, nxt);
			g_signal_handlers_block_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
			if (!ctrl) gtk_icon_view_unselect_all(iv);
			for (int k = lo; k <= hi; ++k) {
				GtkTreePath* rtp = gtk_tree_path_new_from_indices(k, -1);
				gtk_icon_view_select_path(iv, rtp);
				gtk_tree_path_free(rtp);
			}
			gtk_icon_view_set_cursor(iv, target_tp, nullptr, FALSE);
			g_signal_handlers_unblock_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
		} else if (ctrl) {
			g_signal_handlers_block_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
			gtk_icon_view_set_cursor(iv, target_tp, nullptr, FALSE);
			g_signal_handlers_unblock_matched(iv, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, (gpointer)on_icon_selection_changed, nullptr);
		} else {
			g_object_set_data(G_OBJECT(iv), "shift_anchor", GINT_TO_POINTER(nxt + 1));
			gtk_icon_view_unselect_all(iv);
			gtk_icon_view_select_path(iv, target_tp);
			gtk_icon_view_set_cursor(iv, target_tp, nullptr, FALSE);
		}
		gtk_icon_view_scroll_to_path(iv, target_tp, FALSE, 0.0f, 0.0f);
		gtk_tree_path_free(target_tp);
		update_selection_statusbar(p->first, p->second);
		return TRUE;
	})), ctx_pair);
	g_signal_connect(tab->icon_view, "selection-changed", G_CALLBACK(on_icon_selection_changed), ctx_pair);
	g_signal_connect(tab->icon_view, "item-activated", G_CALLBACK(on_icon_item_activated), ctx_pair);
	g_signal_connect(tab->icon_view, "button-press-event", G_CALLBACK(on_icon_button_press), ctx_pair);

	g_signal_connect(tab->compact_view, "selection-changed", G_CALLBACK(on_icon_selection_changed), ctx_pair);
	g_signal_connect(tab->compact_view, "item-activated", G_CALLBACK(on_icon_item_activated), ctx_pair);
	g_signal_connect(tab->compact_view, "button-press-event", G_CALLBACK(on_icon_button_press), ctx_pair);

	gtk_tree_view_set_rubber_banding(GTK_TREE_VIEW(tab->tree_view), FALSE);
	GtkTreeSelection* tree_sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view));
	gtk_tree_selection_set_mode(tree_sel, GTK_SELECTION_MULTIPLE);
	g_signal_connect(tree_sel, "changed", G_CALLBACK(on_tree_selection_changed), ctx_pair);
	g_signal_connect(tab->tree_view, "row-activated", G_CALLBACK(on_tree_row_activated), ctx_pair);
	g_signal_connect(tab->tree_view, "button-press-event", G_CALLBACK(on_tree_button_press), ctx_pair);

	GdkDragAction drag_acts = static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY);
	gtk_icon_view_enable_model_drag_source(GTK_ICON_VIEW(tab->icon_view), GDK_BUTTON1_MASK, dnd_targets, 1, drag_acts);
	gtk_icon_view_enable_model_drag_dest(GTK_ICON_VIEW(tab->icon_view), dnd_targets, 1, drag_acts);
	g_signal_connect(tab->icon_view, "drag-data-get", G_CALLBACK(on_view_drag_data_get), ctx_pair);
	g_signal_connect(tab->icon_view, "drag-data-received", G_CALLBACK(on_icon_drag_data_received), ctx_pair);
	g_signal_connect_after(tab->icon_view, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, gint x, gint y, guint, gpointer d) -> gboolean {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		GtkIconView* iv = GTK_ICON_VIEW(w);
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(iv, x, y);
		if (tp) {
			GtkTreeIter iter;
			if (p->second->store && gtk_tree_model_get_iter(GTK_TREE_MODEL(p->second->store), &iter, tp)) {
				gchar* fp = nullptr;
				gboolean is_dir = FALSE;
				gtk_tree_model_get(GTK_TREE_MODEL(p->second->store), &iter, COL_PATH, &fp, COL_IS_DIR, &is_dir, -1);
				if (fp) {
					std::string fps(fp);
					g_free(fp);
					auto sel = get_selected_paths(p->second);
					bool is_self = (std::find(sel.begin(), sel.end(), fps) != sel.end());
					bool can_drop_into = !is_self && is_dir && fps != "/" && fps != p->first->desktop_dir && fps.rfind("unmounted://", 0) != 0;
					if (can_drop_into) {
						gtk_icon_view_set_drag_dest_item(iv, tp, GTK_ICON_VIEW_DROP_INTO);
					} else {
						gtk_icon_view_set_drag_dest_item(iv, nullptr, GTK_ICON_VIEW_DROP_INTO);
					}
				}
			}
			gtk_tree_path_free(tp);
		}
		return FALSE;
	})), ctx_pair);

	gtk_icon_view_enable_model_drag_source(GTK_ICON_VIEW(tab->compact_view), GDK_BUTTON1_MASK, dnd_targets, 1, drag_acts);
	gtk_icon_view_enable_model_drag_dest(GTK_ICON_VIEW(tab->compact_view), dnd_targets, 1, drag_acts);
	g_signal_connect(tab->compact_view, "drag-data-get", G_CALLBACK(on_view_drag_data_get), ctx_pair);
	g_signal_connect(tab->compact_view, "drag-data-received", G_CALLBACK(on_icon_drag_data_received), ctx_pair);
	g_signal_connect_after(tab->compact_view, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, gint x, gint y, guint, gpointer d) -> gboolean {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		GtkIconView* iv = GTK_ICON_VIEW(w);
		GtkTreePath* tp = gtk_icon_view_get_path_at_pos(iv, x, y);
		if (tp) {
			GtkTreeIter iter;
			if (p->second->store && gtk_tree_model_get_iter(GTK_TREE_MODEL(p->second->store), &iter, tp)) {
				gchar* fp = nullptr; gboolean is_dir = FALSE;
				gtk_tree_model_get(GTK_TREE_MODEL(p->second->store), &iter, COL_PATH, &fp, COL_IS_DIR, &is_dir, -1);
				if (fp) {
					std::string fps(fp); g_free(fp);
					auto sel = get_selected_paths(p->second);
					bool is_self = (std::find(sel.begin(), sel.end(), fps) != sel.end());
					if (!is_self && is_dir && fps != "/" && fps.rfind("unmounted://", 0) != 0)
						gtk_icon_view_set_drag_dest_item(iv, tp, GTK_ICON_VIEW_DROP_INTO);
					else
						gtk_icon_view_set_drag_dest_item(iv, nullptr, GTK_ICON_VIEW_DROP_INTO);
				}
			}
			gtk_tree_path_free(tp);
		} else {
			gtk_icon_view_set_drag_dest_item(iv, nullptr, GTK_ICON_VIEW_DROP_INTO);
		}
		return FALSE;
	})), ctx_pair);

	gtk_tree_view_enable_model_drag_source(GTK_TREE_VIEW(tab->tree_view), GDK_BUTTON1_MASK, dnd_targets, 1, drag_acts);
	gtk_tree_view_enable_model_drag_dest(GTK_TREE_VIEW(tab->tree_view), dnd_targets, 1, drag_acts);
	g_signal_connect(tab->tree_view, "drag-data-get", G_CALLBACK(on_view_drag_data_get), ctx_pair);
	g_signal_connect(tab->tree_view, "drag-data-received", G_CALLBACK(on_tree_drag_data_received), ctx_pair);
	g_signal_connect_after(tab->tree_view, "drag-motion", G_CALLBACK((+[](GtkWidget* w, GdkDragContext*, gint x, gint y, guint, gpointer d) -> gboolean {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		GtkTreeView* tv = GTK_TREE_VIEW(w);
		GtkTreePath* tp = nullptr;
		int bx = 0, by = 0;
		gtk_tree_view_convert_widget_to_bin_window_coords(tv, x, y, &bx, &by);
		if (by >= 0 && gtk_tree_view_get_path_at_pos(tv, bx, by, &tp, nullptr, nullptr, nullptr) && tp) {
			GtkTreeIter iter;
			if (p->second->store && gtk_tree_model_get_iter(GTK_TREE_MODEL(p->second->store), &iter, tp)) {
				gchar* fp = nullptr; gboolean is_dir = FALSE;
				gtk_tree_model_get(GTK_TREE_MODEL(p->second->store), &iter, COL_PATH, &fp, COL_IS_DIR, &is_dir, -1);
				if (fp) {
					std::string fps(fp); g_free(fp);
					auto sel = get_selected_paths(p->second);
					bool is_self = (std::find(sel.begin(), sel.end(), fps) != sel.end());
					if (!is_self && is_dir && fps != "/" && fps.rfind("unmounted://", 0) != 0)
						gtk_tree_view_set_drag_dest_row(tv, tp, GTK_TREE_VIEW_DROP_INTO_OR_BEFORE);
					else
						gtk_tree_view_set_drag_dest_row(tv, nullptr, GTK_TREE_VIEW_DROP_INTO_OR_BEFORE);
				}
			}
			gtk_tree_path_free(tp);
		} else {
			gtk_tree_view_set_drag_dest_row(tv, nullptr, GTK_TREE_VIEW_DROP_INTO_OR_BEFORE);
		}
		return FALSE;
	})), ctx_pair);

	apply_tab_click_mode(app, tab);
	for (GtkWidget* vw : {tab->icon_view, tab->compact_view, tab->tree_view}) {
		gtk_widget_add_events(vw, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
		g_signal_connect(vw, "leave-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventCrossing*, gpointer) -> gboolean {
			g_object_set_data(G_OBJECT(w), "hover_row_idx", GINT_TO_POINTER(-1));
			if (GdkWindow* gw = gtk_widget_get_window(w)) gdk_window_set_cursor(gw, nullptr);
			gtk_widget_queue_draw(w);
			return FALSE;
		}), nullptr);
		g_signal_connect(vw, "motion-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
			auto* pair = static_cast<std::pair<AppState*, TabContext*>*>(d);
			if (!pair->first->config.single_click_to_open || (ev->state & GDK_BUTTON1_MASK)) return FALSE;
			int hit_idx = -1;
			GtkTreePath* tp = nullptr;
			if (GTK_IS_ICON_VIEW(w)) {
				tp = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(w), static_cast<gint>(ev->x), static_cast<gint>(ev->y));
			} else if (GTK_IS_TREE_VIEW(w)) {
				int bx = 0, by = 0;
				gtk_tree_view_convert_widget_to_bin_window_coords(GTK_TREE_VIEW(w), static_cast<gint>(ev->x), static_cast<gint>(ev->y), &bx, &by);
				if (by >= 0) gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), bx, by, &tp, nullptr, nullptr, nullptr);
			}
			if (tp) { hit_idx = gtk_tree_path_get_indices(tp)[0]; gtk_tree_path_free(tp); }
			int prev_idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "hover_row_idx"));
			if (hit_idx != prev_idx) {
				g_object_set_data(G_OBJECT(w), "hover_row_idx", GINT_TO_POINTER(hit_idx));
				if (GdkWindow* gw = gtk_widget_get_window(w)) {
					GdkCursor* cur = (hit_idx >= 0) ? gdk_cursor_new_from_name(gdk_window_get_display(gw), "pointer") : nullptr;
					gdk_window_set_cursor(gw, cur);
					if (cur) g_object_unref(cur);
				}
				gtk_widget_queue_draw(w);
				if (hit_idx >= 0 && (ev->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == 0) {
					struct HoverSel { GtkWidget* w; int idx; };
					auto* hs = new HoverSel{w, hit_idx};
					g_timeout_add_full(G_PRIORITY_DEFAULT, 220, +[](gpointer p) -> gboolean {
						auto* h = static_cast<HoverSel*>(p);
						if (GTK_IS_WIDGET(h->w) && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(h->w), "hover_row_idx")) == h->idx) {
							GtkTreePath* stp = gtk_tree_path_new_from_indices(h->idx, -1);
							if (GTK_IS_ICON_VIEW(h->w)) {
								gtk_icon_view_unselect_all(GTK_ICON_VIEW(h->w));
								gtk_icon_view_select_path(GTK_ICON_VIEW(h->w), stp);
							} else if (GTK_IS_TREE_VIEW(h->w)) {
								GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(h->w));
								gtk_tree_selection_unselect_all(sel);
								gtk_tree_selection_select_path(sel, stp);
							}
							gtk_tree_path_free(stp);
						}
						return G_SOURCE_REMOVE;
					}, hs, [](gpointer p) { delete static_cast<HoverSel*>(p); });
				}
			}
			return FALSE;
		})), ctx_pair);
		attach_rubberband_gesture(vw, ctx_pair);
		g_signal_connect(vw, "button-release-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			if (ev->button == 1 && g_object_get_data(G_OBJECT(w), "multi_drag_tp")) {
				GtkTreePath* tp = gtk_tree_path_copy(static_cast<GtkTreePath*>(g_object_get_data(G_OBJECT(w), "multi_drag_tp")));
				bool was_ctrl = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "multi_drag_ctrl")) != 0);
				bool was_shift = (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "multi_drag_shift")) != 0);
				g_object_set_data(G_OBJECT(w), "multi_drag_paths", nullptr);
				g_object_set_data(G_OBJECT(w), "multi_drag_tp", nullptr);
				g_object_set_data(G_OBJECT(w), "multi_drag_ctrl", nullptr);
				g_object_set_data(G_OBJECT(w), "multi_drag_shift", nullptr);
				if (was_shift) {
					/* Keep selection intact after Shift+Click on already-selected item */
				} else if (was_ctrl) {
					if (GTK_IS_ICON_VIEW(w)) gtk_icon_view_unselect_path(GTK_ICON_VIEW(w), tp);
					else if (GTK_IS_TREE_VIEW(w)) gtk_tree_selection_unselect_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)), tp);
				} else {
					if (GTK_IS_ICON_VIEW(w)) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(w)); gtk_icon_view_select_path(GTK_ICON_VIEW(w), tp); }
					else if (GTK_IS_TREE_VIEW(w)) { GtkTreeSelection* s = gtk_tree_view_get_selection(GTK_TREE_VIEW(w)); gtk_tree_selection_unselect_all(s); gtk_tree_selection_select_path(s, tp); }
				}
				gtk_tree_path_free(tp);
				auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
				update_selection_statusbar(p->first, p->second);
			}
			return FALSE;
		})), ctx_pair);
		g_signal_connect(vw, "drag-end", G_CALLBACK(+[](GtkWidget* w, GdkDragContext*, gpointer) {
			g_object_set_data(G_OBJECT(w), "multi_drag_paths", nullptr);
			g_object_set_data(G_OBJECT(w), "multi_drag_tp", nullptr);
		}), nullptr);
		g_signal_connect_after(vw, "drag-begin", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gpointer d) {
			auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
			g_object_set_data(G_OBJECT(w), "multi_drag_paths", nullptr);
			g_object_set_data(G_OBJECT(w), "multi_drag_tp", nullptr);
			cancel_slow_rename(p->first);
			auto sel = get_selected_paths(p->second);
			if (sel.size() > 1) {
				cairo_surface_t* surf = x11_create_drag_badge_surface(sel.size());
				gtk_drag_set_icon_surface(ctx, surf);
				cairo_surface_destroy(surf);
			}
		})), ctx_pair);
		g_signal_connect(vw, "motion-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventMotion* ev, gpointer d) -> gboolean {
			if (ev->state & GDK_BUTTON1_MASK)
				cancel_slow_rename(static_cast<std::pair<AppState*, TabContext*>*>(d)->first);
			return FALSE;
		})), ctx_pair);
	}

	GtkWidget* header_box = create_tab_header();
	auto focus_pane_cb = +[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
		auto* p = static_cast<std::pair<AppState*, TabContext*>*>(d);
		GtkWidget* pg = p->second->overlay ? p->second->overlay : p->second->stack;
		GtkWidget* nb = pg ? gtk_widget_get_parent(pg) : nullptr;
		if (nb && GTK_IS_NOTEBOOK(nb) && p->first->active_notebook != nb) set_active_pane(p->first, nb);
		return FALSE;
	};
	g_signal_connect(tab->icon_view, "button-press-event", G_CALLBACK(focus_pane_cb), ctx_pair);
	g_signal_connect(tab->compact_view, "button-press-event", G_CALLBACK(focus_pane_cb), ctx_pair);
	g_signal_connect(tab->tree_view, "button-press-event", G_CALLBACK(focus_pane_cb), ctx_pair);

	int page = gtk_notebook_append_page(target_nb, tab->overlay, header_box);
	gtk_notebook_set_tab_reorderable(target_nb, tab->overlay, TRUE);
	gtk_notebook_set_tab_detachable(target_nb, tab->overlay, TRUE);
	populate_directory(app, tab, path);
	gtk_widget_show_all(GTK_WIDGET(target_nb));
	gtk_notebook_set_current_page(target_nb, page);
	set_active_pane(app, GTK_WIDGET(target_nb));
}

static void mount_volume_and_open(AppState* app, GVolume* vol, bool open_new_tab_flag = false);
static void unmount_path_volume(AppState* app, const std::string& mount_path);

static gboolean on_sidebar_list_button_press(GtkWidget* list_box, GdkEventButton* event, gpointer d) {
	if (event->type == GDK_BUTTON_PRESS && event->button == 2) {
		GtkListBoxRow* row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list_box), static_cast<gint>(event->y));
		const char* path = row ? static_cast<const char*>(g_object_get_data(G_OBJECT(row), "path")) : nullptr;
		if (path && *path && std::strncmp(path, "app://", 6) != 0) {
			create_new_tab(static_cast<AppState*>(d), path);
			return TRUE;
		}
	}
	if (event->type == GDK_BUTTON_PRESS && event->button == 3) {
		GtkListBoxRow* row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list_box), static_cast<gint>(event->y));
		if (!row) {
			auto* app = static_cast<AppState*>(d);
			GtkWidget* menu = create_self_unreffing_menu();
			add_menu_item(menu, "Add Application Shortcut...", G_CALLBACK((+[](GtkMenuItem*, gpointer p) {
				auto* a = static_cast<AppState*>(p);
				GtkWidget* dlg = gtk_dialog_new_with_buttons("Add Application to Sidebar", GTK_WINDOW(a->window), GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Add", GTK_RESPONSE_ACCEPT, nullptr);
				GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
				GtkWidget* en = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(en), "Label (e.g. Terminal)");
				GtkWidget* ec = gtk_entry_new(); std::string sb_ph = "Command (e.g. " + detect_default_terminal_cmd() + ")"; gtk_entry_set_placeholder_text(GTK_ENTRY(ec), sb_ph.c_str());
				gtk_box_pack_start(GTK_BOX(box), en, FALSE, FALSE, 4);
				gtk_box_pack_start(GTK_BOX(box), ec, FALSE, FALSE, 4);
				gtk_widget_show_all(dlg);
				if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
					if (a->bookmark_mgr.add_app_bookmark(gtk_entry_get_text(GTK_ENTRY(en)), gtk_entry_get_text(GTK_ENTRY(ec)))) refresh_sidebar(a);
				}
				gtk_widget_destroy(dlg);
			})), app, "list-add-symbolic");
			gtk_widget_show_all(menu);
			safe_popup_menu_at_pointer(menu, event);
			return TRUE;
		}
		gtk_list_box_select_row(GTK_LIST_BOX(list_box), row);
		auto* app = static_cast<AppState*>(d);
		GVolume* vol = static_cast<GVolume*>(g_object_get_data(G_OBJECT(row), "gvolume"));
		if (vol) {
			GtkWidget* menu = gtk_menu_new();
			g_object_ref_sink(menu);
			g_signal_connect(menu, "deactivate", G_CALLBACK((+[](GtkMenuShell* m, gpointer) {
				g_idle_add(+[](gpointer ptr) -> gboolean { g_object_unref(ptr); return G_SOURCE_REMOVE; }, m);
			})), nullptr);
			auto* vpair = new std::pair<AppState*, GVolume*>(app, G_VOLUME(g_object_ref(vol)));
			g_object_set_data_full(G_OBJECT(menu), "vpair", vpair, [](gpointer ptr) {
				auto* vp = static_cast<std::pair<AppState*, GVolume*>*>(ptr);
				g_object_unref(vp->second);
				delete vp;
			});
			add_menu_item(menu, "Mount Volume", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* vp = static_cast<std::pair<AppState*, GVolume*>*>(mdata);
				mount_volume_and_open(vp->first, vp->second, false);
			})), vpair, "media-mount-symbolic");
			add_menu_item(menu, "Mount and Open in New Tab", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* vp = static_cast<std::pair<AppState*, GVolume*>*>(mdata);
				mount_volume_and_open(vp->first, vp->second, true);
			})), vpair, "tab-new-symbolic");
			gtk_widget_show_all(menu);
			safe_popup_menu_at_pointer(menu, event);
			return TRUE;
		}

		const char* path = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "path"));
		if (!path || path[0] == '\0') return FALSE;

		std::string p_str(path);
		GtkWidget* menu = gtk_menu_new();
		g_object_ref_sink(menu);
		g_signal_connect(menu, "deactivate", G_CALLBACK((+[](GtkMenuShell* m, gpointer) {
			g_idle_add(+[](gpointer ptr) -> gboolean { g_object_unref(ptr); return G_SOURCE_REMOVE; }, m);
		})), nullptr);
		auto* act = new MenuActionData{app, {p_str}};
		g_object_set_data_full(G_OBJECT(menu), "act_data", act, [](gpointer ptr) { delete static_cast<MenuActionData*>(ptr); });

		add_menu_item(menu, "Open", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
			auto* m = static_cast<MenuActionData*>(mdata);
			TabContext* tab = get_active_tab(m->app);
			if (tab) navigate_to(m->app, tab, m->paths[0]);
			else create_new_tab(m->app, m->paths[0]);
		})), act, "document-open-symbolic");

		add_menu_item(menu, "Open in New Tab", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
			auto* m = static_cast<MenuActionData*>(mdata);
			create_new_tab(m->app, m->paths[0]);
		})), act, "tab-new-symbolic");

		if (p_str == "network:///") {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			add_menu_item(menu, "Connect to Server...", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* m = static_cast<MenuActionData*>(mdata);
				show_network_connect_dialog_for_app(m->app, get_active_tab(m->app));
			})), act, "network-server-symbolic");
		}
		if (p_str == "trash:///") {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			GtkWidget* empty_item = add_menu_item(menu, tr("Empty Trash"), G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* m = static_cast<MenuActionData*>(mdata);
				empty_trash_bin(m->app);
			})), act, "user-trash-symbolic");
			gtk_widget_set_sensitive(empty_item, is_trash_non_empty());
		}

		if (g_object_get_data(G_OBJECT(row), "is_mounted_volume") != nullptr) {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			add_menu_item(menu, "Unmount Volume", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* m = static_cast<MenuActionData*>(mdata);
				unmount_path_volume(m->app, m->paths[0]);
			})), act, "media-eject-symbolic");
		}

		if (g_object_get_data(G_OBJECT(row), "is_custom_bookmark") != nullptr) {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			add_menu_item(menu, "Remove Bookmark", G_CALLBACK((+[](GtkMenuItem*, gpointer mdata) {
				auto* m = static_cast<MenuActionData*>(mdata);
				if (m->app->bookmark_mgr.remove_bookmark(m->paths[0])) {
					refresh_sidebar(m->app);
					TabContext* tab = get_active_tab(m->app);
					if (tab) sync_sidebar_selection(m->app, tab->current_path);
				}
			})), act, "list-remove-symbolic");
		}

		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return TRUE;
	}
	return FALSE;
}

enum {
	TREE_COL_PIXBUF = 0,
	TREE_COL_NAME,
	TREE_COL_PATH,
	TREE_COL_LOADED,
	TREE_NUM_COLS
};

static GdkPixbuf* load_tree_folder_icon(const char* icon_name) {
	GtkIconTheme* theme = gtk_icon_theme_get_default();
	GIcon* gi = g_themed_icon_new_with_default_fallbacks(icon_name);
	GdkPixbuf* pix = nullptr;
	GtkIconInfo* info = gtk_icon_theme_lookup_by_gicon(theme, gi, 16, GTK_ICON_LOOKUP_USE_BUILTIN);
	if (info) {
		pix = gtk_icon_info_load_icon(info, nullptr);
		g_object_unref(info);
	}
	g_object_unref(gi);
	return pix;
}

static void populate_tree_children(AppState* app, GtkTreeIter* parent_iter, const std::string& dir_path) {
	if (!app || !app->dir_tree_store || dir_path.empty()) return;
	GtkTreeModel* mdl = GTK_TREE_MODEL(app->dir_tree_store);
	GtkTreeIter child;
	while (gtk_tree_model_iter_children(mdl, &child, parent_iter)) {
		gtk_tree_store_remove(app->dir_tree_store, &child);
	}
	gtk_tree_store_set(app->dir_tree_store, parent_iter, TREE_COL_LOADED, TRUE, -1);

	std::error_code ec;
	auto it = fs::directory_iterator(dir_path, fs::directory_options::skip_permission_denied, ec);
	if (ec) return;

	struct SubEntry { std::string name; std::string low; std::string full; };
	std::vector<SubEntry> subs;
	for (; it != fs::directory_iterator(); it.increment(ec)) {
		if (ec) { ec.clear(); continue; }
		std::string fn = it->path().filename().string();
		if (!app->config.show_hidden && !fn.empty() && fn[0] == '.') continue;
		bool is_d = it->is_directory(ec);
		if (ec) { ec.clear(); continue; }
		if (is_d) subs.push_back({fn, to_lower(fn), it->path().string()});
	}
	std::sort(subs.begin(), subs.end(), [](const SubEntry& a, const SubEntry& b) {
		return a.low < b.low;
	});

	GdkPixbuf* folder_pix = load_tree_folder_icon("folder-symbolic");
	for (const auto& s : subs) {
		GtkTreeIter iter;
		gtk_tree_store_append(app->dir_tree_store, &iter, parent_iter);
		gtk_tree_store_set(app->dir_tree_store, &iter,
			TREE_COL_PIXBUF, folder_pix,
			TREE_COL_NAME, s.name.c_str(),
			TREE_COL_PATH, s.full.c_str(),
			TREE_COL_LOADED, FALSE,
			-1);
		GtkTreeIter dummy;
		gtk_tree_store_append(app->dir_tree_store, &dummy, &iter);
		gtk_tree_store_set(app->dir_tree_store, &dummy,
			TREE_COL_NAME, "Loading...",
			TREE_COL_PATH, "",
			TREE_COL_LOADED, TRUE,
			-1);
	}
	if (folder_pix) g_object_unref(folder_pix);
}

static void rebuild_dir_tree(AppState* app) {
	if (!app || !app->dir_tree_store) return;
	gtk_tree_store_clear(app->dir_tree_store);

	auto add_root = [&](const std::string& label, const std::string& path, const char* icon_name) {
		std::error_code ec;
		if (!fs::exists(path, ec) || !fs::is_directory(path, ec)) return;
		GdkPixbuf* pix = load_tree_folder_icon(icon_name);
		GtkTreeIter root_it;
		gtk_tree_store_append(app->dir_tree_store, &root_it, nullptr);
		gtk_tree_store_set(app->dir_tree_store, &root_it,
			TREE_COL_PIXBUF, pix,
			TREE_COL_NAME, label.c_str(),
			TREE_COL_PATH, path.c_str(),
			TREE_COL_LOADED, FALSE,
			-1);
		if (pix) g_object_unref(pix);
		GtkTreeIter dummy;
		gtk_tree_store_append(app->dir_tree_store, &dummy, &root_it);
		gtk_tree_store_set(app->dir_tree_store, &dummy,
			TREE_COL_NAME, "Loading...",
			TREE_COL_PATH, "",
			TREE_COL_LOADED, TRUE,
			-1);
	};

	const char* home = std::getenv("HOME");
	std::string h = home ? home : "/";
	add_root("Home", h, "user-home-symbolic");
	add_root("File System", "/", "drive-harddisk-symbolic");

	GVolumeMonitor* monitor = app->volume_monitor ? app->volume_monitor : g_volume_monitor_get();
	GList* volumes = g_volume_monitor_get_volumes(monitor);
	for (GList* l = volumes; l != nullptr; l = l->next) {
		GVolume* vol = G_VOLUME(l->data);
		if (is_hidden_gvolume(vol) || is_gvolume_user_hidden(vol, app->config.show_hidden_drives)) continue;
		GMount* mount = g_volume_get_mount(vol);
		if (mount) {
			GFile* root = g_mount_get_root(mount);
			char* mp = g_file_get_path(root);
			char* vn = g_volume_get_name(vol);
			if (mp && std::string(mp) != "/" && std::string(mp) != h) {
				add_root(vn ? vn : "Volume", mp, "drive-removable-media-symbolic");
			}
			g_free(mp);
			g_free(vn);
			g_object_unref(root);
			g_object_unref(mount);
		}
	}
	g_list_free_full(volumes, g_object_unref);
	if (monitor != app->volume_monitor) g_object_unref(monitor);
}

static void sync_dir_tree_selection(AppState* app, const std::string& raw_path) {
	if (!app || !app->dir_tree_view || !app->dir_tree_store || raw_path.empty() || raw_path == "trash:///") return;
	std::string target = raw_path;
	while (target.size() > 1 && target.back() == '/') target.pop_back();

	GtkTreeModel* mdl = GTK_TREE_MODEL(app->dir_tree_store);
	GtkTreeIter root_it;
	if (!gtk_tree_model_get_iter_first(mdl, &root_it)) return;

	// Pick the best matching root (longest prefix, e.g. /home/user over /)
	GtkTreeIter best_root = root_it;
	size_t best_len = 0;
	bool found_root = false;
	GtkTreeIter cur = root_it;
	do {
		gchar* rpath = nullptr;
		gtk_tree_model_get(mdl, &cur, TREE_COL_PATH, &rpath, -1);
		if (rpath) {
			std::string rp(rpath);
			g_free(rpath);
			bool match = (rp == "/") ? (target[0] == '/')
				: (target == rp || target.rfind(rp + "/", 0) == 0);
			if (match && rp.size() >= best_len) {
				best_len = rp.size();
				best_root = cur;
				found_root = true;
			}
		}
	} while (gtk_tree_model_iter_next(mdl, &cur));
	if (!found_root) return;

	app->syncing_dir_tree = true;
	GtkTreeIter iter = best_root;
	while (true) {
		gchar* ipath = nullptr;
		gboolean loaded = FALSE;
		gtk_tree_model_get(mdl, &iter, TREE_COL_PATH, &ipath, TREE_COL_LOADED, &loaded, -1);
		std::string cur_p = ipath ? ipath : "";
		g_free(ipath);

		if (cur_p == target) {
			GtkTreePath* tp = gtk_tree_model_get_path(mdl, &iter);
			gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(app->dir_tree_view)), &iter);
			gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(app->dir_tree_view), tp, nullptr, FALSE, 0.0f, 0.0f);
			gtk_tree_path_free(tp);
			break;
		}
		if (!loaded) populate_tree_children(app, &iter, cur_p);
		GtkTreePath* exp_tp = gtk_tree_model_get_path(mdl, &iter);
		gtk_tree_view_expand_row(GTK_TREE_VIEW(app->dir_tree_view), exp_tp, FALSE);
		gtk_tree_path_free(exp_tp);

		GtkTreeIter child;
		if (!gtk_tree_model_iter_children(mdl, &child, &iter)) break;
		bool descended = false;
		do {
			gchar* cpath = nullptr;
			gtk_tree_model_get(mdl, &child, TREE_COL_PATH, &cpath, -1);
			if (cpath) {
				std::string cp(cpath);
				g_free(cpath);
				if (!cp.empty() && (target == cp || target.rfind(cp + "/", 0) == 0)) {
					iter = child;
					descended = true;
					break;
				}
			}
		} while (gtk_tree_model_iter_next(mdl, &child));
		if (!descended) break;
	}
	app->syncing_dir_tree = false;
}

static void apply_side_pane_mode(AppState* app, const std::string& mode, bool persist = true) {
	if (!app || !app->sidebar_stack) return;
	app->config.side_pane_mode = mode;
	if (mode == "hidden") {
		gtk_widget_set_no_show_all(app->sidebar_stack, TRUE);
		gtk_widget_hide(app->sidebar_stack);
	} else {
		gtk_widget_set_no_show_all(app->sidebar_stack, FALSE);
		gtk_widget_show_all(app->sidebar_stack);
		const char* child = (mode == "tree") ? "tree" : "places";
		gtk_stack_set_visible_child_name(GTK_STACK(app->sidebar_stack), child);
		if (app->main_paned) {
			gtk_paned_set_position(GTK_PANED(app->main_paned), std::max(120, app->config.separator_position));
		}
		if (mode == "tree") {
			if (app->dir_tree_store && gtk_tree_model_iter_n_children(GTK_TREE_MODEL(app->dir_tree_store), nullptr) == 0) rebuild_dir_tree(app);
			if (TabContext* tab = get_active_tab(app)) sync_dir_tree_selection(app, tab->current_path);
		}
	}
	sync_pane_menu_ui(app);
	if (persist) app->config.save_side_pane();
}

static void toggle_side_pane_tree(AppState* app) {
	if (!app) return;
	std::string next = (app->config.side_pane_mode == "tree") ? "places" : "tree";
	apply_side_pane_mode(app, next, true);
}

static void toggle_side_pane_visible(AppState* app) {
	if (!app) return;
	if (app->config.side_pane_mode == "hidden") {
		apply_side_pane_mode(app, "places", true);
	} else {
		apply_side_pane_mode(app, "hidden", true);
	}
}

static void add_sidebar_row(GtkWidget* list_box, const std::string& name, const std::string& path, const char* icon_name, GIcon* gicon = nullptr) {
	GtkWidget* row = gtk_list_box_row_new();
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 6);
	gtk_widget_set_margin_bottom(hbox, 6);

	GtkWidget* img = gicon ? gtk_image_new_from_gicon(gicon, GTK_ICON_SIZE_MENU) : gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_MENU);
	GtkWidget* lbl = gtk_label_new(name.c_str());
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);

	gtk_box_pack_start(GTK_BOX(hbox), img, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(row), hbox);

	g_object_set_data_full(G_OBJECT(row), "path", g_strdup(path.c_str()), g_free);
	gtk_drag_dest_set(row, GTK_DEST_DEFAULT_ALL, dnd_targets, 1, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
	g_signal_connect(row, "drag-data-received", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel_data, guint, guint time, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		const char* dest_p = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "path"));
		gchar** uris = gtk_selection_data_get_uris(sel_data);
		if (uris && dest_p) {
			bool is_copy = (gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
			transfer_uris_to_target(a, uris, dest_p, is_copy);
			gtk_drag_finish(ctx, TRUE, FALSE, time);
		} else {
			gtk_drag_finish(ctx, FALSE, FALSE, time);
		}
		if (uris) g_strfreev(uris);
	})), g_object_get_data(G_OBJECT(list_box), "app_ptr"));
	gtk_list_box_insert(GTK_LIST_BOX(list_box), row, -1);
}

void refresh_sidebar(AppState* app) {
	GList* children = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
	for (GList* iter = children; iter != nullptr; iter = g_list_next(iter))
		gtk_widget_destroy(GTK_WIDGET(iter->data));
	g_list_free(children);

	const char* home = std::getenv("HOME");
	std::string h = home ? home : "/";

	auto places = get_standard_places(network_service::enabled_ref());

	app->trash_icon_widget = nullptr;
	std::error_code pec;
	for (const auto& item : places) {
		if (item.path != "trash:///" && item.path != "computer:///" && item.path != "network:///" && !fs::exists(item.path, pec)) { pec.clear(); continue; }
		const char* ico = item.icon;
		if (item.path == "trash:///") {
			ico = get_trash_icon_name(is_trash_non_empty());
		}
		add_sidebar_row(app->sidebar_list, item.name, item.path, ico);
		if (item.path == "trash:///") {
			GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
			GList* last = g_list_last(rows);
			if (last) {
				GtkWidget* hbox = gtk_bin_get_child(GTK_BIN(last->data));
				GList* ch = gtk_container_get_children(GTK_CONTAINER(hbox));
				if (ch) { app->trash_icon_widget = GTK_WIDGET(ch->data); g_list_free(ch); }
			}
			g_list_free(rows);
		}
	}

	std::unordered_set<std::string> seen_sidebar_paths;
	{
		GList* existing_rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
		for (GList* l = existing_rows; l != nullptr; l = l->next) {
			const char* p = static_cast<const char*>(g_object_get_data(G_OBJECT(l->data), "path"));
			if (p) {
				std::string sp(p);
				while (sp.size() > 1 && sp.back() == '/') sp.pop_back();
				seen_sidebar_paths.insert(sp);
			}
		}
		g_list_free(existing_rows);
	}

	for (const auto& bm : app->bookmark_mgr.bookmarks) {
		if (bm.path.rfind("app://", 0) == 0) {
			std::string cmd = bm.path.substr(6);
			std::string bin = cmd.substr(0, cmd.find(' '));
			std::string bname = fs::path(bin).filename().string();
			const char* ico = (!bname.empty() && gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), bname.c_str()))
			                  ? bname.c_str() : "application-x-executable-symbolic";
			add_sidebar_row(app->sidebar_list, bm.label, bm.path, ico);
			GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
			if (GList* last = g_list_last(rows)) g_object_set_data(G_OBJECT(last->data), "is_custom_bookmark", GINT_TO_POINTER(1));
			g_list_free(rows);
			continue;
		}
		std::error_code ec;
		if (!fs::exists(bm.path, ec)) continue;
		std::string norm_bm = bm.path;
		while (norm_bm.size() > 1 && norm_bm.back() == '/') norm_bm.pop_back();
		if (seen_sidebar_paths.count(norm_bm)) continue;
		seen_sidebar_paths.insert(norm_bm);

		add_sidebar_row(app->sidebar_list, bm.label, norm_bm, "folder-bookmark-symbolic");
		GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
		GList* last = g_list_last(rows);
		if (last) g_object_set_data(G_OBJECT(last->data), "is_custom_bookmark", GINT_TO_POINTER(1));
		g_list_free(rows);
	}

	GVolumeMonitor* monitor = app->volume_monitor ? G_VOLUME_MONITOR(g_object_ref(app->volume_monitor)) : g_volume_monitor_get();
	GList* volumes = g_volume_monitor_get_volumes(monitor);
	for (GList* l = volumes; l != nullptr; l = l->next) {
		GVolume* vol = G_VOLUME(l->data);
		if (is_gvolume_user_hidden(vol, app->config.show_hidden_drives)) continue;
		GMount* mount = g_volume_get_mount(vol);
		char* vname = g_volume_get_name(vol);
		GIcon* gicon = g_volume_get_icon(vol);

		if (mount) {
			GFile* root = g_mount_get_root(mount);
			char* path = g_file_get_path(root);
			if (path) {
				std::string norm_p(path);
				while (norm_p.size() > 1 && norm_p.back() == '/') norm_p.pop_back();
				if (!seen_sidebar_paths.count(norm_p)) {
					seen_sidebar_paths.insert(norm_p);
					bool vol_hid = is_gvolume_user_hidden(vol, false);
					std::string sb_lbl = std::string(vname ? vname : "Volume") + (vol_hid ? " (Hidden)" : "");
					add_sidebar_row(app->sidebar_list, sb_lbl, norm_p, "drive-removable-media-symbolic", gicon);
					GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
					GList* last = g_list_last(rows);
					if (last) g_object_set_data(G_OBJECT(last->data), "is_mounted_volume", GINT_TO_POINTER(1));
					g_list_free(rows);
				}
				g_free(path);
			}
			g_object_unref(root);
			g_object_unref(mount);
		} else if (app->config.show_unmounted_volumes && g_volume_can_mount(vol)) {
			std::string disp = std::string(vname ? vname : "Volume") + " (Unmounted)";
			add_sidebar_row(app->sidebar_list, disp, "", "drive-harddisk-symbolic", gicon);
			GList* rows = gtk_container_get_children(GTK_CONTAINER(app->sidebar_list));
			GList* last = g_list_last(rows);
			if (last) {
				g_object_set_data_full(G_OBJECT(last->data), "gvolume", g_object_ref(vol), g_object_unref);
				GtkWidget* hbox = gtk_bin_get_child(GTK_BIN(last->data));
				if (hbox) gtk_widget_set_opacity(hbox, 0.65);
			}
			g_list_free(rows);
		}

		if (gicon) g_object_unref(gicon);
		g_free(vname);
	}
	g_list_free_full(volumes, g_object_unref);
	g_object_unref(monitor);
	gtk_widget_show_all(app->sidebar_list);
}

AppState* g_primary_app = nullptr;
static std::unordered_set<AppState*> g_open_fm_apps;
static void build_fm_window_ui(AppState& app);
static void spawn_inproc_fm_window(AppState* base_app, const std::string& target_dir, const std::string& select_file = "");

void open_new_window_select_file(const std::string& file_path) {
	std::string dir = fs::path(file_path).parent_path().string();
	if (dir.empty()) dir = "/";
	if (g_primary_app && g_primary_app->desktop_mode) {
		spawn_inproc_fm_window(g_primary_app, dir, file_path);
		return;
	}
	std::string exe_str = get_self_exe_path();
	gchar* av[] = { const_cast<gchar*>(exe_str.c_str()), const_cast<gchar*>("-n"), const_cast<gchar*>(file_path.c_str()), nullptr };
	g_spawn_async(nullptr, av, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
}

void open_new_window_for_path(const std::string& target_dir) {
	if (g_primary_app && g_primary_app->desktop_mode) {
		spawn_inproc_fm_window(g_primary_app, target_dir);
		return;
	}
	std::string exe_str = get_self_exe_path();
	char* exe_path = const_cast<char*>(exe_str.c_str());
	if (target_dir == "computer:///") {
		gchar* argv_dv[] = { exe_path, const_cast<gchar*>("-driveview"), nullptr };
		g_spawn_async(nullptr, argv_dv, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
		return;
	}
	gchar* argv_spawn[] = { exe_path, const_cast<gchar*>("-n"), const_cast<gchar*>(target_dir.c_str()), nullptr };
	g_spawn_async(nullptr, argv_spawn, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
}

static gboolean on_window_key_press(GtkWidget*, GdkEventKey* event, gpointer data);
static gboolean on_window_button_press(GtkWidget*, GdkEventButton* event, gpointer data);
static void cleanup_fm_app_state(AppState* a) {
	if (!a) return;
	g_open_fm_apps.erase(a);
	if (a->trash_mon) { g_file_monitor_cancel(a->trash_mon); g_object_unref(a->trash_mon); a->trash_mon = nullptr; }
	a->media_player.on_track_changed = nullptr;
	a->media_player.on_autoplay_changed = nullptr;
	a->media_player.on_repeat_changed = nullptr;
	a->media_player.stop();
	a->search_engine.cancel();
	a->transfer_mgr.on_batch_finished = nullptr;
	if (a->thumb_refresh_timer != 0) { g_source_remove(a->thumb_refresh_timer); a->thumb_refresh_timer = 0; }
	if (a->typeahead_timer != 0) { g_source_remove(a->typeahead_timer); a->typeahead_timer = 0; }
	if (a->search_debounce_timer != 0) { g_source_remove(a->search_debounce_timer); a->search_debounce_timer = 0; }
	if (a->sel_span_status_timer != 0) { g_source_remove(a->sel_span_status_timer); a->sel_span_status_timer = 0; }
	cancel_slow_rename(a);
	if (a->dir_tree_store) { g_object_unref(a->dir_tree_store); a->dir_tree_store = nullptr; }
	a->config.dir_cache_max = 0;
	trim_dir_cache(a);
	clear_app_icon_cache(a);
	if (a->preview_raw_pixbuf) { g_object_unref(a->preview_raw_pixbuf); a->preview_raw_pixbuf = nullptr; }
	if (a->volume_monitor) {
		g_signal_handlers_disconnect_by_data(a->volume_monitor, a);
		g_object_unref(a->volume_monitor);
		a->volume_monitor = nullptr;
	}
	malloc_trim(0);
}

static void spawn_inproc_fm_window(AppState* base_app, const std::string& target_dir, const std::string& select_file) {
	if (!base_app) return;
	bool is_safe = (base_app->window && g_object_get_data(G_OBJECT(base_app->window), "tpp_safe_mode") != nullptr);
	auto* fm = new AppState();
	fm->desktop_mode = false;
	g_open_fm_apps.insert(fm);
	fm->volume_monitor = base_app->volume_monitor ? G_VOLUME_MONITOR(g_object_ref(base_app->volume_monitor)) : g_volume_monitor_get();
	if (!is_safe) {
		fm->config.load();
		load_folder_prefs(fm);
		load_desktop_prefs(fm);
	}
	fm->default_view_mode = fm->config.view_mode;
	media_preview_service::enabled_ref() = fm->service_media_preview;
	network_service::enabled_ref() = fm->service_network;
	media_preview_service::backend_ref() = fm->service_media_backend;
	fm->service_media_keys = base_app->service_media_keys;
	fm->desktop_theme = base_app->desktop_theme;
	fm->desktop_prefer_dark = base_app->desktop_prefer_dark;
	fm->transfer_mgr.debug_throttle_kbps = fm->config.debug_copy_throttle ? fm->config.debug_copy_kbps : 0;
	fm->bookmark_mgr.load();
	fm->plugin_cfg.load();
	fm->uca_mgr.load();
	fm->sendto_mgr.load();
	build_fm_window_ui(*fm);
	if (is_safe && fm->window) g_object_set_data(G_OBJECT(fm->window), "tpp_safe_mode", GINT_TO_POINTER(1));
	fm->transfer_mgr.on_progress_changed = [](uintptr_t xid, bool active, double frac, bool paused) {
		unity_service::set_window_progress(xid, active, frac, paused);
	};
	std::shared_ptr<GtkWidget*> fm_win_weak(new GtkWidget*(fm->window), [](GtkWidget** ptr) {
		if (*ptr) g_object_remove_weak_pointer(G_OBJECT(*ptr), reinterpret_cast<gpointer*>(ptr));
		delete ptr;
	});
	g_object_add_weak_pointer(G_OBJECT(*fm_win_weak), reinterpret_cast<gpointer*>(fm_win_weak.get()));
	fm->transfer_mgr.on_batch_finished = [fm, fm_win_weak]() {
		if (!*fm_win_weak || !fm || fm->window != *fm_win_weak) return;
		TabContext* t1 = get_tab_for_notebook(GTK_NOTEBOOK(fm->notebook));
		if (t1) { invalidate_dir_cache_for_path(fm, t1->current_path); populate_directory(fm, t1, t1->current_path); }
		TabContext* t2 = get_tab_for_notebook(GTK_NOTEBOOK(fm->secondary_notebook));
		if (t2) { invalidate_dir_cache_for_path(fm, t2->current_path); populate_directory(fm, t2, t2->current_path); }
	};
	if (!is_safe && fm->service_thunarx) fm->thunarx_host.load_directory(detect_thunarx_extensions_dir(), fm->plugin_cfg.disabled_plugins);
	create_new_tab(fm, target_dir);
	if (!select_file.empty()) { if (TabContext* t = get_active_tab(fm)) restore_selected_paths(fm, t, {select_file}); }
	gtk_widget_show_all(fm->window);
	if (!target_dir.empty()) stamp_x11_launch_uri(fm->window, target_dir.c_str(), static_cast<int>(target_dir.size()));
	if (fm->preview_text_scroll) gtk_widget_hide(fm->preview_text_scroll);
	apply_side_pane_mode(fm, fm->config.side_pane_mode, false);
	if (fm->config.show_preview_pane) toggle_preview_pane(fm, true, false);
	refresh_sidebar(fm);
	sync_sidebar_selection(fm, target_dir);
	gtk_window_present(GTK_WINDOW(fm->window));
}

void open_new_window(AppState* app) {
	std::string target_dir;
	TabContext* tab = get_active_tab(app);
	if (tab && !tab->current_path.empty()) target_dir = tab->current_path;
	else {
		const char* home = std::getenv("HOME");
		target_dir = home ? home : "/";
	}
	open_new_window_for_path(target_dir);
}
static std::unordered_map<dev_t, bool> g_dev_trash_cache;
static std::string g_last_trash_dir_cache;
bool can_trash_path(const std::string& path) {
	if (path.empty() || path == "trash:///" || path.rfind("unmounted://", 0) == 0 || path.find("/gvfs/") != std::string::npos) return false;
	std::string& last_dir_cache = g_last_trash_dir_cache;
	static bool last_dir_ok = false;
	size_t sl = path.rfind('/');
	if (sl != std::string::npos && sl > 0 && !last_dir_cache.empty() && path.compare(0, sl, last_dir_cache) == 0 && path.find('/', sl + 1) == std::string::npos) {
		return last_dir_ok;
	}
	auto& dev_trash_cache = g_dev_trash_cache;
	static dev_t home_dev = 0;
	static bool home_dev_init = false;
	if (!home_dev_init) {
		struct stat st_home{};
		const char* data_dir = g_get_user_data_dir();
		if (data_dir && stat(data_dir, &st_home) == 0) {
			home_dev = st_home.st_dev;
			home_dev_init = true;
		}
	}
	struct stat st_target{};
	bool has_target = (lstat(path.c_str(), &st_target) == 0);
	if (has_target) {
		auto cit = dev_trash_cache.find(st_target.st_dev);
		if (cit != dev_trash_cache.end()) return cit->second;
		if (home_dev_init && st_target.st_dev == home_dev) {
			dev_trash_cache[st_target.st_dev] = true;
			if (sl != std::string::npos && sl > 0) { last_dir_cache = path.substr(0, sl); last_dir_ok = true; }
			return true;
		}
	}
	std::error_code ec;
	fs::path p(path);
	fs::path real_parent = fs::weakly_canonical(p.parent_path(), ec);
	fs::path check_path = (!ec && !real_parent.empty()) ? (real_parent / p.filename()) : p;
	std::string cp_str = check_path.string();
	if (cp_str.rfind("/run/initramfs/memory/", 0) == 0) {
		if (has_target) dev_trash_cache[st_target.st_dev] = true;
		return true;
	}
	if (cp_str.rfind("/run/user/", 0) == 0 && cp_str.find("/gvfs/") != std::string::npos) {
		if (has_target) dev_trash_cache[st_target.st_dev] = false;
		return false;
	}
	GFile* gf = g_file_new_for_path(check_path.c_str());
	GFileInfo* info = g_file_query_info(gf, G_FILE_ATTRIBUTE_ACCESS_CAN_TRASH, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr);
	bool ok = false;
	if (info) {
		if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_ACCESS_CAN_TRASH)) {
			ok = g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_TRASH);
		}
		g_object_unref(info);
	}
	g_object_unref(gf);
	if (has_target) dev_trash_cache[st_target.st_dev] = ok;
	if (sl != std::string::npos && sl > 0) { last_dir_cache = path.substr(0, sl); last_dir_ok = ok; }
	return ok;
}

void perform_delete_paths(AppState* app, const std::vector<std::string>& paths, bool permanent) {
	if (paths.empty()) return;

	if (!permanent) {
		bool all_trashable = true;
		for (const auto& fp : paths) {
			if (!can_trash_path(fp)) { all_trashable = false; break; }
		}
		if (!all_trashable) {
			std::string msg = (paths.size() == 1)
				? ("\"" + fs::path(paths[0]).filename().string() + "\" is on an external drive or partition that does not support Trash.\n\nDo you want to permanently delete it instead?")
				: ("Some of the " + std::to_string(paths.size()) + " selected items are on a partition or USB drive that does not support Trash.\n\nDo you want to permanently delete them instead?");
			GtkWidget* dlg = gtk_message_dialog_new(
				GTK_WINDOW(app->window),
				GTK_DIALOG_MODAL,
				GTK_MESSAGE_WARNING,
				GTK_BUTTONS_NONE,
				"%s",
				msg.c_str()
			);
			gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Delete Permanently", GTK_RESPONSE_ACCEPT, nullptr);
			gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
			gint res = gtk_dialog_run(GTK_DIALOG(dlg));
			gtk_widget_destroy(dlg);
			if (res != GTK_RESPONSE_ACCEPT) return;

			std::error_code ec;
			for (const auto& fp : paths) {
				ec.clear();
				fs::remove_all(fp, ec);
			}
			if (app && app->desktop_mode && g_win7_desk) { g_win7_desk->forget_coords(paths); return; }
			remove_paths_from_open_tabs(app, paths);
			return;
		}
	}

	if (permanent) {
		std::string msg = (paths.size() == 1)
			? ("Are you sure you want to permanently delete \"" + fs::path(paths[0]).filename().string() + "\"?\n\nIf you delete a file, it is permanently lost.")
			: ("Are you sure you want to permanently delete the " + std::to_string(paths.size()) + " selected items?\n\nIf you delete a file, it is permanently lost.");

		GtkWidget* dlg = gtk_message_dialog_new(
			GTK_WINDOW(app->window),
			GTK_DIALOG_MODAL,
			GTK_MESSAGE_WARNING,
			GTK_BUTTONS_NONE,
			"%s",
			msg.c_str()
		);
		gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Delete", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);

		gint res = gtk_dialog_run(GTK_DIALOG(dlg));
		gtk_widget_destroy(dlg);
		if (res != GTK_RESPONSE_ACCEPT) return;

		std::error_code ec;
		for (const auto& fp : paths) {
			ec.clear();
			fs::remove_all(fp, ec);
		}
		if (app && app->desktop_mode && g_win7_desk) g_win7_desk->forget_coords(paths);
	} else {
		fs::path trash_files = fs::path(g_get_user_data_dir()) / "Trash/files";
		fs::path trash_info  = fs::path(g_get_user_data_dir()) / "Trash/info";
		std::error_code ec;
		fs::create_directories(trash_files, ec);
		fs::create_directories(trash_info, ec);

		for (const auto& fp : paths) {
			ec.clear();
			GFile* gf = g_file_new_for_path(fp.c_str());
			GError* err = nullptr;
			bool ok = g_file_trash(gf, nullptr, &err);
			g_object_unref(gf);
			if (ok) {
				if (err) g_error_free(err);
			} else {
				if (err) g_error_free(err);
				fs::path src(fp);
				if (fs::symlink_status(src, ec).type() == fs::file_type::not_found) continue;
				std::string base_name = src.filename().string();
				std::string dest_name = base_name;
				int idx = 2;
				while (fs::symlink_status(trash_files / dest_name, ec).type() != fs::file_type::not_found ||
					   fs::symlink_status(trash_info / (dest_name + ".trashinfo"), ec).type() != fs::file_type::not_found) {
					dest_name = src.stem().string() + "." + std::to_string(idx++) + src.extension().string();
				}
				fs::path dst_file = trash_files / dest_name;
				fs::rename(src, dst_file, ec);
				if (ec) {
					ec.clear();
					fs::copy(src, dst_file, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
					if (!ec) {
						std::error_code rm_ec;
						fs::remove_all(src, rm_ec);
					} else {
						std::error_code clean_ec;
						fs::remove_all(dst_file, clean_ec);
					}
				}
				if (!ec) {
					std::time_t now = std::time(nullptr);
					char tbuf[64];
					struct tm tb{}; localtime_r(&now, &tb); std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%dT%H:%M:%S", &tb);
					gchar* esc_path = g_uri_escape_string(fp.c_str(), "/", TRUE);
					std::ofstream info_out(trash_info / (dest_name + ".trashinfo"));
					info_out << "[Trash Info]\n";
					info_out << "Path=" << (esc_path ? esc_path : fp) << "\n";
					info_out << "DeletionDate=" << tbuf << "\n";
					if (esc_path) g_free(esc_path);
				}
			}
		}
		update_trash_sidebar_icon(app, true);
	}

	if (app && app->desktop_mode && g_win7_desk) { g_win7_desk->reload(); return; }
	remove_paths_from_open_tabs(app, paths);
}

static bool perform_typeahead_jump(AppState* app, TabContext* tab, const std::string& q_raw) {
	if (!app || !tab || !tab->store || q_raw.empty()) return false;
	std::string q = to_lower(q_raw);
	GtkTreeModel* mdl = GTK_TREE_MODEL(tab->store);
	GtkTreeIter iter;
	gboolean valid = gtk_tree_model_get_iter_first(mdl, &iter);

	GtkTreePath* prefix_match = nullptr;
	GtkTreePath* substr_match = nullptr;

	while (valid) {
		gchar* name = nullptr;
		gtk_tree_model_get(mdl, &iter, COL_NAME, &name, -1);
		if (name) {
			std::string nlow = to_lower(name);
			g_free(name);
			if (!prefix_match && nlow.rfind(q, 0) == 0) {
				prefix_match = gtk_tree_model_get_path(mdl, &iter);
				break;
			}
			if (!substr_match && nlow.find(q) != std::string::npos) {
				substr_match = gtk_tree_model_get_path(mdl, &iter);
			}
		}
		valid = gtk_tree_model_iter_next(mdl, &iter);
	}

	GtkTreePath* target = prefix_match ? prefix_match : substr_match;
	if (prefix_match && substr_match) gtk_tree_path_free(substr_match);
	if (!target) return false;

	const char* view = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
	std::string vname = view ? view : "icon";

	if (vname == "details") {
		GtkTreeView* tv = GTK_TREE_VIEW(tab->tree_view);
		GtkTreeSelection* sel = gtk_tree_view_get_selection(tv);
		gtk_tree_selection_unselect_all(sel);
		gtk_tree_selection_select_path(sel, target);
		gtk_tree_view_set_cursor(tv, target, nullptr, FALSE);
		gtk_tree_view_scroll_to_cell(tv, target, nullptr, FALSE, 0.0f, 0.0f);
	} else {
		GtkIconView* iv = GTK_ICON_VIEW((vname == "compact") ? tab->compact_view : tab->icon_view);
		gtk_icon_view_unselect_all(iv);
		gtk_icon_view_select_path(iv, target);
		gtk_icon_view_set_cursor(iv, target, nullptr, FALSE);
		gtk_icon_view_scroll_to_path(iv, target, FALSE, 0.0f, 0.0f);
	}

	gtk_tree_path_free(target);
	update_selection_statusbar(app, tab);
	return true;
}

static bool is_delete_key_event(const GdkEventKey* ev) {
	if (ev->keyval == GDK_KEY_Delete || ev->keyval == GDK_KEY_KP_Delete || ((ev->state & GDK_SHIFT_MASK) && ev->keyval == GDK_KEY_KP_Decimal)) return true;
	GdkKeymap* km = gdk_keymap_get_for_display(gdk_display_get_default());
	guint kv = 0;
	if (km && gdk_keymap_translate_keyboard_state(km, ev->hardware_keycode, static_cast<GdkModifierType>(0), ev->group, &kv, nullptr, nullptr, nullptr)) {
		return kv == GDK_KEY_Delete || kv == GDK_KEY_KP_Delete;
	}
	return false;
}


static gboolean on_window_key_press(GtkWidget*, GdkEventKey* event, gpointer data) {
	auto* app = static_cast<AppState*>(data);
	cancel_slow_rename(app);
	bool ctrl = (event->state & GDK_CONTROL_MASK) != 0;
	bool shift = (event->state & GDK_SHIFT_MASK) != 0;

	if (event->keyval == GDK_KEY_F12 && app->term_revealer && GTK_IS_REVEALER(app->term_revealer)) {
		bool vis = !gtk_revealer_get_reveal_child(GTK_REVEALER(app->term_revealer));
		gtk_revealer_set_reveal_child(GTK_REVEALER(app->term_revealer), vis);
		if (vis && app->term_entry) gtk_widget_grab_focus(app->term_entry);
		return TRUE;
	}
	if (event->keyval == GDK_KEY_F1) {
		show_plugins_and_uca_dialog(GTK_WINDOW(app->window), &app->thunarx_host, &app->plugin_cfg, &app->uca_mgr, &app->sendto_mgr, &app->config, nullptr, true);
		return TRUE;
	}
	if (event->keyval == GDK_KEY_F3) {
		bool active = (app->search_bar && GTK_IS_REVEALER(app->search_bar) && gtk_revealer_get_reveal_child(GTK_REVEALER(app->search_bar)));
		toggle_search_bar(app, !active);
		return TRUE;
	}
	if ((event->state & GDK_MOD1_MASK) && !ctrl && !shift) {
		TabContext* nav_tab = get_active_tab(app);
		if (nav_tab) {
			if (event->keyval == GDK_KEY_Left || event->keyval == GDK_KEY_KP_Left) {
				go_back(app, nav_tab);
				return TRUE;
			}
			if (event->keyval == GDK_KEY_Right || event->keyval == GDK_KEY_KP_Right) {
				go_forward(app, nav_tab);
				return TRUE;
			}
			if (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up) {
				if (nav_tab->current_path != "computer:///" && nav_tab->current_path != "trash:///") {
					fs::path parent = fs::path(nav_tab->current_path).parent_path();
					if (!parent.empty()) navigate_to(app, nav_tab, parent.string());
				}
				return TRUE;
			}
		}
	}
	if (event->keyval == GDK_KEY_F4) {
		bool vis = app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook);
		toggle_split_view(app, !vis);
		return TRUE;
	}
	if ((event->state & GDK_MOD1_MASK) && !ctrl && !shift && (event->keyval == GDK_KEY_s || event->keyval == GDK_KEY_S)) {
		if (app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook)) {
			GtkWidget* next_nb = (app->active_notebook == app->notebook) ? app->secondary_notebook : app->notebook;
			set_active_pane(app, next_nb);
			if (GtkWidget* vw = get_tab_active_view_widget(get_active_tab(app))) gtk_widget_grab_focus(vw);
		}
		return TRUE;
	}
	if (ctrl && shift && (event->keyval == GDK_KEY_n || event->keyval == GDK_KEY_N)) {
		create_folder_and_rename(app);
		return TRUE;
	}
	if (ctrl && shift && (event->keyval == GDK_KEY_space || event->keyval == GDK_KEY_KP_Space)) {
		select_between_endpoints(app, get_active_tab(app));
		return TRUE;
	}

	GtkWidget* focused = gtk_window_get_focus(GTK_WINDOW(app->window));
	if (!focused || !GTK_IS_EDITABLE(focused)) {
		TabContext* tab = get_active_tab(app);
		bool alt = (event->state & GDK_MOD1_MASK) != 0;
		if (app->desktop_mode && g_win7_desk && !ctrl && !alt) {
			if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
				if (!g_win7_desk->selected.empty()) { g_win7_desk->activate_selected(); return TRUE; }
			}
			if (event->keyval == GDK_KEY_Left || event->keyval == GDK_KEY_KP_Left) { g_win7_desk->navigate_arrow(-1, 0, shift); return TRUE; }
			if (event->keyval == GDK_KEY_Right || event->keyval == GDK_KEY_KP_Right) { g_win7_desk->navigate_arrow(1, 0, shift); return TRUE; }
			if (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up) { g_win7_desk->navigate_arrow(0, -1, shift); return TRUE; }
			if (event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down) { g_win7_desk->navigate_arrow(0, 1, shift); return TRUE; }
		}
		if (tab && !ctrl && !alt) {
			if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
				auto paths = get_selected_paths(tab);
				if (!paths.empty()) {
					app->typeahead_query.clear();
					if (app->typeahead_timer != 0) { g_source_remove(app->typeahead_timer); app->typeahead_timer = 0; }
					std::error_code lec;
					if (paths.size() == 1) {
						const std::string& fp = paths[0];
						if (fp == "connect://server") {
							show_network_connect_dialog_for_app(app, tab);
						} else if (fp.find("://") != std::string::npos && fp.rfind("file://", 0) != 0 && fp.rfind("trash://", 0) != 0 && fp.rfind("computer://", 0) != 0 && fp.rfind("unmounted://", 0) != 0 && !archive_vfs::is_archive_uri(fp)) {
							open_network_uri_in_app(app, tab, fp);
						} else if (archive_vfs::is_archive_uri(fp)) {
							bool sub_dir = false;
							GtkTreeIter it;
							for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(tab->store), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(tab->store), &it)) {
								gchar* mp = nullptr; gboolean is_d = FALSE;
								gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &it, COL_PATH, &mp, COL_IS_DIR, &is_d, -1);
								bool m = (mp && fp == mp); g_free(mp);
								if (m) { sub_dir = is_d; break; }
							}
							if (sub_dir) navigate_to(app, tab, fp);
							else open_archive_entry_external(app, tab, fp);
						} else if (fs::is_directory(fp, lec)) {
							navigate_to(app, tab, fp);
						} else if (!app->desktop_mode && archive_vfs::is_browsable_archive(fp)) {
							navigate_to(app, tab, archive_vfs::make_archive_uri(fp));
						} else {
							launch_local_file_uri(fp);
						}
					} else {
						for (const auto& fp : paths) {
							if (archive_vfs::is_archive_uri(fp)) {
								bool sub_d = false;
								GtkTreeIter it;
								for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(tab->store), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(tab->store), &it)) {
									gchar* mp = nullptr; gboolean is_d = FALSE;
									gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &it, COL_PATH, &mp, COL_IS_DIR, &is_d, -1);
									bool m = (mp && fp == mp); g_free(mp);
									if (m) { sub_d = is_d; break; }
								}
								if (sub_d) create_new_tab(app, fp);
								else open_archive_entry_external(app, tab, fp);
							} else if (fs::is_directory(fp, lec)) create_new_tab(app, fp);
							else launch_local_file_uri(fp);
						}
					}
					return TRUE;
				}
			}
			if (event->keyval == GDK_KEY_Escape && app->typeahead_query.empty() && !g_cut_paths_set.empty()) {
				g_cut_paths_set.clear();
				app->clipboard_is_cut = false;
				redraw_all_tabs_cut_state(app);
				return TRUE;
			}
			if (event->keyval == GDK_KEY_Escape && !app->typeahead_query.empty()) {
				app->typeahead_query.clear();
				if (app->typeahead_timer != 0) { g_source_remove(app->typeahead_timer); app->typeahead_timer = 0; }
				update_selection_statusbar(app, tab);
				return TRUE;
			}
			if (event->keyval == GDK_KEY_Escape && app->typeahead_query.empty() &&
			    app->search_bar && GTK_IS_REVEALER(app->search_bar) &&
			    gtk_revealer_get_reveal_child(GTK_REVEALER(app->search_bar))) {
				toggle_search_bar(app, false);
				return TRUE;
			}
			if (event->keyval == GDK_KEY_BackSpace) {
				if (app->typeahead_query.empty()) {
					if (!shift) go_back(app, tab);
					else go_forward(app, tab);
					return TRUE;
				}
				app->typeahead_query.pop_back();
				if (app->typeahead_timer != 0) g_source_remove(app->typeahead_timer);
				app->typeahead_timer = g_timeout_add(1200, +[](gpointer d) -> gboolean {
					auto* a = static_cast<AppState*>(d);
					a->typeahead_query.clear();
					a->typeahead_timer = 0;
					return G_SOURCE_REMOVE;
				}, app);
				if (!app->typeahead_query.empty()) {
					perform_typeahead_jump(app, tab, app->typeahead_query);
					gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
					gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, ("Jump to: " + app->typeahead_query).c_str());
				} else {
					update_selection_statusbar(app, tab);
				}
				return TRUE;
			}
			guint32 uni = gdk_keyval_to_unicode(event->keyval);
			if (is_delete_key_event(event)) uni = 0;
			if (uni >= 32 && uni != 127 && !(uni == ' ' && app->typeahead_query.empty())) {
				char utf8_buf[8] = {0};
				int len = g_unichar_to_utf8(uni, utf8_buf);
				if (len > 0) {
					app->typeahead_query.append(utf8_buf, len);
					if (app->typeahead_timer != 0) g_source_remove(app->typeahead_timer);
					app->typeahead_timer = g_timeout_add(1200, +[](gpointer d) -> gboolean {
						auto* a = static_cast<AppState*>(d);
						a->typeahead_query.clear();
						a->typeahead_timer = 0;
						return G_SOURCE_REMOVE;
					}, app);
					bool matched = perform_typeahead_jump(app, tab, app->typeahead_query);
					gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
					std::string msg = matched
						? ("Jump to: " + app->typeahead_query)
						: ("Jump to: " + app->typeahead_query + " (no match)");
					gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, msg.c_str());
					return TRUE;
				}
			}
		}
		if (event->keyval == GDK_KEY_F5) {
			if (get_other_notebook(app) && tab) transfer_to_other_pane(app, false);
			else { app_refresh_active_dir(app); show_desktop_osd(app, "Desktop Refreshed"); }
			return TRUE;
		}
		if (event->keyval == GDK_KEY_F6 && tab) {
			transfer_to_other_pane(app, true);
			return TRUE;
		}
		auto get_desk_real_sel = [&]() -> std::vector<std::string> {
			std::vector<std::string> out;
			if (!g_win7_desk) return out;
			for (const auto& sp : g_win7_desk->selected) {
				if (fs::path(sp).parent_path().string() == app->desktop_dir) out.push_back(sp);
			}
			return out;
		};
		if (event->keyval == GDK_KEY_F2 && (tab || (app->desktop_mode && g_win7_desk))) {
			if (tab && (archive_vfs::is_archive_uri(tab->current_path) || tab->current_path == "trash:///" || tab->current_path == "computer:///")) return TRUE;
			auto paths = (app->desktop_mode && g_win7_desk) ? get_desk_real_sel() : get_selected_paths(tab);
			if (paths.size() == 1) {
				show_rename_dialog(app, paths[0]);
				return TRUE;
			} else if (paths.size() > 1) {
				app_open_bulk_rename(app, paths);
				return TRUE;
			}
		}
		if (ctrl && !shift && (event->keyval == GDK_KEY_x || event->keyval == GDK_KEY_X) && (tab || (app->desktop_mode && g_win7_desk))) {
			auto paths = (app->desktop_mode && g_win7_desk) ? get_desk_real_sel() : get_selected_paths(tab);
			if (!paths.empty()) {
				set_system_file_clipboard(app, paths, true);
				std::string cmsg = "Cut " + std::to_string(paths.size()) + " item(s)";
				show_desktop_osd(app, cmsg);
				if (app->statusbar) { gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx); gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, cmsg.c_str()); }
				return TRUE;
			}
		}
		if (ctrl && shift && (event->keyval == GDK_KEY_c || event->keyval == GDK_KEY_C) && (tab || (app->desktop_mode && g_win7_desk))) {
			auto paths = (app->desktop_mode && g_win7_desk) ? get_desk_real_sel() : get_selected_paths(tab);
			if (!paths.empty()) {
				std::string joined;
				for (size_t i = 0; i < paths.size(); ++i) {
					if (i > 0) joined += "\n";
					joined += paths[i];
				}
				gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), joined.c_str(), -1);
				std::string pmsg = "Copied " + std::to_string(paths.size()) + " path(s) to clipboard";
				show_desktop_osd(app, pmsg);
				if (app->statusbar) {
					gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
					gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, pmsg.c_str());
				}
				return TRUE;
			}
		}
		if (ctrl && !shift && (event->keyval == GDK_KEY_c || event->keyval == GDK_KEY_C) && (tab || (app->desktop_mode && g_win7_desk))) {
			auto paths = (app->desktop_mode && g_win7_desk) ? get_desk_real_sel() : get_selected_paths(tab);
			if (!paths.empty()) {
				set_system_file_clipboard(app, paths, false);
				std::string cpmsg = "Copied " + std::to_string(paths.size()) + " item(s)";
				show_desktop_osd(app, cpmsg);
				if (app->statusbar) { gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx); gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, cpmsg.c_str()); }
				return TRUE;
			}
		}
		if (ctrl && !shift && (event->keyval == GDK_KEY_a || event->keyval == GDK_KEY_A)) {
			if (app->desktop_mode && g_win7_desk) {
				for (const auto& it : g_win7_desk->items) g_win7_desk->selected.insert(it.path);
				g_win7_desk->update_selection_styles();
				return TRUE;
			}
			if (tab) { select_all_in_tab(app, tab); return TRUE; }
		}
		if (ctrl && !shift && (event->keyval == GDK_KEY_m || event->keyval == GDK_KEY_M) && (tab || (app->desktop_mode && g_win7_desk))) {
			auto paths = (app->desktop_mode && g_win7_desk) ? get_desk_real_sel() : get_selected_paths(tab);
			if (!paths.empty()) {
				create_symlinks_for_paths(app, paths);
				return TRUE;
			}
		}

		if (ctrl && shift && (event->keyval == GDK_KEY_v || event->keyval == GDK_KEY_V) && tab) {
			auto sel = get_selected_paths(tab);
			std::error_code pec;
			if (sel.size() == 1 && fs::is_directory(sel[0], pec) && load_clipboard_into_app(app)) {
				bool is_mv = app->clipboard_is_cut;
				auto srcs = app->clipboard_paths;
				if (is_mv) { app->clipboard_paths.clear(); g_cut_paths_set.clear(); redraw_all_tabs_cut_state(app); gtk_clipboard_clear(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD)); }
				app->transfer_mgr.enqueue(GTK_WINDOW(app->window), srcs, sel[0], is_mv);
				return TRUE;
			}
		}
		if (ctrl && !shift && (event->keyval == GDK_KEY_v || event->keyval == GDK_KEY_V)) {
			if (load_clipboard_into_app(app)) {
				if (app->desktop_mode && !app->desktop_dir.empty()) {
					std::vector<std::string> srcs, arc_srcs;
					for (const auto& s : app->clipboard_paths) {
						if (archive_vfs::is_archive_uri(s)) arc_srcs.push_back(s);
						else srcs.push_back(s);
					}
					bool is_mv = app->clipboard_is_cut;
					if (is_mv) { app->clipboard_paths.clear(); g_cut_paths_set.clear(); }
					if (!arc_srcs.empty()) paste_archive_uris_async(app, std::move(arc_srcs), app->desktop_dir, [app](const std::string& d) { invalidate_dir_cache_for_path(app, d); });
					if (!srcs.empty()) app->transfer_mgr.enqueue(GTK_WINDOW(app->window), srcs, app->desktop_dir, is_mv);
				} else {
					do_paste(app);
				}
				return TRUE;
			}
		}
		if (is_delete_key_event(event)) {
			if (app->desktop_mode && g_win7_desk && !g_win7_desk->selected.empty()) {
				std::vector<std::string> real_paths;
				for (const auto& sp : g_win7_desk->selected) {
					if (fs::path(sp).parent_path().string() == app->desktop_dir) real_paths.push_back(sp);
				}
				if (!real_paths.empty() && !ctrl && !alt) {
					if (shift) {
						perform_delete_paths(app, real_paths, true);
						if (g_win7_desk) {
			g_idle_add(+[](gpointer) -> gboolean {
				if (g_win7_desk) g_win7_desk->reload();
				return G_SOURCE_REMOVE;
			}, nullptr);
		}
		g_timeout_add(600, +[](gpointer) -> gboolean { malloc_trim(0); return G_SOURCE_REMOVE; }, nullptr);
					} else {
						win7_desk_trash_with_confirm(app, real_paths);
					}
				}
				return TRUE;
			}
			if (tab && tab->current_path == "trash:///") {
				auto paths = get_selected_paths(tab);
				if (!paths.empty() && !ctrl && !alt) {
					std::vector<std::string> real_trash;
					fs::path tf = fs::path(g_get_user_data_dir()) / "Trash/files";
					fs::path ti = fs::path(g_get_user_data_dir()) / "Trash/info";
					for (const auto& u : paths) {
						if (u.rfind("trash:///", 0) != 0) continue;
						gchar* un = g_uri_unescape_string(u.c_str() + 9, nullptr);
						std::string bn = un ? un : (u.c_str() + 9); g_free(un);
						if (!bn.empty() && bn.find('/') == std::string::npos) {
							real_trash.push_back((tf / bn).string());
							real_trash.push_back((ti / (bn + ".trashinfo")).string());
						}
					}
					if (!real_trash.empty()) {
						perform_delete_paths(app, real_trash, true);
						update_trash_sidebar_icon(app, true);
					}
					return TRUE;
				}
			}
			if (tab && tab->current_path != "computer:///" && tab->current_path != "trash:///") {
				auto paths = get_selected_paths(tab);
				if (!paths.empty()) {
					if (archive_vfs::is_archive_uri(tab->current_path)) {
						if (!ctrl && !alt) delete_archive_uris_async(app, paths);
					} else if (!ctrl && !alt) perform_delete_paths(app, paths, shift);
					return TRUE;
				}
			}
		}
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_e || event->keyval == GDK_KEY_E)) {
		toggle_side_pane_tree(app);
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_b || event->keyval == GDK_KEY_B)) {
		toggle_side_pane_visible(app);
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_p || event->keyval == GDK_KEY_P)) {
		bool vis = (app->preview_revealer && GTK_IS_REVEALER(app->preview_revealer) && gtk_revealer_get_reveal_child(GTK_REVEALER(app->preview_revealer)));
		toggle_preview_pane(app, !vis);
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_h || event->keyval == GDK_KEY_H)) {
		toggle_hidden_files(app);
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_l || event->keyval == GDK_KEY_L)) {
		const char* cur = gtk_stack_get_visible_child_name(GTK_STACK(app->path_stack));
		set_addressbar_mode(app, std::string(cur) != "entry");
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_f || event->keyval == GDK_KEY_F)) {
		bool active = (app->search_bar && GTK_IS_REVEALER(app->search_bar) && gtk_revealer_get_reveal_child(GTK_REVEALER(app->search_bar)));
		toggle_search_bar(app, !active);
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_i || event->keyval == GDK_KEY_I)) {
		show_filter_by_pattern_dialog(app);
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_s || event->keyval == GDK_KEY_S)) {
		show_select_by_pattern_dialog(app);
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_d || event->keyval == GDK_KEY_D)) {
		TabContext* tab = get_active_tab(app);
		if (tab && app->bookmark_mgr.add_bookmark(tab->current_path)) {
			refresh_sidebar(app);
			sync_sidebar_selection(app, tab->current_path);
			gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
			gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Added folder to GTK3 bookmarks");
		}
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_n || event->keyval == GDK_KEY_N)) {
		open_new_window(app);
		return TRUE;
	}
	if (ctrl && shift && (event->keyval == GDK_KEY_t || event->keyval == GDK_KEY_T)) {
		if (!app->closed_tabs_history.empty()) {
			std::string reopen = std::move(app->closed_tabs_history.back());
			app->closed_tabs_history.pop_back();
			create_new_tab(app, reopen);
		}
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_t || event->keyval == GDK_KEY_T)) {
		TabContext* tab = get_active_tab(app);
		const char* home = std::getenv("HOME");
		create_new_tab(app, (tab && !tab->current_path.empty()) ? tab->current_path : (home ? home : "/"));
		return TRUE;
	}
	if (ctrl && (event->keyval == GDK_KEY_Tab || event->keyval == GDK_KEY_ISO_Left_Tab ||
	             event->keyval == GDK_KEY_Page_Down || event->keyval == GDK_KEY_Page_Up)) {
		GtkNotebook* nb = get_current_notebook(app);
		int n = nb ? gtk_notebook_get_n_pages(nb) : 0;
		if (n > 1) {
			int cur = gtk_notebook_get_current_page(nb);
			bool back = shift || (event->keyval == GDK_KEY_ISO_Left_Tab) || (event->keyval == GDK_KEY_Page_Up);
			int next = back ? ((cur - 1 + n) % n) : ((cur + 1) % n);
			gtk_notebook_set_current_page(nb, next);
		}
		return TRUE;
	}
	if ((event->state & GDK_MOD1_MASK) && !ctrl && !shift && event->keyval >= GDK_KEY_1 && event->keyval <= GDK_KEY_9) {
		GtkNotebook* nb = get_current_notebook(app);
		int n = nb ? gtk_notebook_get_n_pages(nb) : 0;
		if (n > 0) {
			int idx = static_cast<int>(event->keyval - GDK_KEY_1);
			if (event->keyval == GDK_KEY_9 || idx >= n) idx = n - 1;
			gtk_notebook_set_current_page(nb, idx);
		}
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_w || event->keyval == GDK_KEY_W)) {
		TabContext* tab = get_active_tab(app);
		if (tab) close_tab_widget(app, tab->overlay ? tab->overlay : tab->stack);
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_plus || event->keyval == GDK_KEY_equal || event->keyval == GDK_KEY_KP_Add)) {
		change_zoom(app, 16);
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_minus || event->keyval == GDK_KEY_KP_Subtract)) {
		change_zoom(app, -16);
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_1 || event->keyval == GDK_KEY_KP_1)) {
		set_active_view_mode(app, "icon");
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_2 || event->keyval == GDK_KEY_KP_2)) {
		set_active_view_mode(app, "details");
		return TRUE;
	}
	if (ctrl && !shift && (event->keyval == GDK_KEY_3 || event->keyval == GDK_KEY_KP_3)) {
		set_active_view_mode(app, "compact");
		return TRUE;
	}
	if ((event->state & GDK_CONTROL_MASK) && (event->keyval == GDK_KEY_0 || event->keyval == GDK_KEY_KP_0)) {
		change_zoom(app, 0);
		return TRUE;
	}
	return FALSE;
}

static gboolean on_window_button_press(GtkWidget*, GdkEventButton* event, gpointer data) {
	auto* app = static_cast<AppState*>(data);
	TabContext* tab = get_active_tab(app);
	if (!tab) return FALSE;
	if (event->button == 8) { go_back(app, tab); return TRUE; }
	if (event->button == 9) { go_forward(app, tab); return TRUE; }
	return FALSE;
}

static void on_up_clicked(GtkButton*, gpointer data) {
	auto* a = static_cast<AppState*>(data);
	TabContext* tab = get_active_tab(a);
	if (tab && archive_vfs::is_archive_uri(tab->current_path)) {
		auto [arc_f, inner] = archive_vfs::split_archive_uri(tab->current_path);
		if (inner.empty()) navigate_to(a, tab, fs::path(arc_f).parent_path().string());
		else {
			size_t sl = inner.rfind('/');
			navigate_to(a, tab, archive_vfs::make_archive_uri(arc_f, sl == std::string::npos ? "" : inner.substr(0, sl)));
		}
	} else if (tab && tab->current_path != "computer:///" && tab->current_path != "trash:///") {
		fs::path parent = fs::path(tab->current_path).parent_path();
		if (!parent.empty()) navigate_to(a, tab, parent.string());
	}
}

static void on_new_tab_clicked(GtkButton*, gpointer data) {
	auto* a = static_cast<AppState*>(data);
	TabContext* tab = get_active_tab(a);
	if (tab && !tab->current_path.empty()) create_new_tab(a, tab->current_path);
	else {
		const char* home = std::getenv("HOME");
		create_new_tab(a, home ? home : "/");
	}
}

static std::vector<std::string> scan_dir_completions(const std::string& raw_in) {
	std::string input = raw_in;
	if (!input.empty() && input[0] == '~') {
		const char* hm = std::getenv("HOME");
		if (hm) input = std::string(hm) + input.substr(1);
	}
	if (input.empty() || input[0] != '/') return {};
	size_t slash = input.rfind('/');
	std::string dir_str = (slash == 0) ? "/" : input.substr(0, slash);
	std::string prefix = input.substr(slash + 1);
	std::string prefix_low = to_lower(prefix);
	DIR* dp = opendir(dir_str.c_str());
	if (!dp) return {};
	int dfd = dirfd(dp);
	std::string base_slash = (dir_str == "/") ? "/" : (dir_str + "/");
	std::vector<std::string> matches;
	struct dirent* de = nullptr;
	while ((de = readdir(dp)) != nullptr) {
		const char* dname = de->d_name;
		if (dname[0] == '.' && (dname[1] == '\0' || (dname[1] == '.' && dname[2] == '\0'))) continue;
		if (prefix.empty() && dname[0] == '.') continue;
		std::string fn(dname);
		if (!prefix.empty() && to_lower(fn).rfind(prefix_low, 0) != 0) continue;
		struct stat st{};
		if (fstatat(dfd, dname, &st, 0) != 0 || !S_ISDIR(st.st_mode)) continue;
		matches.push_back(base_slash + fn + "/");
		if (matches.size() >= 64) break;
	}
	closedir(dp);
	std::sort(matches.begin(), matches.end());
	return matches;
}

static void update_path_completion_model(GtkListStore* comp_store, const std::string& raw_in, std::vector<std::string>* out_matches = nullptr) {
	if (!comp_store) return;
	gtk_list_store_clear(comp_store);
	auto matches = scan_dir_completions(raw_in);
	for (const auto& m : matches) {
		GtkTreeIter it;
		gtk_list_store_append(comp_store, &it);
		gtk_list_store_set(comp_store, &it, 0, m.c_str(), -1);
	}
	if (out_matches) *out_matches = std::move(matches);
}

static void on_path_activate(GtkEntry* entry, gpointer data) {
	auto* a = static_cast<AppState*>(data);
	std::string path = gtk_entry_get_text(entry);
	if (!path.empty() && path[0] == '~' && (path.size() == 1 || path[1] == '/')) {
		if (const char* hm = std::getenv("HOME")) path = std::string(hm) + path.substr(1);
	}
	TabContext* tab = get_active_tab(a);
	if (network_service::enabled_ref() && path.find("://") != std::string::npos &&
	    path.rfind("file://", 0) != 0 && path.rfind("trash://", 0) != 0 &&
	    path.rfind("computer://", 0) != 0 && path.rfind("network://", 0) != 0 &&
	    !archive_vfs::is_archive_uri(path)) {
		open_network_uri_in_app(a, tab, path);
		return;
	}
	if (tab) navigate_to(a, tab, path);
	else create_new_tab(a, path);
}

static void mount_volume_and_open(AppState* app, GVolume* vol, bool open_new_tab_flag) {
	if (!app || !vol) return;
	GMountOperation* op = gtk_mount_operation_new(GTK_WINDOW(app->window));

	struct MountCtx {
		AppState* app;
		GtkWidget* win;
		GVolume* vol;
		bool new_tab;
	};
	set_window_busy_cursor(app->window, true);
	auto* mctx = new MountCtx{app, app->window, G_VOLUME(g_object_ref(vol)), open_new_tab_flag};
	if (mctx->win) g_object_add_weak_pointer(G_OBJECT(mctx->win), reinterpret_cast<gpointer*>(&mctx->win));

	g_volume_mount(vol, G_MOUNT_MOUNT_NONE, op, nullptr, +[](GObject* src_obj, GAsyncResult* res, gpointer d) {
		auto* c = static_cast<MountCtx*>(d);
		GVolume* v = G_VOLUME(src_obj);
		GError* err = nullptr;
		bool ok = g_volume_mount_finish(v, res, &err);
		if (!c->win || !c->app || c->app->window != c->win) {
			if (err) g_error_free(err);
			g_object_unref(c->vol);
			delete c;
			return;
		}
		set_window_busy_cursor(c->win, false);
		g_object_remove_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(&c->win));
		if (!ok) {
			if (err) {
				if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
					GtkWidget* md = gtk_message_dialog_new(
						GTK_WINDOW(c->app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
						"Failed to mount volume: %s", err->message);
					gtk_dialog_run(GTK_DIALOG(md));
					gtk_widget_destroy(md);
				}
				g_error_free(err);
			}
		} else {
			refresh_sidebar(c->app);
			if (c->app->desktop_mode) app_refresh_active_dir(c->app);
			GMount* mnt = g_volume_get_mount(v);
			if (mnt) {
				GFile* root = g_mount_get_root(mnt);
				char* mpath = g_file_get_path(root);
				if (mpath) {
					if (c->app->desktop_mode) {
						if (c->new_tab) open_new_window_for_path(mpath);
					} else if (c->new_tab) {
						create_new_tab(c->app, mpath);
					} else {
						TabContext* tab = get_active_tab(c->app);
						if (tab) navigate_to(c->app, tab, mpath);
						else create_new_tab(c->app, mpath);
					}
					g_free(mpath);
				}
				g_object_unref(root);
				g_object_unref(mnt);
			}
		}
		g_object_unref(c->vol);
		delete c;
	}, mctx);

	g_object_unref(op);
}

static std::string detect_busy_processes_on_mount(const std::string& mount_path) {
	if (mount_path.empty()) return "";
	std::string mnorm = mount_path;
	while (mnorm.size() > 1 && mnorm.back() == '/') mnorm.pop_back();
	std::vector<std::string> hits;
	std::unordered_set<pid_t> seen_pids;
	DIR* dp = opendir("/proc");
	if (dp) {
		struct dirent* de = nullptr;
		char lbuf[4096], cbuf[128];
		while ((de = readdir(dp)) != nullptr && hits.size() < 8) {
			if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
			pid_t pid = static_cast<pid_t>(std::atoi(de->d_name));
			if (pid <= 1 || seen_pids.count(pid)) continue;
			std::string pdir = std::string("/proc/") + de->d_name;
			bool busy = false;
			ssize_t cl = readlink((pdir + "/cwd").c_str(), lbuf, sizeof(lbuf) - 1);
			if (cl > 0) {
				lbuf[cl] = '\0';
				std::string cwd(lbuf, cl);
				if (cwd == mnorm || cwd.rfind(mnorm + "/", 0) == 0) busy = true;
			}
			if (!busy) {
				if (DIR* fdp = opendir((pdir + "/fd").c_str())) {
					struct dirent* fde = nullptr;
					while ((fde = readdir(fdp)) != nullptr) {
						if (fde->d_name[0] == '.') continue;
						ssize_t fl = readlink((pdir + "/fd/" + fde->d_name).c_str(), lbuf, sizeof(lbuf) - 1);
						if (fl > 0) {
							lbuf[fl] = '\0';
							std::string fp(lbuf, fl);
							if (fp == mnorm || fp.rfind(mnorm + "/", 0) == 0) { busy = true; break; }
						}
					}
					closedir(fdp);
				}
			}
			if (busy && seen_pids.insert(pid).second) {
				std::string comm = "process";
				int cfd = open((pdir + "/comm").c_str(), O_RDONLY | O_CLOEXEC);
				if (cfd >= 0) {
					ssize_t cr = read(cfd, cbuf, sizeof(cbuf) - 1);
					close(cfd);
					if (cr > 0) { while (cr > 0 && (cbuf[cr - 1] == '\n' || cbuf[cr - 1] == '\r')) --cr; cbuf[cr] = '\0'; comm = cbuf; }
				}
				hits.push_back(comm + " (PID " + std::to_string(pid) + ")");
			}
		}
		closedir(dp);
	}
	if (hits.empty()) return "";
	std::string out = "\n\nProcesses using this drive:\n";
	for (const auto& h : hits) out += "  • " + h + "\n";
	return out;
}

static void run_mount_teardown_op(AppState* app, const std::string& mount_path, bool eject) {
	if (!app || mount_path.empty()) return;
	GFile* gf = g_file_new_for_path(mount_path.c_str());
	GError* err = nullptr;
	GMount* mnt = g_file_find_enclosing_mount(gf, nullptr, &err);
	g_object_unref(gf);
	if (!mnt) {
		if (err) g_error_free(err);
		GtkWidget* win_ref = (app->window && GTK_IS_WINDOW(app->window)) ? app->window : nullptr;
		struct UdiskFallbackCtx { AppState* app; GtkWidget* win; std::string mpath; bool eject; bool ok; };
		auto* uctx = new UdiskFallbackCtx{app, win_ref, mount_path, eject, false};
		if (uctx->win) {
			set_window_busy_cursor(uctx->win, true);
			g_object_add_weak_pointer(G_OBJECT(uctx->win), reinterpret_cast<gpointer*>(&uctx->win));
		}
		std::thread([uctx]() {
			if (!uctx->eject) {
				gchar* qm = g_shell_quote(uctx->mpath.c_str());
				std::string ucmd = std::string("udisksctl unmount --no-user-interaction -f ") + qm + " >/dev/null 2>&1";
				g_free(qm);
				gint ust = -1;
				gchar* uav[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(ucmd.c_str()), nullptr };
				uctx->ok = (g_spawn_sync(nullptr, uav, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &ust, nullptr) && ust == 0);
			}
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				std::unique_ptr<UdiskFallbackCtx> h(static_cast<UdiskFallbackCtx*>(d));
				GtkWidget* w = h->win;
				if (w) {
					set_window_busy_cursor(w, false);
					g_object_remove_weak_pointer(G_OBJECT(w), reinterpret_cast<gpointer*>(&h->win));
				}
				if (!h->ok && h->app && h->app->window == w) {
					gchar* qm = g_shell_quote(h->mpath.c_str());
					std::string rcmd = (h->eject ? "eject " : "umount ") + std::string(qm);
					g_free(qm);
					show_root_auth_and_run(rcmd, (w && GTK_IS_WINDOW(w)) ? GTK_WINDOW(w) : nullptr);
				}
				return G_SOURCE_REMOVE;
			}, uctx);
		}).detach();
		return;
	}
	GtkWindow* pwin = (app->window && GTK_IS_WINDOW(app->window)) ? GTK_WINDOW(app->window) : nullptr;
	GMountOperation* op = gtk_mount_operation_new(pwin);
	struct TeardownCtx { AppState* app; GtkWidget* win; std::string mpath; GMountOperation* op; bool eject; };
	set_window_busy_cursor(app->window, true);
	auto* ctx = new TeardownCtx{app, app->window, mount_path, op, eject};
	if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
	auto on_done = +[](GObject* src, GAsyncResult* res, gpointer d) {
		std::unique_ptr<TeardownCtx> h(static_cast<TeardownCtx*>(d));
		if (h->op) g_object_unref(h->op);
		GtkWidget* wref = h->win;
		if (wref) {
			set_window_busy_cursor(wref, false);
			g_object_remove_weak_pointer(G_OBJECT(wref), reinterpret_cast<gpointer*>(&h->win));
		}
		if (!wref || !GTK_IS_WINDOW(wref) || !h->app || (h->app != g_primary_app && !g_open_fm_apps.count(h->app)) || h->app->window != wref) return;
		auto* a = h->app;
		GError* uerr = nullptr;
		bool ok = h->eject ? g_mount_eject_with_operation_finish(G_MOUNT(src), res, &uerr)
		                   : g_mount_unmount_with_operation_finish(G_MOUNT(src), res, &uerr);
		if (!ok && uerr) {
			std::string msg = uerr->message ? uerr->message : "";
			bool not_auth = (msg.find("Not authorized") != std::string::npos || msg.find("superuser") != std::string::npos);
			bool cancelled = g_error_matches(uerr, G_IO_ERROR, G_IO_ERROR_CANCELLED);
			g_error_free(uerr);
			if (not_auth) {
				gchar* qm = g_shell_quote(h->mpath.c_str());
				show_root_auth_and_run((h->eject ? "eject " : "umount ") + std::string(qm), GTK_WINDOW(a->window));
				g_free(qm);
			} else if (!cancelled && a->window && GTK_IS_WINDOW(a->window)) {
				std::string busy_info = detect_busy_processes_on_mount(h->mpath);
				GtkWidget* md = gtk_message_dialog_new(
					GTK_WINDOW(a->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Failed to %s volume: %s%s", h->eject ? "eject" : "unmount", msg.c_str(), busy_info.c_str());
				gtk_dialog_run(GTK_DIALOG(md));
				gtk_widget_destroy(md);
			}
		} else if (ok) {
			refresh_sidebar(a);
			if (a->desktop_mode) app_refresh_active_dir(a);
			const char* home = std::getenv("HOME");
			TabContext* tab = get_active_tab(a);
			std::error_code eec;
			if (tab && tab->current_path != "trash:///" && tab->current_path != "computer:///" && !fs::exists(tab->current_path, eec)) {
				navigate_to(a, tab, home ? home : "/");
			}
		}
	};
	if (eject) g_mount_eject_with_operation(mnt, G_MOUNT_UNMOUNT_NONE, op, nullptr, on_done, ctx);
	else g_mount_unmount_with_operation(mnt, G_MOUNT_UNMOUNT_NONE, op, nullptr, on_done, ctx);
	g_object_unref(mnt);
}

static void unmount_path_volume(AppState* app, const std::string& mount_path) {
	run_mount_teardown_op(app, mount_path, false);
}

static guint64 g_vol_cache_ts = 0;
static void invalidate_volume_root_cache() { g_vol_cache_ts = 0; g_dev_trash_cache.clear(); g_last_trash_dir_cache.clear(); }

bool is_mounted_volume_root(const std::string& path, bool* out_can_eject = nullptr) {
	if (out_can_eject) *out_can_eject = false;
	if (path.empty() || path == "/" || path == "trash:///" || path == "computer:///" || path.rfind("unmounted://", 0) == 0) return false;
	std::string norm = path;
	while (norm.size() > 1 && norm.back() == '/') norm.pop_back();
	static std::unordered_map<std::string, bool> vol_cache;
	guint64& vol_cache_ts = g_vol_cache_ts;
	guint64 now_us = g_get_monotonic_time();
	if (vol_cache_ts != 0 && (now_us - vol_cache_ts) < 15000000ULL) {
		auto vit = vol_cache.find(norm);
		if (vit == vol_cache.end()) return false;
		if (out_can_eject) *out_can_eject = vit->second;
		return true;
	}
	struct stat st_p{}, st_par{};
	fs::path parent_p = fs::path(norm).parent_path();
	if (stat(norm.c_str(), &st_p) != 0 || stat(parent_p.c_str(), &st_par) != 0 || st_p.st_dev == st_par.st_dev) return false;
	vol_cache.clear();
	vol_cache_ts = now_us;
	bool matched = false;
	extern AppState* g_primary_app;
	GVolumeMonitor* vmon = (g_primary_app && g_primary_app->volume_monitor) ? G_VOLUME_MONITOR(g_object_ref(g_primary_app->volume_monitor)) : g_volume_monitor_get();
	GList* vols = g_volume_monitor_get_volumes(vmon);
	for (GList* vl = vols; vl != nullptr; vl = vl->next) {
		GVolume* vol = G_VOLUME(vl->data);
		GMount* mnt = g_volume_get_mount(vol);
		if (!mnt) continue;
		GFile* rt = g_mount_get_root(mnt);
		char* mp = g_file_get_path(rt);
		if (mp) {
			std::string mnorm(mp);
			while (mnorm.size() > 1 && mnorm.back() == '/') mnorm.pop_back();
			GDrive* drv = g_volume_get_drive(vol);
			bool ejectable = g_mount_can_eject(mnt) || g_volume_can_eject(vol) || (drv && g_drive_can_eject(drv));
			if (drv) g_object_unref(drv);
			vol_cache[mnorm] = ejectable;
			if (mnorm == norm) {
				matched = true;
				if (out_can_eject) *out_can_eject = ejectable;
			}
			g_free(mp);
		}
		g_object_unref(rt);
		g_object_unref(mnt);
	}
	g_list_free_full(vols, g_object_unref);
	g_object_unref(vmon);
	return matched;
}

void eject_or_unmount_path_volume(AppState* app, const std::string& mount_path, bool eject) {
	run_mount_teardown_op(app, mount_path, eject);
}

static void on_sidebar_row_activated(GtkListBox*, GtkListBoxRow* row, gpointer data) {
	auto* a = static_cast<AppState*>(data);
	GVolume* vol = static_cast<GVolume*>(g_object_get_data(G_OBJECT(row), "gvolume"));
	if (vol) {
		g_object_ref(vol);
		TabContext* cur = get_active_tab(a);
		bool in_trash = (cur && cur->current_path == "trash:///");
		mount_volume_and_open(a, vol, in_trash);
		g_object_unref(vol);
		return;
	}
	const char* path = (const char*)g_object_get_data(G_OBJECT(row), "path");
	if (!path || path[0] == '\0') return;
	if (std::strncmp(path, "app://", 6) == 0) {
		std::string cmd = path + 6;
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
		return;
	}
	TabContext* tab = get_active_tab(a);
	if (tab) navigate_to(a, tab, path);
	else create_new_tab(a, path);
}

void set_sort_mode(AppState* app, SortField field, bool toggle_order) {
	if (!app) return;
	if (toggle_order) {
		app->sort_ascending = !app->sort_ascending;
	} else {
		if (app->sort_field == field) {
			app->sort_ascending = !app->sort_ascending;
		} else {
			app->sort_field = field;
			app->sort_ascending = true;
		}
	}
	if (app->desktop_mode && g_win7_desk) {
		app->desktop_manual_sort = false;
		g_win7_desk->sort_and_arrange(app->sort_field, app->sort_ascending);
		return;
	}
	if (TabContext* t = get_active_tab(app)) {
		record_current_folder_pref(app, t->current_path);
		for (auto it = app->dir_cache.begin(); it != app->dir_cache.end(); ) {
			if (it->path == t->current_path) { if (it->store) g_object_unref(it->store); it = app->dir_cache.erase(it); }
			else ++it;
		}
		populate_directory(app, t, t->current_path);
		return;
	}
	app_refresh_active_dir(app);
}

void set_active_view_mode(AppState* app, const std::string& mode) {
	if (!app || app->syncing_view_ui) return;
	app->syncing_view_ui = true;
	app->config.view_mode = mode;
	app->default_view_mode = mode;
	app->folder_prefs.clear();
	save_folder_prefs(app);
	app->config.save_window_state();

	TabContext* tab = get_active_tab(app);
	if (tab && tab->current_path == "computer:///") {
		app->syncing_view_ui = false;
		return;
	}
	if (tab) {
		const char* old_v = gtk_stack_get_visible_child_name(GTK_STACK(tab->stack));
		std::string old_vm = old_v ? old_v : "icon";
		if (!tab->current_path.empty()) {
			GtkWidget* old_sw = (old_vm == "details") ? tab->list_scroll : ((old_vm == "compact") ? tab->compact_scroll : tab->icon_scroll);
			if (old_sw) {
				if (GtkAdjustment* va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(old_sw))) {
					tab->last_scroll_by_path[tab->current_path + "|" + old_vm] = gtk_adjustment_get_value(va);
				}
			}
		}
		record_current_folder_pref(app, tab->current_path);
		auto sel = get_selected_paths(tab);
		if (mode == "icon" && tab->store && !g_object_get_data(G_OBJECT(tab->store), "icon_wrapped")) {
			g_object_set_data(G_OBJECT(tab->store), "icon_wrapped", GINT_TO_POINTER(1));
			GtkTreeModel* m = GTK_TREE_MODEL(tab->store);
			GtkTreeIter it;
			int wrap_w = std::max(72, app->config.icon_size + 44);
			g_object_freeze_notify(G_OBJECT(tab->store));
			for (gboolean v = gtk_tree_model_get_iter_first(m, &it); v; v = gtk_tree_model_iter_next(m, &it)) {
				gchar *nm = nullptr, *inm = nullptr;
				gtk_tree_model_get(m, &it, COL_NAME, &nm, COL_ICON_NAME, &inm, -1);
				if (nm && inm && std::strcmp(nm, inm) == 0 && std::strlen(nm) > 10)
					gtk_list_store_set(tab->store, &it, COL_ICON_NAME, make_icon_label(nm, wrap_w).c_str(), -1);
				g_free(nm); g_free(inm);
			}
			g_object_thaw_notify(G_OBJECT(tab->store));
		}
		gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), mode.c_str());
		sync_active_view_model(tab);
		auto vm_sc_it = tab->last_scroll_by_path.find(tab->current_path + "|" + mode);
		bool has_vm_sc = (vm_sc_it != tab->last_scroll_by_path.end());
		if (!sel.empty()) restore_selected_paths(app, tab, sel, !has_vm_sc);
		if (has_vm_sc) schedule_scroll_restore(app, tab->id, mode, vm_sc_it->second);
		g_idle_add(+[](gpointer d) -> gboolean {
			auto* a = static_cast<AppState*>(d);
			if (TabContext* t = get_active_tab(a)) decode_visible_thumbnails(a, t, 24);
			return G_SOURCE_REMOVE;
		}, app);
	}

	if (app->view_menu_btn) {
		const char* btn_ico = (mode == "details") ? "view-list-symbolic"
			: ((mode == "compact") ? "view-column-symbolic" : "view-grid-symbolic");
		GtkWidget* cur_img = gtk_button_get_image(GTK_BUTTON(app->view_menu_btn));
		if (cur_img && GTK_IS_IMAGE(cur_img))
			gtk_image_set_from_icon_name(GTK_IMAGE(cur_img), btn_ico, GTK_ICON_SIZE_BUTTON);
	}

	if (app->view_radio_icon) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_icon), mode == "icon");
	if (app->view_radio_details) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_details), mode == "details");
	if (app->view_radio_compact) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app->view_radio_compact), mode == "compact");

	app->syncing_view_ui = false;
}

static GtkWidget* create_view_dropdown_menu(AppState* app) {
	GtkWidget* menu = gtk_menu_new();
	GSList* grp = nullptr;
	auto add_view_radio = [&](const char* label, const char* mode, GtkWidget** out_widget) {
		GtkWidget* item = gtk_radio_menu_item_new_with_label(grp, label);
		grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
		if (app->config.view_mode == mode) {
			gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), TRUE);
		}
		*out_widget = item;
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);

		auto* vd = new std::pair<AppState*, std::string>(app, mode);
		g_signal_connect_data(item, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
			if (!gtk_check_menu_item_get_active(ci)) return;
			auto* p = static_cast<std::pair<AppState*, std::string>*>(d);
			set_active_view_mode(p->first, p->second);
		})), vd, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
	};
	add_view_radio("Icon View (Ctrl+1)", "icon", &app->view_radio_icon);
	add_view_radio("Details View (Ctrl+2)", "details", &app->view_radio_details);
	add_view_radio("Compact List View (Ctrl+3)", "compact", &app->view_radio_compact);
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

	GtkWidget* thumb_item = add_menu_item(menu, "Toggle Image Thumbnails", nullptr, nullptr, "image-x-generic-symbolic");
	g_signal_connect(thumb_item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->show_thumbnails = !a->show_thumbnails;
		TabContext* tab = get_active_tab(a);
		if (tab) populate_directory(a, tab, tab->current_path);
	})), app);

	gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

	GtkWidget* zin_item = add_menu_item(menu, "Zoom In (Ctrl + Wheel Up)", nullptr, nullptr, "zoom-in-symbolic");
	g_signal_connect(zin_item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) { change_zoom(static_cast<AppState*>(d), 16); })), app);

	GtkWidget* zout_item = add_menu_item(menu, "Zoom Out (Ctrl + Wheel Down)", nullptr, nullptr, "zoom-out-symbolic");
	g_signal_connect(zout_item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) { change_zoom(static_cast<AppState*>(d), -16); })), app);

	GtkWidget* zrst_item = add_menu_item(menu, "Normal Size (Ctrl + 0)", nullptr, nullptr, "zoom-original-symbolic");
	g_signal_connect(zrst_item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) { change_zoom(static_cast<AppState*>(d), 0); })), app);

	gtk_widget_show_all(menu);
	return menu;
}

static GtkWidget* create_arrange_dropdown_menu(AppState* app) {
	GtkWidget* menu = gtk_menu_new();
	auto add_sort_item = [&](const char* label, SortField field, const char* icon) {
		GtkWidget* item = add_menu_item(menu, label, nullptr, nullptr, icon);
		auto* sd = new std::pair<AppState*, SortField>(app, field);
		g_signal_connect_data(item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* p = static_cast<std::pair<AppState*, SortField>*>(d);
			set_sort_mode(p->first, p->second, false);
		})), sd, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, SortField>*>(d); }, static_cast<GConnectFlags>(0));
	};
	add_sort_item("Arrange by Name", SortField::NAME, "view-sort-ascending-symbolic");
	add_sort_item("Arrange by Size", SortField::SIZE, "drive-harddisk-symbolic");
	add_sort_item("Arrange by Modification Date", SortField::MODIFIED, "document-open-recent-symbolic");
	add_sort_item("Arrange by Creation Date", SortField::CREATED, "x-office-calendar-symbolic");
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

	GtkWidget* rev_item = add_menu_item(menu, "Reverse Order (Asc / Desc)", nullptr, nullptr, "object-flip-vertical-symbolic");
	g_signal_connect(rev_item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		set_sort_mode(a, a->sort_field, true);
	})), app);

	gtk_widget_show_all(menu);
	return menu;
}

static GtkWidget* create_panes_dropdown_menu(AppState* app) {
	GtkWidget* menu = gtk_menu_new();
	GSList* grp = nullptr;
	auto add_side_radio = [&](const char* label, const char* mode, GtkWidget** out_w) {
		GtkWidget* item = gtk_radio_menu_item_new_with_label(grp, label);
		grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
		if (app->config.side_pane_mode == mode) {
			gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), TRUE);
		}
		*out_w = item;
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
		auto* pd = new std::pair<AppState*, std::string>(app, mode);
		g_signal_connect_data(item, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
			if (!gtk_check_menu_item_get_active(ci)) return;
			auto* p = static_cast<std::pair<AppState*, std::string>*>(d);
			if (p->first->syncing_pane_ui) return;
			apply_side_pane_mode(p->first, p->second, true);
		})), pd, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
	};

	add_side_radio("Places Side Pane", "places", &app->pane_radio_places);
	add_side_radio("Directory Tree Side Pane (Ctrl+E)", "tree", &app->pane_radio_tree);
	add_side_radio("Hide Side Pane (Ctrl+B)", "hidden", &app->pane_radio_hidden);

	gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

	GtkWidget* prev_chk = gtk_check_menu_item_new_with_label("File Preview Pane (Ctrl+P)");
	gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(prev_chk), app->config.show_preview_pane);
	app->pane_chk_preview = prev_chk;
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), prev_chk);
	g_signal_connect(prev_chk, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (a->syncing_pane_ui) return;
		toggle_preview_pane(a, gtk_check_menu_item_get_active(ci), true);
	})), app);

	GtkWidget* mp_chk = gtk_check_menu_item_new_with_label("Media Preview Player (mpv / vlc)");
	gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mp_chk), app->service_media_preview);
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), mp_chk);
	g_signal_connect(mp_chk, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool on = gtk_check_menu_item_get_active(ci);
		a->service_media_preview = on;
		media_preview_service::enabled_ref() = on;
		if (g_primary_app) g_primary_app->service_media_preview = on;
		if (!on) a->media_player.stop();
		save_desktop_prefs(g_primary_app ? g_primary_app : a);
		if (TabContext* t = get_active_tab(a)) {
			auto sel = get_selected_paths(t);
			update_preview_pane(a, sel.size() == 1 ? sel[0] : "");
		}
	})), app);

	GtkWidget* art_chk = gtk_check_menu_item_new_with_label("Album / Embedded Art in Preview");
	gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(art_chk), app->preview_album_art);
	gtk_menu_shell_append(GTK_MENU_SHELL(menu), art_chk);
	g_signal_connect(art_chk, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool on = gtk_check_menu_item_get_active(ci);
		a->preview_album_art = on;
		if (g_primary_app) g_primary_app->preview_album_art = on;
		save_desktop_prefs(g_primary_app ? g_primary_app : a);
		if (TabContext* t = get_active_tab(a)) {
			auto sel = get_selected_paths(t);
			update_preview_pane(a, sel.size() == 1 ? sel[0] : "");
		}
	})), app);

	gtk_widget_show_all(menu);
	return menu;
}
static constexpr const char* DEFAULT_TOOLBAR_LAYOUT =
	"back,fwd,up,new_win,split,path,search,arrange,view,preview,sel_span,hidden,settings";

static std::vector<std::string> split_tb(const std::string& raw) {
	std::vector<std::string> out;
	std::unordered_set<std::string> seen;
	std::stringstream ss(raw.empty() ? DEFAULT_TOOLBAR_LAYOUT : raw);
	std::string t;
	while (std::getline(ss, t, ','))
		if (!t.empty() && seen.insert(t).second) out.push_back(t);
	std::stringstream ds(DEFAULT_TOOLBAR_LAYOUT);
	while (std::getline(ds, t, ','))
		if (seen.insert(t).second) out.push_back(t);
	return out;
}

static std::string load_tb_layout() {
	auto ini = ThunarConfig::read_ini_map();
	auto it = ini.find("/misc-toolbar-layout");
	return (it != ini.end() && !it->second.empty()) ? it->second : DEFAULT_TOOLBAR_LAYOUT;
}

static void save_tb_layout(const std::string& s) {
	ThunarConfig::set_ini_string("/misc-toolbar-layout", s);
}

static void apply_tb_layout(GtkWidget* tb,
                            const std::unordered_map<std::string, GtkWidget*>& m,
                            const std::string& layout) {
	for (const auto& kv : m) g_object_ref(kv.second);
	GList* ch = gtk_container_get_children(GTK_CONTAINER(tb));
	for (GList* l = ch; l; l = l->next)
		gtk_container_remove(GTK_CONTAINER(tb), GTK_WIDGET(l->data));
	g_list_free(ch);
	auto toks = split_tb(layout);
	auto pit = std::find(toks.begin(), toks.end(), "path");
	for (auto it = toks.begin(); it != pit; ++it)
		if (auto f = m.find(*it); f != m.end())
			gtk_box_pack_start(GTK_BOX(tb), f->second, FALSE, FALSE, 0);
	if (pit != toks.end()) {
		if (auto f = m.find("path"); f != m.end())
			gtk_box_pack_start(GTK_BOX(tb), f->second, TRUE, TRUE, 4);
		for (auto it = std::next(pit); it != toks.end(); ++it)
			if (auto f = m.find(*it); f != m.end())
				gtk_box_pack_start(GTK_BOX(tb), f->second, FALSE, FALSE, 0);
	}
	for (const auto& kv : m) g_object_unref(kv.second);
	gtk_widget_show_all(tb);
}

struct TbDlgCtx {
	GtkTreeView* tv;
	GtkListStore* store;
	GtkWidget* tb;
	const std::unordered_map<std::string, GtkWidget*>* items;
};

static void tb_fill(GtkListStore* st, const std::string& layout) {
	static const std::unordered_map<std::string, const char*> L = {
		{"back", tr("Back")}, {"fwd", tr("Forward")}, {"up", tr("Up")},
		{"new_win", tr("New Window")}, {"split", "Split View"},
		{"path", "Location Bar"}, {"search", "Search"}, {"arrange", "Arrange"},
		{"sel_span", "Select Between (⇄)"},
		{"view", "View"}, {"preview", "Panes"}, {"settings", "Settings"}, {"hidden", "Hidden Files"},
	};
	gtk_list_store_clear(st);
	for (const auto& tok : split_tb(layout)) {
		auto it = L.find(tok);
		GtkTreeIter iter;
		gtk_list_store_append(st, &iter);
		gtk_list_store_set(st, &iter, 0, tok.c_str(), 1, it != L.end() ? it->second : tok.c_str(), -1);
	}
}

static void tb_commit(TbDlgCtx* c) {
	std::string joined;
	GtkTreeIter iter;
	for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(c->store), &iter);
	     v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(c->store), &iter)) {
		gchar* tok = nullptr;
		gtk_tree_model_get(GTK_TREE_MODEL(c->store), &iter, 0, &tok, -1);
		if (tok) {
			if (!joined.empty()) joined += ",";
			joined += tok;
			g_free(tok);
		}
	}
	save_tb_layout(joined);
	apply_tb_layout(c->tb, *c->items, joined);
}

static void tb_move(TbDlgCtx* c, int delta) {
	GtkTreeModel* mdl = nullptr;
	GtkTreeIter cur, other;
	if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(c->tv), &mdl, &cur)) return;
	GtkTreePath* tp = gtk_tree_model_get_path(mdl, &cur);
	int dst = gtk_tree_path_get_indices(tp)[0] + delta;
	gtk_tree_path_free(tp);
	if (dst >= 0 && dst < gtk_tree_model_iter_n_children(mdl, nullptr) &&
	    gtk_tree_model_iter_nth_child(mdl, &other, nullptr, dst)) {
		gtk_list_store_swap(c->store, &cur, &other);
		tb_commit(c);
	}
}

static void show_tb_dialog(GtkWindow* parent, GtkWidget* tb,
                           const std::unordered_map<std::string, GtkWidget*>& items) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		"Toolbar Order", parent, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 320, 390);
	GtkListStore* st = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
	tb_fill(st, load_tb_layout());
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tv), FALSE);
	gtk_tree_view_insert_column_with_attributes(
		GTK_TREE_VIEW(tv), -1, "Item", gtk_cell_renderer_text_new(), "text", 1, nullptr);
	TbDlgCtx ctx{GTK_TREE_VIEW(tv), st, tb, &items};
	GtkWidget* up = gtk_button_new_with_label("Move Up");
	GtkWidget* dn = gtk_button_new_with_label("Move Down");
	GtkWidget* df = gtk_button_new_with_label("Default");
	g_signal_connect(up, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { tb_move((TbDlgCtx*)d, -1); })), &ctx);
	g_signal_connect(dn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { tb_move((TbDlgCtx*)d, +1); })), &ctx);
	g_signal_connect(df, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = (TbDlgCtx*)d;
		tb_fill(c->store, DEFAULT_TOOLBAR_LAYOUT);
		tb_commit(c);
	})), &ctx);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_box_pack_start(GTK_BOX(col), up, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(col), dn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(col), df, FALSE, FALSE, 0);
	GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(row), 10);
	gtk_box_pack_start(GTK_BOX(row), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(row), col, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), row, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
}


void sync_desktop_props_ui(AppState* app) {
	if (!app || !app->window) return;
	GtkWidget* pw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app->window), "tpp_props_win"));
	if (!pw || !GTK_IS_WINDOW(pw)) return;
	if (auto* fn = static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(pw), "sync_gen_fn"))) (*fn)();
}
void save_desktop_prefs_only(AppState* app) {
	if (app && g_primary_app && app != g_primary_app) {
		g_primary_app->service_startmenu = app->service_startmenu;
		g_primary_app->service_sm_notes = app->service_sm_notes;
		g_primary_app->service_sm_calc = app->service_sm_calc;
		g_primary_app->service_sm_alarm = app->service_sm_alarm;
		g_primary_app->service_sm_alarm_actions = app->service_sm_alarm_actions;
		g_primary_app->service_sm_timer = app->service_sm_timer;
		g_primary_app->service_sm_android = app->service_sm_android;
		g_primary_app->service_sm_web = app->service_sm_web;
		g_primary_app->service_sm_web_engine = app->service_sm_web_engine;
		g_primary_app->service_sm_worldclock = app->service_sm_worldclock;
		g_primary_app->service_sm_translator = app->service_sm_translator;
	}
	save_desktop_prefs(app);
}
void persist_desktop_prefs_and_refresh(AppState* app) {
	if (!app) return;
	sync_desktop_props_ui(app);
	save_desktop_prefs(app);
	if (TabContext* t = get_active_tab(app)) record_current_folder_pref(app, t->current_path);
	app_refresh_active_dir(app);
	for (AppState* fm : g_open_fm_apps) {
		if (fm && fm != app && fm->window) {
			refresh_sidebar(fm);
			app_refresh_active_dir(fm);
		}
	}
}

static void build_fm_window_ui(AppState& app) {
	app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	if (app.desktop_mode) {
		gboolean saved_dk = FALSE;
		if (GtkSettings* gs = gtk_settings_get_default()) g_object_get(gs, "gtk-application-prefer-dark-theme", &saved_dk, nullptr);
		if (!app.desktop_cursor_theme.empty()) save_and_apply_gtk_appearance("", "", app.desktop_cursor_theme, saved_dk != FALSE);
		if (!app.desktop_ob_theme.empty()) apply_wm_decoration_theme(app.desktop_ob_theme, saved_dk != FALSE);
		if ((!app.desktop_output.empty() && !app.desktop_res_mode.empty()) || (app.desktop_dpi >= 48.0 && app.desktop_dpi <= 480.0)) {
			apply_display_res_and_dpi(app.desktop_output, app.desktop_res_mode, app.desktop_dpi);
		}
		gtk_window_set_role(GTK_WINDOW(app.window), "thunarcpp-desktop");
		gtk_window_set_type_hint(GTK_WINDOW(app.window), GDK_WINDOW_TYPE_HINT_DESKTOP);
		gtk_window_set_accept_focus(GTK_WINDOW(app.window), TRUE);
		if (std::string xml = read_openbox_rc(); !xml.empty() && xml.find("role=\"thunarcpp-desktop\"") == std::string::npos) {
			size_t kb1 = xml.find("<keepBorder>yes</keepBorder>");
			if (kb1 != std::string::npos) xml.replace(kb1, 28, "<keepBorder>no</keepBorder>");
			size_t ap = xml.find("</applications>");
			if (ap != std::string::npos) {
				xml.insert(ap, "  <application role=\"thunarcpp-desktop\" type=\"desktop\"><decor>no</decor><shade>no</shade><skip_pager>yes</skip_pager><skip_taskbar>yes</skip_taskbar><layer>below</layer><desktop>all</desktop></application>\n  ");
				write_openbox_rc(xml, true);
			}
		}
		gtk_window_set_decorated(GTK_WINDOW(app.window), FALSE);
		gtk_window_set_skip_taskbar_hint(GTK_WINDOW(app.window), TRUE);
		gtk_window_set_skip_pager_hint(GTK_WINDOW(app.window), TRUE);
		gtk_window_set_keep_below(GTK_WINDOW(app.window), TRUE);
		gtk_window_stick(GTK_WINDOW(app.window));
		auto strip_desk_decor = +[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
			if (GdkWindow* dgw = gtk_widget_get_window(w); dgw && GDK_IS_X11_WINDOW(dgw)) {
				gdk_window_set_decorations(dgw, static_cast<GdkWMDecoration>(0));
				Display* dpy = GDK_WINDOW_XDISPLAY(dgw); Window xw = GDK_WINDOW_XID(dgw);
				long mhints[5] = {2, 0, 0, 0, 0};
				XChangeProperty(dpy, xw, XInternAtom(dpy, "_MOTIF_WM_HINTS", False),
				                XInternAtom(dpy, "_MOTIF_WM_HINTS", False), 32, PropModeReplace,
				                reinterpret_cast<unsigned char*>(mhints), 5);
				unsigned long all_d = 0xFFFFFFFFUL;
				Atom a_wmd = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
				XChangeProperty(dpy, xw, a_wmd, XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&all_d), 1);
				XEvent dmsg{}; dmsg.xclient.type = ClientMessage; dmsg.xclient.window = xw;
				dmsg.xclient.message_type = a_wmd; dmsg.xclient.format = 32;
				dmsg.xclient.data.l[0] = static_cast<long>(0xFFFFFFFFUL); dmsg.xclient.data.l[1] = 2;
				XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &dmsg);
				XFlush(dpy);
			}
			return FALSE;
		};
		g_signal_connect(app.window, "map-event", G_CALLBACK(strip_desk_decor), nullptr);
		g_signal_connect(app.window, "configure-event", G_CALLBACK(strip_desk_decor), nullptr);
		GdkRectangle wa = get_primary_monitor_rect(true);
		gtk_window_set_default_size(GTK_WINDOW(app.window), wa.width, wa.height);
		gtk_window_move(GTK_WINDOW(app.window), wa.x, wa.y);
		if (GdkScreen* scr = gdk_screen_get_default()) {
			auto sync_desk_geom = +[](GdkScreen*, gpointer d) {
				auto* a = static_cast<AppState*>(d);
				if (!a || !a->window) return;
				auto apply_rect = [](AppState* ap) {
					if (!ap || !ap->window || !ap->desktop_mode) return;
					GdkRectangle r = get_primary_monitor_rect(true);
					if (g_win7_desk && g_win7_desk->fixed) gtk_widget_set_size_request(g_win7_desk->fixed, 100, 100);
					gtk_window_set_geometry_hints(GTK_WINDOW(ap->window), nullptr, nullptr, static_cast<GdkWindowHints>(0));
					if (GdkWindow* dgw = gtk_widget_get_window(ap->window); dgw && GDK_IS_X11_WINDOW(dgw)) {
						Display* dpy = GDK_WINDOW_XDISPLAY(dgw); Window xw = GDK_WINDOW_XID(dgw);
						XSizeHints sh{}; sh.flags = USPosition | PPosition | USSize | PSize | PMinSize | PMaxSize;
						sh.x = r.x; sh.y = r.y; sh.width = sh.min_width = sh.max_width = r.width; sh.height = sh.min_height = sh.max_height = r.height;
						XSetWMNormalHints(dpy, xw, &sh);
						XMoveResizeWindow(dpy, xw, r.x, r.y, r.width, r.height);
						XSync(dpy, False);
					}
					gtk_window_resize(GTK_WINDOW(ap->window), r.width, r.height);
					gtk_window_move(GTK_WINDOW(ap->window), r.x, r.y);
					GdkGeometry gh{}; gh.min_width = gh.max_width = r.width; gh.min_height = gh.max_height = r.height;
					gtk_window_set_geometry_hints(GTK_WINDOW(ap->window), nullptr, &gh, static_cast<GdkWindowHints>(GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE));
					if (g_win7_desk) g_win7_desk->reposition_all_widgets();
				};
				apply_rect(a);
				for (guint ms : {160U, 480U}) {
					g_timeout_add(ms, +[](gpointer p) -> gboolean {
						auto* ap = static_cast<AppState*>(p);
						if (!ap || !ap->window || !ap->desktop_mode) return G_SOURCE_REMOVE;
						GdkRectangle r = get_primary_monitor_rect(true);
						gtk_window_set_geometry_hints(GTK_WINDOW(ap->window), nullptr, nullptr, static_cast<GdkWindowHints>(0));
						if (GdkWindow* dgw = gtk_widget_get_window(ap->window); dgw && GDK_IS_X11_WINDOW(dgw)) {
							Display* dpy = GDK_WINDOW_XDISPLAY(dgw); Window xw = GDK_WINDOW_XID(dgw);
							XSizeHints sh{}; sh.flags = USPosition | PPosition | USSize | PSize | PMinSize | PMaxSize;
							sh.x = r.x; sh.y = r.y; sh.width = sh.min_width = sh.max_width = r.width; sh.height = sh.min_height = sh.max_height = r.height;
							XSetWMNormalHints(dpy, xw, &sh);
							XMoveResizeWindow(dpy, xw, r.x, r.y, r.width, r.height);
							XSync(dpy, False);
						}
						gtk_window_resize(GTK_WINDOW(ap->window), r.width, r.height);
						gtk_window_move(GTK_WINDOW(ap->window), r.x, r.y);
						GdkGeometry gh{}; gh.min_width = gh.max_width = r.width; gh.min_height = gh.max_height = r.height;
						gtk_window_set_geometry_hints(GTK_WINDOW(ap->window), nullptr, &gh, static_cast<GdkWindowHints>(GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE));
						if (g_win7_desk) g_win7_desk->reposition_all_widgets();
						return G_SOURCE_REMOVE;
					}, a);
				}
			};
			g_signal_connect(scr, "size-changed", G_CALLBACK(sync_desk_geom), &app);
			g_signal_connect(scr, "monitors-changed", G_CALLBACK(sync_desk_geom), &app);
		}
	} else {
		GdkRectangle init_wa = get_primary_monitor_rect(true);
		int iw = std::min(app.config.window_width, std::max(400, init_wa.width - 16));
		int ih = std::min(app.config.window_height, std::max(300, init_wa.height - 36));
		gtk_window_set_default_size(GTK_WINDOW(app.window), iw, ih);
		if (app.config.window_maximized) gtk_window_maximize(GTK_WINDOW(app.window));
		if (GdkScreen* scr = gdk_screen_get_default()) {
			auto clamp_fm = +[](GdkScreen*, gpointer d) {
				auto** wp = new GtkWidget*(GTK_WIDGET(d));
				g_object_add_weak_pointer(G_OBJECT(*wp), reinterpret_cast<gpointer*>(wp));
				g_timeout_add_full(G_PRIORITY_DEFAULT, 160, +[](gpointer p) -> gboolean {
					GtkWidget* w = *static_cast<GtkWidget**>(p);
					if (!w || !GTK_IS_WINDOW(w) || !gtk_widget_get_mapped(w) || gtk_window_is_maximized(GTK_WINDOW(w))) return G_SOURCE_REMOVE;
					GdkRectangle r = get_primary_monitor_rect(true);
					if (GdkDisplay* gd = gtk_widget_get_display(w); gd && gtk_widget_get_window(w))
						if (GdkMonitor* mn = gdk_display_get_monitor_at_window(gd, gtk_widget_get_window(w)))
							gdk_monitor_get_workarea(mn, &r);
					int cw = 0, ch = 0, cx = 0, cy = 0;
					gtk_window_get_size(GTK_WINDOW(w), &cw, &ch);
					gtk_window_get_position(GTK_WINDOW(w), &cx, &cy);
					int nw = std::min(cw, std::max(360, r.width - 12));
					int nh = std::min(ch, std::max(260, r.height - 32));
					if (nw != cw || nh != ch) gtk_window_resize(GTK_WINDOW(w), nw, nh);
					int nx = std::clamp(cx, r.x, std::max(r.x, r.x + r.width - nw));
					int ny = std::clamp(cy, r.y, std::max(r.y, r.y + r.height - nh));
					if (nx != cx || ny != cy) gtk_window_move(GTK_WINDOW(w), nx, ny);
					return G_SOURCE_REMOVE;
				}, wp, [](gpointer p) {
					auto** ptr = static_cast<GtkWidget**>(p);
					if (*ptr) g_object_remove_weak_pointer(G_OBJECT(*ptr), reinterpret_cast<gpointer*>(ptr));
					delete ptr;
				});
			};
			g_signal_connect_object(scr, "size-changed", G_CALLBACK(clamp_fm), app.window, static_cast<GConnectFlags>(0));
			g_signal_connect_object(scr, "monitors-changed", G_CALLBACK(clamp_fm), app.window, static_cast<GConnectFlags>(0));
		}
	}
	gtk_window_set_title(GTK_WINDOW(app.window), app.desktop_mode ? "Desktop" : "Thunar++");
	if (!app.desktop_mode) {
		app.header_bar = gtk_header_bar_new();
		gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(app.header_bar), TRUE);
		gtk_header_bar_set_decoration_layout(GTK_HEADER_BAR(app.header_bar), ":minimize,maximize,close");
		app.title_tab_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
		GtkWidget* hb_scroll = gtk_scrolled_window_new(nullptr, nullptr);
		gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(hb_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
		gtk_widget_set_hexpand(hb_scroll, TRUE);
		gtk_widget_add_events(hb_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_BUTTON_PRESS_MASK);
		g_signal_connect(hb_scroll, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) { on_new_tab_clicked(nullptr, d); return TRUE; }
			if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
				GtkWidget* top = gtk_widget_get_toplevel(w);
				if (GTK_IS_WINDOW(top)) {
					if (gtk_window_is_maximized(GTK_WINDOW(top))) gtk_window_unmaximize(GTK_WINDOW(top));
					else gtk_window_maximize(GTK_WINDOW(top));
					return TRUE;
				}
			}
			return FALSE;
		})), &app);
		g_signal_connect(hb_scroll, "scroll-event", G_CALLBACK((+[](GtkWidget* sw, GdkEventScroll* ev, gpointer) -> gboolean {
			GtkAdjustment* hadj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sw));
			if (!hadj) return FALSE;
			double delta = (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) ? -48.0
			             : (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) ? 48.0
			             : ((ev->delta_x != 0.0 ? ev->delta_x : ev->delta_y) * 48.0);
			double max_v = std::max(0.0, gtk_adjustment_get_upper(hadj) - gtk_adjustment_get_page_size(hadj));
			gtk_adjustment_set_value(hadj, std::clamp(gtk_adjustment_get_value(hadj) + delta, 0.0, max_v));
			return TRUE;
		})), nullptr);
		gtk_container_add(GTK_CONTAINER(hb_scroll), app.title_tab_box);
		gtk_header_bar_set_custom_title(GTK_HEADER_BAR(app.header_bar), hb_scroll);
		if (!app.desktop_mode) gtk_window_set_titlebar(GTK_WINDOW(app.window), app.header_bar);
	}

	gtk_window_set_icon_name(GTK_WINDOW(app.window), "system-file-manager");
	GdkPixbuf* wpb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "system-file-manager", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr); if (!wpb) wpb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "folder", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr); if (wpb) {
		gtk_window_set_icon(GTK_WINDOW(app.window), wpb);
		g_object_unref(wpb);
	}

	g_signal_connect(app.window, "delete-event", G_CALLBACK((+[](GtkWidget* w, GdkEvent*, gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		if (a->desktop_mode) return FALSE;
		a->config.window_maximized = gtk_window_is_maximized(GTK_WINDOW(w));
		if (!a->config.window_maximized) {
			gtk_window_get_size(GTK_WINDOW(w), &a->config.window_width, &a->config.window_height);
		}
		a->config.save_window_state();
		ThunarConfig::flush_ini_now();
		save_session_tabs_now(a, true);
		return FALSE;
	})), &app);

	g_signal_connect(app.window, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_engine.cancel();
		if (a->thumb_refresh_timer != 0) { g_source_remove(a->thumb_refresh_timer); a->thumb_refresh_timer = 0; }
		if (a->typeahead_timer != 0) { g_source_remove(a->typeahead_timer); a->typeahead_timer = 0; }
		if (a->search_debounce_timer != 0) { g_source_remove(a->search_debounce_timer); a->search_debounce_timer = 0; }
		if (a->sel_span_status_timer != 0) { g_source_remove(a->sel_span_status_timer); a->sel_span_status_timer = 0; }
		a->window = nullptr;
		a->sel_span_btn = nullptr;
		a->statusbar = nullptr;
		a->preview_revealer = nullptr;
		a->search_bar = nullptr;
		a->term_revealer = nullptr;
		a->arc_banner = nullptr;
		a->arc_banner_lbl = nullptr;
		a->arc_install_btn = nullptr;
		if (a == g_primary_app) {
			if (gtk_main_level() > 0) gtk_main_quit();
		} else {
			g_idle_add(+[](gpointer ptr) -> gboolean {
				auto* st = static_cast<AppState*>(ptr);
				cleanup_fm_app_state(st);
				delete st;
				return G_SOURCE_REMOVE;
			}, a);
		}
	})), &app);
	g_signal_connect(app.window, "button-press-event", G_CALLBACK(on_window_button_press), &app);
	g_signal_connect(app.window, "key-press-event", G_CALLBACK(on_window_key_press), &app);

	if (app.desktop_mode) {
		GtkWidget* d_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		GtkWidget* body_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		g_object_set_data(G_OBJECT(app.window), "body_hbox", body_hbox);
		gtk_box_pack_start(GTK_BOX(d_vbox), body_hbox, TRUE, TRUE, 0);
		gtk_container_add(GTK_CONTAINER(app.window), d_vbox);
		return;
	}
	GtkWidget* toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_widget_set_margin_start(toolbar, 6);
	gtk_widget_set_margin_end(toolbar, 6);
	gtk_widget_set_margin_top(toolbar, 4);
	gtk_widget_set_margin_bottom(toolbar, 4);

	auto make_nav_split = [&](const char* icon_name, bool is_back, GtkWidget** out_main, GtkWidget** out_drop) -> GtkWidget* {
		GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_style_context_add_class(gtk_widget_get_style_context(box), "linked");
		GtkWidget* mbtn = gtk_button_new_from_icon_name(icon_name, GTK_ICON_SIZE_BUTTON);
		GtkWidget* dbtn = gtk_button_new_from_icon_name("pan-down-symbolic", GTK_ICON_SIZE_MENU);
		gtk_widget_set_size_request(dbtn, 16, -1);
		gtk_widget_set_sensitive(mbtn, FALSE);
		gtk_widget_set_sensitive(dbtn, FALSE);
		gtk_widget_set_tooltip_text(dbtn, is_back ? "Recent Back History" : "Recent Forward History");
		gtk_box_pack_start(GTK_BOX(box), mbtn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(box), dbtn, FALSE, FALSE, 0);
		auto* dctx = new std::pair<AppState*, bool>(&app, is_back);
		g_signal_connect_data(dbtn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer d) {
			auto* pr = static_cast<std::pair<AppState*, bool>*>(d);
			show_history_popup_menu(pr->first, GTK_WIDGET(b), nullptr, pr->second);
		})), dctx, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, bool>*>(d); }, static_cast<GConnectFlags>(0));
		*out_main = mbtn;
		*out_drop = dbtn;
		return box;
	};
	GtkWidget* back_btn = nullptr;
	GtkWidget* fwd_btn = nullptr;
	GtkWidget* back_grp = make_nav_split("go-previous-symbolic", true, &back_btn, &app.back_drop_btn);
	GtkWidget* fwd_grp = make_nav_split("go-next-symbolic", false, &fwd_btn, &app.fwd_drop_btn);
	app.back_btn = back_btn;
	app.fwd_btn = fwd_btn;
	GtkWidget* up_btn = gtk_button_new_from_icon_name("go-up-symbolic", GTK_ICON_SIZE_BUTTON);
	GtkWidget* new_win_btn = gtk_button_new_from_icon_name("window-new-symbolic", GTK_ICON_SIZE_BUTTON);
	gtk_widget_set_tooltip_text(new_win_btn, "New Window (Ctrl+N)");
	app.split_btn = gtk_toggle_button_new();
	gtk_button_set_image(GTK_BUTTON(app.split_btn), gtk_image_new_from_icon_name("view-dual-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(app.split_btn, tr("Toggle Split View (F4)"));
	g_signal_connect(app.split_btn, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool act = gtk_toggle_button_get_active(b);
		bool cur = a->secondary_notebook && gtk_widget_get_visible(a->secondary_notebook);
		if (act != cur) toggle_split_view(a, act);
	})), &app);

	app.view_menu_btn = gtk_menu_button_new();
	const char* init_vico = (app.config.view_mode == "details") ? "view-list-symbolic"
		: ((app.config.view_mode == "compact") ? "view-column-symbolic" : "view-grid-symbolic");
	gtk_button_set_image(GTK_BUTTON(app.view_menu_btn), gtk_image_new_from_icon_name(init_vico, GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(app.view_menu_btn, tr("View Options"));
	gtk_menu_button_set_popup(GTK_MENU_BUTTON(app.view_menu_btn), create_view_dropdown_menu(&app));

	GtkWidget* arrange_menu_btn = gtk_menu_button_new();
	gtk_button_set_image(GTK_BUTTON(arrange_menu_btn), gtk_image_new_from_icon_name("view-sort-ascending-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(arrange_menu_btn, tr("Arrange Items"));
	gtk_menu_button_set_popup(GTK_MENU_BUTTON(arrange_menu_btn), create_arrange_dropdown_menu(&app));

	app.path_stack = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(app.path_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_set_transition_duration(GTK_STACK(app.path_stack), 120);

	GtkWidget* crumb_frame = gtk_frame_new(nullptr);
	gtk_frame_set_shadow_type(GTK_FRAME(crumb_frame), GTK_SHADOW_IN);
	gtk_widget_set_hexpand(crumb_frame, TRUE);
	GtkWidget* crumb_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(crumb_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(crumb_scroll), 80);
	app.breadcrumb_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
	gtk_container_add(GTK_CONTAINER(crumb_scroll), app.breadcrumb_box);
	gtk_container_add(GTK_CONTAINER(crumb_frame), crumb_scroll);

	app.path_entry = gtk_entry_new();
	gtk_entry_set_width_chars(GTK_ENTRY(app.path_entry), 8);
	gtk_entry_set_icon_from_icon_name(GTK_ENTRY(app.path_entry), GTK_ENTRY_ICON_SECONDARY, "window-close-symbolic");
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(app.path_entry), GTK_ENTRY_ICON_SECONDARY, "Cancel Edit Location (Esc)");
	g_signal_connect(app.path_entry, "icon-release", G_CALLBACK((+[](GtkEntry*, GtkEntryIconPosition pos, GdkEvent*, gpointer d) {
		if (pos == GTK_ENTRY_ICON_SECONDARY) {
			set_addressbar_mode(static_cast<AppState*>(d), false);
		}
	})), &app);

	gtk_stack_add_named(GTK_STACK(app.path_stack), crumb_frame, "breadcrumb");
	gtk_stack_add_named(GTK_STACK(app.path_stack), app.path_entry, "entry");

	g_signal_connect(app.path_stack, "size-allocate", G_CALLBACK((+[](GtkWidget*, GdkRectangle* alloc, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		int bucket = (alloc->width / 32) * 32;
		if (a->last_crumb_width == 0 && !a->current_addressbar_path.empty()) {
			a->last_crumb_width = bucket;
			a->last_crumb_path = a->current_addressbar_path;
		} else if (alloc->width > 120 && (bucket != a->last_crumb_width || a->last_crumb_path != a->current_addressbar_path)) {
			a->last_crumb_width = bucket;
			a->last_crumb_path = a->current_addressbar_path;
			if (!a->current_addressbar_path.empty()) {
				g_idle_add(+[](gpointer ptr) -> gboolean {
					auto* ap = static_cast<AppState*>(ptr);
					if (!ap->current_addressbar_path.empty()) update_addressbar(ap, ap->current_addressbar_path);
					return G_SOURCE_REMOVE;
				}, a);
			}
		}
	})), &app);

	GtkEntryCompletion* path_comp = gtk_entry_completion_new();
	GtkListStore* path_comp_store = gtk_list_store_new(1, G_TYPE_STRING);
	gtk_entry_completion_set_model(path_comp, GTK_TREE_MODEL(path_comp_store));
	gtk_entry_completion_set_text_column(path_comp, 0);
	gtk_entry_completion_set_inline_completion(path_comp, FALSE);
	gtk_entry_completion_set_popup_completion(path_comp, TRUE);
	gtk_entry_completion_set_minimum_key_length(path_comp, 1);
	gtk_entry_set_completion(GTK_ENTRY(app.path_entry), path_comp);
	g_object_unref(path_comp_store);
	g_object_unref(path_comp);

	g_signal_connect(app.path_entry, "changed", G_CALLBACK((+[](GtkEditable* ed, gpointer) {
		GtkEntryCompletion* c = gtk_entry_get_completion(GTK_ENTRY(ed));
		GtkTreeModel* m = c ? gtk_entry_completion_get_model(c) : nullptr;
		if (!m) return;
		uint64_t my_gen = g_path_comp_gen.fetch_add(1) + 1;
		std::string q = gtk_entry_get_text(GTK_ENTRY(ed));
		GtkListStore* st = GTK_LIST_STORE(g_object_ref(m));
		std::thread([st, my_gen, q = std::move(q)]() {
			auto matches = scan_dir_completions(q);
			struct CompRes { GtkListStore* st; uint64_t id; std::vector<std::string> res; };
			auto* cr = new CompRes{st, my_gen, std::move(matches)};
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				std::unique_ptr<CompRes> h(static_cast<CompRes*>(d));
				if (g_path_comp_gen.load() == h->id) {
					gtk_list_store_clear(h->st);
					for (const auto& item : h->res) {
						GtkTreeIter it;
						gtk_list_store_insert_with_values(h->st, &it, -1, 0, item.c_str(), -1);
					}
				}
				g_object_unref(h->st);
				return G_SOURCE_REMOVE;
			}, cr);
		}).detach();
	})), nullptr);

	g_signal_connect(app.path_entry, "key-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventKey* ev, gpointer d) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) {
			set_addressbar_mode(static_cast<AppState*>(d), false);
			return TRUE;
		}
		if (ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) {
			GtkEntryCompletion* c = gtk_entry_get_completion(GTK_ENTRY(w));
			GtkListStore* st = c ? GTK_LIST_STORE(gtk_entry_completion_get_model(c)) : nullptr;
			std::vector<std::string> matches;
			update_path_completion_model(st, gtk_entry_get_text(GTK_ENTRY(w)), &matches);
			if (!matches.empty()) {
				std::string lcp = matches[0];
				for (size_t i = 1; i < matches.size(); ++i) {
					size_t j = 0;
					while (j < lcp.size() && j < matches[i].size() && g_ascii_tolower(lcp[j]) == g_ascii_tolower(matches[i][j])) ++j;
					lcp.resize(j);
				}
				gtk_entry_set_text(GTK_ENTRY(w), lcp.c_str());
				gtk_editable_set_position(GTK_EDITABLE(w), -1);
				if (matches.size() > 1 && c) gtk_entry_completion_complete(c);
			}
			return TRUE;
		}
		return FALSE;
	})), &app);

	app.hidden_btn = gtk_toggle_button_new();
	gtk_button_set_image(GTK_BUTTON(app.hidden_btn), gtk_image_new_from_icon_name("view-reveal-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(app.hidden_btn, tr("Show Hidden Files (Ctrl+H)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app.hidden_btn), app.config.show_hidden);

	app.sel_span_btn = gtk_button_new_from_icon_name("object-flip-horizontal-symbolic", GTK_ICON_SIZE_BUTTON);
	gtk_widget_set_sensitive(app.sel_span_btn, FALSE);
	gtk_widget_set_tooltip_text(app.sel_span_btn, "Toggle selection between first and last selected (Ctrl+Shift+Space)");
	g_signal_connect(app.sel_span_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		select_between_endpoints(a, get_active_tab(a));
	})), &app);

	app.search_btn = gtk_toggle_button_new();
	gtk_button_set_image(GTK_BUTTON(app.search_btn), gtk_image_new_from_icon_name("system-search-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(app.search_btn, tr("Search Files (Ctrl+F)"));

	GtkWidget* settings_btn = gtk_button_new_from_icon_name("emblem-system-symbolic", GTK_ICON_SIZE_BUTTON);
	gtk_widget_set_tooltip_text(settings_btn, "Settings (Right-click: Toolbar Order)");
	g_signal_connect(settings_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		show_plugins_and_uca_dialog(GTK_WINDOW(a->window), &a->thunarx_host, &a->plugin_cfg, &a->uca_mgr, &a->sendto_mgr, &a->config, [a]() {
			if (g_primary_app && g_primary_app != a) {
				g_primary_app->config.show_hidden_drives = a->config.show_hidden_drives;
				g_primary_app->config.show_unmounted_volumes = a->config.show_unmounted_volumes;
				g_primary_app->config.double_click_empty_go_up = a->config.double_click_empty_go_up;
				g_primary_app->config.single_click_to_open = a->config.single_click_to_open;
				app_refresh_active_dir(g_primary_app);
			}
			for (auto& kv : a->tabs_by_id) {
				if (!kv.second) continue;
				if (kv.second->icon_view) gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(kv.second->icon_view), a->config.single_click_to_open);
				if (kv.second->compact_view) gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(kv.second->compact_view), a->config.single_click_to_open);
				if (kv.second->tree_view) gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(kv.second->tree_view), a->config.single_click_to_open);
			}
			for (AppState* fm : g_open_fm_apps) {
				if (!fm || fm == a) continue;
				fm->config.double_click_empty_go_up = a->config.double_click_empty_go_up;
				fm->config.single_click_to_open = a->config.single_click_to_open;
				for (auto& kv : fm->tabs_by_id) {
					if (!kv.second) continue;
					if (kv.second->icon_view) gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(kv.second->icon_view), fm->config.single_click_to_open);
					if (kv.second->compact_view) gtk_icon_view_set_activate_on_single_click(GTK_ICON_VIEW(kv.second->compact_view), fm->config.single_click_to_open);
					if (kv.second->tree_view) gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(kv.second->tree_view), fm->config.single_click_to_open);
				}
			}
			a->transfer_mgr.debug_throttle_kbps = a->config.debug_copy_throttle ? a->config.debug_copy_kbps : 0;
			trim_dir_cache(a);
			refresh_sidebar(a);
			TabContext* t = get_active_tab(a);
			if (t) {
				if (t->current_path == "computer:///") populate_directory(a, t, "computer:///");
				sync_sidebar_selection(a, t->current_path);
			}
		});
	})), &app);
	app.preview_btn = gtk_menu_button_new();
	gtk_button_set_image(GTK_BUTTON(app.preview_btn), gtk_image_new_from_icon_name("document-page-setup-symbolic", GTK_ICON_SIZE_BUTTON));
	gtk_widget_set_tooltip_text(app.preview_btn, "Side & Preview Panes (Ctrl+E / Ctrl+B / Ctrl+P)");
	gtk_menu_button_set_popup(GTK_MENU_BUTTON(app.preview_btn), create_panes_dropdown_menu(&app));


	auto* tb_map = new std::unordered_map<std::string, GtkWidget*>{
		{"back", back_grp}, {"fwd", fwd_grp}, {"up", up_btn},
		{"new_win", new_win_btn}, {"split", app.split_btn},
		{"path", app.path_stack}, {"sel_span", app.sel_span_btn}, {"search", app.search_btn}, {"arrange", arrange_menu_btn},
		{"view", app.view_menu_btn}, {"preview", app.preview_btn}, {"settings", settings_btn}, {"hidden", app.hidden_btn},
	};
	g_object_set_data_full(G_OBJECT(toolbar), "tb_map", tb_map, [](gpointer x) {
		delete static_cast<std::unordered_map<std::string, GtkWidget*>*>(x);
	});
	apply_tb_layout(toolbar, *tb_map, load_tb_layout());
	g_signal_connect(settings_btn, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
		if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
			GtkWidget* tb = gtk_widget_get_parent(w);
			auto* m = static_cast<std::unordered_map<std::string, GtkWidget*>*>(g_object_get_data(G_OBJECT(tb), "tb_map"));
			if (tb && m) show_tb_dialog(GTK_WINDOW(d), tb, *m);
			return TRUE;
		}
		return FALSE;
	})), app.window);

	GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget* tb_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tb_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(tb_scroll), 240);
	gtk_container_add(GTK_CONTAINER(tb_scroll), toolbar);
	g_object_set_data(G_OBJECT(app.window), "tb_scroll", tb_scroll);
	gtk_box_pack_start(GTK_BOX(vbox), tb_scroll, FALSE, FALSE, 0);
	GtkWidget* tb_sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
	g_object_set_data(G_OBJECT(app.window), "tb_sep", tb_sep);
	gtk_box_pack_start(GTK_BOX(vbox), tb_sep, FALSE, FALSE, 0);

	app.filter_banner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_style_context_add_class(gtk_widget_get_style_context(app.filter_banner), "info");
	gtk_widget_set_margin_start(app.filter_banner, 8);
	gtk_widget_set_margin_end(app.filter_banner, 8);
	gtk_widget_set_margin_top(app.filter_banner, 4);
	gtk_widget_set_margin_bottom(app.filter_banner, 4);
	GtkWidget* f_ico = gtk_image_new_from_icon_name("edit-find-symbolic", GTK_ICON_SIZE_MENU);
	app.filter_banner_lbl = gtk_label_new("");
	gtk_widget_set_halign(app.filter_banner_lbl, GTK_ALIGN_START);
	gtk_label_set_ellipsize(GTK_LABEL(app.filter_banner_lbl), PANGO_ELLIPSIZE_END);
	GtkWidget* f_clr_btn = gtk_button_new_with_label("Clear Filter");
	gtk_button_set_image(GTK_BUTTON(f_clr_btn), gtk_image_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_MENU));
	gtk_button_set_always_show_image(GTK_BUTTON(f_clr_btn), TRUE);
	g_signal_connect(f_clr_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		clear_pattern_filter(static_cast<AppState*>(d));
	})), &app);
	gtk_box_pack_start(GTK_BOX(app.filter_banner), f_ico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(app.filter_banner), app.filter_banner_lbl, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(app.filter_banner), f_clr_btn, FALSE, FALSE, 0);
	gtk_widget_set_no_show_all(app.filter_banner, TRUE);
	gtk_box_pack_start(GTK_BOX(vbox), app.filter_banner, FALSE, FALSE, 0);

	app.arc_banner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_style_context_add_class(gtk_widget_get_style_context(app.arc_banner), "info");
	gtk_widget_set_margin_start(app.arc_banner, 8);
	gtk_widget_set_margin_end(app.arc_banner, 8);
	gtk_widget_set_margin_top(app.arc_banner, 4);
	gtk_widget_set_margin_bottom(app.arc_banner, 4);
	app.arc_banner_lbl = gtk_label_new("");
	gtk_widget_set_halign(app.arc_banner_lbl, GTK_ALIGN_START);
	gtk_label_set_ellipsize(GTK_LABEL(app.arc_banner_lbl), PANGO_ELLIPSIZE_END);
	GtkWidget* arc_ext_btn = gtk_button_new_with_label("Extract All...");
	gtk_button_set_image(GTK_BUTTON(arc_ext_btn), gtk_image_new_from_icon_name("package-x-generic-symbolic", GTK_ICON_SIZE_MENU));
	gtk_button_set_always_show_image(GTK_BUTTON(arc_ext_btn), TRUE);
	g_signal_connect(arc_ext_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (!a->arc_banner_file.empty()) show_extract_to_dialog_win(a, GTK_WINDOW(a->window), GTK_STATUSBAR(a->statusbar), a->status_ctx, a->arc_banner_file);
	})), &app);
	gtk_box_pack_start(GTK_BOX(app.arc_banner), gtk_image_new_from_icon_name("dialog-information-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(app.arc_banner), app.arc_banner_lbl, TRUE, TRUE, 0);
	app.arc_install_btn = gtk_button_new_with_label("Install Package...");
	gtk_button_set_image(GTK_BUTTON(app.arc_install_btn), gtk_image_new_from_icon_name("system-software-install-symbolic", GTK_ICON_SIZE_MENU));
	gtk_button_set_always_show_image(GTK_BUTTON(app.arc_install_btn), TRUE);
	g_signal_connect(app.arc_install_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (!a->arc_banner_file.empty()) show_deb_install_dialog(GTK_WINDOW(a->window), a->arc_banner_file);
	})), &app);
	gtk_box_pack_end(GTK_BOX(app.arc_banner), app.arc_install_btn, FALSE, FALSE, 0);
	GtkWidget* arc_pw_btn = gtk_button_new_with_label("Password...");
	g_object_set_data(G_OBJECT(app.arc_banner), "arc_pw_btn", arc_pw_btn);
	g_signal_connect(arc_pw_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (a->arc_banner_file.empty()) return;
		GtkWidget* dlg = gtk_dialog_new_with_buttons("Archive Password", GTK_WINDOW(a->window), GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Unlock", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
		GtkWidget* ent = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(ent), FALSE);
		gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
		gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "Enter archive password...");
		gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), ent); gtk_widget_show_all(dlg);
		if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
			std::string pw = gtk_entry_get_text(GTK_ENTRY(ent));
			archive_vfs::set_archive_password(a->arc_banner_file, pw);
			secure_wipe_string(pw);
			archive_vfs::invalidate_archive_cache(a->arc_banner_file);
			app_refresh_active_dir(a);
		}
		gtk_widget_destroy(dlg);
	})), &app);
	gtk_box_pack_end(GTK_BOX(app.arc_banner), arc_pw_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(app.arc_banner), arc_ext_btn, FALSE, FALSE, 0);
	gtk_widget_set_no_show_all(app.arc_banner, TRUE);
	gtk_box_pack_start(GTK_BOX(vbox), app.arc_banner, FALSE, FALSE, 0);

	app.search_bar = gtk_revealer_new();
	gtk_revealer_set_transition_type(GTK_REVEALER(app.search_bar), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
	GtkWidget* search_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	app.search_entry = gtk_search_entry_new();
	gtk_entry_set_width_chars(GTK_ENTRY(app.search_entry), 18);
	app.search_recursive_chk = gtk_check_button_new_with_label("Recursive");
	g_signal_connect(app.search_recursive_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_recursive = gtk_toggle_button_get_active(b);
		TabContext* tab = get_active_tab(a);
		if (tab) populate_directory(a, tab, tab->current_path);
	})), &app);
	app.search_files_chk = gtk_check_button_new_with_label("Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app.search_files_chk), TRUE);
	g_signal_connect(app.search_files_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_files = gtk_toggle_button_get_active(b);
		TabContext* tab = get_active_tab(a);
		if (tab) populate_directory(a, tab, tab->current_path);
	})), &app);

	app.search_dirs_chk = gtk_check_button_new_with_label("Folders");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app.search_dirs_chk), TRUE);
	g_signal_connect(app.search_dirs_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_dirs = gtk_toggle_button_get_active(b);
		TabContext* tab = get_active_tab(a);
		if (tab) populate_directory(a, tab, tab->current_path);
	})), &app);

	app.search_date_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_combo), "All Date");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_combo), "Modified");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_combo), "Created");
	gtk_combo_box_set_active(GTK_COMBO_BOX(app.search_date_combo), 0);
	app.search_date_btn = gtk_menu_button_new();
	gtk_button_set_label(GTK_BUTTON(app.search_date_btn), "Date");
	gtk_widget_set_sensitive(app.search_date_btn, FALSE);
	GtkWidget* date_pop = gtk_popover_new(app.search_date_btn);
	app.search_calendar = gtk_calendar_new();
	gtk_container_add(GTK_CONTAINER(date_pop), app.search_calendar);
	gtk_widget_show(app.search_calendar);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(app.search_date_btn), date_pop);
	g_signal_connect(app.search_date_combo, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_date_mode = gtk_combo_box_get_active(cb);
		bool on = (a->search_date_mode != 0);
		gtk_widget_set_sensitive(a->search_date_btn, on);
		if (a->search_date_cmp_combo) gtk_widget_set_sensitive(a->search_date_cmp_combo, on);
		if (TabContext* tab = get_active_tab(a)) populate_directory(a, tab, tab->current_path);
	})), &app);
	g_signal_connect(app.search_calendar, "day-selected", G_CALLBACK((+[](GtkCalendar* cal, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		guint y = 0, m = 0, day = 0;
		gtk_calendar_get_date(cal, &y, &m, &day);
		a->search_date_y = static_cast<int>(y);
		a->search_date_m = static_cast<int>(m);
		a->search_date_d = static_cast<int>(day);
		char b[32];
		snprintf(b, sizeof(b), "%04u-%02u-%02u", y, m + 1, day);
		gtk_button_set_label(GTK_BUTTON(a->search_date_btn), b);
		if (a->search_date_mode != 0) {
			if (TabContext* tab = get_active_tab(a)) populate_directory(a, tab, tab->current_path);
		}
	})), &app);
	auto add_search_item = [&](GtkWidget* w) {
		gtk_box_pack_start(GTK_BOX(search_hbox), w, FALSE, FALSE, 0);
	};
	add_search_item(app.search_entry);
	add_search_item(app.search_files_chk);
	add_search_item(app.search_dirs_chk);
	add_search_item(app.search_recursive_chk);

	app.search_date_cmp_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_cmp_combo), "After");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_cmp_combo), "Before");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.search_date_cmp_combo), "Exact");
	gtk_combo_box_set_active(GTK_COMBO_BOX(app.search_date_cmp_combo), 0);
	gtk_widget_set_sensitive(app.search_date_cmp_combo, FALSE);
	g_signal_connect(app.search_date_cmp_combo, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_date_cmp = gtk_combo_box_get_active(cb);
		if (a->search_date_mode != 0) {
			if (TabContext* tab = get_active_tab(a)) populate_directory(a, tab, tab->current_path);
		}
	})), &app);
	add_search_item(app.search_date_combo);
	add_search_item(app.search_date_cmp_combo);
	add_search_item(app.search_date_btn);
	gtk_widget_set_halign(search_hbox, GTK_ALIGN_CENTER);
	gtk_widget_set_hexpand(search_hbox, FALSE);
	gtk_widget_set_margin_start(search_hbox, 8);
	gtk_widget_set_margin_end(search_hbox, 8);
	gtk_widget_set_margin_top(search_hbox, 4);
	gtk_widget_set_margin_bottom(search_hbox, 4);
	GtkWidget* search_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(search_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(search_scroll), 120);
	gtk_container_add(GTK_CONTAINER(search_scroll), search_hbox);

	GtkWidget* search_wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start(GTK_BOX(search_wrap), search_scroll, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(search_wrap), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(app.search_bar), search_wrap);
	gtk_box_pack_start(GTK_BOX(vbox), app.search_bar, FALSE, FALSE, 0);

	GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	app.main_paned = paned;
	gtk_paned_set_position(GTK_PANED(paned), app.config.separator_position);
	g_signal_connect(paned, "notify::position", G_CALLBACK((+[](GObject* obj, GParamSpec*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (a->sidebar_stack && gtk_widget_get_visible(a->sidebar_stack)) {
			a->config.separator_position = gtk_paned_get_position(GTK_PANED(obj));
		}
	})), &app);

	app.sidebar_list = gtk_list_box_new();
	g_object_set_data(G_OBJECT(app.sidebar_list), "app_ptr", &app);
	GtkWidget* sb_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sb_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(sb_scroll), 90);
	gtk_container_add(GTK_CONTAINER(sb_scroll), app.sidebar_list);

	app.dir_tree_store = gtk_tree_store_new(TREE_NUM_COLS, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
	app.dir_tree_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app.dir_tree_store));
	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(app.dir_tree_view), FALSE);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(app.dir_tree_view), FALSE);
	GtkTreeViewColumn* tcol = gtk_tree_view_column_new();
	GtkCellRenderer* tpix = gtk_cell_renderer_pixbuf_new();
	GtkCellRenderer* ttxt = gtk_cell_renderer_text_new();
	g_object_set(ttxt, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
	gtk_tree_view_column_pack_start(tcol, tpix, FALSE);
	gtk_tree_view_column_add_attribute(tcol, tpix, "pixbuf", TREE_COL_PIXBUF);
	gtk_tree_view_column_pack_start(tcol, ttxt, TRUE);
	gtk_tree_view_column_add_attribute(tcol, ttxt, "text", TREE_COL_NAME);
	gtk_tree_view_append_column(GTK_TREE_VIEW(app.dir_tree_view), tcol);
	if (app.config.side_pane_mode == "tree") rebuild_dir_tree(&app);

	g_signal_connect(app.dir_tree_view, "row-expanded", G_CALLBACK((+[](GtkTreeView*, GtkTreeIter* iter, GtkTreePath*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		gchar* fp = nullptr;
		gboolean loaded = FALSE;
		gtk_tree_model_get(GTK_TREE_MODEL(a->dir_tree_store), iter, TREE_COL_PATH, &fp, TREE_COL_LOADED, &loaded, -1);
		if (fp && *fp && !loaded) populate_tree_children(a, iter, fp);
		g_free(fp);
	})), &app);

	g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(app.dir_tree_view)), "changed", G_CALLBACK((+[](GtkTreeSelection* sel, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (a->syncing_dir_tree) return;
		GtkTreeModel* mdl = nullptr;
		GtkTreeIter iter;
		if (gtk_tree_selection_get_selected(sel, &mdl, &iter)) {
			gchar* fp = nullptr;
			gtk_tree_model_get(mdl, &iter, TREE_COL_PATH, &fp, -1);
			if (fp && *fp) {
				TabContext* tab = get_active_tab(a);
				if (tab && tab->current_path != fp) navigate_to(a, tab, fp);
			}
			g_free(fp);
		}
	})), &app);

	gtk_drag_dest_set(app.dir_tree_view, GTK_DEST_DEFAULT_ALL, dnd_targets, 1, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
	g_signal_connect(app.dir_tree_view, "drag-data-received", G_CALLBACK((+[](GtkWidget* w, GdkDragContext* ctx, gint x, gint y, GtkSelectionData* sel_data, guint, guint time, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		gchar** uris = gtk_selection_data_get_uris(sel_data);
		GtkTreePath* tp = nullptr;
		if (uris && gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), x, y, &tp, nullptr, nullptr, nullptr)) {
			GtkTreeIter iter;
			if (gtk_tree_model_get_iter(GTK_TREE_MODEL(a->dir_tree_store), &iter, tp)) {
				gchar* fp = nullptr;
				gtk_tree_model_get(GTK_TREE_MODEL(a->dir_tree_store), &iter, TREE_COL_PATH, &fp, -1);
				if (fp && *fp) {
					bool is_copy = (gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY);
					transfer_uris_to_target(a, uris, fp, is_copy);
					gtk_drag_finish(ctx, TRUE, FALSE, time);
					g_free(fp);
					gtk_tree_path_free(tp);
					g_strfreev(uris);
					return;
				}
				g_free(fp);
			}
			gtk_tree_path_free(tp);
		}
		if (uris) g_strfreev(uris);
		gtk_drag_finish(ctx, FALSE, FALSE, time);
	})), &app);

	GtkWidget* tree_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tree_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(tree_scroll), 90);
	gtk_container_add(GTK_CONTAINER(tree_scroll), app.dir_tree_view);

	app.sidebar_stack = gtk_stack_new();
	gtk_stack_add_named(GTK_STACK(app.sidebar_stack), sb_scroll, "places");
	gtk_stack_add_named(GTK_STACK(app.sidebar_stack), tree_scroll, "tree");
	gtk_paned_add1(GTK_PANED(paned), app.sidebar_stack);

	if (!app.volume_monitor) app.volume_monitor = g_volume_monitor_get();
	GVolumeMonitor* monitor = app.volume_monitor;
	auto on_vol_changed = +[](GVolumeMonitor*, GObject*, gpointer d) {
		invalidate_volume_root_cache();
		auto* a = static_cast<AppState*>(d);
		if (!a || !a->window) return;
		auto* wp = new std::pair<AppState*, GtkWidget*>(a, a->window);
		g_object_add_weak_pointer(G_OBJECT(wp->second), reinterpret_cast<gpointer*>(&wp->second));
		g_idle_add(+[](gpointer ptr) -> gboolean {
			std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(ptr));
			GtkWidget* wref = h->second;
			if (wref) g_object_remove_weak_pointer(G_OBJECT(wref), reinterpret_cast<gpointer*>(&h->second));
			if (!wref || !GTK_IS_WINDOW(wref) || !h->first || (h->first != g_primary_app && !g_open_fm_apps.count(h->first)) || h->first->window != wref) return G_SOURCE_REMOVE;
			AppState* ap = h->first;
			refresh_sidebar(ap);
			rebuild_dir_tree(ap);
			if (ap->desktop_mode) app_refresh_active_dir(ap);
			else {
				const char* hm = std::getenv("HOME");
				std::string fb_home = (hm && *hm) ? hm : "/";
				std::vector<uint64_t> comp_ids, dead_ids;
				std::error_code vec;
				for (const auto& kv : ap->tabs_by_id) {
					if (!kv.second) continue;
					if (kv.second->current_path == "computer:///") comp_ids.push_back(kv.first);
					else if (!kv.second->current_path.empty() && kv.second->current_path[0] == '/' && !fs::exists(kv.second->current_path, vec))
						dead_ids.push_back(kv.first);
				}
				for (uint64_t id : comp_ids) if (auto it = ap->tabs_by_id.find(id); it != ap->tabs_by_id.end()) populate_directory(ap, it->second, "computer:///");
				for (uint64_t id : dead_ids) if (auto it = ap->tabs_by_id.find(id); it != ap->tabs_by_id.end()) navigate_to(ap, it->second, fb_home);
			}
			return G_SOURCE_REMOVE;
		}, wp);
	};
	g_signal_connect(monitor, "mount-added", G_CALLBACK(on_vol_changed), &app);
	g_signal_connect(monitor, "mount-removed", G_CALLBACK(on_vol_changed), &app);
	g_signal_connect(monitor, "volume-added", G_CALLBACK(on_vol_changed), &app);
	g_signal_connect(monitor, "volume-added", G_CALLBACK(+[](GVolumeMonitor*, GVolume*, gpointer d) {
		static guint am_tid = 0;
		if (am_tid != 0) g_source_remove(am_tid);
		am_tid = g_timeout_add(300, +[](gpointer ptr) -> gboolean {
			am_tid = 0;
			auto* ap = static_cast<AppState*>(ptr);
			trigger_lazy_automount_volumes((ap && ap->window) ? ap->volume_monitor : nullptr, false);
			return G_SOURCE_REMOVE;
		}, d);
	}), &app);
	g_signal_connect(monitor, "volume-removed", G_CALLBACK(on_vol_changed), &app);

	{
		std::error_code ec;
		fs::path tf = fs::path(g_get_user_data_dir()) / "Trash/files";
		fs::create_directories(tf, ec);
		GFile* tgf = g_file_new_for_path(tf.c_str());
		app.trash_mon = g_file_monitor_directory(tgf, G_FILE_MONITOR_NONE, nullptr, nullptr);
		g_object_unref(tgf);
		if (app.trash_mon) {
			g_signal_connect(app.trash_mon, "changed", G_CALLBACK((+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent ev, gpointer d) {
				if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED || ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) return;
				auto* a = static_cast<AppState*>(d);
				if (!a || !a->window) return;
				update_trash_sidebar_icon(a);
				if (a->desktop_mode && a->desktop_show_trash && g_win7_desk) {
					static guint desk_trash_tid = 0;
					if (desk_trash_tid == 0) {
						desk_trash_tid = g_timeout_add(150, +[](gpointer) -> gboolean {
							desk_trash_tid = 0;
							if (g_win7_desk) g_win7_desk->refresh_trash_icon_in_place();
							return G_SOURCE_REMOVE;
						}, nullptr);
					}
				}
				TabContext* tab = get_active_tab(a);
				if (tab && tab->current_path == "trash:///") populate_trash_directory(a, tab);
			})), &app);
		}
	}

	app.split_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);

	app.notebook = gtk_notebook_new();
	gtk_notebook_set_scrollable(GTK_NOTEBOOK(app.notebook), TRUE);
	app.active_notebook = app.notebook;

	gtk_notebook_set_group_name(GTK_NOTEBOOK(app.notebook), "thunar-cpp-tabs");
	app.secondary_notebook = gtk_notebook_new();
	gtk_notebook_set_group_name(GTK_NOTEBOOK(app.secondary_notebook), "thunar-cpp-tabs");
	gtk_notebook_set_scrollable(GTK_NOTEBOOK(app.secondary_notebook), TRUE);
	gtk_widget_set_no_show_all(app.secondary_notebook, TRUE);

	auto on_nb_switch = +[](GtkNotebook* nb, GtkWidget* page, guint, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		set_active_pane(a, GTK_WIDGET(nb), page);
	};
	auto on_nb_press = +[](GtkWidget* nb, GdkEventButton*, gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		if (a->active_notebook != nb) set_active_pane(a, nb);
		return FALSE;
	};
	g_signal_connect(app.notebook, "switch-page", G_CALLBACK(on_nb_switch), &app);
	g_signal_connect(app.secondary_notebook, "switch-page", G_CALLBACK(on_nb_switch), &app);
	g_signal_connect(app.notebook, "button-press-event", G_CALLBACK(on_nb_press), &app);
	g_signal_connect(app.secondary_notebook, "button-press-event", G_CALLBACK(on_nb_press), &app);

	auto on_nb_create_window = +[](GtkNotebook* src_nb, GtkWidget* page, gint, gint, gpointer d) -> GtkNotebook* {
		auto* a = static_cast<AppState*>(d);
		auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(page), "tab_ctx"));
		std::string target = (tc && !tc->current_path.empty()) ? tc->current_path : "";
		if (!target.empty()) {
			open_new_window_for_path(target);
			struct CloseDetached { AppState* app; GtkWidget* pg; GtkWidget* src_nb; };
			auto* cd = new CloseDetached{a, page, GTK_WIDGET(src_nb)};
			g_object_add_weak_pointer(G_OBJECT(page), reinterpret_cast<gpointer*>(&cd->pg));
			g_idle_add(+[](gpointer ptr) -> gboolean {
				std::unique_ptr<CloseDetached> h(static_cast<CloseDetached*>(ptr));
				if (!h->app || !h->app->window) {
					if (h->pg) g_object_remove_weak_pointer(G_OBJECT(h->pg), reinterpret_cast<gpointer*>(&h->pg));
					return G_SOURCE_REMOVE;
				}
				if (h->pg) {
					GtkWidget* pg_ref = h->pg;
					g_object_remove_weak_pointer(G_OBJECT(pg_ref), reinterpret_cast<gpointer*>(&h->pg));
					auto* t = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg_ref), "tab_ctx"));
					if (t && t->pinned) set_tab_pinned(h->app, pg_ref, false);
					if (gtk_widget_get_parent(pg_ref)) {
						close_tab_widget(h->app, pg_ref);
						return G_SOURCE_REMOVE;
					}
				}
				int pri_n = h->app->notebook ? gtk_notebook_get_n_pages(GTK_NOTEBOOK(h->app->notebook)) : 0;
				int sec_n = (h->app->secondary_notebook && gtk_widget_get_visible(h->app->secondary_notebook))
					? gtk_notebook_get_n_pages(GTK_NOTEBOOK(h->app->secondary_notebook)) : 0;
				if (pri_n + sec_n == 0) {
					if (h->app->config.close_window_on_last_tab) gtk_window_close(GTK_WINDOW(h->app->window));
					else { const char* hm = std::getenv("HOME"); create_new_tab(h->app, hm ? hm : "/"); }
				} else if (pri_n == 0 && sec_n > 0) {
					toggle_split_view(h->app, false);
				}
				return G_SOURCE_REMOVE;
			}, cd);
		}
		return nullptr;
	};
	g_signal_connect(app.notebook, "create-window", G_CALLBACK(on_nb_create_window), &app);
	g_signal_connect(app.secondary_notebook, "create-window", G_CALLBACK(on_nb_create_window), &app);

	gtk_paned_pack1(GTK_PANED(app.split_paned), app.notebook, TRUE, TRUE);
	gtk_paned_pack2(GTK_PANED(app.split_paned), app.secondary_notebook, TRUE, TRUE);
	gtk_paned_add2(GTK_PANED(paned), app.split_paned);

	app.statusbar = gtk_statusbar_new();
	g_object_add_weak_pointer(G_OBJECT(app.statusbar), reinterpret_cast<gpointer*>(&app.statusbar));
	app.status_ctx = gtk_statusbar_get_context_id(GTK_STATUSBAR(app.statusbar), "file-info");
	if (GtkWidget* ma = gtk_statusbar_get_message_area(GTK_STATUSBAR(app.statusbar))) {
		if (GList* ch = gtk_container_get_children(GTK_CONTAINER(ma))) {
			if (GTK_IS_LABEL(ch->data)) {
				gtk_label_set_ellipsize(GTK_LABEL(ch->data), PANGO_ELLIPSIZE_END);
				gtk_label_set_width_chars(GTK_LABEL(ch->data), 1);
			}
			g_list_free(ch);
		}
	}

	app.preview_revealer = gtk_revealer_new();
	gtk_revealer_set_transition_type(GTK_REVEALER(app.preview_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT);
	GtkWidget* prev_outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_pack_start(GTK_BOX(prev_outer), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
	GtkWidget* prev_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_widget_set_size_request(prev_box, 180, -1);
	gtk_widget_set_hexpand(prev_box, TRUE);
	gtk_container_set_border_width(GTK_CONTAINER(prev_box), 12);
	app.preview_image = gtk_drawing_area_new();
	gtk_widget_set_size_request(app.preview_image, -1, 64);
	gtk_widget_set_hexpand(app.preview_image, TRUE);
	g_signal_connect(app.preview_image, "draw", G_CALLBACK((+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
		auto* a = static_cast<AppState*>(d);
		int aw = gtk_widget_get_allocated_width(w);
		int ah = gtk_widget_get_allocated_height(w);
		if (aw <= 2 || ah <= 2) return FALSE;
		GdkPixbuf* pb = a->preview_raw_pixbuf;
		if (pb) {
			int pw = std::max(1, gdk_pixbuf_get_width(pb));
			int ph = std::max(1, gdk_pixbuf_get_height(pb));
			double max_sc = (pw <= 64 && ph <= 64) ? 1.0 : 2.0;
			double sc = std::min(max_sc, std::min(static_cast<double>(aw) / pw, static_cast<double>(ah) / ph));
			double dw = pw * sc, dh = ph * sc;
			cairo_save(cr);
			cairo_translate(cr, (aw - dw) * 0.5, (ah - dh) * 0.5);
			cairo_scale(cr, sc, sc);
			gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		return FALSE;
	})), &app);
	app.preview_title = gtk_label_new(tr("No file selected"));
	gtk_label_set_line_wrap(GTK_LABEL(app.preview_title), TRUE);
	gtk_label_set_line_wrap_mode(GTK_LABEL(app.preview_title), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_width_chars(GTK_LABEL(app.preview_title), 1);
	gtk_label_set_max_width_chars(GTK_LABEL(app.preview_title), 22);
	gtk_label_set_justify(GTK_LABEL(app.preview_title), GTK_JUSTIFY_CENTER);
	gtk_label_set_xalign(GTK_LABEL(app.preview_title), 0.5f);
	gtk_widget_set_hexpand(app.preview_title, TRUE);
	gtk_widget_set_halign(app.preview_title, GTK_ALIGN_FILL);
	PangoAttrList* battrs = pango_attr_list_new();
	pango_attr_list_insert(battrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
	gtk_label_set_attributes(GTK_LABEL(app.preview_title), battrs);
	pango_attr_list_unref(battrs);
	app.preview_meta = gtk_label_new("Select a single file or folder to preview.");
	gtk_label_set_line_wrap(GTK_LABEL(app.preview_meta), TRUE);
	gtk_label_set_line_wrap_mode(GTK_LABEL(app.preview_meta), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_width_chars(GTK_LABEL(app.preview_meta), 1);
	gtk_label_set_max_width_chars(GTK_LABEL(app.preview_meta), 24);
	gtk_label_set_justify(GTK_LABEL(app.preview_meta), GTK_JUSTIFY_CENTER);
	gtk_label_set_xalign(GTK_LABEL(app.preview_meta), 0.5f);
	gtk_widget_set_hexpand(app.preview_meta, TRUE);
	gtk_widget_set_halign(app.preview_meta, GTK_ALIGN_FILL);
	app.preview_text_view = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(app.preview_text_view), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app.preview_text_view), FALSE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app.preview_text_view), GTK_WRAP_WORD_CHAR);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(app.preview_text_view), TRUE);
	app.preview_text_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(app.preview_text_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(app.preview_text_scroll), 110);
	gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(app.preview_text_scroll), GTK_SHADOW_IN);
	gtk_container_add(GTK_CONTAINER(app.preview_text_scroll), app.preview_text_view);
	app.media_player.autoplay = app.config.media_autoplay;
	app.media_player.repeat_mode = std::clamp(app.config.media_repeat_mode, 0, 2);
	MpvPreviewPlayer::tray_singleton().repeat_mode = app.media_player.repeat_mode;
	app.media_player.on_autoplay_changed = [&app](bool on) {
		app.config.media_autoplay = on;
		ThunarConfig::set_ini_bool("/misc-media-autoplay", on);
	};
	auto save_rep = [&app](int m) {
		app.config.media_repeat_mode = std::clamp(m, 0, 2);
		app.media_player.repeat_mode = app.config.media_repeat_mode;
		app.media_player.sync_repeat_buttons();
		MpvPreviewPlayer::tray_singleton().repeat_mode = app.config.media_repeat_mode;
		MpvPreviewPlayer::tray_singleton().sync_repeat_buttons();
		ThunarConfig::set_ini_int("/misc-media-repeat-mode", app.config.media_repeat_mode);
	};
	app.media_player.on_repeat_changed = save_rep;
	MpvPreviewPlayer::tray_singleton().on_repeat_changed = save_rep;
	app.media_player.on_track_changed = [&app](const std::string& fp) {
		TabContext* tab = get_active_tab(&app);
		if (!tab || !tab->store || tab->current_path != fs::path(fp).parent_path().string()) return;
		GtkTreeIter it;
		for (gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(tab->store), &it); ok; ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(tab->store), &it)) {
			gchar* row_p = nullptr;
			gtk_tree_model_get(GTK_TREE_MODEL(tab->store), &it, COL_PATH, &row_p, -1);
			bool match = (row_p && fp == row_p);
			g_free(row_p);
			if (match) {
				g_object_set_data(G_OBJECT(app.window), "mpv_sync_sel", GINT_TO_POINTER(1));
				GtkTreePath* tp = gtk_tree_model_get_path(GTK_TREE_MODEL(tab->store), &it);
				if (tab->icon_view && gtk_icon_view_get_model(GTK_ICON_VIEW(tab->icon_view))) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(tab->icon_view)); gtk_icon_view_select_path(GTK_ICON_VIEW(tab->icon_view), tp); gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(tab->icon_view), tp, FALSE, 0.5f, 0.5f); }
				if (tab->compact_view && gtk_icon_view_get_model(GTK_ICON_VIEW(tab->compact_view))) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(tab->compact_view)); gtk_icon_view_select_path(GTK_ICON_VIEW(tab->compact_view), tp); gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(tab->compact_view), tp, FALSE, 0.5f, 0.5f); }
				if (tab->tree_view && gtk_tree_view_get_model(GTK_TREE_VIEW(tab->tree_view))) { GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tab->tree_view)); gtk_tree_selection_unselect_all(sel); gtk_tree_selection_select_path(sel, tp); gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(tab->tree_view), tp, nullptr, FALSE, 0.5f, 0.5f); }
				gtk_tree_path_free(tp);
				g_object_set_data(G_OBJECT(app.window), "mpv_sync_sel", nullptr);
				break;
			}
		}
	};
	gtk_box_pack_start(GTK_BOX(prev_box), app.media_player.build_widget(), FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(prev_box), app.preview_image, FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(prev_box), app.preview_title, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(prev_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(prev_box), app.preview_meta, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(prev_box), app.preview_text_scroll, TRUE, TRUE, 4);
	gtk_box_pack_start(GTK_BOX(prev_outer), prev_box, TRUE, TRUE, 0);
	gtk_widget_show_all(prev_outer);
	gtk_widget_hide(app.preview_text_scroll);
	gtk_container_add(GTK_CONTAINER(app.preview_revealer), prev_outer);

	app.right_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_paned_pack1(GTK_PANED(app.right_paned), paned, TRUE, TRUE);
	gtk_paned_pack2(GTK_PANED(app.right_paned), app.preview_revealer, FALSE, TRUE);
	gtk_widget_set_no_show_all(app.preview_revealer, TRUE);
	gtk_widget_set_size_request(app.preview_revealer, 0, -1);
	g_signal_connect(app.right_paned, "map", G_CALLBACK((+[](GtkWidget* rp, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		auto* pair = new std::pair<AppState*, GtkWidget*>(a, rp);
		g_idle_add(+[](gpointer ptr) -> gboolean {
			std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(ptr));
			if (h->first && h->first->window && GTK_IS_PANED(h->second)) {
				int w = gtk_widget_get_allocated_width(h->second);
				if (w > 300) gtk_paned_set_position(GTK_PANED(h->second), std::max(200, w - h->first->config.preview_width));
			}
			return G_SOURCE_REMOVE;
		}, pair);
	})), &app);
	g_signal_connect(app.right_paned, "notify::position", G_CALLBACK((+[](GObject* obj, GParamSpec*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (!a || !a->preview_revealer || !gtk_widget_get_mapped(a->preview_revealer) ||
		    !gtk_revealer_get_reveal_child(GTK_REVEALER(a->preview_revealer))) return;
		int rw = gtk_widget_get_allocated_width(GTK_WIDGET(obj));
		int pos = gtk_paned_get_position(GTK_PANED(obj));
		if (rw > 300 && pos > 150 && rw - pos >= 180) {
			int nw = std::clamp(rw - pos, 180, 1200);
			if (a->config.preview_width != nw) {
				a->config.preview_width = nw;
				if (g_primary_app) g_primary_app->config.preview_width = nw;
				ThunarConfig::set_ini_int("/last-preview-width", nw);
				ThunarConfig::flush_ini_now();
			}
		}
	})), &app);
	g_signal_connect(app.preview_revealer, "size-allocate", G_CALLBACK((+[](GtkWidget*, GdkRectangle* alloc, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (!a || !alloc || alloc->width < 160 || !gtk_revealer_get_reveal_child(GTK_REVEALER(a->preview_revealer))) return;
		int chars = std::max(12, (alloc->width - 28) / 8);
		if (a->preview_title) gtk_label_set_max_width_chars(GTK_LABEL(a->preview_title), chars);
		if (a->preview_meta) gtk_label_set_max_width_chars(GTK_LABEL(a->preview_meta), chars);
		if (a->preview_raw_pixbuf && a->preview_image) {
			int pw = std::max(1, gdk_pixbuf_get_width(a->preview_raw_pixbuf));
			int ph = std::max(1, gdk_pixbuf_get_height(a->preview_raw_pixbuf));
			int target_w = std::clamp(alloc->width - 28, 140, 1200);
			int h = std::clamp((ph * target_w) / pw, 80, std::max(180, static_cast<int>(target_w * 0.85)));
			gtk_widget_set_size_request(a->preview_image, -1, h);
			gtk_widget_queue_draw(a->preview_image);
		}
	})), &app);
	GtkWidget* body_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	g_object_set_data(G_OBJECT(app.window), "body_hbox", body_hbox);
	gtk_box_pack_start(GTK_BOX(body_hbox), app.right_paned, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), body_hbox, TRUE, TRUE, 0);
	app.term_revealer = gtk_revealer_new();
	GtkWidget* tbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4); gtk_container_set_border_width(GTK_CONTAINER(tbox), 6);
	GtkWidget* tview = gtk_text_view_new(); gtk_text_view_set_editable(GTK_TEXT_VIEW(tview), FALSE); gtk_text_view_set_monospace(GTK_TEXT_VIEW(tview), TRUE);
	app.term_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tview));
	GtkWidget* tsc = gtk_scrolled_window_new(nullptr, nullptr); gtk_widget_set_size_request(tsc, -1, 135); gtk_container_add(GTK_CONTAINER(tsc), tview);
	app.term_entry = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(app.term_entry), "Run shell command in active folder (F12 to toggle)...");
	auto term_alive = std::make_shared<std::atomic<bool>>(true);
	g_object_set_data_full(G_OBJECT(app.term_entry), "term_alive", new std::shared_ptr<std::atomic<bool>>(term_alive),
		+[](gpointer p) { auto* sp = static_cast<std::shared_ptr<std::atomic<bool>>*>(p); **sp = false; delete sp; });
	g_signal_connect(app.term_entry, "activate", G_CALLBACK((+[](GtkEntry* ent, gpointer d) {
		auto* a = static_cast<AppState*>(d); std::string cmd = gtk_entry_get_text(ent); if (cmd.empty()) return;
		auto* alive_ptr = static_cast<std::shared_ptr<std::atomic<bool>>*>(g_object_get_data(G_OBJECT(ent), "term_alive"));
		if (!alive_ptr) return;
		gtk_entry_set_text(ent, ""); TabContext* t = get_active_tab(a);
		std::string wd = (t && !t->current_path.empty() && t->current_path[0] == '/') ? t->current_path : ".";
		GtkTextIter end; gtk_text_buffer_get_end_iter(a->term_buf, &end);
		gtk_text_buffer_insert(a->term_buf, &end, ("$ " + cmd + "\n").c_str(), -1);
		struct TermJob { std::shared_ptr<std::atomic<bool>> alive; AppState* app; std::string wd; std::string cmd; std::string out; };
		auto* job = new TermJob{*alive_ptr, a, std::move(wd), std::move(cmd), {}};
		std::thread([job]() {
			gchar* out = nullptr; gchar* err = nullptr;
			gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(job->cmd.c_str()), nullptr };
			g_spawn_sync(job->wd.c_str(), av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, &out, &err, nullptr, nullptr);
			if (out) { job->out += out; g_free(out); }
			if (err) { job->out += err; g_free(err); }
			g_idle_add(+[](gpointer p) -> gboolean {
				std::unique_ptr<TermJob> j(static_cast<TermJob*>(p));
				if (j->alive && j->alive->load() && j->app && j->app->window && j->app->term_buf) {
					GtkTextIter it; gtk_text_buffer_get_end_iter(j->app->term_buf, &it);
					gtk_text_buffer_insert(j->app->term_buf, &it, j->out.c_str(), -1);
					gtk_text_buffer_get_end_iter(j->app->term_buf, &it);
					GtkTextMark* mk = gtk_text_buffer_get_insert(j->app->term_buf);
					gtk_text_buffer_place_cursor(j->app->term_buf, &it);
					if (GtkWidget* sc = gtk_widget_get_parent(j->app->term_entry)) {
						GList* ch = gtk_container_get_children(GTK_CONTAINER(sc));
						if (ch && GTK_IS_SCROLLED_WINDOW(ch->data)) {
							GtkWidget* tv = gtk_bin_get_child(GTK_BIN(ch->data));
							if (GTK_IS_TEXT_VIEW(tv)) gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(tv), mk);
						}
						g_list_free(ch);
					}
					app_refresh_active_dir(j->app);
				}
				return G_SOURCE_REMOVE;
			}, job);
		}).detach();
	})), &app);
	gtk_box_pack_start(GTK_BOX(tbox), tsc, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(tbox), app.term_entry, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(app.term_revealer), tbox);
	gtk_box_pack_start(GTK_BOX(vbox), app.term_revealer, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vbox), app.statusbar, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(app.window), vbox);

	auto attach_hist_btn = [&](GtkWidget* btn, bool is_back) {
		struct HBtnCtx { AppState* app; GtkWidget* btn; bool is_back; guint hold_tid = 0; bool opened = false; };
		auto* ctx = new HBtnCtx{&app, btn, is_back, 0, false};
		g_object_set_data_full(G_OBJECT(btn), "hctx", ctx, [](gpointer d) {
			auto* c = static_cast<HBtnCtx*>(d);
			if (c->hold_tid != 0) g_source_remove(c->hold_tid);
			delete c;
		});
		g_signal_connect(btn, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			auto* c = static_cast<HBtnCtx*>(d);
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
				show_history_popup_menu(c->app, w, ev, c->is_back);
				return TRUE;
			}
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
				c->opened = false;
				if (c->hold_tid != 0) g_source_remove(c->hold_tid);
				c->hold_tid = g_timeout_add(350, +[](gpointer p) -> gboolean {
					auto* h = static_cast<HBtnCtx*>(p);
					h->hold_tid = 0; h->opened = true;
					show_history_popup_menu(h->app, h->btn, nullptr, h->is_back);
					return G_SOURCE_REMOVE;
				}, c);
			}
			return FALSE;
		})), ctx);
		g_signal_connect(btn, "button-release-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
			auto* c = static_cast<HBtnCtx*>(d);
			if (c->hold_tid != 0) { g_source_remove(c->hold_tid); c->hold_tid = 0; }
			return FALSE;
		})), ctx);
		g_signal_connect(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* c = static_cast<HBtnCtx*>(d);
			if (c->opened) { c->opened = false; return; }
			if (c->is_back) go_back(c->app, get_active_tab(c->app));
			else go_forward(c->app, get_active_tab(c->app));
		})), ctx);
	};
	gtk_widget_set_tooltip_text(back_btn, "Back (Alt+Left • Right-click or hold for history)");
	gtk_widget_set_tooltip_text(fwd_btn, "Forward (Alt+Right • Right-click or hold for history)");
	attach_hist_btn(back_btn, true);
	attach_hist_btn(fwd_btn, false);

	g_signal_connect(up_btn, "clicked", G_CALLBACK(on_up_clicked), &app);
	g_signal_connect(new_win_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		open_new_window(static_cast<AppState*>(d));
	})), &app);

	g_signal_connect(app.hidden_btn, "toggled", G_CALLBACK((+[](GtkToggleButton* btn, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool active = gtk_toggle_button_get_active(btn);
		if (a->config.show_hidden != active) {
			a->config.show_hidden = active;
			a->config.save();
			TabContext* tab = get_active_tab(a);
			if (tab) populate_directory(a, tab, tab->current_path);
		}
	})), &app);

	g_signal_connect(app.search_btn, "toggled", G_CALLBACK((+[](GtkToggleButton* btn, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		bool active = gtk_toggle_button_get_active(btn);
		if (a->search_bar && GTK_IS_REVEALER(a->search_bar) && gtk_revealer_get_reveal_child(GTK_REVEALER(a->search_bar)) != active)
			toggle_search_bar(a, active);
	})), &app);

	g_signal_connect(app.search_entry, "search-changed", G_CALLBACK((+[](GtkSearchEntry* se, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		a->search_query = gtk_entry_get_text(GTK_ENTRY(se));
		if (a->search_debounce_timer != 0) g_source_remove(a->search_debounce_timer);
		a->search_debounce_timer = g_timeout_add(120, +[](gpointer ptr) -> gboolean {
			auto* ap = static_cast<AppState*>(ptr);
			ap->search_debounce_timer = 0;
			TabContext* tab = get_active_tab(ap);
			if (tab) populate_directory(ap, tab, tab->current_path);
			return G_SOURCE_REMOVE;
		}, a);
	})), &app);

	g_signal_connect(app.search_entry, "activate", G_CALLBACK((+[](GtkEntry*, gpointer d) {
		auto* a = static_cast<AppState*>(d);
		if (GtkWidget* vw = get_tab_active_view_widget(get_active_tab(a))) gtk_widget_grab_focus(vw);
	})), &app);
	g_signal_connect(app.search_entry, "stop-search", G_CALLBACK((+[](GtkSearchEntry*, gpointer d) {
		toggle_search_bar(static_cast<AppState*>(d), false);
	})), &app);

	g_signal_connect(app.path_entry, "activate", G_CALLBACK(on_path_activate), &app);
	g_signal_connect(app.sidebar_list, "row-activated", G_CALLBACK(on_sidebar_row_activated), &app);
	gtk_widget_add_events(app.sidebar_list, GDK_BUTTON_PRESS_MASK);
	g_signal_connect(app.sidebar_list, "button-press-event", G_CALLBACK(on_sidebar_list_button_press), &app);

}

#include <sys/socket.h>
#include <netdb.h>
#include <sys/time.h>

static int run_builtin_sntp_sync() {
	int ok = 1;
	for (const char* host : {"pool.ntp.org", "time." "google.com", "time." "cloudflare.com"}) {
	struct addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if (getaddrinfo(host, "123", &hints, &res) != 0 || !res) continue;
	for (struct addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
		int fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
		if (fd < 0) continue;
		struct timeval tv{3, 0};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		uint8_t pkt[48] = {0x1B};
		if (sendto(fd, pkt, sizeof(pkt), 0, rp->ai_addr, rp->ai_addrlen) == 48 &&
		    recv(fd, pkt, sizeof(pkt), 0) >= 48) {
			uint32_t sec = (uint32_t(pkt[40]) << 24) | (uint32_t(pkt[41]) << 16) | (uint32_t(pkt[42]) << 8) | uint32_t(pkt[43]);
			uint32_t frac = (uint32_t(pkt[44]) << 24) | (uint32_t(pkt[45]) << 16) | (uint32_t(pkt[46]) << 8) | uint32_t(pkt[47]);
			if (sec > 2208988800U) {
				struct timespec ts{};
				ts.tv_sec = static_cast<time_t>(sec - 2208988800U);
				ts.tv_nsec = static_cast<long>((uint64_t(frac) * 1000000000ULL) >> 32);
				if (clock_settime(CLOCK_REALTIME, &ts) == 0) {
					int hw_rc = std::system("hwclock -w >/dev/null 2>&1 || true");
					(void)hw_rc;
					ok = 0;
				}
			}
		}
		close(fd);
		if (ok == 0) break;
	}
	freeaddrinfo(res);
	if (ok == 0) break;
	}
	return ok;
}

static std::atomic<uint64_t> g_ui_heartbeat{0};
static std::atomic<bool> g_hang_trace_pending{false};
static void dump_hang_backtrace(int) {
	void* frames[64];
	int n = backtrace(frames, 64);
	std::string logp = std::string(g_get_user_cache_dir()) + "/thunar-cpp/hang_trace.log";
	int fd = open(logp.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		time_t now = time(nullptr);
		struct tm tb{}; localtime_r(&now, &tb);
		int df = user_date_format_ref(), tf = user_time_format_ref();
		const char* dfmt = (df == 1) ? "%d/%m/%Y" : (df == 2) ? "%m/%d/%Y" : (df == 3) ? "%d %b %Y" : "%Y-%m-%d";
		const char* tfmt = (tf == 1) ? "%H:%M" : (tf == 2) ? "%I:%M:%S %p" : (tf == 3) ? "%H:%M:%S" : "%I:%M %p";
		char full_fmt[48], dt_str[96], hdr[192];
		std::snprintf(full_fmt, sizeof(full_fmt), "%s %s", dfmt, tfmt);
		std::strftime(dt_str, sizeof(dt_str), full_fmt, &tb);
		int hl = std::snprintf(hdr, sizeof(hdr), "\n=== UI HANG (>1.5s) AT %s (%ld) ===\n", dt_str, static_cast<long>(now));
		if (hl > 0) { ssize_t w = write(fd, hdr, static_cast<size_t>(hl)); (void)w; }
		backtrace_symbols_fd(frames, n, fd);
		close(fd);
		g_hang_trace_pending.store(true);
	}
}

int main(int argc, char* argv[]) {
	if (argc >= 2 && std::strcmp(argv[1], "--sntp-sync") == 0) {
		return run_builtin_sntp_sync();
	}
	if (argc >= 2 && std::strcmp(argv[1], "--diskmon-helper") == 0) {
		return run_diskmon_root_helper();
	}
	std::setlocale(LC_CTYPE, "");
	std::setlocale(LC_COLLATE, "");
	for (int i = 1; i < argc; ++i) if (std::strcmp(argv[i], "--safemode") == 0 || std::strcmp(argv[i], "-safemode") == 0) { i18n::safe_mode_ref() = true; ThunarConfig::safe_mode_ref() = true; }
	std::vector<std::string> cli_paths;
	bool new_window = false;
	bool desktop_mode = false;
	bool drive_view_mode = false;
	bool reload_mode = false;
	bool full_reload = false;
	bool debug_mode = false;
	bool safe_mode = false;
	bool no_autostart = false;
	std::string cli_wallpaper;
	std::string cli_panel_mode;
	bool parse_opts = true;
	for (int i = 1; i < argc; ++i) {
		std::string a = argv[i];
		if (parse_opts && a == "--") { parse_opts = false; continue; }
		if (parse_opts && (a == "-driveview" || a == "--driveview")) {
			drive_view_mode = true;
			new_window = true;
			continue;
		}
		if (parse_opts && (a == "--version" || a == "-V")) {
			std::printf("Thunar++ %s\n", THUNAR_CPP_VERSION);
			return 0;
		}
		if (parse_opts && a == "--notify-relogin") {
			int g_ac = 1; char* g_av_b[] = { argv[0], nullptr }; char** g_av = g_av_b;
			gtk_init(&g_ac, &g_av);
			GtkWidget* dlg = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_NONE,
				"Thunar++ (v%s) has been installed/updated.\n\nPlease log out and log back in to load the new version and session updates.", THUNAR_CPP_VERSION);
			gtk_window_set_title(GTK_WINDOW(dlg), "Thunar++ Updated — Re-login Required");
			gtk_window_set_icon_name(GTK_WINDOW(dlg), "system-file-manager");
			gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
			gtk_window_set_keep_above(GTK_WINDOW(dlg), TRUE);
			gtk_dialog_add_button(GTK_DIALOG(dlg), "_OK", GTK_RESPONSE_CANCEL);
			gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
			gtk_dialog_run(GTK_DIALOG(dlg));
			gtk_widget_destroy(dlg);
			return 0;
		}
		if (parse_opts && (a == "--help" || a == "-h")) {
			std::printf("Usage: %s [OPTION...] [--] [PATH|URI...]\n"
			            "  -d, --desktop     Manage desktop icons (~/Desktop)\n"
			            "  --debug           Show all GTK/GLib theme and runtime warnings\n"
			            "  -driveview        Open in Windows 7 Drive & Partition View\n"
			            "  -w, --wallpaper   Set wallpaper image in desktop mode\n"
			            "  -panel=<mode>     Desktop panel mode: auto, override, off\n"
			            "  -h, --help        Show help\n"
			            "  -n, --new-window  Open in a new window\n"
			            "  -r, --reload      Hot-reload running Thunar++ (add -f to restart WM, Panel & Desktop)\n"
			            "  --safemode        Load desktop with clean default settings\n"
			            "  -V, --version     Show version\n", argv[0]);
			return 0;
		}
		if (parse_opts && a == "--no-autostart") { no_autostart = true; continue; }
		if (parse_opts && (a == "--safemode" || a == "-safemode")) { safe_mode = true; desktop_mode = true; new_window = true; i18n::safe_mode_ref() = true; ThunarConfig::safe_mode_ref() = true; continue; }
		if (parse_opts && a == "--debug") {
			debug_mode = true;
			unity_service::debug_log_ref() = true;
			continue;
		}
		if (parse_opts && (a == "-r" || a == "--reload")) {
			reload_mode = true;
			continue;
		}
		if (parse_opts && (a == "-f" || a == "--full")) {
			full_reload = true;
			continue;
		}
		if (parse_opts && (a == "-n" || a == "--new-window")) {
			new_window = true;
			continue;
		}
		if (parse_opts && (a == "-d" || a == "--desktop")) {
			desktop_mode = true;
			new_window = true;
			continue;
		}
		if (parse_opts && (a == "-w" || a == "--wallpaper") && i + 1 < argc) {
			cli_wallpaper = argv[++i];
			continue;
		}
		if (parse_opts && a.rfind("--wallpaper=", 0) == 0) {
			cli_wallpaper = a.substr(12);
			continue;
		}
		if (parse_opts && (a == "-panel" || a == "--panel")) {
			cli_panel_mode = "override";
			continue;
		}
		if (parse_opts && (a.rfind("-panel=", 0) == 0 || a.rfind("--panel=", 0) == 0)) {
			cli_panel_mode = a.substr(a.find('=') + 1);
			continue;
		}
		if (parse_opts && a.size() > 1 && a[0] == '-') {
			std::fprintf(stderr, "Unknown option: %s\n", a.c_str());
			return 2;
		}
		cli_paths.push_back(std::move(a));
	}
	i18n::init();
	if (reload_mode) {
		int g_ac = 1; char* g_av_b[] = { argv[0], nullptr }; char** g_av = g_av_b;
		gtk_init(&g_ac, &g_av);
		GApplication* probe = full_reload ? nullptr : g_application_new("org.thunarcpp.FileManager", static_cast<GApplicationFlags>(0));
		if (probe && g_application_register(probe, nullptr, nullptr) && g_application_get_is_remote(probe)) {
			g_action_group_activate_action(G_ACTION_GROUP(probe), "reload", nullptr);
			g_main_context_iteration(nullptr, FALSE);
			if (probe) g_object_unref(probe);
			return 0;
		}
		if (probe) g_object_unref(probe);
		std::error_code ec;
		fs::path self_bin = fs::weakly_canonical(argv[0], ec);
		if (ec || !fs::exists(self_bin, ec)) {
			char exe[4096] = {0};
			ssize_t l = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
			if (l > 0) { exe[l] = '\0'; self_bin = exe; }
		}
		pid_t my_pid = getpid();
		uid_t my_uid = getuid();
		std::vector<pid_t> targets;
		std::vector<std::vector<std::string>> relaunch_cmds;
		std::unordered_set<std::string> seen_cmds;
		bool seen_desk_cmd = false;
		bool xsession_running = false;
		std::vector<pid_t> xsession_pids;
		if (DIR* dp = opendir("/proc")) {
			struct dirent* de = nullptr;
			while ((de = readdir(dp)) != nullptr) {
				if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
				pid_t pid = static_cast<pid_t>(std::atoi(de->d_name));
				if (pid <= 1 || pid == my_pid) continue;
				std::string pdir = std::string("/proc/") + de->d_name;
				struct stat pst{};
				if (stat(pdir.c_str(), &pst) != 0 || pst.st_uid != my_uid) continue;
				std::ifstream cf(pdir + "/cmdline", std::ios::binary);
				std::string raw((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
				if (raw.empty()) continue;
				std::vector<std::string> args;
				size_t pos = 0;
				while (pos < raw.size()) {
					size_t z = raw.find('\0', pos);
					std::string tok = (z == std::string::npos) ? raw.substr(pos) : raw.substr(pos, z - pos);
					if (!tok.empty()) args.push_back(std::move(tok));
					if (z == std::string::npos) break;
					pos = z + 1;
				}
				if (args.empty()) continue;
				for (const auto& tok : args) {
					if (fs::path(tok).filename() == "thunarcpp-xsession") { xsession_running = true; xsession_pids.push_back(pid); break; }
				}
				std::string bname = fs::path(args[0]).filename().string();
				if (bname != "thunarcpp" && bname != "thunar-cpp") continue;
				targets.push_back(pid);
				args[0] = self_bin.string();
				bool is_desk = false;
				std::string sig;
				for (size_t k = 1; k < args.size(); ++k) {
					if (args[k] == "-d" || args[k] == "--desktop") is_desk = true;
					sig += '\x1f' + args[k];
				}
				if (is_desk) {
					if (!seen_desk_cmd) {
						seen_desk_cmd = true;
						if (std::find(args.begin(), args.end(), "--no-autostart") == args.end()) args.push_back("--no-autostart");
						relaunch_cmds.insert(relaunch_cmds.begin(), std::move(args));
					}
				} else if (seen_cmds.insert(sig).second) {
					relaunch_cmds.push_back(std::move(args));
				}
			}
			closedir(dp);
		}
		if (full_reload && !xsession_pids.empty()) {
			for (pid_t xpid : xsession_pids) kill(xpid, SIGUSR1);
			usleep(150000);
			bool alive = false;
			for (pid_t xpid : xsession_pids) if (kill(xpid, 0) == 0) alive = true;
			if (alive) return 0;
		}
		for (pid_t pid : targets) kill(pid, SIGTERM);
		for (int w = 0; w < 50 && !targets.empty(); ++w) {
			targets.erase(std::remove_if(targets.begin(), targets.end(), [](pid_t p) { return kill(p, 0) != 0; }), targets.end());
			if (!targets.empty()) usleep(20000);
		}
		for (pid_t pid : targets) { kill(pid, SIGKILL); usleep(10000); }
		bool want_desk = full_reload || seen_desk_cmd || desktop_mode || xsession_running ||
		                 (std::getenv("DESKTOP_SESSION") && std::string(std::getenv("DESKTOP_SESSION")).find("thunarcpp") != std::string::npos);
		if (!seen_desk_cmd && want_desk) {
			std::vector<std::string> dcmd = {self_bin.string(), "-d", "--no-autostart"};
			if (debug_mode) dcmd.push_back("--debug");
			if (!cli_wallpaper.empty()) dcmd.push_back("--wallpaper=" + cli_wallpaper);
			std::string pmode = !cli_panel_mode.empty() ? cli_panel_mode : (full_reload ? "override" : "");
			if (!pmode.empty()) dcmd.push_back("-panel=" + pmode);
			relaunch_cmds.insert(relaunch_cmds.begin(), std::move(dcmd));
		} else if (seen_desk_cmd && full_reload && !relaunch_cmds.empty()) {
			bool has_pmode = false;
			for (const auto& arg : relaunch_cmds[0]) if (arg.rfind("-panel=", 0) == 0 || arg.rfind("--panel=", 0) == 0) has_pmode = true;
			if (!has_pmode) relaunch_cmds[0].push_back("-panel=" + (cli_panel_mode.empty() ? std::string("override") : cli_panel_mode));
		}
		if (relaunch_cmds.empty()) {
			std::vector<std::string> fallback = {self_bin.string()};
			if (debug_mode) fallback.push_back("--debug");
			if (desktop_mode) fallback.push_back("-d");
			if (drive_view_mode) fallback.push_back("-driveview");
			if (!cli_wallpaper.empty()) fallback.push_back("--wallpaper=" + cli_wallpaper);
			if (!cli_panel_mode.empty()) fallback.push_back("-panel=" + cli_panel_mode);
			for (const auto& cp : cli_paths) fallback.push_back(cp);
			relaunch_cmds.push_back(std::move(fallback));
		}
		if (full_reload) {
			AppState tmp_cfg; load_desktop_prefs(&tmp_cfg);
			std::string wmt = tmp_cfg.service_window_manager;
			if (wmt == "auto" || wmt.empty()) wmt = wm_switcher_service::detect_running_wm();
			if (wmt.empty()) wmt = "auto";
			wm_switcher_service::switch_to_wm(wmt, true);
			usleep(120000);
		}
		for (size_t idx = 0; idx < relaunch_cmds.size(); ++idx) {
			std::vector<char*> cargv;
			for (auto& sa : relaunch_cmds[idx]) cargv.push_back(const_cast<char*>(sa.c_str()));
			cargv.push_back(nullptr);
			g_spawn_async(nullptr, cargv.data(), nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
			if (idx + 1 < relaunch_cmds.size()) usleep(40000);
		}
		return 0;
	}
	int gtk_argc = 1;
	char* gtk_argv_buf[] = { argv[0], nullptr };
	char** gtk_argv = gtk_argv_buf;
	gtk_init(&gtk_argc, &gtk_argv);
	XSetErrorHandler(+[](Display*, XErrorEvent*) -> int { return 0; });
	XSetIOErrorHandler(+[](Display*) -> int { _exit(0); return 0; });
	if (GtkSettings* gs = gtk_settings_get_default()) { g_object_set(gs, "gtk-enable-mnemonics", TRUE, "gtk-auto-mnemonics", FALSE, nullptr); }
	gtk_widget_set_default_direction(i18n::is_rtl_ref() ? GTK_TEXT_DIR_RTL : GTK_TEXT_DIR_LTR);
	if (!debug_mode) g_log_set_writer_func(+[](GLogLevelFlags level, const GLogField* fields, gsize n_fields, gpointer) -> GLogWriterOutput {
		const char* dom = nullptr;
		const char* msg = nullptr;
		for (gsize i = 0; i < n_fields; ++i) {
			if (g_strcmp0(fields[i].key, "GLIB_DOMAIN") == 0) dom = static_cast<const char*>(fields[i].value);
			else if (g_strcmp0(fields[i].key, "MESSAGE") == 0) msg = static_cast<const char*>(fields[i].value);
		}
		if (dom && msg && g_strcmp0(dom, "Gtk") == 0 && std::strstr(msg, "Theme parsing error:") != nullptr)
			return G_LOG_WRITER_HANDLED;
		return g_log_writer_default(level, fields, n_fields, nullptr);
	}, nullptr, nullptr);
	auto on_unix_sig = +[](gpointer) -> gboolean {
		DebouncedDiskFile::flush_all();
		if (gtk_main_level() > 0) gtk_main_quit();
		return G_SOURCE_REMOVE;
	};
	g_unix_signal_add(SIGTERM, on_unix_sig, nullptr);
	g_unix_signal_add(SIGINT, on_unix_sig, nullptr);

	const bool in_tpp_xsession = (std::getenv("TPP_XSESSION") != nullptr);
	if (in_tpp_xsession) unsetenv("TPP_XSESSION");
	AppState app;
	g_primary_app = &app;
	app.desktop_mode = desktop_mode;
	if (desktop_mode && !safe_mode) {
		const char* xdg_cur = std::getenv("XDG_CURRENT_DESKTOP");
		load_desktop_prefs(&app);
		unity_service::set_enabled(app.service_libunity);
		window_snap_service::key_enabled_ref() = app.service_window_snap_keys;
		window_snap_service::set_enabled(app.service_window_snap || window_snap_service::is_active_on_disk());
		folder_color_service::set_enabled(app.service_folder_colors);
		clipboard_service::set_enabled(app.service_clipboard);
		eq_dsp_service::set_enabled(app.service_equalizer);
	media_preview_service::enabled_ref() = app.service_media_preview;
	media_preview_service::backend_ref() = app.service_media_backend;
	media_preview_service::keys_enabled_ref() = app.service_media_keys;
	media_preview_service::on_media_osd_ref() = [](const std::string& msg) {
		if (g_primary_app) show_desktop_osd(g_primary_app, msg);
	};
	media_preview_service::on_restore_request_ref() = [](const std::string& fpath) {
		if (g_primary_app && g_primary_app->desktop_mode)
			spawn_inproc_fm_window(g_primary_app, fs::path(fpath).parent_path().string(), fpath);
		else open_new_window_for_path(fs::path(fpath).parent_path().string());
	};
	filemanager1_service::open_cb_ref() = [](const std::string& dir, const std::string& sel) {
		if (g_primary_app && g_primary_app->desktop_mode) spawn_inproc_fm_window(g_primary_app, dir, sel);
		else open_new_window_for_path(dir);
	};
	filemanager1_service::set_enabled(app.service_filemanager1);
	wm_switcher_service::on_wm_switched_ref() = []() { resync_desktop_panel_wm(); };
	if (app.service_window_manager != "auto") {
		wm_switcher_service::selected_wm_ref() = app.service_window_manager;
		if (!in_tpp_xsession) wm_switcher_service::switch_to_wm(app.service_window_manager, false);
	}
	task_manager_service::mode_ref() = app.service_task_manager;
	task_manager_service::custom_cmd_ref() = app.service_task_manager_cmd;
	task_manager_service::monitors_enabled_ref() = app.service_sysmon_monitors;
	compositor_service::enabled_ref() = app.service_compositor;
	network_service::enabled_ref() = app.service_network;
	startmenu_service::cfg() = {app.service_startmenu, app.service_sm_notes, app.service_sm_calc, app.service_sm_alarm, app.service_sm_alarm_actions, app.service_sm_timer, app.service_sm_android, app.service_sm_web, app.service_sm_web_engine, app.service_sm_worldclock, app.service_sm_translator};
	startmenu_service::on_config_changed();
	startmenu_service::osd_cb() = [](const std::string& m) { if (g_primary_app) show_desktop_osd(g_primary_app, m); };
	if (app.service_startmenu) { if (app.service_sm_notes) startmenu_service::load_notes(); if (app.service_sm_android) startmenu_service::load_priorities(); if (app.service_sm_alarm) startmenu_service::load_alarms(); }
	{
		std::error_code bec;
		fs::path bm_auto = fs::path(g_get_user_config_dir()) / "autostart/blueman.desktop";
		if (!app.bluetooth_enabled) {
			atomic_write_file(bm_auto, "[Desktop Entry]\nType=Application\nName=Blueman Applet\nHidden=true\n");
			g_spawn_command_line_async("sh -c 'pkill -TERM -x blueman-applet >/dev/null 2>&1 || true; command -v bluetoothctl >/dev/null 2>&1 && bluetoothctl power off >/dev/null 2>&1; command -v rfkill >/dev/null 2>&1 && rfkill block bluetooth >/dev/null 2>&1'", nullptr);
		} else {
			fs::remove(bm_auto, bec);
		}
	}
	compositor_service::backend_ref() = app.service_compositor_backend;
	compositor_service::preset_ref() = app.service_compositor_preset;
	compositor_service::custom_cmd_ref() = app.service_compositor_cmd;
	compositor_service::on_osd_ref() = [](const std::string& msg) { if (g_primary_app) show_desktop_osd(g_primary_app, msg); };
	if (app.service_compositor) {
		g_timeout_add(350, +[](gpointer) -> gboolean {
			compositor_service::apply();
			g_timeout_add(250, +[](gpointer) -> gboolean { refresh_panel_tray_backgrounds(); return G_SOURCE_REMOVE; }, nullptr);
			return G_SOURCE_REMOVE;
		}, nullptr);
	}
		const char* want_xdg = app.service_libunity ? "Unity:Thunar++:XFCE" : "Thunar++:XFCE";
		if (!xdg_cur || !*xdg_cur || std::strcmp(xdg_cur, "XFCE") == 0 || std::strcmp(xdg_cur, "Unity") == 0 || std::strstr(xdg_cur, "Thunar++") != nullptr) {
			setenv("XDG_CURRENT_DESKTOP", want_xdg, 1);
			if (!in_tpp_xsession) {
				g_spawn_command_line_async("/bin/sh -c 'command -v dbus-update-activation-environment >/dev/null 2>&1 && (dbus-update-activation-environment --systemd XDG_CURRENT_DESKTOP LD_LIBRARY_PATH DISPLAY XAUTHORITY >/dev/null 2>&1 || dbus-update-activation-environment XDG_CURRENT_DESKTOP LD_LIBRARY_PATH DISPLAY XAUTHORITY >/dev/null 2>&1) || true'", nullptr);
			}
		}
	}
	app.volume_monitor = g_volume_monitor_get();
	app.transfer_mgr.on_progress_changed = [](uintptr_t xid, bool active, double frac, bool paused) {
		unity_service::set_window_progress(xid, active, frac, paused);
	};
	app.transfer_mgr.on_batch_finished = [&app]() {
		if (app.desktop_mode && g_win7_desk) { g_win7_desk->reload(); return; }
		TabContext* t1 = get_tab_for_notebook(GTK_NOTEBOOK(app.notebook));
		if (t1) { invalidate_dir_cache_for_path(&app, t1->current_path); populate_directory(&app, t1, t1->current_path); }
		TabContext* t2 = get_tab_for_notebook(GTK_NOTEBOOK(app.secondary_notebook));
		if (t2) { invalidate_dir_cache_for_path(&app, t2->current_path); populate_directory(&app, t2, t2->current_path); }
	};
	if (!safe_mode) app.config.load();
	if (GtkIconTheme* def_theme = gtk_icon_theme_get_default()) {
		g_signal_connect_swapped(def_theme, "changed", G_CALLBACK(clear_app_icon_cache), &app);
	}
	app.default_view_mode = app.config.view_mode;
	if (!safe_mode) {
		load_folder_prefs(&app);
		if (!desktop_mode) load_desktop_prefs(&app);
	}
	app.transfer_mgr.debug_throttle_kbps = app.config.debug_copy_throttle ? app.config.debug_copy_kbps : 0;
	app.bookmark_mgr.load();
	app.plugin_cfg.load();
	app.uca_mgr.load();
	app.sendto_mgr.load();
	guint startup_idle_id = 0;
	auto* idle_pair = new std::pair<AppState*, guint*>(&app, &startup_idle_id);
	startup_idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer d) -> gboolean {
		auto* pr = static_cast<std::pair<AppState*, guint*>*>(d);
		*(pr->second) = 0;
		auto* a = pr->first;
		if (!a || !a->window) return G_SOURCE_REMOVE;
		if (!a->desktop_mode && a->sidebar_list) {
			refresh_sidebar(a);
			if (TabContext* t = get_active_tab(a)) sync_sidebar_selection(a, t->current_path);
		}
		if (!g_object_get_data(G_OBJECT(a->window), "tpp_safe_mode")) {
			if (a->service_thunarx) a->thunarx_host.load_directory(detect_thunarx_extensions_dir(), a->plugin_cfg.disabled_plugins);
			trigger_lazy_automount_volumes(a->volume_monitor);
		}
		return G_SOURCE_REMOVE;
	}, idle_pair, [](gpointer d) { delete static_cast<std::pair<AppState*, guint*>*>(d); });

	build_fm_window_ui(app);

	const char* home = std::getenv("HOME");
	if (!home || !*home) home = g_get_home_dir();
	const char* xdg_desk = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
	std::string desktop_dir = (xdg_desk && *xdg_desk) ? std::string(xdg_desk) : (home ? (std::string(home) + "/Desktop") : "/tmp");
	app.desktop_dir = desktop_dir;
	std::string cli_cwd;
	if (!drive_view_mode && !app.desktop_mode && isatty(STDIN_FILENO)) {
		if (gchar* cd = g_get_current_dir()) { cli_cwd = cd; g_free(cd); }
	}
	std::string fallback_dir = drive_view_mode ? "computer:///" : (app.desktop_mode ? desktop_dir : (!cli_cwd.empty() ? cli_cwd : (home ? home : "/")));
	struct CliTarget { std::string dir; std::string select_file; };
	auto resolve_cli_target = [&](std::string arg) -> CliTarget {
		if (arg == "trash:///" || arg == "computer:///") return {arg, ""};
		if (arg.rfind("file://", 0) == 0) {
			gchar* local_p = g_filename_from_uri(arg.c_str(), nullptr, nullptr);
			if (local_p) { arg = local_p; g_free(local_p); }
		}
		std::error_code ec;
		fs::path fp = fs::absolute(arg, ec);
		if (!ec && fs::exists(fp, ec)) {
			if (fs::is_directory(fp, ec)) {
				std::string d = fp.string();
				while (d.size() > 1 && d.back() == '/') d.pop_back();
				return {d, ""};
			}
			return {fp.parent_path().string(), fp.string()};
		}
		return {"", ""};
	};
	if (app.desktop_mode) {
		if (!cli_wallpaper.empty()) app.desktop_wallpaper = cli_wallpaper;
		}
	std::vector<CliTarget> open_targets;
	for (const auto& raw : cli_paths) {
		CliTarget t = resolve_cli_target(raw);
		if (!t.dir.empty()) open_targets.push_back(std::move(t));
	}
	if (open_targets.empty()) open_targets.push_back({fallback_dir, ""});
	GApplication* single_app = nullptr;
	GApplication* desk_guard = nullptr;
	if (desktop_mode) {
		desk_guard = g_application_new("org.thunarcpp.Desktop", static_cast<GApplicationFlags>(0));
		for (int attempt = 0; attempt < 10; ++attempt) {
			if (!g_application_register(desk_guard, nullptr, nullptr) || !g_application_get_is_remote(desk_guard)) break;
			g_usleep(25000);
		}
		if (g_application_get_is_remote(desk_guard)) {
			g_object_unref(desk_guard);
			return 0;
		}
	}
	if (!new_window || desktop_mode) {
		single_app = g_application_new("org.thunarcpp.FileManager", G_APPLICATION_HANDLES_OPEN);
		for (int attempt = 0; attempt < 6; ++attempt) {
			if (!g_application_register(single_app, nullptr, nullptr) || !g_application_get_is_remote(single_app)) break;
			g_usleep(25000);
		}
		if (g_application_get_is_remote(single_app)) {
			std::vector<GFile*> files;
			files.reserve(open_targets.size());
			for (const auto& t : open_targets) {
				const std::string& item = t.select_file.empty() ? t.dir : t.select_file;
				files.push_back(item == "trash:///" ? g_file_new_for_uri(item.c_str()) : g_file_new_for_path(item.c_str()));
			}
			g_application_open(single_app, files.data(), static_cast<gint>(files.size()), "");
			for (GFile* gf : files) g_object_unref(gf);
			g_object_unref(single_app);
			return 0;
		}
		GSimpleAction* rel_act = g_simple_action_new("reload", nullptr);
		g_signal_connect(rel_act, "activate", G_CALLBACK((+[](GSimpleAction*, GVariant*, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			clear_app_icon_cache(a);
			x11_clear_icon_cache();
			i18n::init();
			load_desktop_prefs(a);
			startmenu_service::cfg() = {a->service_startmenu, a->service_sm_notes, a->service_sm_calc, a->service_sm_alarm, a->service_sm_alarm_actions, a->service_sm_timer, a->service_sm_android, a->service_sm_web, a->service_sm_web_engine, a->service_sm_worldclock, a->service_sm_translator};
			startmenu_service::on_config_changed();
			if (a->desktop_mode) {
				unity_service::set_enabled(a->service_libunity);
				const char* rxdg = a->service_libunity ? "Unity:Thunar++:XFCE" : "Thunar++:XFCE";
				setenv("XDG_CURRENT_DESKTOP", rxdg, 1);
				g_spawn_command_line_async("/bin/sh -c 'dbus-update-activation-environment --systemd XDG_CURRENT_DESKTOP XDG_RUNTIME_DIR >/dev/null 2>&1 || dbus-update-activation-environment XDG_CURRENT_DESKTOP XDG_RUNTIME_DIR >/dev/null 2>&1 || true'", nullptr);
			}
			a->uca_mgr.load();
			apply_win7_or_system_theme(a->desktop_theme, a->desktop_mode);
			if (a->desktop_mode) {
				set_desktop_wallpaper_live(a, a->desktop_wallpaper);
				resync_desktop_panel_wm();
				show_desktop_osd(a, "Thunar++ Reloaded");
			}
			app_refresh_active_dir(a);
			for (AppState* fm : g_open_fm_apps) if (fm && fm->window) { clear_app_icon_cache(fm); app_refresh_active_dir(fm); }
			g_timeout_add(400, +[](gpointer) -> gboolean { malloc_trim(0); return G_SOURCE_REMOVE; }, nullptr);
		})), &app);
		g_action_map_add_action(G_ACTION_MAP(single_app), G_ACTION(rel_act));
		g_object_unref(rel_act);
		g_signal_connect(single_app, "open", G_CALLBACK((+[](GApplication*, GFile** files, gint n_files, const gchar*, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			if (a->desktop_mode) {
				for (gint i = 0; i < n_files; ++i) {
					char* lp = g_file_get_path(files[i]);
					char* uri = lp ? nullptr : g_file_get_uri(files[i]);
					std::string tgt = lp ? lp : (uri ? uri : "");
					g_free(lp); g_free(uri);
					if (!tgt.empty()) open_new_window_for_path(tgt);
				}
				return;
			}
			for (gint i = 0; i < n_files; ++i) {
				char* lp = g_file_get_path(files[i]);
				char* uri = lp ? nullptr : g_file_get_uri(files[i]);
				std::string target = lp ? lp : (uri ? uri : "");
				g_free(lp);
				g_free(uri);
				if (!target.empty()) {
					std::error_code oec;
					if (target != "trash:///" && fs::exists(target, oec) && !fs::is_directory(target, oec)) {
						create_new_tab(a, fs::path(target).parent_path().string());
						if (TabContext* tab = get_active_tab(a)) restore_selected_paths(a, tab, {target});
					} else {
						while (target.size() > 1 && target.back() == '/') target.pop_back();
						create_new_tab(a, target);
					}
				}
			}
			if (a->window) gtk_window_present(GTK_WINDOW(a->window));
		})), &app);
	}
	bool restored_any_session = false;
	if (!cli_paths.empty() && app.window) g_object_set_data(G_OBJECT(app.window), "tpp_cli_win", GINT_TO_POINTER(1));
	if (!app.desktop_mode && !drive_view_mode) {
		g_restoring_session = true;
		fs::path sess_file = ThunarConfig::get_ini_path().parent_path() / "session.ini";
		std::ifstream sin(sess_file);
		std::string sline;
		std::error_code sec;
		bool split_opened = false;
		int want_act0 = -1, want_act1 = -1;
		while (std::getline(sin, sline)) {
			while (!sline.empty() && (sline.back() == '\r' || sline.back() == '\n')) sline.pop_back();
			if (sline.rfind("#active\t", 0) == 0) {
				std::sscanf(sline.c_str() + 8, "%d\t%d", &want_act0, &want_act1);
				continue;
			}
			if (sline.size() < 3 || sline[1] != '\t') continue;
			bool pin = (sline[0] == '1');
			if (!pin && (!cli_paths.empty() || !app.config.restore_session_tabs)) continue;
			int pane = 0;
			std::string spath = sline.substr(2);
			if (spath.size() >= 3 && (spath[0] == '0' || spath[0] == '1') && spath[1] == '\t') {
				pane = (spath[0] == '1') ? 1 : 0;
				spath = spath.substr(2);
			}
			bool valid_arc = (spath.rfind("archive://", 0) == 0 && fs::is_regular_file(archive_vfs::split_archive_uri(spath).first, sec));
			if (spath == "trash:///" || spath == "computer:///" || spath == "network:///" || valid_arc || (fs::exists(spath, sec) && fs::is_directory(spath, sec))) {
				GtkNotebook* target_nb = GTK_NOTEBOOK(app.notebook);
				if (pane == 1) {
					if (!split_opened) { toggle_split_view(&app, true); split_opened = true; }
					target_nb = GTK_NOTEBOOK(app.secondary_notebook);
				}
				create_new_tab_in_notebook(&app, target_nb, spath);
				if (pin) {
					if (TabContext* t = get_tab_for_notebook(target_nb)) set_tab_pinned(&app, t->overlay ? t->overlay : t->stack, true);
				}
				restored_any_session = true;
			}
		}
		if (restored_any_session && cli_paths.empty()) {
			if (want_act0 >= 0 && app.notebook && want_act0 < gtk_notebook_get_n_pages(GTK_NOTEBOOK(app.notebook)))
				gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), want_act0);
			if (split_opened && want_act1 >= 0 && app.secondary_notebook && want_act1 < gtk_notebook_get_n_pages(GTK_NOTEBOOK(app.secondary_notebook)))
				gtk_notebook_set_current_page(GTK_NOTEBOOK(app.secondary_notebook), want_act1);
		}
		g_restoring_session = false;
	}
	if (!app.desktop_mode && (!restored_any_session || !cli_paths.empty())) {
		for (const auto& t : open_targets) {
			create_new_tab(&app, t.dir);
			if (!t.select_file.empty()) {
				if (TabContext* tab = get_active_tab(&app)) restore_selected_paths(&app, tab, {t.select_file});
			}
		}
	}

	if (!safe_mode) if (GtkSettings* gs = gtk_settings_get_default()) {
		fs::path gini = fs::path(g_get_user_config_dir()) / "gtk-3.0/settings.ini";
		std::ifstream gin(gini); std::string gln;
		auto trim_s = [](std::string s) {
			while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
			size_t b = s.find_first_not_of(" \t");
			return (b == std::string::npos) ? std::string() : s.substr(b);
		};
		if (!app.desktop_gtk_theme.empty()) g_object_set(gs, "gtk-theme-name", app.desktop_gtk_theme.c_str(), nullptr);
		if (!app.desktop_icon_theme.empty()) g_object_set(gs, "gtk-icon-theme-name", app.desktop_icon_theme.c_str(), nullptr);
		while (std::getline(gin, gln)) {
			gln = trim_s(gln);
			size_t eq = gln.find('=');
			if (eq == std::string::npos) continue;
			std::string k = trim_s(gln.substr(0, eq));
			std::string v = trim_s(gln.substr(eq + 1));
			if (k == "gtk-theme-name" && !v.empty())
				g_object_set(gs, "gtk-theme-name", v.c_str(), nullptr);
			else if (k == "gtk-icon-theme-name" && !v.empty())
				g_object_set(gs, "gtk-icon-theme-name", v.c_str(), nullptr);
			else if (k == "gtk-application-prefer-dark-theme" && (v == "1" || v == "true" || v == "TRUE"))
				app.desktop_prefer_dark = true;
		}
		gboolean pref_dk = FALSE;
		g_object_get(gs, "gtk-application-prefer-dark-theme", &pref_dk, nullptr);
		bool want_dk = app.desktop_prefer_dark || (pref_dk != FALSE);
		if (const char* gt_env = std::getenv("GTK_THEME"); gt_env && *gt_env) {
			std::string gts(gt_env);
			if (want_dk && gts.find(":dark") == std::string::npos && to_lower(gts).find("dark") == std::string::npos) {
				setenv("GTK_THEME", (gts + ":dark").c_str(), 1);
			}
		}
		if (want_dk) {
			app.desktop_prefer_dark = true;
			g_object_set(gs, "gtk-application-prefer-dark-theme", TRUE, nullptr);
			if (app.desktop_mode || pref_dk == FALSE) {
				gchar *cur_g = nullptr, *cur_i = nullptr, *cur_c = nullptr;
				g_object_get(gs, "gtk-theme-name", &cur_g, "gtk-icon-theme-name", &cur_i, "gtk-cursor-theme-name", &cur_c, nullptr);
				save_and_apply_gtk_appearance(cur_g ? cur_g : "", cur_i ? cur_i : "", cur_c ? cur_c : "", true);
				g_free(cur_g); g_free(cur_i); g_free(cur_c);
			}
		}
		g_object_set(gs, "gtk-overlay-scrolling", app.desktop_overlay_scrollbars ? TRUE : FALSE, nullptr);
		if (app.desktop_mode && !app.desktop_cursor_theme.empty()) {
			g_object_set(gs, "gtk-cursor-theme-name", app.desktop_cursor_theme == "Default" ? "" : app.desktop_cursor_theme.c_str(), nullptr);
		}
	}
	apply_win7_or_system_theme(app.desktop_theme, app.desktop_mode);
	if (app.desktop_mode) animate_window_fade_in(app.window);
	gtk_widget_show_all(app.window);
	if (app.window) {
		const char* st_uri = static_cast<const char*>(g_object_get_data(G_OBJECT(app.window), "tpp_launch_uri"));
		if (st_uri && *st_uri) {
			if (GdkWindow* gw = gtk_widget_get_window(app.window); gw && GDK_IS_X11_WINDOW(gw)) {
				Display* dp = GDK_WINDOW_XDISPLAY(gw);
				XChangeProperty(dp, GDK_WINDOW_XID(gw), XInternAtom(dp, "_TPP_LAUNCH_URI", False),
				                XInternAtom(dp, "UTF8_STRING", False), 8, PropModeReplace,
				                reinterpret_cast<const unsigned char*>(st_uri), static_cast<int>(std::strlen(st_uri)));
			}
		}
	}
	if (drive_view_mode && app.window) stamp_x11_launch_uri(app.window, "computer:///", 12);
	if (app.preview_text_scroll) gtk_widget_hide(app.preview_text_scroll);
	if (!app.desktop_mode) {
		apply_side_pane_mode(&app, app.config.side_pane_mode, false);
		if (app.config.show_preview_pane) toggle_preview_pane(&app, true, false);
	}
	GFileMonitor* desk_mon = nullptr;
	guint desk_mon_timer = 0;
	if (app.desktop_mode) {
		GtkCssProvider* dcss = gtk_css_provider_new();
		gtk_css_provider_load_from_data(dcss,
			"scrolledwindow.tpp-desk-scroll, scrolledwindow.tpp-desk-scroll undershoot.top, scrolledwindow.tpp-desk-scroll undershoot.bottom, scrolledwindow.tpp-desk-scroll undershoot.left, scrolledwindow.tpp-desk-scroll undershoot.right, scrolledwindow.tpp-desk-scroll overshoot { background: none; background-image: none; border: none; box-shadow: none; }" 
			"window, scrolledwindow, scrolledwindow > widget, viewport, border { border: none; border-width: 0; outline: none; box-shadow: none; background-color: transparent; }"
			"scrolledwindow, viewport { background-color: transparent; }"
			".win7-desk-item { background-color: transparent; border: 1px solid transparent; border-radius: 4px; }"
			".win7-desk-item:hover { background-color: rgba(255, 255, 255, 0.14); border-color: rgba(255, 255, 255, 0.35); }"
			".win7-desk-item.win7-desk-selected { background-color: rgba(52, 132, 228, 0.45); border-color: rgba(110, 180, 255, 0.85); }"
			".win7-desk-item.win7-desk-cut { opacity: 0.48; }"
			".win7-desk-item.win7-desk-hover-link label { text-decoration: underline; }"
			".win7-desk-item image { -gtk-icon-shadow: 0 2px 4px rgba(0, 0, 0, 0.75); } "
			".win7-desk-item label { color: #ffffff; background-color: rgba(12, 16, 24, 0.38); border-radius: 4px; padding: 1px 4px; text-shadow: 0 1px 2px rgba(0, 0, 0, 1.0), 0 0 4px rgba(0, 0, 0, 0.95), 1px 1px 3px rgba(0, 0, 0, 0.9); } "
			".tpp-aero-light .win7-desk-item label { color: #0f253d; background-color: rgba(240, 247, 255, 0.62); text-shadow: 0 1px 2px rgba(255, 255, 255, 1.0), 0 0 5px rgba(255, 255, 255, 0.95), 1px 1px 3px rgba(255, 255, 255, 0.9); } "
			".win7-desk-item.win7-desk-selected label { background-color: transparent; color: #ffffff; text-shadow: 0 1px 2px rgba(0, 0, 0, 0.95); }",
			-1, nullptr);
		gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
			GTK_STYLE_PROVIDER(dcss), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
		g_object_unref(dcss);
		if (GtkWidget* tb_bar = gtk_window_get_titlebar(GTK_WINDOW(app.window))) {
			gtk_widget_hide(tb_bar);
			gtk_window_set_titlebar(GTK_WINDOW(app.window), nullptr);
		}
		if (auto* tbs = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app.window), "tb_scroll")))
			gtk_widget_hide(tbs);
		if (auto* tsep = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app.window), "tb_sep")))
			gtk_widget_hide(tsep);
		GtkWidget* body_hbox = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(app.window), "body_hbox"));
		if (app.right_paned) gtk_widget_hide(app.right_paned);
		if (app.preview_revealer) gtk_widget_hide(app.preview_revealer);
		if (app.statusbar) gtk_widget_hide(app.statusbar);

		GtkWidget* desk_widget = create_win7_desktop_widget(&app);
		gtk_box_pack_start(GTK_BOX(body_hbox), desk_widget, TRUE, TRUE, 0);
		gtk_widget_show_all(desk_widget);

		if (safe_mode && app.window) g_object_set_data(G_OBJECT(app.window), "tpp_safe_mode", GINT_TO_POINTER(1));
		if (!safe_mode && !no_autostart && in_tpp_xsession) {
			std::error_code aec;
			fs::path adir = fs::path(g_get_user_config_dir()) / "autostart";
			if (fs::is_directory(adir, aec)) {
				for (const auto& de : fs::directory_iterator(adir, fs::directory_options::skip_permission_denied, aec)) {
					if (de.path().extension() != ".desktop") continue;
					std::string fn = de.path().filename().string();
					if (fn.find("thunar-cpp") != std::string::npos || fn.find("screensaver") != std::string::npos ||
					    fn.find("locker") != std::string::npos || fn.find("power-manager") != std::string::npos ||
					    fn.find("powermanagement") != std::string::npos || fn == "xfdesktop.desktop" ||
					    fn == "xfce4-panel.desktop" || fn == "xfsettingsd.desktop") continue;
					GKeyFile* kf = g_key_file_new();
					if (g_key_file_load_from_file(kf, de.path().c_str(), G_KEY_FILE_NONE, nullptr) &&
					    !g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", nullptr)) {
						gchar* ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", nullptr);
						if (ex && *ex) {
							std::string cmd(ex);
							for (const char* code : {"%f", "%F", "%u", "%U", "%i", "%c", "%k"}) {
								size_t p = 0; while ((p = cmd.find(code, p)) != std::string::npos) cmd.erase(p, 2);
							}
							g_spawn_command_line_async(cmd.c_str(), nullptr);
						}
						g_free(ex);
					}
					g_key_file_free(kf);
				}
			}
		}
		if (!safe_mode && cli_wallpaper.empty() && (app.service_spotlight || app.desktop_wp_mode == "spotlight")) {
			std::error_code sp_ec;
			long long now_sp = static_cast<long long>(std::time(nullptr));
			bool sp_due = app.desktop_wallpaper.empty() || !fs::is_regular_file(app.desktop_wallpaper, sp_ec) ||
			              app.spotlight_last_change_ts <= 0 || (now_sp - app.spotlight_last_change_ts) >= 43200LL;
			if (sp_due && (app.service_spotlight_source == "bing" || app.service_spotlight_source == "spotlight" || app.service_spotlight_source == "custom" || app.service_spotlight_source == "custom1" || app.service_spotlight_source == "custom2" || app.service_spotlight_source == "mix")) {
				AppState* ap_ptr = &app;
				static bool spot_fetched_online = false;
				auto trigger_online_spot = +[](AppState* a) {
					if (!a || spot_fetched_online) return;
					spot_fetched_online = true;
					if (count_cached_spotlight_for_source(a->service_spotlight_source) >= static_cast<size_t>(std::max(1, a->service_spotlight_cache_max))) return;
					std::string bsrc = a->service_spotlight_source;
					int bmax = a->service_spotlight_cache_max;
					std::string bcu = a->service_spotlight_custom_url, bcu2 = a->service_spotlight_custom_url2;
					GtkWidget* wref = a->window;
					struct NetSpotCtx { AppState* app; GtkWidget* win; std::string src; };
					auto* nctx = new NetSpotCtx{a, wref, bsrc};
					if (nctx->win) g_object_add_weak_pointer(G_OBJECT(nctx->win), reinterpret_cast<gpointer*>(&nctx->win));
					std::thread([nctx, bsrc, bmax, bcu, bcu2]() {
						std::string cmd = build_spotlight_fetch_cmd(bsrc, bmax, bcu, bcu2);
						g_spawn_command_line_sync(("/bin/sh -c " + shell_quote_arg(cmd)).c_str(), nullptr, nullptr, nullptr, nullptr);
						g_idle_add(+[](gpointer d) -> gboolean {
							std::unique_ptr<NetSpotCtx> h(static_cast<NetSpotCtx*>(d));
							if (h->win) {
								g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
								if (h->app && h->app->window == h->win) {
									std::string nw = pick_random_spotlight_wallpaper(h->app->desktop_wallpaper, h->src);
									if (!nw.empty() && nw != h->app->desktop_wallpaper) spotlight_push_and_apply(h->app, nw, false);
								}
							}
							return G_SOURCE_REMOVE;
						}, nctx);
					}).detach();
				};
				GNetworkMonitor* nm = g_network_monitor_get_default();
				if (nm && g_network_monitor_get_network_available(nm)) trigger_online_spot(ap_ptr);
				else if (nm) {
					g_signal_connect_data(nm, "network-changed", G_CALLBACK(+[](GNetworkMonitor*, gboolean avail, gpointer d) {
						if (avail) (*static_cast<void(**)(AppState*)>(d))(g_primary_app);
					}), new (void(*)(AppState*))(trigger_online_spot), [](gpointer d, GClosure*) { delete static_cast<void(**)(AppState*)>(d); }, static_cast<GConnectFlags>(0));
				}
				g_timeout_add(3500, +[](gpointer d) -> gboolean {
					auto* a = static_cast<AppState*>(d);
					if (g_primary_app == a && a->window && (a->service_spotlight_source == "bing" || a->service_spotlight_source == "spotlight" || a->service_spotlight_source == "custom" || a->service_spotlight_source == "custom1" || a->service_spotlight_source == "custom2" || a->service_spotlight_source == "mix") &&
					    a->desktop_wallpaper.find("/thunar-cpp/spotlight/") == std::string::npos) {
						std::string nw = pick_random_spotlight_wallpaper(a->desktop_wallpaper, a->service_spotlight_source);
						if (nw.find("/thunar-cpp/spotlight/") != std::string::npos) spotlight_push_and_apply(a, nw, false);
					}
					return G_SOURCE_REMOVE;
				}, ap_ptr);

			}
			if (sp_due) {
				std::string next_wp = pick_random_spotlight_wallpaper(app.desktop_wallpaper, app.service_spotlight_source);
				if (!next_wp.empty()) {
					app.desktop_wallpaper = next_wp;
					app.spotlight_last_change_ts = now_sp;
				}
			}
		}
		if (!app.desktop_wallpaper.empty()) { app.spotlight_history = {app.desktop_wallpaper}; app.spotlight_hist_idx = 0; }
		set_desktop_wallpaper_live(&app, app.desktop_wallpaper);
		init_desktop_panel(&app, cli_panel_mode, safe_mode);
		if (safe_mode) show_desktop_osd(&app, "Safe Mode: Loaded desktop with default settings");
	if (!i18n::pending_osd_ref().empty()) {
		std::string msg = i18n::pending_osd_ref();
		i18n::pending_osd_ref().clear();
		auto* mptr = new std::string(std::move(msg));
		g_timeout_add_full(G_PRIORITY_DEFAULT, 800, +[](gpointer d) -> gboolean {
			auto* m = static_cast<std::string*>(d);
			if (g_primary_app) show_desktop_osd(g_primary_app, *m);
			return G_SOURCE_REMOVE;
		}, mptr, [](gpointer d){ delete static_cast<std::string*>(d); });
	}
		if (g_win7_desk) g_win7_desk->reload();

		GFile* dgf = g_file_new_for_path(app.desktop_dir.c_str());
		desk_mon = g_file_monitor_directory(dgf, G_FILE_MONITOR_NONE, nullptr, nullptr);
		g_object_unref(dgf);
		if (desk_mon) {
			g_signal_connect(desk_mon, "changed", G_CALLBACK((+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent ev, gpointer d) {
				if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED || ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) return;
				auto* tid = static_cast<guint*>(d);
				if (*tid == 0) {
					*tid = g_timeout_add(350, +[](gpointer p) -> gboolean {
						*static_cast<guint*>(p) = 0;
						if (g_win7_desk) g_win7_desk->reload();
						return G_SOURCE_REMOVE;
					}, tid);
				}
			})), &desk_mon_timer);
		}
	}
	struct sigaction sa_hang{};
	sa_hang.sa_handler = dump_hang_backtrace;
	sigemptyset(&sa_hang.sa_mask);
	sa_hang.sa_flags = SA_RESTART;
	sigaction(SIGUSR2, &sa_hang, nullptr);
	g_ui_heartbeat.store(1);
	guint hb_tid = g_timeout_add(300, +[](gpointer d) -> gboolean {
		g_ui_heartbeat.fetch_add(1);
		if (g_hang_trace_pending.exchange(false)) {
			auto* a = static_cast<AppState*>(d);
			std::string logp = std::string(g_get_user_cache_dir()) + "/thunar-cpp/hang_trace.log";
			std::string exe = get_self_exe_path();
			if (has_program_in_path("addr2line") && !exe.empty()) {
				std::thread([logp, exe]() {
					std::ifstream in(logp);
					std::vector<std::string> lines;
					for (std::string ln; std::getline(in, ln); ) lines.push_back(std::move(ln));
					in.close();
					size_t start = lines.size();
					while (start > 0 && lines[start - 1].rfind("=== UI HANG", 0) != 0) --start;
					std::string addrs, resolved;
					for (size_t i = start; i < lines.size(); ++i) {
						size_t p1 = lines[i].find("(+0x"), p2 = (p1 != std::string::npos) ? lines[i].find(')', p1) : std::string::npos;
						if (p2 != std::string::npos) addrs += " " + lines[i].substr(p1 + 2, p2 - (p1 + 2));
					}
					if (!addrs.empty()) {
						gchar* out = nullptr;
						std::string cmd = "addr2line -f -C -p -e " + shell_quote_arg(exe) + addrs + " 2>/dev/null";
						if (g_spawn_command_line_sync(("/bin/sh -c " + shell_quote_arg(cmd)).c_str(), &out, nullptr, nullptr, nullptr) && out) {
							resolved = out; g_free(out);
						}
					}
					if (!resolved.empty()) {
						std::ofstream app_f(logp, std::ios::app);
						app_f << "--- Resolved Source Lines (addr2line) ---\n" << resolved << "\n";
					}
				}).detach();
			}
			std::string msg = "UI Hang Trace saved to: " + logp;
			if (a) show_desktop_osd(a, msg);
			if (a && a->statusbar) {
				gtk_statusbar_pop(GTK_STATUSBAR(a->statusbar), a->status_ctx);
				gtk_statusbar_push(GTK_STATUSBAR(a->statusbar), a->status_ctx, msg.c_str());
			}
		}
		return G_SOURCE_CONTINUE;
	}, &app);
	pthread_t main_tid = pthread_self();
	std::atomic<bool> wd_stop{false};
	std::thread wd_thread([&wd_stop, main_tid]() {
		uint64_t last = g_ui_heartbeat.load();
		int stalled_ticks = 0;
		while (!wd_stop.load()) {
			usleep(500000);
			if (wd_stop.load()) break;
			if (!ThunarConfig::hang_detect_ref().load()) { last = g_ui_heartbeat.load(); stalled_ticks = 0; continue; }
			uint64_t cur = g_ui_heartbeat.load();
			if (cur == last) {
				if (++stalled_ticks == 3) pthread_kill(main_tid, SIGUSR2);
			} else { last = cur; stalled_ticks = 0; }
		}
	});
	gtk_main();
	wd_stop.store(true);
	if (hb_tid != 0) g_source_remove(hb_tid);
	if (wd_thread.joinable()) wd_thread.join();
	g_primary_app = nullptr;
	if (app.window && GTK_IS_WIDGET(app.window)) {
		gtk_widget_destroy(app.window);
		app.window = nullptr;
	}
	if (desk_mon_timer != 0) { g_source_remove(desk_mon_timer); desk_mon_timer = 0; }
	if (desk_mon) { g_signal_handlers_disconnect_by_data(desk_mon, &desk_mon_timer); g_file_monitor_cancel(desk_mon); g_object_unref(desk_mon); desk_mon = nullptr; }
	if (app.trash_mon) {
		g_signal_handlers_disconnect_by_data(app.trash_mon, &app);
		g_file_monitor_cancel(app.trash_mon);
		g_object_unref(app.trash_mon);
		app.trash_mon = nullptr;
	}
	if (app.volume_monitor) {
		g_signal_handlers_disconnect_by_data(app.volume_monitor, &app);
		g_object_unref(app.volume_monitor);
		app.volume_monitor = nullptr;
	}
	if (startup_idle_id != 0) g_source_remove(startup_idle_id);
	filemanager1_service::stop();
	MpvPreviewPlayer::tray_singleton().stop();
	compositor_service::stop();
	if (desktop_mode) {
		if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
			Display* dpy = gdk_x11_display_get_xdisplay(gd);
			Window root = DefaultRootWindow(dpy);
			XSetWindowBackground(dpy, root, BlackPixel(dpy, DefaultScreen(dpy)));
			XClearWindow(dpy, root);
			XFlush(dpy);
		}

	}
	MpvPreviewPlayer::tray_singleton().stop();
	destroy_desktop_panel();
	app.search_engine.cancel();
	app.transfer_mgr.on_batch_finished = nullptr;
	if (desk_guard) g_object_unref(desk_guard);
	if (single_app) g_object_unref(single_app);
	if (app.thumb_refresh_timer != 0) { g_source_remove(app.thumb_refresh_timer); app.thumb_refresh_timer = 0; }
	if (app.typeahead_timer != 0) { g_source_remove(app.typeahead_timer); app.typeahead_timer = 0; }
	if (app.search_debounce_timer != 0) { g_source_remove(app.search_debounce_timer); app.search_debounce_timer = 0; }
	if (app.sel_span_status_timer != 0) { g_source_remove(app.sel_span_status_timer); app.sel_span_status_timer = 0; }
	cancel_slow_rename(&app);
	if (GdkScreen* scr = gdk_screen_get_default()) g_signal_handlers_disconnect_by_data(scr, &app);
	if (app.dir_tree_store) { g_object_unref(app.dir_tree_store); app.dir_tree_store = nullptr; }
	app.config.dir_cache_max = 0;
	trim_dir_cache(&app);
	if (GtkIconTheme* def_theme = gtk_icon_theme_get_default()) {
		g_signal_handlers_disconnect_by_data(def_theme, &app);
	}
	clear_app_icon_cache(&app);
	if (app.preview_raw_pixbuf) g_object_unref(app.preview_raw_pixbuf);
	if (app.desktop_wp_raw) g_object_unref(app.desktop_wp_raw);
	if (app.desktop_wp_scaled) g_object_unref(app.desktop_wp_scaled);
	compositor_service::stop();
	window_snap_service::stop_runtime();
	unity_service::stop();
	filemanager1_service::stop();
	archive_vfs::clear_all_archive_passwords();
	x11_clear_icon_cache();
	DebouncedDiskFile::flush_all();
	{
		std::error_code tec;
		fs::remove_all(fs::temp_directory_path(tec) / ("thunar-cpp-arc-" + std::to_string(getuid())), tec);
	}
	return 0;
}

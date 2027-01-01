#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <gtk/gtk.h>
#include <gio/gio.h>
#include "xfce_integration.hpp"
#include "thunarx_host.hpp"
#include "uca_and_plugins_ui.hpp"
#include "file_transfer.hpp"
#include "bookmarks_and_openwith.hpp"
#include "recursive_search.hpp"
#include "media_preview_service.hpp"

enum {
	COL_PIXBUF,
	COL_SMALL_PIXBUF,
	COL_NAME,
	COL_ICON_NAME,
	COL_SIZE_STR,
	COL_DATE_STR,
	COL_PATH,
	COL_IS_DIR,
	COL_RAW_SIZE,
	COL_TYPE_STR,
	COL_CREATED_STR,
	COL_PERMS_STR,
	COL_OWNER_STR,
	COL_HAS_THUMB,
	NUM_COLS
};

enum class SortField { NAME, SIZE, MODIFIED, CREATED, TYPE, PERMS, OWNER };

struct TabContext;
struct AppState {
	std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
	~AppState() { if (alive) alive->store(false); }
	uint64_t next_tab_id = 1;
	std::unordered_map<uint64_t, TabContext*> tabs_by_id;
	SortField sort_field = SortField::NAME;
	bool sort_ascending = true;
	std::string default_view_mode = "icon";
	struct FolderPref {
		std::string view_mode;
		SortField sort_field = SortField::NAME;
		bool sort_ascending = true;
	};
	std::unordered_map<std::string, FolderPref> folder_prefs;
	bool show_thumbnails = true;
	GtkWidget* window = nullptr;
	GtkWidget* header_bar = nullptr;
	GtkWidget* title_tab_box = nullptr;
	GtkWidget* notebook = nullptr;
	GtkWidget* secondary_notebook = nullptr;
	GtkWidget* active_notebook = nullptr;
	GtkWidget* split_paned = nullptr;
	GtkWidget* split_btn = nullptr;
	GtkWidget* view_menu_btn = nullptr;
	GtkWidget* view_radio_icon = nullptr;
	GtkWidget* view_radio_details = nullptr;
	GtkWidget* view_radio_compact = nullptr;
	bool syncing_view_ui = false;
	bool desktop_mode = false;
	bool desktop_manual_sort = false;
	GVolumeMonitor* volume_monitor = nullptr;
	std::string desktop_wallpaper;
	std::string desktop_wp_mode = "fit";
	std::string desktop_bg_color = "#1c2430";
	std::string desktop_align = "left";
	std::string desktop_theme = "system";
	bool desktop_prefer_dark = false;
	bool desktop_overlay_scrollbars = true;
	std::string desktop_cursor_theme;
	std::string desktop_ob_theme;
	std::string desktop_gtk_theme;
	std::string desktop_icon_theme;
	std::string desktop_dir;
	std::string desktop_output;
	std::string desktop_res_mode;
	double desktop_dpi = 0.0;
	bool desktop_show_computer = true;
	bool desktop_show_user = true;
	bool desktop_show_trash = true;
	bool desktop_show_mounted = true;
	bool desktop_show_unmounted = false;
	bool service_libunity = false;
	bool service_window_snap = false;
	bool service_window_snap_keys = false;
	bool service_folder_colors = false;
	bool service_clipboard = false;
	bool service_equalizer = false;
	bool service_media_preview = false;
	bool preview_album_art = true;
	std::string service_media_backend = "mpv";
	bool service_media_keys = false;
	bool service_filemanager1 = false;
	std::string service_window_manager = "auto";
	std::string service_task_manager = "auto";
	std::string service_task_manager_cmd;
	bool service_sysmon_monitors = true;
	bool service_compositor = false;
	bool service_network = false;
	bool service_thunarx = false;
	bool service_spotlight = false;
	bool service_startmenu = false;
	bool service_sm_notes = false;
	bool service_sm_calc = false;
	bool service_sm_alarm = false;
	bool service_sm_alarm_actions = false;
	bool service_sm_timer = false;
	bool service_sm_android = false;
	bool service_sm_web = false;
	std::string service_sm_web_engine = "google";
	bool service_sm_worldclock = false;
	bool service_sm_translator = false;
	bool our_desktop_polkit = true;
	std::string service_spotlight_source = "local";
	std::string service_spotlight_custom_url;
	std::string service_spotlight_custom_url2;
	int service_spotlight_cache_max = 10;
	std::vector<std::string> spotlight_history;
	int spotlight_hist_idx = -1;
	long long spotlight_last_change_ts = 0;
	bool bluetooth_enabled = true;
	std::string service_compositor_backend = "auto";
	std::string service_compositor_preset = "balanced";
	std::string service_compositor_cmd;
	int desktop_wp_w = 0;
	int desktop_wp_h = 0;
	GdkPixbuf* desktop_wp_raw = nullptr;
	GdkPixbuf* desktop_wp_scaled = nullptr;
	GtkWidget* statusbar = nullptr;
	GtkWidget* term_revealer = nullptr;
	GtkWidget* term_entry = nullptr;
	GtkTextBuffer* term_buf = nullptr;
	GtkWidget* right_paned = nullptr;
	GtkWidget* preview_revealer = nullptr;
	GtkWidget* preview_btn = nullptr;
	GtkWidget* pane_radio_places = nullptr;
	GtkWidget* pane_radio_tree = nullptr;
	GtkWidget* pane_radio_hidden = nullptr;
	GtkWidget* pane_chk_preview = nullptr;
	bool syncing_pane_ui = false;
	GtkWidget* preview_image = nullptr;
	GdkPixbuf* preview_raw_pixbuf = nullptr;
	GtkWidget* preview_title = nullptr;
	GtkWidget* preview_meta = nullptr;
	GtkWidget* preview_text_scroll = nullptr;
	GtkWidget* preview_text_view = nullptr;
	MpvPreviewPlayer media_player;
	GtkWidget* main_paned = nullptr;
	GtkWidget* sidebar_stack = nullptr;
	GtkWidget* sidebar_list = nullptr;
	GtkWidget* dir_tree_view = nullptr;
	GtkTreeStore* dir_tree_store = nullptr;
	bool syncing_dir_tree = false;
	GtkWidget* trash_icon_widget = nullptr;
	GtkWidget* path_stack = nullptr;
	GtkWidget* breadcrumb_box = nullptr;
	std::string current_addressbar_path;
	int last_crumb_width = 0;
	GtkWidget* path_entry = nullptr;
	GtkWidget* back_btn = nullptr;
	GtkWidget* back_drop_btn = nullptr;
	GtkWidget* fwd_btn = nullptr;
	GtkWidget* fwd_drop_btn = nullptr;
	GtkWidget* hidden_btn = nullptr;
	GtkWidget* search_bar = nullptr;
	GtkWidget* search_entry = nullptr;
	GtkWidget* sel_span_btn = nullptr;
	GtkWidget* search_btn = nullptr;
	guint status_ctx = 0;
	ThunarConfig config;
	ThunarxHost thunarx_host;
	PluginConfigManager plugin_cfg;
	UcaManager uca_mgr;
	SendToManager sendto_mgr;
	FileTransferManager transfer_mgr;
	BookmarkManager bookmark_mgr;
	RecursiveSearchEngine search_engine;
	GtkWidget* search_recursive_chk = nullptr;
	GtkWidget* search_files_chk = nullptr;
	GtkWidget* search_dirs_chk = nullptr;
	bool search_recursive = false;
	bool search_files = true;
	bool search_dirs = true;
	GtkWidget* search_date_combo = nullptr;
	GtkWidget* search_date_btn = nullptr;
	GtkWidget* search_calendar = nullptr;
	int search_date_mode = 0;
	int search_date_y = 0;
	int search_date_m = 0;
	int search_date_d = 0;
	GtkWidget* search_date_cmp_combo = nullptr;
	int search_date_cmp = 0;
	std::vector<std::string> clipboard_paths;
	bool clipboard_is_cut = false;
	std::string search_query;
	std::string pattern_filter;
	std::string typeahead_query;
	guint typeahead_timer = 0;
	guint search_debounce_timer = 0;
	guint sel_span_status_timer = 0;
	guint slow_rename_timer = 0;
	std::string slow_rename_path;
	GtkWidget* filter_banner = nullptr;
	GtkWidget* filter_banner_lbl = nullptr;
	guint thumb_refresh_timer = 0;
	uint64_t thumb_gen = 0;
	uint64_t archive_load_gen = 0;
	std::unordered_map<uint32_t, std::string> uid_cache;
	std::unordered_map<uint32_t, std::string> gid_cache;
	int icon_cache_size = 0;
	std::unordered_map<std::string, std::pair<GdkPixbuf*, GdkPixbuf*>> icon_cache;
	std::unordered_map<std::string, std::pair<GdkPixbuf*, GdkPixbuf*>> thumb_cache;
	std::unordered_map<GdkPixbuf*, GdkPixbuf*> faded_pix_cache;
	std::string last_crumb_path;

	struct DirCacheEntry {
		std::string key;
		std::string path;
		GtkListStore* store = nullptr;
	};
	std::list<DirCacheEntry> dir_cache;
	std::vector<std::string> closed_tabs_history;
	GtkWidget* arc_banner = nullptr;
	GtkWidget* arc_banner_lbl = nullptr;
	GtkWidget* arc_install_btn = nullptr;
	std::string arc_banner_file;
	GFileMonitor* trash_mon = nullptr;
};

struct RubberBandState {
	bool active = false;
	double start_x = 0.0;
	double start_y = 0.0;
	double cur_x = 0.0;
	double cur_y = 0.0;
};

struct TabContext {
	GtkWidget* overlay = nullptr;
	GtkWidget* empty_box = nullptr;
	GtkWidget* empty_lbl = nullptr;
	GtkWidget* stack = nullptr;
	GFileMonitor* dir_monitor = nullptr;
	guint monitor_timer = 0;
	guint64 last_populated_us = 0;
	GtkWidget* icon_scroll = nullptr;
	GtkWidget* list_scroll = nullptr;
	GtkWidget* compact_scroll = nullptr;
	GtkWidget* drive_scroll = nullptr;
	GtkWidget* icon_view = nullptr;
	GtkWidget* tree_view = nullptr;
	GtkWidget* compact_view = nullptr;
	GtkTreeViewColumn* col_name = nullptr;
	GtkTreeViewColumn* col_size = nullptr;
	GtkTreeViewColumn* col_date = nullptr;
	GtkTreeViewColumn* col_type = nullptr;
	GtkTreeViewColumn* col_created = nullptr;
	GtkTreeViewColumn* col_perms = nullptr;
	GtkTreeViewColumn* col_owner = nullptr;
	GtkListStore* store = nullptr;
	std::string current_path;
	std::vector<std::string> back_history;
	std::vector<std::string> forward_history;
	std::unordered_map<std::string, std::vector<std::string>> last_selection_by_path;
	std::unordered_map<std::string, double> last_scroll_by_path;
	uint64_t id = 0;
	bool pinned = false;
	std::string group_color;
	std::vector<std::pair<std::vector<std::string>, std::vector<std::string>>> span_history;
	RubberBandState rb;
};

struct MenuActionData { AppState* app; std::vector<std::string> paths; };
struct CrumbData { AppState* app; std::string path; };
struct TabHeaderData { AppState* app; GtkWidget* page_widget; };

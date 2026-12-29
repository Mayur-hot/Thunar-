#include "desktop_grid.hpp"
#include <unordered_set>
#include <fstream>
#include <filesystem>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <cstdio>
#include <string>
#include <vector>
#include <gtk/gtk.h>
#include "app_state.hpp"
#include "i18n.hpp"
#include "desktop_props.hpp"
#include "desktop_panel.hpp"
#include "archive_ui.hpp"
#include "deb_installer.hpp"

GtkWidget* add_menu_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data, const char* icon_name = nullptr);
bool should_show_menu_icons();
bool is_supported_image(const std::string& ext);
std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);
bool is_executable_or_script(const std::string& path);
std::string get_default_app_label_for_file(const std::string& path);
void execute_local_program(const std::string& path);
void launch_local_file_uri(const std::string& path);
void navigate_to(AppState* app, TabContext* tab, const std::string& path);
void create_new_tab(AppState* app, const std::string& path);
void refresh_sidebar(AppState* app);
void sync_sidebar_selection(AppState* app, const std::string& path);
TabContext* get_active_tab(AppState* app);
void restore_trash_items(AppState* app, const std::vector<std::string>& uris);
void empty_trash_bin(AppState* app);
void do_paste(AppState* app);
void set_system_file_clipboard(AppState* app, const std::vector<std::string>& paths, bool is_cut);
void show_rename_dialog(AppState* app, const std::string& filepath);
void create_folder_and_rename(AppState* app);
void create_blank_file_and_rename(AppState* app);
void create_from_template_and_rename(AppState* app, const std::string& template_path);
void perform_delete_paths(AppState* app, const std::vector<std::string>& paths, bool permanent);
bool can_trash_path(const std::string& path);
void show_select_by_pattern_dialog(AppState* app);
void show_filter_by_pattern_dialog(AppState* app);
void clear_pattern_filter(AppState* app);
bool can_select_between_endpoints(TabContext* tab);
void select_between_endpoints(AppState* app, TabContext* tab);
void set_active_view_mode(AppState* app, const std::string& mode);
void set_sort_mode(AppState* app, SortField field, bool toggle_order);
void show_multi_properties_dialog(AppState* app, const std::vector<std::string>& paths);
void open_new_window_for_path(const std::string& target_dir);
bool mount_unmounted_desktop_uri(AppState* app, const std::string& uri, bool open_after);
bool is_mounted_volume_root(const std::string& path, bool* out_can_eject = nullptr);
void eject_or_unmount_path_volume(AppState* app, const std::string& mount_path, bool eject);
void persist_desktop_prefs_and_refresh(AppState* app);
void set_desktop_wallpaper_live(AppState* app, const std::string& img_path);
void apply_desktop_icon_alignment(AppState* app, const std::string& align);
void app_open_bulk_rename(AppState* app, const std::vector<std::string>& paths);
void open_archive_entry_external(AppState* app, TabContext* tab, const std::string& uri);

namespace fs = std::filesystem;

std::string to_lower(std::string s);
void app_refresh_active_dir(AppState* app);
void show_desktop_osd(AppState* app, const std::string& msg);

static bool ends_with_ci(const std::string& low, const char* ext) {
	std::string e(ext);
	return low.size() > e.size() && low.compare(low.size() - e.size(), e.size(), e) == 0;
}

static bool is_archive_file(const std::string& path) {
	return is_archive_filename(fs::path(path).filename().string());
}

static bool can_extract_archive(const std::string& path) {
	std::string low = to_lower(fs::path(path).filename().string());
	if (ends_with_ci(low, ".tar.xz") || ends_with_ci(low, ".txz")) {
		return archive_vfs::has_cli("tar") && archive_vfs::has_cli("xz");
	}
	if (ends_with_ci(low, ".tar.zst") || ends_with_ci(low, ".tzst")) {
		return archive_vfs::has_cli("tar") && archive_vfs::has_cli("zstd");
	}
	if (ends_with_ci(low, ".tar.gz") || ends_with_ci(low, ".tgz")) {
		return archive_vfs::has_cli("tar") && (archive_vfs::has_cli("gzip") || archive_vfs::has_cli("gunzip"));
	}
	if (ends_with_ci(low, ".tar.bz2") || ends_with_ci(low, ".tbz2")) {
		return archive_vfs::has_cli("tar") && (archive_vfs::has_cli("bzip2") || archive_vfs::has_cli("bunzip2"));
	}
	if (ends_with_ci(low, ".tar")) {
		return archive_vfs::has_cli("tar");
	}
	if (ends_with_ci(low, ".gz")) return archive_vfs::has_cli("gunzip") || archive_vfs::has_cli("gzip");
	if (ends_with_ci(low, ".bz2")) return archive_vfs::has_cli("bunzip2") || archive_vfs::has_cli("bzip2");
	if (ends_with_ci(low, ".rar")) return archive_vfs::has_cli("unrar") || archive_vfs::has_cli("rar") || !archive_vfs::detect_7z_cli().empty();
	if (ends_with_ci(low, ".zip")) return archive_vfs::has_cli("unzip") || !archive_vfs::detect_7z_cli().empty();
	if (ends_with_ci(low, ".7z")) return !archive_vfs::detect_7z_cli().empty();
	return false;
}

void create_symlinks_for_paths(AppState* app, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	std::error_code ec;
	for (const auto& fp : paths) {
		fs::path src(fp);
		if (fs::symlink_status(src, ec).type() == fs::file_type::not_found) continue;
		fs::path dst = make_unique_renamed_path(src.parent_path() / ("Link to " + src.filename().string()), true);
		ec.clear();
		if (fs::is_directory(src, ec)) fs::create_directory_symlink(src, dst, ec);
		else fs::create_symlink(src, dst, ec);
	}
	app_refresh_active_dir(app);
}

struct ArchiveWatchCtx {
	AppState* app;
	GtkWidget* win;
	GtkStatusbar* statusbar;
	guint status_ctx;
	std::string done_msg;
	std::string fail_msg;
	std::string select_path;
};

static void spawn_archive_cmd(AppState* app, GtkStatusbar* statusbar, guint status_ctx, const std::string& workdir,
                              const std::string& cmd, const std::string& start_msg,
                              const std::string& done_msg, const std::string& fail_msg,
                              const std::string& select_path = "") {
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	GPid pid = 0;
	if (g_spawn_async(workdir.c_str(), argv, nullptr,
	                  static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD),
	                  nullptr, nullptr, &pid, nullptr)) {
		if (app && app->desktop_mode) show_desktop_osd(app, start_msg);
		if (statusbar) {
			gtk_statusbar_pop(statusbar, status_ctx);
			gtk_statusbar_push(statusbar, status_ctx, start_msg.c_str());
			g_object_ref(statusbar);
		}
		GtkWidget* win = app ? app->window : nullptr;
		auto* ctx = new ArchiveWatchCtx{app, win, statusbar, status_ctx, done_msg, fail_msg, select_path};
		if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
		g_child_watch_add(pid, +[](GPid child_pid, gint wait_status, gpointer d) {
			auto* c = static_cast<ArchiveWatchCtx*>(d);
			g_spawn_close_pid(child_pid);
			GError* err = nullptr;
			bool ok = g_spawn_check_wait_status(wait_status, &err);
			if (err) g_error_free(err);
			if (c->win) {
				g_object_remove_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(&c->win));
				if (c->app && c->app->window == c->win) {
					if (ok) {
						app_refresh_active_dir(c->app);
						if (!c->select_path.empty() && !c->app->desktop_mode) {
							if (TabContext* t = get_active_tab(c->app); t && t->store && t->current_path == fs::path(c->select_path).parent_path().string()) {
								GtkTreeIter it;
								for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(t->store), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(t->store), &it)) {
									gchar* fp = nullptr; gtk_tree_model_get(GTK_TREE_MODEL(t->store), &it, COL_PATH, &fp, -1);
									bool hit = (fp && c->select_path == fp); g_free(fp);
									if (hit) {
										GtkTreePath* tp = gtk_tree_model_get_path(GTK_TREE_MODEL(t->store), &it);
										if (t->icon_view && gtk_icon_view_get_model(GTK_ICON_VIEW(t->icon_view))) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(t->icon_view)); gtk_icon_view_select_path(GTK_ICON_VIEW(t->icon_view), tp); gtk_icon_view_set_cursor(GTK_ICON_VIEW(t->icon_view), tp, nullptr, FALSE); gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(t->icon_view), tp, FALSE, 0.5f, 0.5f); }
										if (t->compact_view && gtk_icon_view_get_model(GTK_ICON_VIEW(t->compact_view))) { gtk_icon_view_unselect_all(GTK_ICON_VIEW(t->compact_view)); gtk_icon_view_select_path(GTK_ICON_VIEW(t->compact_view), tp); gtk_icon_view_set_cursor(GTK_ICON_VIEW(t->compact_view), tp, nullptr, FALSE); gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(t->compact_view), tp, FALSE, 0.5f, 0.5f); }
										if (t->tree_view && gtk_tree_view_get_model(GTK_TREE_VIEW(t->tree_view))) { GtkTreeSelection* s = gtk_tree_view_get_selection(GTK_TREE_VIEW(t->tree_view)); gtk_tree_selection_unselect_all(s); gtk_tree_selection_select_path(s, tp); gtk_tree_view_set_cursor(GTK_TREE_VIEW(t->tree_view), tp, nullptr, FALSE); gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(t->tree_view), tp, nullptr, FALSE, 0.5f, 0.5f); }
										gtk_tree_path_free(tp); break;
									}
								}
							}
						}
					}
					if (c->app->desktop_mode) show_desktop_osd(c->app, ok ? c->done_msg : c->fail_msg);
				}
			}
			if (c->statusbar) {
				gtk_statusbar_pop(c->statusbar, c->status_ctx);
				gtk_statusbar_push(c->statusbar, c->status_ctx, (ok ? c->done_msg : c->fail_msg).c_str());
				g_object_unref(c->statusbar);
			}
			delete c;
		}, ctx);
	}
}

static bool archive_needs_password_prompt(const std::string& arc_path, const std::string& low) {
	if (!archive_vfs::get_archive_password(arc_path).empty()) return false;
	std::string z7 = archive_vfs::detect_7z_cli();
	if (!z7.empty() && (ends_with_ci(low, ".7z") || ends_with_ci(low, ".zip") || ends_with_ci(low, ".rar"))) {
		gchar *qz = g_shell_quote(z7.c_str()), *qa = g_shell_quote(arc_path.c_str());
		std::string chk = std::string("if command -v timeout >/dev/null 2>&1; then timeout 1.5 ") + qz + "; else " + qz + "; fi l -slt -p- -- " + qa + " 2>&1";
		g_free(qz); g_free(qa);
		gchar* out = nullptr; gint st = 0;
		bool ran = g_spawn_command_line_sync(chk.c_str(), &out, nullptr, &st, nullptr);
		bool need = ran && out && (st != 0 || std::strstr(out, "Encrypted = +") != nullptr || std::strstr(out, "Wrong password") != nullptr);
		g_free(out);
		return need;
	}
	return false;
}

void extract_archive_win(AppState* app, GtkStatusbar* statusbar, guint status_ctx, const std::string& archive_path, const std::string& target_dir) {
	std::string low = to_lower(fs::path(archive_path).filename().string());
	std::string eff_dir = target_dir;
	{
		auto top_entries = archive_vfs::list_folder_entries(archive_path, "");
		std::error_code cec;
		std::string hit;
		for (const auto& te : top_entries) {
			if (!te.name.empty() && fs::symlink_status(fs::path(eff_dir) / te.name, cec).type() != fs::file_type::not_found) {
				hit = te.name; break;
			}
		}
		if (!hit.empty()) {
			GtkWindow* par = (app && app->window && GTK_IS_WINDOW(app->window)) ? GTK_WINDOW(app->window) : nullptr;
			GtkWidget* cdlg = gtk_message_dialog_new(par, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
				"\"%s\" already exists in \"%s\".\nHow would you like to extract \"%s\"?",
				hit.c_str(), fs::path(eff_dir).filename().c_str(), fs::path(archive_path).filename().c_str());
			gtk_dialog_add_buttons(GTK_DIALOG(cdlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Extract to New Folder", 1, "_Overwrite", 2, nullptr);
			gtk_dialog_set_default_response(GTK_DIALOG(cdlg), 1);
			gint resp = gtk_dialog_run(GTK_DIALOG(cdlg));
			gtk_widget_destroy(cdlg);
			if (resp == 1) {
				auto [stem, _] = split_compound_filename(fs::path(archive_path).filename().string());
				fs::path sub = make_unique_renamed_path(fs::path(eff_dir) / (stem.empty() ? "Extracted" : stem), true);
				fs::create_directories(sub, cec);
				eff_dir = sub.string();
			} else if (resp != 2) {
				return;
			}
		}
	}
	if (archive_needs_password_prompt(archive_path, low)) {
		GtkWindow* par = (app && app->window && GTK_IS_WINDOW(app->window)) ? GTK_WINDOW(app->window) : nullptr;
		GtkWidget* pdlg = gtk_dialog_new_with_buttons("Archive Password Required", par, GTK_DIALOG_MODAL,
			"_Cancel", GTK_RESPONSE_CANCEL, "_Extract", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_dialog_set_default_response(GTK_DIALOG(pdlg), GTK_RESPONSE_ACCEPT);
		GtkWidget* pent = gtk_entry_new();
		gtk_entry_set_visibility(GTK_ENTRY(pent), FALSE);
		gtk_entry_set_activates_default(GTK_ENTRY(pent), TRUE);
		gtk_entry_set_placeholder_text(GTK_ENTRY(pent), ("Password for " + fs::path(archive_path).filename().string()).c_str());
		gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(pdlg))), pent);
		gtk_widget_show_all(pdlg);
		int resp = gtk_dialog_run(GTK_DIALOG(pdlg));
		std::string entered = gtk_entry_get_text(GTK_ENTRY(pent));
		gtk_widget_destroy(pdlg);
		if (resp != GTK_RESPONSE_ACCEPT || entered.empty()) { secure_wipe_string(entered); return; }
		archive_vfs::set_archive_password(archive_path, entered);
		secure_wipe_string(entered);
	}
	std::string q_arc = shell_quote_arg(archive_path);
	std::string q_dir = shell_quote_arg(eff_dir);
	std::string cmd;

	if (ends_with_ci(low, ".tar.gz") || ends_with_ci(low, ".tgz") ||
	    ends_with_ci(low, ".tar.xz") || ends_with_ci(low, ".txz") ||
	    ends_with_ci(low, ".tar.bz2") || ends_with_ci(low, ".tbz2") ||
	    ends_with_ci(low, ".tar.zst") || ends_with_ci(low, ".tzst") ||
	    ends_with_ci(low, ".tar")) {
		cmd = "tar -xf " + q_arc + " -C " + q_dir;
	} else if (ends_with_ci(low, ".gz")) {
		fs::path out_p = make_unique_renamed_path(fs::path(eff_dir) / fs::path(archive_path).stem());
		std::string q_out = shell_quote_arg(out_p.string());
		const char* gunzip_cmd = archive_vfs::has_cli("gunzip") ? "gunzip -c " : "gzip -dc ";
		cmd = std::string(gunzip_cmd) + q_arc + " > " + q_out;
	} else if (ends_with_ci(low, ".bz2")) {
		fs::path out_p = make_unique_renamed_path(fs::path(eff_dir) / fs::path(archive_path).stem());
		std::string q_out = shell_quote_arg(out_p.string());
		const char* bunzip_cmd = archive_vfs::has_cli("bunzip2") ? "bunzip2 -c " : "bzip2 -dc ";
		cmd = std::string(bunzip_cmd) + q_arc + " > " + q_out;
	} else if (ends_with_ci(low, ".zip")) {
		std::string pw = archive_vfs::get_archive_password(archive_path);
		std::string z7 = archive_vfs::detect_7z_cli();
		if (!pw.empty() && !z7.empty())
			cmd = z7 + " x -y " + shell_quote_arg("-p" + pw) + " " + shell_quote_arg("-o" + eff_dir) + " -- " + q_arc;
		else if (!pw.empty())
			cmd = "unzip -o -P " + shell_quote_arg(pw) + " " + q_arc + " -d " + q_dir;
		else if (!z7.empty())
			cmd = "unzip -o " + q_arc + " -d " + q_dir + " || " + z7 + " x -y -p- " + shell_quote_arg("-o" + eff_dir) + " -- " + q_arc;
		else
			cmd = "unzip -o " + q_arc + " -d " + q_dir;
	} else if (ends_with_ci(low, ".7z")) {
		std::string pw = archive_vfs::get_archive_password(archive_path);
		std::string pflag = shell_quote_arg("-p" + (pw.empty() ? "-" : pw));
		cmd = archive_vfs::detect_7z_cli() + " x -y " + pflag + " " + shell_quote_arg("-o" + eff_dir) + " -- " + q_arc;
	} else if (ends_with_ci(low, ".rar")) {
		std::string pw = archive_vfs::get_archive_password(archive_path);
		std::string pflag = pw.empty() ? " -p-" : (" " + shell_quote_arg("-p" + pw));
		std::string dir_slash = eff_dir;
		if (dir_slash.empty() || dir_slash.back() != '/') dir_slash += '/';
		std::string q_dir_slash = shell_quote_arg(dir_slash);
		cmd = (archive_vfs::has_cli("unrar") ? "unrar x -o+" : "rar x -o+") + pflag + " " + q_arc + " " + q_dir_slash;
	}
	if (cmd.empty()) return;

	std::string fname = fs::path(archive_path).filename().string();
	spawn_archive_cmd(app, statusbar, status_ctx, eff_dir, cmd,
	                  "Extracting " + fname + "...",
	                  "Extracted " + fname,
	                  "Failed to extract " + fname);
}

void show_extract_to_dialog_win(AppState* app, GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx, const std::string& archive_path) {
	GtkWidget* dlg = gtk_file_chooser_dialog_new("Extract Archive To", parent,
		GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Cancel", GTK_RESPONSE_CANCEL, "_Extract", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), fs::path(archive_path).parent_path().c_str());
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		gchar* folder = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
		if (folder) {
			extract_archive_win(app, statusbar, status_ctx, archive_path, folder);
			g_free(folder);
		}
	}
	gtk_widget_destroy(dlg);
}

void show_compress_dialog_win(AppState* app, GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	std::string z7 = archive_vfs::detect_7z_cli();
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Create Archive", parent,
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Create", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

	GtkWidget* name_entry = gtk_entry_new();
	std::string default_stem = (paths.size() == 1) ? fs::path(paths[0]).stem().string() : "archive";
	gtk_entry_set_text(GTK_ENTRY(name_entry), default_stem.c_str());
	gtk_entry_set_activates_default(GTK_ENTRY(name_entry), TRUE);
	gtk_widget_set_hexpand(name_entry, TRUE);

	GtkWidget* fmt_combo = gtk_combo_box_text_new();
	if (archive_vfs::has_cli("zip") || !z7.empty()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".zip");
	if (!z7.empty()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".7z");
	if (archive_vfs::has_cli("tar") && archive_vfs::has_cli("gzip")) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.gz");
	if (archive_vfs::has_cli("tar")) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.xz");
	if (archive_vfs::has_cli("tar") && archive_vfs::has_cli("zstd")) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.zst");
	if (archive_vfs::has_cli("rar")) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".rar");
	if (!gtk_tree_model_iter_n_children(gtk_combo_box_get_model(GTK_COMBO_BOX(fmt_combo)), nullptr))
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.gz");
	gtk_combo_box_set_active(GTK_COMBO_BOX(fmt_combo), 0);

	GtkWidget* lvl_combo = gtk_combo_box_text_new();
	for (const char* lv : {"Store (No Compression)", "Fast", "Normal (Default)", "High", "Ultra (Maximum)"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(lvl_combo), lv);
	gtk_combo_box_set_active(GTK_COMBO_BOX(lvl_combo), 2);

	GtkWidget* pw_entry = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(pw_entry), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(pw_entry), TRUE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(pw_entry), "Optional password...");
	gtk_entry_set_icon_from_icon_name(GTK_ENTRY(pw_entry), GTK_ENTRY_ICON_SECONDARY, "view-reveal-symbolic");
	g_signal_connect(pw_entry, "icon-press", G_CALLBACK(+[](GtkEntry* e, GtkEntryIconPosition pos, GdkEvent*, gpointer) {
		if (pos == GTK_ENTRY_ICON_SECONDARY) {
			bool v = !gtk_entry_get_visibility(e);
			gtk_entry_set_visibility(e, v);
			gtk_entry_set_icon_from_icon_name(e, GTK_ENTRY_ICON_SECONDARY, v ? "view-conceal-symbolic" : "view-reveal-symbolic");
		}
	}), nullptr);

	GtkWidget* enc_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(enc_combo), "AES-256 (Strong)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(enc_combo), "ZipCrypto (Legacy)");
	gtk_combo_box_set_active(GTK_COMBO_BOX(enc_combo), !z7.empty() ? 0 : 1);

	GtkWidget* hide_names_chk = gtk_check_button_new_with_label("Encrypt file names (hide file list — .7z / .rar)");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hide_names_chk), FALSE);

	GtkWidget* name_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(name_row), name_entry, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(name_row), fmt_combo, FALSE, FALSE, 0);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Archive Name:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), name_row, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Compression:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), lvl_combo, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Password:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), pw_entry, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Encryption:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), enc_combo, 1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), hide_names_chk, 1, 4, 1, 1);

	struct ArcOptSync { GtkComboBoxText* fmt; GtkEntry* pw; GtkComboBox* enc; GtkWidget* hide_chk; bool has_7z; };
	auto* async_ui = new ArcOptSync{GTK_COMBO_BOX_TEXT(fmt_combo), GTK_ENTRY(pw_entry), GTK_COMBO_BOX(enc_combo), hide_names_chk, !z7.empty()};
	g_object_set_data_full(G_OBJECT(dlg), "arc_opt_sync", async_ui, [](gpointer d){ delete static_cast<ArcOptSync*>(d); });
	auto sync_fn = +[](gpointer d) {
		auto* s = static_cast<ArcOptSync*>(d);
		gchar* er = gtk_combo_box_text_get_active_text(s->fmt);
		std::string e = er ? er : ""; g_free(er);
		const char* ptxt = gtk_entry_get_text(s->pw);
		bool has_pw = (ptxt && *ptxt);
		bool can_pw = (e == ".zip" || e == ".7z" || e == ".rar");
		gtk_widget_set_sensitive(GTK_WIDGET(s->pw), can_pw);
		gtk_widget_set_sensitive(GTK_WIDGET(s->enc), can_pw && has_pw && e == ".zip" && s->has_7z);
		gtk_widget_set_sensitive(s->hide_chk, has_pw && (e == ".7z" || e == ".rar"));
	};
	sync_fn(async_ui);
	g_signal_connect_swapped(fmt_combo, "changed", G_CALLBACK(sync_fn), async_ui);
	g_signal_connect_swapped(pw_entry, "changed", G_CALLBACK(sync_fn), async_ui);

	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_container_add(GTK_CONTAINER(content), grid);
	gtk_widget_show_all(dlg);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string stem = gtk_entry_get_text(GTK_ENTRY(name_entry));
		gchar* ext_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(fmt_combo));
		std::string ext = ext_raw ? ext_raw : ".zip";
		if (ext_raw) g_free(ext_raw);
		int lvl_idx = gtk_combo_box_get_active(GTK_COMBO_BOX(lvl_combo));
		std::string pw = gtk_entry_get_text(GTK_ENTRY(pw_entry));
		bool use_aes = (gtk_combo_box_get_active(GTK_COMBO_BOX(enc_combo)) == 0);
		bool hide_names = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hide_names_chk));

		if (!stem.empty() && stem != "." && stem != ".." && stem.find('/') == std::string::npos) {
			fs::path parent_dir = fs::path(paths[0]).parent_path();
			std::string out_archive = make_unique_renamed_path(parent_dir / (stem + ext), true).string();
			std::string q_out = shell_quote_arg(out_archive);
			bool same_parent = true;
			for (const auto& p_item : paths) {
				if (fs::path(p_item).parent_path() != parent_dir) { same_parent = false; break; }
			}
			std::string items_arg;
			for (const auto& p_item : paths)
				items_arg += " " + shell_quote_arg(same_parent ? fs::path(p_item).filename().string() : p_item);
			static constexpr int kZip7zLvl[5] = {0, 1, 5, 7, 9};
			static constexpr int kTarLvl[5] = {1, 2, 6, 8, 9};
			int zl = kZip7zLvl[std::clamp(lvl_idx, 0, 4)];
			int tl = kTarLvl[std::clamp(lvl_idx, 0, 4)];
			std::string cmd;
			if (ext == ".zip") {
				if (!z7.empty() && (!archive_vfs::has_cli("zip") || (!pw.empty() && use_aes))) {
					std::string pflag = pw.empty() ? "" : (" -mem=AES256 " + shell_quote_arg("-p" + pw));
					cmd = shell_quote_arg(z7) + " a -tzip -mx=" + std::to_string(zl) + pflag + " " + q_out + " --" + items_arg;
				} else {
					std::string pflag = pw.empty() ? "" : (" -P " + shell_quote_arg(pw));
					cmd = (same_parent ? "zip -r -" : "zip -rj -") + std::to_string(zl) + pflag + " " + q_out + " --" + items_arg;
				}
			} else if (ext == ".tar.gz") {
				cmd = "GZIP=-" + std::to_string(tl) + " tar -czf " + q_out + " --" + items_arg;
			} else if (ext == ".tar.xz") {
				cmd = "XZ_OPT=-" + std::to_string(tl) + " tar -cJf " + q_out + " --" + items_arg;
			} else if (ext == ".tar.zst") {
				cmd = "ZSTD_CLEVEL=" + std::to_string(tl * 2) + " tar -I zstd -cf " + q_out + " --" + items_arg;
			} else if (ext == ".rar") {
				static constexpr int kRarLvl[5] = {0, 1, 3, 4, 5};
				std::string pflag = pw.empty() ? "" : ((hide_names ? " -hp" : " -p") + shell_quote_arg(pw));
				cmd = (same_parent ? "rar a -r -m" : "rar a -r -ep1 -m") + std::to_string(kRarLvl[std::clamp(lvl_idx, 0, 4)]) + pflag + " " + q_out + " --" + items_arg;
			} else {
				std::string pflag = pw.empty() ? "" : ((hide_names ? " -mhe=on " : " ") + shell_quote_arg("-p" + pw));
				cmd = shell_quote_arg(z7) + " a -mx=" + std::to_string(zl) + pflag + " " + q_out + " --" + items_arg;
			}
			if (!pw.empty()) archive_vfs::set_archive_password(out_archive, pw);
			secure_wipe_string(pw);
			spawn_archive_cmd(app, statusbar, status_ctx, parent_dir.string(), cmd,
			                  "Compressing to " + stem + ext + "...",
			                  "Created " + stem + ext,
			                  "Failed to create " + stem + ext,
			                  out_archive);
		}
	}
	gtk_entry_set_text(GTK_ENTRY(pw_entry), "");
	gtk_widget_destroy(dlg);
}


void show_context_menu(AppState* app, GdkEventButton* event, const std::vector<std::string>& filepaths, bool is_background) {
	if (filepaths.empty()) return;
	if (app && app->slow_rename_timer != 0) {
		g_source_remove(app->slow_rename_timer);
		app->slow_rename_timer = 0;
		app->slow_rename_path.clear();
	}
	GtkWidget* menu = create_self_unreffing_menu();
	if (app && app->window) gtk_menu_attach_to_widget(GTK_MENU(menu), app->window, nullptr);
	auto* act = new MenuActionData{app, filepaths};
	g_object_set_data_full(G_OBJECT(menu), "act_data", act, [](gpointer d) { delete static_cast<MenuActionData*>(d); });
	bool multi = (filepaths.size() > 1);
	TabContext* cur_tab = get_active_tab(app);
	bool in_trash = (cur_tab && cur_tab->current_path == "trash:///");

	if (!is_background && !multi && app->desktop_mode && filepaths[0] == "trash:///") {
		add_menu_item(menu, "Open Trash", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
			open_new_window_for_path("trash:///");
		})), nullptr, "document-open-symbolic");
		add_menu_item(menu, tr("Empty Trash"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			auto* wp = new std::pair<AppState*, GtkWidget*>(m->app, m->app ? m->app->window : nullptr);
			if (wp->second) g_object_add_weak_pointer(G_OBJECT(wp->second), reinterpret_cast<gpointer*>(&wp->second));
			g_idle_add(+[](gpointer ptr) -> gboolean { std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(ptr)); if (h->second) { g_object_remove_weak_pointer(G_OBJECT(h->second), reinterpret_cast<gpointer*>(&h->second)); if (h->first && h->first->window == h->second) empty_trash_bin(h->first); } return G_SOURCE_REMOVE; }, wp);
		})), act, "user-trash-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}
	if (!is_background && !multi && app->desktop_mode && (filepaths[0] == "computer:///" || filepaths[0] == "/")) {
		add_menu_item(menu, "Open Computer", G_CALLBACK((+[](GtkMenuItem*, gpointer) {
			open_new_window_for_path("computer:///");
		})), nullptr, "computer-symbolic");
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		auto detect_sess = []() -> std::string {
			static std::string cached_sess;
			if (!cached_sess.empty()) return cached_sess;
			const char* xdg = std::getenv("XDG_CURRENT_DESKTOP");
			const char* dsk = std::getenv("DESKTOP_SESSION");
			std::string env = to_lower(std::string(xdg ? xdg : "") + " " + (dsk ? dsk : ""));
			auto procs = scan_running_proc_comms();
			if (env.find("xfce") != std::string::npos || procs.count("xfce4-session")) return cached_sess = "XFCE";
			if (env.find("lxde") != std::string::npos || procs.count("lxsession")) return cached_sess = "LXDE";
			if (env.find("openbox") != std::string::npos || procs.count("openbox")) return cached_sess = "Openbox";
			if (env.find("fluxbox") != std::string::npos || procs.count("fluxbox")) return cached_sess = "Fluxbox";
			if (env.find("mate") != std::string::npos || procs.count("mate-session")) return cached_sess = "MATE";
			if (env.find("i3") != std::string::npos || procs.count("i3")) return cached_sess = "i3";
			return cached_sess = "Session";
		};
		std::string sess_name = detect_sess();
		std::string lo_lbl = "Logout (" + sess_name + ")...";
		struct LogoutCtx { AppState* app; };
		auto* lctx = new LogoutCtx{app};
		g_object_set_data_full(G_OBJECT(menu), "logout_ctx", lctx, [](gpointer d) { delete static_cast<LogoutCtx*>(d); });
		add_menu_item(menu, lo_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* c = static_cast<LogoutCtx*>(d);
			show_desktop_logout_dialog(c->app && c->app->window ? GTK_WINDOW(c->app->window) : nullptr);
		})), lctx, "system-log-out-symbolic");
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		add_menu_item(menu, "Properties...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_multi_properties_dialog(m->app, {"/"});
		})), act, "document-properties-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}
	if (!is_background && !multi && app->desktop_mode && filepaths[0].rfind("unmounted://", 0) == 0) {
		add_menu_item(menu, tr("Mount Volume"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			mount_unmounted_desktop_uri(m->app, m->paths[0], false);
		})), act, "media-mount-symbolic");
		add_menu_item(menu, "Mount and Open", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			mount_unmounted_desktop_uri(m->app, m->paths[0], true);
		})), act, "document-open-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}
	bool can_eject_vol = false;
	if (!is_background && !multi && app->desktop_mode && is_mounted_volume_root(filepaths[0], &can_eject_vol)) {
		add_menu_item(menu, tr("Open"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			open_new_window_for_path(m->paths[0]);
		})), act, "document-open-symbolic");
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		add_menu_item(menu, tr("Unmount Volume"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			if (!m || !m->app || m->paths.empty()) return;
			struct VolOpReq { AppState* app; GtkWidget* win; std::string path; bool eject; };
			auto* req = new VolOpReq{m->app, m->app->window, m->paths[0], false};
			if (req->win) g_object_add_weak_pointer(G_OBJECT(req->win), reinterpret_cast<gpointer*>(&req->win));
			g_idle_add(+[](gpointer ptr) -> gboolean {
				std::unique_ptr<VolOpReq> h(static_cast<VolOpReq*>(ptr));
				if (h->win) {
					g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
					if (h->app && h->app->window == h->win) eject_or_unmount_path_volume(h->app, h->path, h->eject);
				}
				return G_SOURCE_REMOVE;
			}, req);
		})), act, "media-eject-symbolic");
		if (can_eject_vol) {
			add_menu_item(menu, tr("Eject Volume"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				if (!m || !m->app || m->paths.empty()) return;
				struct VolOpReq { AppState* app; GtkWidget* win; std::string path; bool eject; };
				auto* req = new VolOpReq{m->app, m->app->window, m->paths[0], true};
				if (req->win) g_object_add_weak_pointer(G_OBJECT(req->win), reinterpret_cast<gpointer*>(&req->win));
				g_idle_add(+[](gpointer ptr) -> gboolean {
					std::unique_ptr<VolOpReq> h(static_cast<VolOpReq*>(ptr));
					if (h->win) {
						g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
						if (h->app && h->app->window == h->win) eject_or_unmount_path_volume(h->app, h->path, h->eject);
					}
					return G_SOURCE_REMOVE;
				}, req);
			})), act, "media-eject-symbolic");
		}
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		add_menu_item(menu, "Properties...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_multi_properties_dialog(m->app, m->paths);
		})), act, "document-properties-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}

	if (cur_tab && cur_tab->current_path.rfind("archive://", 0) == 0) {
		if (!is_background) {
			if (!multi) {
				add_menu_item(menu, tr("Open"), G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					TabContext* t = get_active_tab(m->app);
					if (!t) return;
					GtkTreeIter it;
					for (gboolean v = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(t->store), &it); v; v = gtk_tree_model_iter_next(GTK_TREE_MODEL(t->store), &it)) {
						gchar* mp = nullptr; gboolean is_d = FALSE;
						gtk_tree_model_get(GTK_TREE_MODEL(t->store), &it, COL_PATH, &mp, COL_IS_DIR, &is_d, -1);
						bool match = (mp && m->paths[0] == mp); g_free(mp);
						if (match) {
							if (is_d) navigate_to(m->app, t, m->paths[0]);
							else open_archive_entry_external(m->app, t, m->paths[0]);
							return;
						}
					}
				}), act, "document-open-symbolic");
			}
			add_menu_item(menu, "Copy (Extract on Paste)", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				set_system_file_clipboard(m->app, m->paths, false);
				if (m->app->statusbar) {
					gtk_statusbar_pop(GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx);
					std::string msg = "Copied " + std::to_string(m->paths.size()) + " archive item(s) — Paste in any folder to extract";
					gtk_statusbar_push(GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, msg.c_str());
				}
			}), act, "edit-copy-symbolic");
			add_menu_item(menu, "Extract Selected To...", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				GtkWidget* dlg = gtk_file_chooser_dialog_new("Extract Selected Items To", GTK_WINDOW(m->app->window),
					GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Cancel", GTK_RESPONSE_CANCEL, "_Extract", GTK_RESPONSE_ACCEPT, nullptr);
				std::string arc_f = archive_vfs::split_archive_uri(m->paths[0]).first;
				gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), fs::path(arc_f).parent_path().c_str());
				if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
					if (gchar* dir = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg))) {
						AppState* ap = m->app;
						paste_archive_uris_async(ap, m->paths, dir, [ap](const std::string& d) {
							if (!ap) return;
							for (auto it = ap->dir_cache.begin(); it != ap->dir_cache.end(); )
								if (it->path == d) { if (it->store) g_object_unref(it->store); it = ap->dir_cache.erase(it); } else ++it;
						});
						g_free(dir);
					}
				}
				gtk_widget_destroy(dlg);
			}), act, "folder-open-symbolic");
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		}
		auto [arc_f, inner_cur] = archive_vfs::split_archive_uri(cur_tab->current_path);
		bool writable_arc = archive_vfs::is_writable_archive(arc_f);
		if (writable_arc) {
			if (!is_background) {
				add_menu_item(menu, "Delete from Archive", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					delete_archive_uris_async(m->app, m->paths);
				}), act, "edit-delete-symbolic");
			} else {
				add_menu_item(menu, tr("Create Folder..."), G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					if (TabContext* t = get_active_tab(m->app)) create_folder_in_archive_prompt(m->app, t->current_path);
				}), act, "folder-new-symbolic");
				GtkWidget* p_arc = add_menu_item(menu, "Paste into Archive", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					do_paste(m->app);
				}), act, "edit-paste-symbolic");
				gtk_widget_set_sensitive(p_arc, !app->clipboard_paths.empty());
			}
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		}
		auto* arc_act = new MenuActionData{app, {arc_f}};
		g_object_set_data_full(G_OBJECT(menu), "arc_act", arc_act, [](gpointer d) { delete static_cast<MenuActionData*>(d); });
		add_menu_item(menu, "Extract All...", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_extract_to_dialog_win(m->app, GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths[0]);
		}), arc_act, "package-x-generic-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}

	if (in_trash) {
		if (!is_background) {
			add_menu_item(menu, "Restore from Trash", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				struct RestoreReq { AppState* app; std::vector<std::string> paths; };
				auto* req = new RestoreReq{m->app, m->paths};
				g_idle_add(+[](gpointer ptr) -> gboolean {
					std::unique_ptr<RestoreReq> h(static_cast<RestoreReq*>(ptr));
					restore_trash_items(h->app, h->paths);
					return G_SOURCE_REMOVE;
				}, req);
			})), act, "edit-undo-symbolic");
		}
		add_menu_item(menu, tr("Empty Trash"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			auto* wp = new std::pair<AppState*, GtkWidget*>(m->app, m->app ? m->app->window : nullptr);
			if (wp->second) g_object_add_weak_pointer(G_OBJECT(wp->second), reinterpret_cast<gpointer*>(&wp->second));
			g_idle_add(+[](gpointer ptr) -> gboolean { std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(ptr)); if (h->second) { g_object_remove_weak_pointer(G_OBJECT(h->second), reinterpret_cast<gpointer*>(&h->second)); if (h->first && h->first->window == h->second) empty_trash_bin(h->first); } return G_SOURCE_REMOVE; }, wp);
		})), act, "user-trash-symbolic");
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, event);
		return;
	}

	if (!is_background) {
		std::error_code ec;
		bool is_single_dir = (!multi && fs::is_directory(filepaths[0], ec));
		bool is_single_exec = (!multi && !is_single_dir && is_executable_or_script(filepaths[0]));

		if (is_single_exec) {
			add_menu_item(menu, "Execute", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				execute_local_program(m->paths[0]);
			})), act, "system-run-symbolic");
		} else {
			std::string open_lbl = multi
				? ("Open " + std::to_string(filepaths.size()) + " Items")
				: (is_single_dir ? tr("Open") : get_default_app_label_for_file(filepaths[0]));
			add_menu_item(menu, open_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				TabContext* tab = get_active_tab(m->app);
				std::error_code lec;
				if (m->paths.size() == 1 && fs::is_directory(m->paths[0], lec) && tab) {
					if (m->app->desktop_mode) open_new_window_for_path(m->paths[0]);
					else navigate_to(m->app, tab, m->paths[0]);
				} else {
					for (const auto& fp : m->paths) {
						if (fs::is_directory(fp, lec)) create_new_tab(m->app, fp);
						else launch_local_file_uri(fp);
					}
				}
			})), act, "document-open-symbolic");
			if (!multi && !is_single_dir && to_lower(fs::path(filepaths[0]).extension().string()) == ".deb" && archive_vfs::has_cli("apt-get")) {
				add_menu_item(menu, "Install Package...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					show_deb_install_dialog(GTK_WINDOW(m->app->window), m->paths[0]);
				})), act, "system-software-install-symbolic");
			}
			if (!multi && !is_single_dir && !app->desktop_mode && archive_vfs::is_browsable_archive(filepaths[0])) {
				add_menu_item(menu, "Browse Archive", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					if (TabContext* tab = get_active_tab(m->app))
						navigate_to(m->app, tab, archive_vfs::make_archive_uri(m->paths[0]));
				})), act, "folder-open-symbolic");
			}
			if (is_single_dir && !app->desktop_mode) {
				add_menu_item(menu, tr("Open in New Tab"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					create_new_tab(m->app, m->paths[0]);
				})), act, "tab-new-symbolic");
				add_menu_item(menu, tr("Open in New Window"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					open_new_window_for_path(m->paths[0]);
				})), act, "window-new-symbolic");
			}
			if (!multi && !is_single_dir && access(filepaths[0].c_str(), X_OK) == 0) {
				std::string ct = detect_file_content_type(filepaths[0], fs::path(filepaths[0]).filename().string());
				if (ct == "text/x-python3" || ct == "text/x-python" ||
				    ct == "application/x-shellscript" || ct == "text/x-shellscript") {
					add_menu_item(menu, "Execute", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
						auto* m = static_cast<MenuActionData*>(d);
						execute_local_program(m->paths[0]);
					})), act, "system-run-symbolic");
				}
			}
		}

		bool any_file = false;
		for (const auto& fp : filepaths) {
			std::error_code fec;
			if (!fs::is_directory(fp, fec)) { any_file = true; break; }
		}
		if (any_file) {
			add_menu_item(menu, "Open With...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				show_open_with_dialog(GTK_WINDOW(m->app->window), m->paths);
			})), act, "application-x-executable-symbolic");
		}

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

		add_menu_item(menu, tr("Cut"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			set_system_file_clipboard(m->app, m->paths, true);
		})), act, "edit-cut-symbolic");

		add_menu_item(menu, tr("Copy"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			set_system_file_clipboard(m->app, m->paths, false);
		})), act, "edit-copy-symbolic");

		add_menu_item(menu, "Copy Path (Ctrl+Shift+C)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			std::string joined;
			for (size_t i = 0; i < m->paths.size(); ++i) {
				if (i > 0) joined += "\n";
				joined += m->paths[i];
			}
			gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), joined.c_str(), -1);
			if (m->app && m->app->statusbar) {
				gtk_statusbar_pop(GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx);
				std::string msg = "Copied " + std::to_string(m->paths.size()) + " path(s) to clipboard";
				gtk_statusbar_push(GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, msg.c_str());
			}
		})), act, "edit-copy-symbolic");

		if (multi && cur_tab && can_select_between_endpoints(cur_tab)) {
			add_menu_item(menu, "Select Between (⇄) (Ctrl+Shift+Space)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				select_between_endpoints(m->app, get_active_tab(m->app));
			})), act, "edit-select-all-symbolic");
		}

		add_menu_item(menu, "Make Link (Ctrl+M)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			create_symlinks_for_paths(m->app, m->paths);
		})), act, "insert-link-symbolic");

		if (folder_color_service::enabled_ref()) {
			bool all_dirs = true; std::error_code fc_ec;
			for (const auto& fp : filepaths) if (fp.empty() || fp[0] != '/' || !fs::is_directory(fp, fc_ec)) { all_dirs = false; break; }
			if (all_dirs) {
				GtkWidget* fc_sub = gtk_menu_new();
				GtkWidget* fc_root = add_menu_item(menu, tr("Folder Color"), nullptr, nullptr, "preferences-color-symbolic");
				gtk_menu_item_set_submenu(GTK_MENU_ITEM(fc_root), fc_sub);
				struct FColCtx { AppState* app; std::vector<std::string> paths; std::string col; };
				for (const auto& opt : std::vector<std::pair<const char*, const char*>>{{"Blue","blue"},{"Green","green"},{"Orange","orange"},{"Purple","purple"},{"Red","red"},{"Default",""}}) {
					GtkWidget* ci = add_menu_item(fc_sub, opt.first, nullptr, nullptr, nullptr);
					auto* cd = new FColCtx{app, filepaths, opt.second};
					g_signal_connect_data(ci, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
						auto* c = static_cast<FColCtx*>(d);
						for (const auto& fp : c->paths) folder_color_service::set_color(fp, c->col);
						app_refresh_active_dir(c->app);
					})), cd, [](gpointer d, GClosure*) { delete static_cast<FColCtx*>(d); }, static_cast<GConnectFlags>(0));
				}
			}
		}

		if (!app->sendto_mgr.items.empty()) {
			GtkWidget* sendto_sub = gtk_menu_new();
			GtkWidget* sendto_root = add_menu_item(menu, tr("Send To"), nullptr, nullptr, "document-send-symbolic");
			gtk_menu_item_set_submenu(GTK_MENU_ITEM(sendto_root), sendto_sub);

			bool has_any_dir = false;
			for (const auto& fp : filepaths) {
				std::error_code dec;
				if (fs::is_directory(fp, dec)) { has_any_dir = true; break; }
			}
			struct SendToClickData { AppState* app; SendToTarget target; std::vector<std::string> paths; };
			for (const auto& st_item : app->sendto_mgr.items) {
				if (st_item.kind == "bookmark" && !has_any_dir) continue;
				GtkWidget* sitem = add_menu_item(sendto_sub, st_item.name.c_str(), nullptr, nullptr,
					st_item.icon.empty() ? nullptr : st_item.icon.c_str());
				auto* sdata = new SendToClickData{app, st_item, filepaths};
				g_signal_connect_data(sitem, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* sd = static_cast<SendToClickData*>(d);
					if (sd->target.kind == "zip") {
						std::string z7 = archive_vfs::detect_7z_cli();
						if (!archive_vfs::has_cli("zip") && z7.empty()) {
							if (sd->app && sd->app->statusbar) {
								gtk_statusbar_pop(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx);
								gtk_statusbar_push(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx, "Install 'zip' or '7zip' to create compressed folders");
							}
							return;
						}
						fs::path parent_dir = fs::path(sd->paths[0]).parent_path();
						bool same_par = true;
						for (const auto& fp : sd->paths) if (fs::path(fp).parent_path() != parent_dir) { same_par = false; break; }
						std::string stem = (sd->paths.size() == 1) ? fs::path(sd->paths[0]).stem().string() : parent_dir.filename().string();
						if (stem.empty()) stem = "archive";
						fs::path out_zip = make_unique_renamed_path(parent_dir / (stem + ".zip"), true);
						std::string items_arg;
						for (const auto& fp : sd->paths) items_arg += " " + shell_quote_arg(same_par ? fs::path(fp).filename().string() : fp);
						std::string cmd = archive_vfs::has_cli("zip")
							? ((same_par ? "zip -r " : "zip -rj ") + shell_quote_arg(out_zip.string()) + " --" + items_arg)
							: (shell_quote_arg(z7) + " a -tzip " + shell_quote_arg(out_zip.string()) + " --" + items_arg);
						spawn_archive_cmd(sd->app, GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx, parent_dir.string(), cmd,
						                  "Compressing to " + out_zip.filename().string() + "...",
						                  "Created " + out_zip.filename().string(),
						                  "Failed to create " + out_zip.filename().string(),
						                  out_zip.string());
						return;
					}
					if (sd->target.kind == "bookmark") {
						size_t added = 0;
						for (const auto& p : sd->paths) if (sd->app->bookmark_mgr.add_bookmark(p)) ++added;
						refresh_sidebar(sd->app);
						if (TabContext* t = get_active_tab(sd->app)) sync_sidebar_selection(sd->app, t->current_path);
						if (sd->app->statusbar) {
							gtk_statusbar_pop(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx);
							std::string msg = added > 0 ? ("Added " + std::to_string(added) + " folder(s) to Side Pane bookmarks") : "Folder already in Side Pane bookmarks";
							gtk_statusbar_push(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx, msg.c_str());
						}
						return;
					}
					SendToManager::execute_target(
						GTK_WINDOW(sd->app->window),
						sd->target,
						sd->paths,
						[sd](const std::vector<std::string>& srcs, const std::string& dest) {
							sd->app->transfer_mgr.enqueue(GTK_WINDOW(sd->app->window), srcs, dest, false);
						},
						[sd](const std::string& msg) {
							if (!sd->app || !sd->app->statusbar) return;
							gtk_statusbar_pop(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx);
							gtk_statusbar_push(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx, msg.c_str());
						}
					);
				})), sdata, [](gpointer d, GClosure*) { delete static_cast<SendToClickData*>(d); }, static_cast<GConnectFlags>(0));
			}
		}

		if (!app->thunarx_host.has_archive_plugin()) {
			if (!multi && is_archive_file(filepaths[0]) && can_extract_archive(filepaths[0])) {
				add_menu_item(menu, tr("Extract Here"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					extract_archive_win(m->app, GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths[0], fs::path(m->paths[0]).parent_path().string());
				})), act, "package-x-generic-symbolic");
				add_menu_item(menu, tr("Extract To..."), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					show_extract_to_dialog_win(m->app, GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths[0]);
				})), act, "folder-open-symbolic");
			}
			add_menu_item(menu, "Create Archive...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				show_compress_dialog_win(m->app, GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths);
			})), act, "package-x-generic-symbolic");
		}

		bool can_ren = true;
		for (const auto& fp : filepaths) {
			if (fp == "/" || fp == "trash:///" || fp == "computer:///" || fp.rfind("unmounted://", 0) == 0 || fp.rfind("archive://", 0) == 0) {
				can_ren = false; break;
			}
		}
		if (can_ren) {
		std::string ren_lbl = multi ? ("Bulk Rename (" + std::to_string(filepaths.size()) + " items)...") : tr("Rename...");
		add_menu_item(menu, ren_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			if (m->paths.size() == 1) {
				show_rename_dialog(m->app, m->paths[0]);
			} else {
				app_open_bulk_rename(m->app, m->paths);
			}
		})), act, "document-edit-symbolic");
		}

		bool all_can_trash = true;
		for (const auto& fp : filepaths) {
			if (!can_trash_path(fp)) { all_can_trash = false; break; }
		}
		if (all_can_trash) {
			std::string trash_lbl = multi ? ("Move " + std::to_string(filepaths.size()) + " Items to Trash") : tr("Move to Trash");
			add_menu_item(menu, trash_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				perform_delete_paths(m->app, m->paths, false);
			})), act, "user-trash-symbolic");
		}

		if (!all_can_trash || app->config.show_delete_in_context_menu) {
			add_menu_item(menu, "Delete Permanently (Shift+Del)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				perform_delete_paths(m->app, m->paths, true);
			})), act, "edit-delete-symbolic");
		}

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

		std::string ext = to_lower(fs::path(filepaths[0]).extension().string());
		if (!multi && is_supported_image(ext)) {
			add_menu_item(menu, "Set as Wallpaper", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				set_desktop_wallpaper_live(m->app, m->paths[0]);
			})), act, "preferences-desktop-wallpaper-symbolic");
		}
	} else {
		GtkWidget* create_sub = gtk_menu_new();
		GtkWidget* create_root = add_menu_item(menu, "Create New", nullptr, nullptr, "document-new-symbolic");
		gtk_menu_item_set_submenu(GTK_MENU_ITEM(create_root), create_sub);

		add_menu_item(create_sub, "Folder... (Ctrl+Shift+N)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			create_folder_and_rename(m->app);
		})), act, "folder-new-symbolic");

		add_menu_item(create_sub, "Blank File...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			create_blank_file_and_rename(m->app);
		})), act, "document-new-symbolic");

		const char* xdg_tpl = g_get_user_special_dir(G_USER_DIRECTORY_TEMPLATES);
		const char* home_env = std::getenv("HOME");
		std::string home_norm = home_env ? home_env : "";
		while (home_norm.size() > 1 && home_norm.back() == '/') home_norm.pop_back();

		fs::path tpl_dir;
		if (xdg_tpl && *xdg_tpl) {
			std::string xnorm(xdg_tpl);
			while (xnorm.size() > 1 && xnorm.back() == '/') xnorm.pop_back();
			if (xnorm != "/" && xnorm != home_norm) tpl_dir = xnorm;
		}
		if (tpl_dir.empty() && !home_norm.empty()) {
			tpl_dir = fs::path(home_norm) / "Templates";
		}
		std::error_code tec;
		if (!tpl_dir.empty() && fs::exists(tpl_dir, tec) && fs::is_directory(tpl_dir, tec)) {
			std::vector<fs::path> tpl_files;
			for (const auto& entry : fs::directory_iterator(tpl_dir, fs::directory_options::skip_permission_denied, tec)) {
				std::string fn = entry.path().filename().string();
				if (fn.empty() || fn[0] == '.') continue;
				std::error_code fe;
				if (entry.is_regular_file(fe)) tpl_files.push_back(entry.path());
			}
			std::sort(tpl_files.begin(), tpl_files.end(), [](const fs::path& a, const fs::path& b) {
				return to_lower(a.filename().string()) < to_lower(b.filename().string());
			});
			if (!tpl_files.empty()) {
				gtk_menu_shell_append(GTK_MENU_SHELL(create_sub), gtk_separator_menu_item_new());
				struct TemplateClickData { AppState* app; std::string tpl_path; };
				for (const auto& tp : tpl_files) {
					std::string stem_lbl = tp.stem().string();
					if (stem_lbl.empty()) stem_lbl = tp.filename().string();
					GtkWidget* titem = add_menu_item(create_sub, stem_lbl.c_str(), nullptr, nullptr, "text-x-generic-symbolic");
					auto* tdata = new TemplateClickData{app, tp.string()};
					g_signal_connect_data(titem, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
						auto* td = static_cast<TemplateClickData*>(d);
						create_from_template_and_rename(td->app, td->tpl_path);
					})), tdata, [](gpointer d, GClosure*) { delete static_cast<TemplateClickData*>(d); }, static_cast<GConnectFlags>(0));
				}
			}
		}

		if (!app->desktop_mode) {
			add_menu_item(menu, "Add Folder to Bookmarks (Ctrl+D)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				TabContext* tab = get_active_tab(m->app);
				if (tab && m->app->bookmark_mgr.add_bookmark(tab->current_path)) {
					refresh_sidebar(m->app);
					sync_sidebar_selection(m->app, tab->current_path);
				}
			})), act, "bookmark-new-symbolic");
		}

		GtkWidget* paste_item = add_menu_item(menu, tr("Paste"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			do_paste(m->app);
		})), act, "edit-paste-symbolic");
		GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
		bool has_clip = !app->clipboard_paths.empty() || gtk_clipboard_wait_is_uris_available(cb) ||
		                gtk_clipboard_wait_is_target_available(cb, gdk_atom_intern_static_string("x-special/gnome-copied-files"));
		gtk_widget_set_sensitive(paste_item, has_clip);


		add_menu_item(menu, "Select by Pattern... (Ctrl+S)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_select_by_pattern_dialog(m->app);
		})), act, "edit-select-all-symbolic");

		if (!app->desktop_mode) {
			add_menu_item(menu, tr("Filter by Pattern..."), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				show_filter_by_pattern_dialog(m->app);
			})), act, "edit-find-symbolic");

			GtkWidget* clr_item = add_menu_item(menu, tr("Clear Filter"), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				clear_pattern_filter(m->app);
			})), act, "edit-clear-symbolic");
			gtk_widget_set_sensitive(clr_item, !app->pattern_filter.empty());

			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

			GtkWidget* view_sub = gtk_menu_new();
			GtkWidget* view_root = add_menu_item(menu, "View Settings", nullptr, nullptr, "view-grid-symbolic");
			gtk_menu_item_set_submenu(GTK_MENU_ITEM(view_root), view_sub);

			std::string cur_vmode = app->config.view_mode;
			if (TabContext* atab = get_active_tab(app)) {
				const char* vis = gtk_stack_get_visible_child_name(GTK_STACK(atab->stack));
				if (vis) cur_vmode = vis;
			}
			GSList* ctx_vgrp = nullptr;
			auto add_ctx_view_radio = [&](const char* label, const char* mode) {
				GtkWidget* vitem = gtk_radio_menu_item_new_with_label(ctx_vgrp, label);
				ctx_vgrp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(vitem));
				if (cur_vmode == mode) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(vitem), TRUE);
				gtk_menu_shell_append(GTK_MENU_SHELL(view_sub), vitem);
				auto* vd = new std::pair<AppState*, std::string>(app, mode);
				g_signal_connect_data(vitem, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
					if (!gtk_check_menu_item_get_active(ci)) return;
					auto* p = static_cast<std::pair<AppState*, std::string>*>(d);
					set_active_view_mode(p->first, p->second);
				})), vd, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
			};
			add_ctx_view_radio("Icon View", "icon");
			add_ctx_view_radio("Details View", "details");
			add_ctx_view_radio("Compact List View", "compact");

		}

		GtkWidget* sort_sub = gtk_menu_new();
		GtkWidget* sort_root = add_menu_item(menu, "Sort By", nullptr, nullptr, "view-sort-ascending-symbolic");
		gtk_menu_item_set_submenu(GTK_MENU_ITEM(sort_root), sort_sub);

		bool is_manual_desk = (app->desktop_mode && app->desktop_manual_sort);
		GSList* sort_grp = nullptr;
		if (is_manual_desk) {
			GtkWidget* hidden_none = gtk_radio_menu_item_new_with_label(sort_grp, "");
			sort_grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(hidden_none));
			gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(hidden_none), TRUE);
			g_object_set_data_full(G_OBJECT(sort_sub), "hidden_none", g_object_ref_sink(hidden_none), g_object_unref);
		}
		auto add_ctx_sort = [&](const char* lbl, SortField fld) {
			GtkWidget* sitem = gtk_radio_menu_item_new_with_label(sort_grp, lbl);
			sort_grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(sitem));
			if (!is_manual_desk && app->sort_field == fld) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(sitem), TRUE);
			gtk_menu_shell_append(GTK_MENU_SHELL(sort_sub), sitem);
			auto* sd = new std::pair<AppState*, SortField>(app, fld);
			g_signal_connect_data(sitem, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
				if (!gtk_check_menu_item_get_active(ci)) return;
				auto* p = static_cast<std::pair<AppState*, SortField>*>(d);
				if (p->first->sort_field != p->second || (p->first->desktop_mode && p->first->desktop_manual_sort)) {
					p->first->sort_field = p->second;
					set_sort_mode(p->first, p->second, false);
				}
			})), sd, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, SortField>*>(d); }, static_cast<GConnectFlags>(0));
		};
		add_ctx_sort("Name", SortField::NAME);
		add_ctx_sort("Size", SortField::SIZE);
		add_ctx_sort("Date Modified", SortField::MODIFIED);
		add_ctx_sort("Date Created", SortField::CREATED);

		gtk_menu_shell_append(GTK_MENU_SHELL(sort_sub), gtk_separator_menu_item_new());
		GtkWidget* asc_chk = gtk_check_menu_item_new_with_label("Ascending Order");
		gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(asc_chk), app->sort_ascending);
		gtk_menu_shell_append(GTK_MENU_SHELL(sort_sub), asc_chk);
		g_signal_connect(asc_chk, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
			auto* a = static_cast<AppState*>(d);
			bool want_asc = gtk_check_menu_item_get_active(ci);
			if (a->sort_ascending != want_asc) set_sort_mode(a, a->sort_field, true);
		})), app);

		if (app->desktop_mode) {
			add_menu_item(menu, "Refresh (F5)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				app_refresh_active_dir(m->app);
				show_desktop_osd(m->app, "Desktop Refreshed");
			})), act, "view-refresh-symbolic");
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			GtkWidget* d_sub = gtk_menu_new();
			GtkWidget* d_root = add_menu_item(menu, "Desktop Icons", nullptr, nullptr, "user-desktop-symbolic");
			gtk_menu_item_set_submenu(GTK_MENU_ITEM(d_root), d_sub);

			GSList* dgrp = nullptr;
			auto add_d_align = [&](const char* lbl, const char* mode) {
				GtkWidget* di = gtk_radio_menu_item_new_with_label(dgrp, lbl);
				dgrp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(di));
				if (app->desktop_align == mode) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(di), TRUE);
				gtk_menu_shell_append(GTK_MENU_SHELL(d_sub), di);
				auto* ad = new std::pair<AppState*, std::string>(app, mode);
				g_signal_connect_data(di, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
					if (!gtk_check_menu_item_get_active(ci)) return;
					auto* p = static_cast<std::pair<AppState*, std::string>*>(d);
					apply_desktop_icon_alignment(p->first, p->second);
				})), ad, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, std::string>*>(d); }, static_cast<GConnectFlags>(0));
			};
			add_d_align("Left Side (Windows Style)", "left");
			add_d_align("Top Side (KDE Style)", "top");
			add_d_align("Right Side", "right");

			gtk_menu_shell_append(GTK_MENU_SHELL(d_sub), gtk_separator_menu_item_new());

			auto add_d_vis = [&](const char* lbl, bool* flag_ptr) {
				GtkWidget* chk = gtk_check_menu_item_new_with_label(lbl);
				gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(chk), *flag_ptr);
				gtk_menu_shell_append(GTK_MENU_SHELL(d_sub), chk);
				auto* vp = new std::pair<AppState*, bool*>(app, flag_ptr);
				g_signal_connect_data(chk, "toggled", G_CALLBACK((+[](GtkCheckMenuItem* ci, gpointer d) {
					auto* p = static_cast<std::pair<AppState*, bool*>*>(d);
					*(p->second) = gtk_check_menu_item_get_active(ci);
					persist_desktop_prefs_and_refresh(p->first);
				})), vp, [](gpointer d, GClosure*) { delete static_cast<std::pair<AppState*, bool*>*>(d); }, static_cast<GConnectFlags>(0));
			};
			add_d_vis("Show Computer Icon", &app->desktop_show_computer);
			add_d_vis("Show User Directory", &app->desktop_show_user);
			add_d_vis("Show Trash Icon", &app->desktop_show_trash);
			add_d_vis("Show Mounted Volumes", &app->desktop_show_mounted);
			add_d_vis("Show Unmounted Volumes", &app->desktop_show_unmounted);

		}
	}

	bool show_mi = should_show_menu_icons();
	bool added_uca_sep = false;
	bool uca_analyzed = false;
	std::vector<UcaManager::SelectionEntry> uca_sel;
	std::string term_dir;
	std::error_code term_ec;
	if (is_background && !filepaths[0].empty() && filepaths[0][0] == '/' && fs::is_directory(filepaths[0], term_ec))
		term_dir = filepaths[0];
	else if (!is_background && !multi && !filepaths[0].empty() && filepaths[0][0] == '/' && fs::is_directory(filepaths[0], term_ec))
		term_dir = filepaths[0];
	if (!term_dir.empty()) {
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		auto* tdata = new std::string(term_dir);
		GtkWidget* titem = add_menu_item(menu, tr("Open Terminal Here"), nullptr, nullptr, "utilities-terminal-symbolic");
		g_signal_connect_data(titem, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
			open_terminal_in_dir(*static_cast<std::string*>(d));
		}), tdata, [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
	}

	for (size_t i = 0; i < app->uca_mgr.actions.size(); ++i) {
		const auto& uact = app->uca_mgr.actions[i];
		if (!term_dir.empty() && to_lower(uact.name).find("terminal") != std::string::npos) continue;
		if (is_background) {
			if (!uact.directories) continue;
		} else {
			if (!uca_analyzed) { uca_sel = UcaManager::analyze_selection(filepaths); uca_analyzed = true; }
			if (!app->uca_mgr.matches_analyzed(uact, uca_sel, false)) continue;
		}
		if (!added_uca_sep) {
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
			added_uca_sep = true;
		}
		GtkWidget* uitem = add_menu_item(menu, uact.name.c_str(), nullptr, nullptr, uact.icon.empty() ? nullptr : uact.icon.c_str());
		auto* udata = new std::pair<UcaAction, std::vector<std::string>>(uact, filepaths);
		g_signal_connect_data(
			uitem,
			"activate",
			G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* p = static_cast<std::pair<UcaAction, std::vector<std::string>>*>(d);
				UcaManager::execute_action(p->first, p->second);
			})),
			udata,
			[](gpointer d, GClosure*) { delete static_cast<std::pair<UcaAction, std::vector<std::string>>*>(d); },
			static_cast<GConnectFlags>(0)
		);
	}
	app->thunarx_host.append_menu_items(menu, GTK_WINDOW(app->window), filepaths, is_background, show_mi);

	gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

	if (is_background && app->desktop_mode) {
		if (g_win7_desk) {
			GtkWidget* lock_it = gtk_check_menu_item_new_with_label("Lock Icon Positions");
			gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(lock_it), g_win7_desk->lock_icons);
			g_signal_connect(lock_it, "toggled", G_CALLBACK(+[](GtkCheckMenuItem* ci, gpointer) {
				if (!g_win7_desk) return;
				g_win7_desk->lock_icons = gtk_check_menu_item_get_active(ci);
				g_win7_desk->show_osd(g_win7_desk->lock_icons ? "Desktop Icons Locked" : "Desktop Icons Unlocked");
			}), nullptr);
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), lock_it);
			add_menu_item(menu, "Auto-Align Icons to Grid", G_CALLBACK(+[](GtkMenuItem*, gpointer) {
				if (!g_win7_desk) return;
				g_win7_desk->reposition_all_widgets();
				g_win7_desk->save_coords();
				g_win7_desk->show_osd("Desktop Icons Aligned to Grid");
			}), nullptr, "view-grid-symbolic");
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		}
		add_menu_item(menu, tr("Desktop Properties..."), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			auto* wp = new std::pair<AppState*, GtkWidget*>(m->app, m->app ? m->app->window : nullptr);
			if (wp->second) g_object_add_weak_pointer(G_OBJECT(wp->second), reinterpret_cast<gpointer*>(&wp->second));
			g_idle_add(+[](gpointer ptr) -> gboolean {
				std::unique_ptr<std::pair<AppState*, GtkWidget*>> h(static_cast<std::pair<AppState*, GtkWidget*>*>(ptr));
				if (h->second) {
					g_object_remove_weak_pointer(G_OBJECT(h->second), reinterpret_cast<gpointer*>(&h->second));
					if (h->first && h->first->window == h->second) show_desktop_properties_dialog(h->first);
				}
				return G_SOURCE_REMOVE;
			}, wp);
		})), act, "preferences-desktop-wallpaper-symbolic");
	} else {
		add_menu_item(menu, "Properties...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_multi_properties_dialog(m->app, m->paths);
		})), act, "document-properties-symbolic");
	}

	gtk_widget_show_all(menu);
	safe_popup_menu_at_pointer(menu, event);
}

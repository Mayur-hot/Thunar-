#include <filesystem>
#include <string>
#include <vector>
#include <gtk/gtk.h>
#include "app_state.hpp"

GtkWidget* add_menu_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data, const char* icon_name = nullptr);
bool should_show_menu_icons();
bool is_supported_image(const std::string& ext);
std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);
bool is_executable_or_script(const std::string& path, bool* out_is_script = nullptr);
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
void show_rename_dialog(AppState* app, const std::string& filepath);
void create_folder_and_rename(AppState* app);
void perform_delete_paths(AppState* app, const std::vector<std::string>& paths, bool permanent);
std::string get_undo_menu_label(AppState* app);
void perform_undo(AppState* app);
void show_select_by_pattern_dialog(AppState* app);
void show_filter_by_pattern_dialog(AppState* app);
void clear_pattern_filter(AppState* app);
void set_active_view_mode(AppState* app, const std::string& mode);
void show_multi_properties_dialog(AppState* app, const std::vector<std::string>& paths);
void app_open_bulk_rename(AppState* app, const std::vector<std::string>& paths);

namespace fs = std::filesystem;

std::string to_lower(std::string s);
std::string shell_quote_arg(const std::string& arg);
void app_refresh_active_dir(AppState* app);

bool is_archive_file(const std::string& path) {
	std::string low = to_lower(fs::path(path).filename().string());
	const char* exts[] = {".zip", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.bz2", ".tbz2", ".7z", ".rar"};
	for (const char* ext : exts) {
		std::string e(ext);
		if (low.size() > e.size() && low.compare(low.size() - e.size(), e.size(), e) == 0) return true;
	}
	return false;
}

void create_symlinks_for_paths(AppState* app, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	std::error_code ec;
	for (const auto& fp : paths) {
		fs::path src(fp);
		if (fs::symlink_status(src, ec).type() == fs::file_type::not_found) continue;
		fs::path dir = src.parent_path();
		std::string base = "Link to " + src.filename().string();
		fs::path dst = dir / base;
		int idx = 2;
		while (idx < 10000) {
			ec.clear();
			auto dst_st = fs::symlink_status(dst, ec);
			if (dst_st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) break;
			if (ec && ec != std::errc::no_such_file_or_directory) break;
			dst = dir / (base + " (" + std::to_string(idx++) + ")");
		}
		ec.clear();
		if (fs::is_directory(src, ec)) fs::create_directory_symlink(src, dst, ec);
		else fs::create_symlink(src, dst, ec);
	}
	app_refresh_active_dir(app);
}

void extract_archive_win(GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx, const std::string& archive_path, const std::string& target_dir) {
	(void)parent;
	std::string low = to_lower(fs::path(archive_path).filename().string());
	std::string q_arc = shell_quote_arg(archive_path);
	std::string q_dir = shell_quote_arg(target_dir);
	std::string cmd;

	if (low.size() > 4 && low.substr(low.size() - 4) == ".zip") {
		cmd = "unzip -o " + q_arc + " -d " + q_dir;
	} else if (low.size() > 3 && low.substr(low.size() - 3) == ".7z") {
		cmd = "7z x -y -o" + q_dir + " " + q_arc;
	} else if (low.size() > 4 && low.substr(low.size() - 4) == ".rar") {
		cmd = "unrar x -o+ " + q_arc + " " + q_dir + "/";
	} else {
		cmd = "tar -xf " + q_arc + " -C " + q_dir;
	}

	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	if (g_spawn_async(target_dir.c_str(), argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr)) {
		gtk_statusbar_pop(statusbar, status_ctx);
		gtk_statusbar_push(statusbar, status_ctx,
			("Extracting " + fs::path(archive_path).filename().string() + "...").c_str());
	}
}

void show_extract_to_dialog_win(GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx, const std::string& archive_path) {
	GtkWidget* dlg = gtk_file_chooser_dialog_new("Extract Archive To", parent,
		GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Cancel", GTK_RESPONSE_CANCEL, "_Extract", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), fs::path(archive_path).parent_path().c_str());
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		gchar* folder = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
		if (folder) {
			extract_archive_win(parent, statusbar, status_ctx, archive_path, folder);
			g_free(folder);
		}
	}
	gtk_widget_destroy(dlg);
}

void show_compress_dialog_win(GtkWindow* parent, GtkStatusbar* statusbar, guint status_ctx, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Compress Selected Items", parent,
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Compress", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(hbox), 12);

	GtkWidget* name_entry = gtk_entry_new();
	std::string default_stem = (paths.size() == 1) ? fs::path(paths[0]).stem().string() : "archive";
	gtk_entry_set_text(GTK_ENTRY(name_entry), default_stem.c_str());
	gtk_entry_set_activates_default(GTK_ENTRY(name_entry), TRUE);

	GtkWidget* fmt_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".zip");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.gz");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".tar.xz");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fmt_combo), ".7z");
	gtk_combo_box_set_active(GTK_COMBO_BOX(fmt_combo), 0);

	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_box_pack_start(GTK_BOX(hbox), gtk_label_new("Archive Name:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), name_entry, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(hbox), fmt_combo, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(content), hbox);
	gtk_widget_show_all(dlg);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string stem = gtk_entry_get_text(GTK_ENTRY(name_entry));
		gchar* ext_raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(fmt_combo));
		std::string ext = ext_raw ? ext_raw : ".zip";
		if (ext_raw) g_free(ext_raw);

		if (!stem.empty()) {
			fs::path parent_dir = fs::path(paths[0]).parent_path();
			std::string out_archive = (parent_dir / (stem + ext)).string();
			std::string q_out = shell_quote_arg(out_archive);
			std::string rel_items;
			for (const auto& p_item : paths) {
				rel_items += " " + shell_quote_arg(fs::path(p_item).filename().string());
			}
			std::string cmd;
			if (ext == ".zip") cmd = "zip -r " + q_out + rel_items;
			else if (ext == ".tar.gz") cmd = "tar -czf " + q_out + rel_items;
			else if (ext == ".tar.xz") cmd = "tar -cJf " + q_out + rel_items;
			else cmd = "7z a " + q_out + rel_items;

			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
			if (g_spawn_async(parent_dir.c_str(), argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr)) {
				gtk_statusbar_pop(statusbar, status_ctx);
				gtk_statusbar_push(statusbar, status_ctx,
					("Compressing to " + stem + ext + "...").c_str());
			}
		}
	}
	gtk_widget_destroy(dlg);
}


void show_context_menu(AppState* app, GdkEventButton* event, const std::vector<std::string>& filepaths, bool is_background) {
	if (filepaths.empty()) return;
	GtkWidget* menu = gtk_menu_new();
	g_object_ref_sink(menu);
	g_signal_connect(menu, "deactivate", G_CALLBACK(+[](GtkMenuShell* m, gpointer) {
		g_idle_add(+[](gpointer ptr) -> gboolean {
			g_object_unref(ptr);
			return G_SOURCE_REMOVE;
		}, m);
	}), nullptr);
	auto* act = new MenuActionData{app, filepaths};
	g_object_set_data_full(G_OBJECT(menu), "act_data", act, [](gpointer d) { delete static_cast<MenuActionData*>(d); });
	bool multi = (filepaths.size() > 1);
	TabContext* cur_tab = get_active_tab(app);
	bool in_trash = (cur_tab && cur_tab->current_path == "trash:///");

	if (in_trash) {
		if (!is_background) {
			add_menu_item(menu, "Restore from Trash", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				restore_trash_items(m->app, m->paths);
			})), act, "edit-undo-symbolic");
		}
		add_menu_item(menu, "Empty Trash", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			empty_trash_bin(m->app);
		})), act, "user-trash-symbolic");
		gtk_widget_show_all(menu);
		gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent*)event);
		return;
	}

	if (!is_background) {
		std::error_code ec;
		bool is_single_dir = (!multi && fs::is_directory(filepaths[0], ec));
		bool is_sh = false;
		bool is_single_exec = (!multi && !is_single_dir && is_executable_or_script(filepaths[0], &is_sh));

		if (is_single_exec) {
			add_menu_item(menu, "Execute", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				execute_local_program(m->paths[0]);
			})), act, "system-run-symbolic");
			if (is_sh) {
				std::string ed_lbl = get_default_app_label_for_file(filepaths[0]);
				add_menu_item(menu, ed_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* m = static_cast<MenuActionData*>(d);
					gchar* uri = g_filename_to_uri(m->paths[0].c_str(), nullptr, nullptr);
					if (uri) { g_app_info_launch_default_for_uri(uri, nullptr, nullptr); g_free(uri); }
				})), act, "document-open-symbolic");
			}
		} else {
			std::string open_lbl = multi
				? ("Open " + std::to_string(filepaths.size()) + " Items")
				: (is_single_dir ? "Open" : get_default_app_label_for_file(filepaths[0]));
			add_menu_item(menu, open_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				TabContext* tab = get_active_tab(m->app);
				std::error_code lec;
				if (m->paths.size() == 1 && fs::is_directory(m->paths[0], lec) && tab) {
					navigate_to(m->app, tab, m->paths[0]);
				} else {
					for (const auto& fp : m->paths) {
						if (fs::is_directory(fp, lec)) create_new_tab(m->app, fp);
						else launch_local_file_uri(fp);
					}
				}
			})), act, "document-open-symbolic");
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
			if (!fs::is_directory(fp)) { any_file = true; break; }
		}
		if (any_file) {
			add_menu_item(menu, "Open With...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				show_open_with_dialog(GTK_WINDOW(m->app->window), m->paths);
			})), act, "application-x-executable-symbolic");
		}

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

		add_menu_item(menu, "Cut", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			m->app->clipboard_paths = m->paths;
			m->app->clipboard_is_cut = true;
		})), act, "edit-cut-symbolic");

		add_menu_item(menu, "Copy", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			m->app->clipboard_paths = m->paths;
			m->app->clipboard_is_cut = false;
		})), act, "edit-copy-symbolic");

		add_menu_item(menu, "Make Link (Ctrl+M)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			create_symlinks_for_paths(m->app, m->paths);
		})), act, "insert-link-symbolic");

		if (!app->sendto_mgr.items.empty()) {
			GtkWidget* sendto_sub = gtk_menu_new();
			GtkWidget* sendto_root = add_menu_item(menu, "Send To", nullptr, nullptr, "document-send-symbolic");
			gtk_menu_item_set_submenu(GTK_MENU_ITEM(sendto_root), sendto_sub);

			struct SendToClickData { AppState* app; SendToTarget target; std::vector<std::string> paths; };
			for (const auto& st_item : app->sendto_mgr.items) {
				GtkWidget* sitem = add_menu_item(sendto_sub, st_item.name.c_str(), nullptr, nullptr,
					st_item.icon.empty() ? nullptr : st_item.icon.c_str());
				auto* sdata = new SendToClickData{app, st_item, filepaths};
				g_signal_connect_data(sitem, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
					auto* sd = static_cast<SendToClickData*>(d);
					SendToManager::execute_target(
						GTK_WINDOW(sd->app->window),
						sd->target,
						sd->paths,
						[sd](const std::vector<std::string>& srcs, const std::string& dest) {
							sd->app->transfer_mgr.enqueue(GTK_WINDOW(sd->app->window), srcs, dest, false);
						},
						[sd](const std::string& msg) {
							gtk_statusbar_pop(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx);
							gtk_statusbar_push(GTK_STATUSBAR(sd->app->statusbar), sd->app->status_ctx, msg.c_str());
						}
					);
				})), sdata, [](gpointer d, GClosure*) { delete static_cast<SendToClickData*>(d); }, static_cast<GConnectFlags>(0));
			}
		}

		if (!multi && is_archive_file(filepaths[0])) {
			add_menu_item(menu, "Extract Here", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				extract_archive_win(GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths[0], fs::path(m->paths[0]).parent_path().string());
			})), act, "package-x-generic-symbolic");
			add_menu_item(menu, "Extract To...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				show_extract_to_dialog_win(GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths[0]);
			})), act, "folder-open-symbolic");
		}
		add_menu_item(menu, "Compress...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_compress_dialog_win(GTK_WINDOW(m->app->window), GTK_STATUSBAR(m->app->statusbar), m->app->status_ctx, m->paths);
		})), act, "package-x-generic-symbolic");

		std::string ren_lbl = multi ? ("Bulk Rename (" + std::to_string(filepaths.size()) + " items)...") : "Rename...";
		add_menu_item(menu, ren_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			if (m->paths.size() == 1) {
				show_rename_dialog(m->app, m->paths[0]);
			} else {
				app_open_bulk_rename(m->app, m->paths);
			}
		})), act, "document-edit-symbolic");

		std::string trash_lbl = multi ? ("Move " + std::to_string(filepaths.size()) + " Items to Trash") : "Move to Trash";
		add_menu_item(menu, trash_lbl.c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			perform_delete_paths(m->app, m->paths, false);
		})), act, "user-trash-symbolic");

		if (app->config.show_delete_in_context_menu) {
			add_menu_item(menu, "Delete Permanently (Shift+Del)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				perform_delete_paths(m->app, m->paths, true);
			})), act, "edit-delete-symbolic");
		}

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

		std::string ext = to_lower(fs::path(filepaths[0]).extension().string());
		if (!multi && is_supported_image(ext)) {
			add_menu_item(menu, "Set as Wallpaper (XFCE)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				auto* m = static_cast<MenuActionData*>(d);
				set_xfce_wallpaper(m->paths[0]);
			})), act, "preferences-desktop-wallpaper-symbolic");
		}
	} else {
		add_menu_item(menu, "Create Folder... (Ctrl+Shift+N)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			create_folder_and_rename(m->app);
		})), act, "folder-new-symbolic");

		add_menu_item(menu, "Add Folder to Bookmarks (Ctrl+D)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			TabContext* tab = get_active_tab(m->app);
			if (tab && m->app->bookmark_mgr.add_bookmark(tab->current_path)) {
				refresh_sidebar(m->app);
				sync_sidebar_selection(m->app, tab->current_path);
			}
		})), act, "bookmark-new-symbolic");

		GtkWidget* paste_item = add_menu_item(menu, "Paste", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			do_paste(m->app);
		})), act, "edit-paste-symbolic");
		gtk_widget_set_sensitive(paste_item, !app->clipboard_paths.empty());

		GtkWidget* undo_item = add_menu_item(menu, get_undo_menu_label(app).c_str(), G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			perform_undo(m->app);
		})), act, "edit-undo-symbolic");
		gtk_widget_set_sensitive(undo_item, !app->undo_stack.empty());

		add_menu_item(menu, "Select by Pattern... (Ctrl+S)", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_select_by_pattern_dialog(m->app);
		})), act, "edit-select-all-symbolic");

		add_menu_item(menu, "Filter by Pattern...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			show_filter_by_pattern_dialog(m->app);
		})), act, "edit-find-symbolic");

		GtkWidget* clr_item = add_menu_item(menu, "Clear Filter", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			auto* m = static_cast<MenuActionData*>(d);
			clear_pattern_filter(m->app);
		})), act, "edit-clear-symbolic");
		gtk_widget_set_sensitive(clr_item, !app->pattern_filter.empty());

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

		GtkWidget* view_sub = gtk_menu_new();
		GtkWidget* view_root = gtk_menu_item_new_with_label("View Settings");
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

		gtk_menu_shell_append(GTK_MENU_SHELL(menu), view_root);
	}

	bool show_mi = should_show_menu_icons();
	bool added_uca_sep = false;
	for (size_t i = 0; i < app->uca_mgr.actions.size(); ++i) {
		const auto& uact = app->uca_mgr.actions[i];
		if (!app->uca_mgr.matches_selection(uact, filepaths, is_background)) continue;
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

	add_menu_item(menu, "Properties...", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
		auto* m = static_cast<MenuActionData*>(d);
		show_multi_properties_dialog(m->app, m->paths);
	})), act, "document-properties-symbolic");

	gtk_widget_show_all(menu);
	gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent*)event);
}

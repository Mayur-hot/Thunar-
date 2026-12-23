#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <algorithm>

namespace fs = std::filesystem;

struct BookmarkEntry {
	std::string label;
	std::string path;
};

class BookmarkManager {
public:
	std::vector<BookmarkEntry> bookmarks;
	std::vector<std::string> extra_lines;

	static fs::path get_bookmarks_file() {
		return fs::path(g_get_user_config_dir()) / "gtk-3.0/bookmarks";
	}

	static std::string normalize_path(std::string p) {
		while (p.size() > 1 && p.back() == '/') p.pop_back();
		return p;
	}

	void load() {
		bookmarks.clear();
		extra_lines.clear();
		fs::path bm_file = get_bookmarks_file();
		std::error_code ec;
		if (!fs::exists(bm_file, ec)) return;

		std::ifstream in(bm_file);
		std::string line;
		while (std::getline(in, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			if (line.empty()) continue;

			size_t sp = line.find(' ');
			std::string uri = (sp == std::string::npos) ? line : line.substr(0, sp);
			std::string custom_lbl = (sp == std::string::npos) ? "" : line.substr(sp + 1);

			if (uri.rfind("app://", 0) == 0) {
				std::string lbl = custom_lbl.empty() ? uri.substr(6) : custom_lbl;
				bookmarks.push_back({lbl, uri});
				continue;
			}
			if (uri.rfind("file://", 0) != 0) { extra_lines.push_back(line); continue; }
			gchar* local_p = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
			if (!local_p) { extra_lines.push_back(line); continue; }
			std::string path_str = normalize_path(local_p);
			g_free(local_p);

			if (custom_lbl.empty()) {
				custom_lbl = fs::path(path_str).filename().string();
				if (custom_lbl.empty()) custom_lbl = "/";
			}
			bookmarks.push_back({custom_lbl, path_str});
		}
	}

	void save() const {
		std::ostringstream out;
		for (const auto& b : bookmarks) {
			if (b.path.rfind("app://", 0) == 0) {
				out << b.path << (b.label.empty() ? "" : (" " + b.label)) << "\n";
				continue;
			}
			gchar* uri = g_filename_to_uri(b.path.c_str(), nullptr, nullptr);
			if (!uri) continue;
			std::string default_lbl = fs::path(b.path).filename().string();
			if (default_lbl.empty()) default_lbl = "/";
			out << uri;
			if (!b.label.empty() && b.label != default_lbl) out << " " << b.label;
			out << "\n";
			g_free(uri);
		}
		for (const auto& raw : extra_lines) out << raw << "\n";
		atomic_write_file(get_bookmarks_file(), out.str());
	}

	bool add_app_bookmark(const std::string& label, const std::string& cmd) {
		load();
		if (cmd.empty()) return false;
		std::string uri = "app://" + cmd;
		for (const auto& b : bookmarks) if (b.path == uri) return false;
		bookmarks.push_back({label.empty() ? cmd : label, uri});
		save();
		return true;
	}

	bool add_bookmark(const std::string& raw_path) {
		load();
		std::string path = normalize_path(raw_path);
		if (path.empty() || path == "trash:///" || path == "computer:///") return false;
		std::error_code ec;
		if (!fs::is_directory(path, ec)) return false;
		for (const auto& b : bookmarks) if (b.path == path) return false;

		std::string lbl = fs::path(path).filename().string();
		if (lbl.empty()) lbl = "/";
		bookmarks.push_back({lbl, path});
		save();
		return true;
	}

	bool remove_bookmark(const std::string& raw_path) {
		load();
		std::string path = normalize_path(raw_path);
		auto it = std::remove_if(bookmarks.begin(), bookmarks.end(), [&](const BookmarkEntry& b) {
			return b.path == path;
		});
		if (it == bookmarks.end()) return false;
		bookmarks.erase(it, bookmarks.end());
		save();
		return true;
	}
};

inline void show_open_with_dialog(GtkWindow* parent, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	GFile* gf = (paths[0].find("://") != std::string::npos)
		? g_file_new_for_uri(paths[0].c_str())
		: g_file_new_for_path(paths[0].c_str());
	GtkWidget* dlg = gtk_app_chooser_dialog_new(parent, GTK_DIALOG_MODAL, gf);
	gtk_window_set_title(GTK_WINDOW(dlg), "Open With");
	std::string heading = (paths.size() == 1)
		? ("Select an application to open \"" + fs::path(paths[0]).filename().string() + "\"")
		: ("Select an application to open " + std::to_string(paths.size()) + " selected items");
	gtk_app_chooser_dialog_set_heading(GTK_APP_CHOOSER_DIALOG(dlg), heading.c_str());

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
		GAppInfo* app_info = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(dlg));
		if (app_info) {
			GError* err = nullptr;
			gboolean ok = FALSE;
			if (g_app_info_supports_files(app_info) || !g_app_info_supports_uris(app_info)) {
				GList* file_list = nullptr;
				for (const auto& p : paths) {
					GFile* item_gf = (p.find("://") != std::string::npos) ? g_file_new_for_uri(p.c_str()) : g_file_new_for_path(p.c_str());
					file_list = g_list_prepend(file_list, item_gf);
				}
				file_list = g_list_reverse(file_list);
				ok = g_app_info_launch(app_info, file_list, nullptr, &err);
				g_list_free_full(file_list, g_object_unref);
			} else {
				GList* uri_list = nullptr;
				for (const auto& p : paths) {
					gchar* u = g_filename_to_uri(p.c_str(), nullptr, nullptr);
					if (u) uri_list = g_list_prepend(uri_list, u);
				}
				uri_list = g_list_reverse(uri_list);
				ok = g_app_info_launch_uris(app_info, uri_list, nullptr, &err);
				g_list_free_full(uri_list, g_free);
			}
			if (!ok) {
				GtkWidget* msg = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Failed to launch application: %s", err ? err->message : "Unknown error");
				gtk_dialog_run(GTK_DIALOG(msg));
				gtk_widget_destroy(msg);
				if (err) g_error_free(err);
			}
			g_object_unref(app_info);
		}
	}

	gtk_widget_destroy(dlg);
	g_object_unref(gf);
}

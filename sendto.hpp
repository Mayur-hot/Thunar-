#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <functional>
#include <cstdlib>

namespace fs = std::filesystem;

struct SendToTarget {
	std::string name;
	std::string icon;
	std::string kind;   // "desktop_link", "bluetooth", "mail", "folder", "command"
	std::string target; // folder path or shell command template (%F / %f)
};

class SendToManager {
public:
	std::vector<SendToTarget> items;

	static std::vector<SendToTarget> get_defaults() {
		return {
			{"Desktop (Create Link)", "user-desktop-symbolic", "desktop_link", ""},
			{"Bluetooth Device", "bluetooth-symbolic", "bluetooth", ""},
			{"Mail Recipient", "mail-send-symbolic", "mail", ""}
		};
	}

	fs::path get_conf_path() const {
		return fs::path(g_get_user_config_dir()) / "thunar-cpp/sendto.conf";
	}

	static std::string sanitize_field(std::string s) {
		for (char& c : s) {
			if (c == '\t' || c == '\r' || c == '\n') c = ' ';
		}
		return s;
	}

	void load() {
		items.clear();
		fs::path p = get_conf_path();
		std::error_code ec;
		if (!fs::exists(p, ec)) {
			items = get_defaults();
			save();
			return;
		}
		std::ifstream f(p);
		std::string line;
		while (std::getline(f, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			if (line.empty() || line[0] == '#') continue;
			std::vector<std::string> parts;
			std::stringstream ss(line);
			std::string tok;
			while (std::getline(ss, tok, '\t')) parts.push_back(tok);
			if (parts.size() >= 3) {
				SendToTarget t;
				t.name = parts[0];
				t.icon = parts[1];
				t.kind = parts[2];
				t.target = (parts.size() >= 4) ? parts[3] : "";
				if (!t.name.empty()) items.push_back(std::move(t));
			}
		}
	}

	void save() const {
		fs::path p = get_conf_path();
		std::error_code ec;
		fs::create_directories(p.parent_path(), ec);
		std::ofstream out(p);
		out << "# Thunar++ Send To targets (name\\ticon\\tkind\\ttarget)\n";
		for (const auto& it : items) {
			out << sanitize_field(it.name) << "\t"
			    << sanitize_field(it.icon) << "\t"
			    << sanitize_field(it.kind) << "\t"
			    << sanitize_field(it.target) << "\n";
		}
	}

	void reset_defaults() {
		items = get_defaults();
		save();
	}

	static std::string shell_quote(const std::string& s) {
		gchar* q = g_shell_quote(s.c_str());
		std::string out = q ? q : s;
		g_free(q);
		return out;
	}

	static void execute_target(
		GtkWindow* parent,
		const SendToTarget& item,
		const std::vector<std::string>& paths,
		const std::function<void(const std::vector<std::string>&, const std::string&)>& copy_to_folder_cb,
		const std::function<void(const std::string&)>& status_cb
	) {
		if (paths.empty()) return;
		std::error_code ec;

		if (item.kind == "desktop_link") {
			const char* xdg_desk = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
			const char* home = std::getenv("HOME");
			fs::path desk = xdg_desk ? fs::path(xdg_desk) : (fs::path(home ? home : "/tmp") / "Desktop");
			fs::create_directories(desk, ec);
			size_t created = 0;
			for (const auto& fp : paths) {
				ec.clear();
				fs::path src(fp);
				auto st = fs::symlink_status(src, ec);
				if (ec || st.type() == fs::file_type::not_found) continue;
				std::string base = "Link to " + src.filename().string();
				fs::path dst = desk / base;
				int idx = 2;
				bool slot_ok = false;
				while (idx < 10000) {
					ec.clear();
					auto dst_st = fs::symlink_status(dst, ec);
					if (dst_st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
						ec.clear(); slot_ok = true; break;
					}
					if (ec && ec != std::errc::no_such_file_or_directory) break;
					dst = desk / (base + " (" + std::to_string(idx++) + ")");
				}
				if (!slot_ok) continue;
				ec.clear();
				bool is_dir = fs::is_directory(src, ec);
				ec.clear();
				if (is_dir) fs::create_directory_symlink(src, dst, ec);
				else fs::create_symlink(src, dst, ec);
				if (!ec) created++;
			}
			if (status_cb) status_cb("Created " + std::to_string(created) + " link(s) on Desktop");
			return;
		}

		if (item.kind == "bluetooth") {
			std::string all_f;
			for (size_t i = 0; i < paths.size(); ++i) {
				if (i > 0) all_f += " ";
				all_f += shell_quote(paths[i]);
			}
			std::string cmd = "if command -v blueman-sendto >/dev/null 2>&1; then blueman-sendto " + all_f +
				"; elif command -v bluetooth-sendto >/dev/null 2>&1; then bluetooth-sendto " + all_f +
				"; else exit 127; fi";
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
			if (g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr)) {
				if (status_cb) status_cb("Sending " + std::to_string(paths.size()) + " item(s) via Bluetooth...");
			}
			return;
		}

		if (item.kind == "mail") {
			std::string args;
			for (const auto& fp : paths) {
				args += " --attach " + shell_quote(fp);
			}
			std::string cmd = "xdg-email" + args;
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
			if (g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr)) {
				if (status_cb) status_cb("Opening mail composer with " + std::to_string(paths.size()) + " attachment(s)...");
			}
			return;
		}

		if (item.kind == "folder" && !item.target.empty()) {
			if (!fs::exists(item.target, ec) || !fs::is_directory(item.target, ec)) {
				GtkWidget* md = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Send To destination folder does not exist:\n%s", item.target.c_str());
				gtk_dialog_run(GTK_DIALOG(md));
				gtk_widget_destroy(md);
				return;
			}
			if (copy_to_folder_cb) copy_to_folder_cb(paths, item.target);
			return;
		}

		if (item.kind == "command" && !item.target.empty()) {
			std::string cmd = item.target;
			std::string first_f = shell_quote(paths[0]);
			std::string all_F;
			all_F.reserve(paths.size() * 64);
			for (size_t i = 0; i < paths.size(); ++i) {
				if (i > 0) all_F += " ";
				all_F += shell_quote(paths[i]);
			}
			std::string expanded;
			expanded.reserve(cmd.size() + all_F.size());
			bool replaced = false;
			for (size_t i = 0; i < cmd.size(); ++i) {
				if (cmd[i] == '%' && i + 1 < cmd.size()) {
					char next = cmd[i + 1];
					if (next == 'F') { expanded += all_F; replaced = true; ++i; continue; }
					if (next == 'f') { expanded += first_f; replaced = true; ++i; continue; }
					if (next == '%') { expanded += '%'; ++i; continue; }
				}
				expanded += cmd[i];
			}
			if (!replaced) expanded += " " + all_F;
			cmd = std::move(expanded);
			std::string work_dir = fs::is_directory(paths[0], ec) ? paths[0] : fs::path(paths[0]).parent_path().string();
			gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
			g_spawn_async(work_dir.empty() ? nullptr : work_dir.c_str(), argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
		}
	}
};

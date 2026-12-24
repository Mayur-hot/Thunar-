#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <charconv>
#include <unordered_set>
#include <unordered_map>
#include <fnmatch.h>
#include <functional>
#include <cstdlib>
#include "thunarx_host.hpp"
#include "sendto.hpp"

namespace fs = std::filesystem;

struct UcaAction {
	std::string icon;
	std::string name;
	std::string unique_id;
	std::string command;
	std::string description;
	std::string patterns = "*";
	bool directories = false;
	bool audio_files = false;
	bool image_files = false;
	bool other_files = false;
	bool text_files = false;
	bool video_files = false;
	size_t range_min = 0;
	size_t range_max = 0;
};

class UcaManager {
public:
	std::vector<UcaAction> actions;

	static std::string xml_decode(const std::string& s) {
		std::string out;
		out.reserve(s.size());
		for (size_t i = 0; i < s.size(); ++i) {
			if (s[i] == '&') {
				if (s.compare(i, 4, "&lt;") == 0) { out += '<'; i += 3; continue; }
				if (s.compare(i, 4, "&gt;") == 0) { out += '>'; i += 3; continue; }
				if (s.compare(i, 6, "&quot;") == 0) { out += '"'; i += 5; continue; }
				if (s.compare(i, 6, "&apos;") == 0) { out += '\''; i += 5; continue; }
				if (s.compare(i, 5, "&amp;") == 0) { out += '&'; i += 4; continue; }
			}
			out += s[i];
		}
		return out;
	}

	static std::string xml_encode(std::string s) {
		auto rep = [&](const std::string& from, const std::string& to) {
			size_t pos = 0;
			while ((pos = s.find(from, pos)) != std::string::npos) {
				s.replace(pos, from.length(), to);
				pos += to.length();
			}
		};
		rep("&", "&amp;");
		rep("<", "&lt;");
		rep(">", "&gt;");
		rep("\"", "&quot;");
		rep("'", "&apos;");
		return s;
	}

	static std::string extract_tag(const std::string& block, const std::string& tag) {
		std::string open_t = "<" + tag + ">";
		std::string close_t = "</" + tag + ">";
		size_t p1 = block.find(open_t);
		if (p1 == std::string::npos) return "";
		p1 += open_t.length();
		size_t p2 = block.find(close_t, p1);
		if (p2 == std::string::npos) return "";
		return xml_decode(block.substr(p1, p2 - p1));
	}

	fs::path get_user_uca_path() const {
		const char* home = std::getenv("HOME");
		return fs::path(home ? home : "/tmp") / ".config/Thunar/uca.xml";
	}

	void load() {
		actions.clear();
		std::error_code ec;
		fs::path up = get_user_uca_path();
		if (!fs::is_regular_file(up, ec) || fs::file_size(up, ec) > (2ULL << 20)) up = "/etc/xdg/Thunar/uca.xml";
		if (!fs::is_regular_file(up, ec) || fs::file_size(up, ec) > (2ULL << 20)) return;
		std::ifstream f(up);
		if (!f) return;
		std::stringstream buf;
		buf << f.rdbuf();
		std::string xml = buf.str();

		size_t pos = 0;
		while ((pos = xml.find("<action>", pos)) != std::string::npos) {
			size_t end_pos = xml.find("</action>", pos);
			if (end_pos == std::string::npos) break;
			std::string blk = xml.substr(pos, end_pos - pos);

			UcaAction a;
			a.icon = extract_tag(blk, "icon");
			a.name = extract_tag(blk, "name");
			a.unique_id = extract_tag(blk, "unique-id");
			a.command = extract_tag(blk, "command");
			a.description = extract_tag(blk, "description");
			std::string pat = extract_tag(blk, "patterns");
			a.patterns = pat.empty() ? "*" : pat;
			auto has_flag = [&](const char* t) {
				std::string a = std::string("<") + t + "/>";
				std::string b = std::string("<") + t + " />";
				return blk.find(a) != std::string::npos || blk.find(b) != std::string::npos;
			};
			a.directories = has_flag("directories");
			a.audio_files = has_flag("audio-files");
			a.image_files = has_flag("image-files");
			a.other_files = has_flag("other-files");
			a.text_files = has_flag("text-files");
			a.video_files = has_flag("video-files");
			if (size_t rp = blk.find("<range "); rp != std::string::npos) {
				size_t re = blk.find('>', rp);
				std::string rtag = (re != std::string::npos) ? blk.substr(rp, re - rp) : "";
				auto parse_attr = [&](const char* k) -> size_t {
					std::string attr_key = std::string(k) + "=\"";
					size_t p = rtag.find(attr_key);
					if (p == std::string::npos) return 0;
					p += attr_key.size();
					size_t q = rtag.find('"', p);
					size_t out_v = 0; if (q != std::string::npos) std::from_chars(rtag.data() + p, rtag.data() + q, out_v); return out_v;
				};
				a.range_min = parse_attr("min");
				a.range_max = parse_attr("max");
			}

			if (!a.name.empty() && !a.command.empty()) actions.push_back(a);
			pos = end_pos + 9;
		}
	}

	void save() const {
		fs::path path = get_user_uca_path();
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		fs::path tmp = path.string() + ".tmp." + std::to_string(g_get_monotonic_time());
		std::ofstream out(tmp);
		if (!out) return;
		out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n";
		for (const auto& a : actions) {
			out << "<action>\n";
			out << "\t<icon>" << xml_encode(a.icon) << "</icon>\n";
			out << "\t<name>" << xml_encode(a.name) << "</name>\n";
			if (!a.unique_id.empty()) out << "\t<unique-id>" << xml_encode(a.unique_id) << "</unique-id>\n";
			out << "\t<command>" << xml_encode(a.command) << "</command>\n";
			out << "\t<description>" << xml_encode(a.description) << "</description>\n";
			out << "\t<patterns>" << xml_encode(a.patterns.empty() ? "*" : a.patterns) << "</patterns>\n";
			if (a.directories) out << "\t<directories/>\n";
			if (a.audio_files) out << "\t<audio-files/>\n";
			if (a.image_files) out << "\t<image-files/>\n";
			if (a.other_files) out << "\t<other-files/>\n";
			if (a.text_files) out << "\t<text-files/>\n";
			if (a.video_files) out << "\t<video-files/>\n";
			if (a.range_min > 0 || a.range_max > 0) {
				out << "\t<range";
				if (a.range_min > 0) out << " min=\"" << a.range_min << "\"";
				if (a.range_max > 0) out << " max=\"" << a.range_max << "\"";
				out << "/>\n";
			}
			out << "</action>\n";
		}
		out << "</actions>\n";
		out.close();
		fs::rename(tmp, path, ec);
		if (ec) fs::remove(tmp, ec);
	}

	static bool match_patterns(const std::string& filename, const std::string& patterns_str) {
		std::stringstream ss(patterns_str);
		std::string token;
		while (std::getline(ss, token, ';')) {
			size_t b = token.find_first_not_of(" \t");
			if (b == std::string::npos) continue;
			size_t e = token.find_last_not_of(" \t");
			token = token.substr(b, e - b + 1);
			if (fnmatch(token.c_str(), filename.c_str(), FNM_CASEFOLD) == 0) return true;
		}
		return false;
	}

	struct SelectionEntry {
		std::string filename;
		std::string mime;
		bool is_dir = false;
	};

	static std::vector<SelectionEntry> analyze_selection(const std::vector<std::string>& paths) {
		std::vector<SelectionEntry> out;
		out.reserve(paths.size());
		std::error_code ec;
		std::unordered_map<std::string, std::string> ext_mime_cache;
		for (const auto& fp : paths) {
			fs::path p(fp);
			std::string fn = p.filename().string();
			bool is_d = fs::is_directory(p, ec);
			std::string mime;
			if (!is_d) {
				std::string ext_key = p.extension().string();
				if (ext_key.empty()) ext_key = fn;
				auto mit = ext_mime_cache.find(ext_key);
				if (mit != ext_mime_cache.end()) {
					mime = mit->second;
				} else {
					gboolean uncertain = FALSE;
					gchar* ctype = g_content_type_guess(fn.c_str(), nullptr, 0, &uncertain);
					if (ctype) {
						gchar* m = g_content_type_get_mime_type(ctype);
						if (m) { mime = m; g_free(m); }
						g_free(ctype);
					}
					ext_mime_cache.emplace(std::move(ext_key), mime);
				}
			}
			out.push_back({std::move(fn), std::move(mime), is_d});
		}
		return out;
	}

	bool matches_analyzed(const UcaAction& act, const std::vector<SelectionEntry>& entries, bool is_background) const {
		if (entries.empty()) return false;
		if (is_background) return act.directories;
		if (act.range_min > 0 && entries.size() < act.range_min) return false;
		if (act.range_max > 0 && entries.size() > act.range_max) return false;

		for (const auto& item : entries) {
			if (!match_patterns(item.filename, act.patterns)) return false;
			if (item.is_dir) {
				if (!act.directories) return false;
			} else {
				const std::string& mime = item.mime;
				bool ok = false;
				if (mime.rfind("image/", 0) == 0 && act.image_files) ok = true;
				else if (mime.rfind("audio/", 0) == 0 && act.audio_files) ok = true;
				else if (mime.rfind("video/", 0) == 0 && act.video_files) ok = true;
				else if ((mime.rfind("text/", 0) == 0 || mime == "application/json" || mime == "application/xml" || mime == "application/x-shellscript") && act.text_files) ok = true;
				else if (act.other_files) ok = true;
				if (!ok) return false;
			}
		}
		return true;
	}

	static void execute_action(const UcaAction& act, const std::vector<std::string>& paths) {
		if (paths.empty()) return;
		std::error_code ec;
		std::string cmd = act.command;

		std::string first_f = shell_quote_arg(paths[0]);
		std::string first_n = shell_quote_arg(fs::path(paths[0]).filename().string());
		std::string first_d = shell_quote_arg(fs::is_directory(paths[0], ec) ? paths[0] : fs::path(paths[0]).parent_path().string());

		std::string all_F, all_N, all_D;
		all_F.reserve(paths.size() * 64);
		all_N.reserve(paths.size() * 24);
		all_D.reserve(paths.size() * 48);
		for (size_t i = 0; i < paths.size(); ++i) {
			if (i > 0) { all_F += " "; all_N += " "; all_D += " "; }
			all_F += shell_quote_arg(paths[i]);
			all_N += shell_quote_arg(fs::path(paths[i]).filename().string());
			all_D += shell_quote_arg(fs::is_directory(paths[i], ec) ? paths[i] : fs::path(paths[i]).parent_path().string());
		}

		std::string expanded;
		expanded.reserve(cmd.size() + all_F.size());
		for (size_t i = 0; i < cmd.size(); ++i) {
			if (cmd[i] == '%' && i + 1 < cmd.size()) {
				char next = cmd[i + 1];
				if (next == 'F') { expanded += all_F; ++i; continue; }
				if (next == 'f') { expanded += first_f; ++i; continue; }
				if (next == 'N') { expanded += all_N; ++i; continue; }
				if (next == 'n') { expanded += first_n; ++i; continue; }
				if (next == 'D') { expanded += all_D; ++i; continue; }
				if (next == 'd') { expanded += first_d; ++i; continue; }
				if (next == '%') { expanded += '%'; ++i; continue; }
			}
			expanded += cmd[i];
		}
		cmd = std::move(expanded);

		std::string work_dir = fs::is_directory(paths[0], ec) ? paths[0] : fs::path(paths[0]).parent_path().string();
		if (cmd.find("exo-open") != std::string::npos && cmd.find("TerminalEmulator") != std::string::npos && !has_program_in_path("exo-open")) {
			std::string sh_exec = "exec ${SHELL:-/bin/sh}";
			std::string cd_cmd = work_dir.empty() ? sh_exec : ("cd " + shell_quote_arg(work_dir) + " && " + sh_exec);
			cmd = build_terminal_exec_cmd(cd_cmd, false);
		} else if (cmd.rfind("xfce4-terminal", 0) == 0) {
			if (has_program_in_path("xfce4-terminal")) {
				std::string tbase = detect_default_terminal_cmd();
				const std::string ds_flag = " --disable-server";
				size_t dsp = cmd.find(ds_flag);
				if (dsp != std::string::npos) cmd.erase(dsp, ds_flag.size());
				cmd.replace(0, 14, tbase);
				if (!work_dir.empty() && cmd.find("--working-directory=") != std::string::npos && !fs::is_directory(paths[0], ec)) {
					size_t wp = cmd.find("--working-directory=");
					cmd.replace(wp, std::string::npos, "--working-directory=" + shell_quote_arg(work_dir));
				}
			} else {
				bool hold = (cmd.find(" -H") != std::string::npos || cmd.find("--hold") != std::string::npos);
				std::string inner_cmd = "exec ${SHELL:-/bin/sh}";
				size_t ep = cmd.find(" -e ");
				size_t xp = cmd.find(" -x ");
				if (ep != std::string::npos) inner_cmd = cmd.substr(ep + 4);
				else if (xp != std::string::npos) inner_cmd = cmd.substr(xp + 4);
				std::string cd_cmd = work_dir.empty() ? inner_cmd : ("cd " + shell_quote_arg(work_dir) + " && " + inner_cmd);
				cmd = build_terminal_exec_cmd(cd_cmd, hold);
			}
		}
		gchar** argv = nullptr;
		if (g_shell_parse_argv(cmd.c_str(), nullptr, &argv, nullptr)) {
			g_spawn_async(work_dir.c_str(), argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
			g_strfreev(argv);
		}
	}
};

class PluginConfigManager {
public:
	std::unordered_set<std::string> disabled_plugins;

	fs::path get_conf_path() const {
		const char* home = std::getenv("HOME");
		return fs::path(home ? home : "/tmp") / ".config/thunar-cpp/disabled_plugins.txt";
	}

	void load() {
		disabled_plugins.clear();
		fs::path p = get_conf_path();
		if (!g_file_test(p.c_str(), G_FILE_TEST_EXISTS)) return;
		std::ifstream f(p);
		std::string line;
		while (std::getline(f, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			if (!line.empty()) disabled_plugins.insert(line);
		}
	}

	void save() const {
		std::ostringstream out;
		for (const auto& name : disabled_plugins) out << name << "\n";
		atomic_write_file(get_conf_path(), out.str());
	}

};

struct SettingsDialogCtx {
	ThunarxHost* host;
	PluginConfigManager* pcfg;
	UcaManager* uca;
	SendToManager* sendto;
	GtkListStore* uca_store;
	GtkWidget* uca_tree;
	GtkListStore* sendto_store;
	GtkWidget* sendto_tree;
	GtkWindow* parent_win;
};

static void refresh_uca_store(SettingsDialogCtx* ctx) {
	gtk_list_store_clear(ctx->uca_store);
	for (size_t i = 0; i < ctx->uca->actions.size(); ++i) {
		const auto& a = ctx->uca->actions[i];
		GtkTreeIter iter;
		gtk_list_store_append(ctx->uca_store, &iter);
		gtk_list_store_set(ctx->uca_store, &iter,
			0, a.name.c_str(),
			1, a.command.c_str(),
			2, a.patterns.c_str(),
			3, static_cast<int>(i),
			-1);
	}
}

static void show_uca_edit_dialog(SettingsDialogCtx* ctx, int edit_idx) {
	bool is_edit = (edit_idx >= 0 && edit_idx < static_cast<int>(ctx->uca->actions.size()));
	UcaAction cur = is_edit ? ctx->uca->actions[edit_idx] : UcaAction{};
	if (!is_edit) {
		cur.icon = "utilities-terminal";
		cur.patterns = "*";
		cur.directories = true;
	}

	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		is_edit ? "Edit Custom Action (uca.xml)" : "Add Custom Action (uca.xml)",
		ctx->parent_win,
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));

	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

	GtkWidget* e_name = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_name), cur.name.c_str());
	gtk_widget_set_size_request(e_name, 300, -1);

	GtkWidget* e_desc = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_desc), cur.description.c_str());

	GtkWidget* e_icon = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_icon), cur.icon.c_str());

	GtkWidget* e_cmd = gtk_entry_new();
	std::string uca_ph = "e.g. " + detect_default_terminal_cmd() + " --working-directory=%f";
	gtk_entry_set_placeholder_text(GTK_ENTRY(e_cmd), uca_ph.c_str());
	gtk_entry_set_text(GTK_ENTRY(e_cmd), cur.command.c_str());

	GtkWidget* e_pat = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_pat), cur.patterns.empty() ? "*" : cur.patterns.c_str());

	GtkWidget* chk_dir = gtk_check_button_new_with_label("Directories");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_dir), cur.directories);
	GtkWidget* chk_txt = gtk_check_button_new_with_label("Text Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_txt), cur.text_files);
	GtkWidget* chk_img = gtk_check_button_new_with_label("Image Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_img), cur.image_files);
	GtkWidget* chk_aud = gtk_check_button_new_with_label("Audio Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_aud), cur.audio_files);
	GtkWidget* chk_vid = gtk_check_button_new_with_label("Video Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_vid), cur.video_files);
	GtkWidget* chk_oth = gtk_check_button_new_with_label("Other Files");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_oth), cur.other_files);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Name:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_name, 1, 0, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Description:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_desc, 1, 1, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Icon:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_icon, 1, 2, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Command:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_cmd, 1, 3, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("File Pattern:"), 0, 4, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_pat, 1, 4, 2, 1);

	gtk_grid_attach(GTK_GRID(grid), chk_dir, 0, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), chk_txt, 1, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), chk_img, 2, 5, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), chk_aud, 0, 6, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), chk_vid, 1, 6, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), chk_oth, 2, 6, 1, 1);

	gtk_box_pack_start(GTK_BOX(content), grid, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);

	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		UcaAction a = cur;
		a.name = gtk_entry_get_text(GTK_ENTRY(e_name));
		a.description = gtk_entry_get_text(GTK_ENTRY(e_desc));
		a.icon = gtk_entry_get_text(GTK_ENTRY(e_icon));
		a.command = gtk_entry_get_text(GTK_ENTRY(e_cmd));
		a.patterns = gtk_entry_get_text(GTK_ENTRY(e_pat));
		if (a.patterns.empty()) a.patterns = "*";
		if (a.unique_id.empty()) a.unique_id = std::to_string(g_get_real_time());
		a.directories = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_dir));
		a.text_files = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_txt));
		a.image_files = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_img));
		a.audio_files = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_aud));
		a.video_files = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_vid));
		a.other_files = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_oth));

		if (!a.name.empty() && !a.command.empty()) {
			if (is_edit) ctx->uca->actions[edit_idx] = std::move(a);
			else ctx->uca->actions.push_back(std::move(a));
			ctx->uca->save();
			refresh_uca_store(ctx);
		}
	}
	gtk_widget_destroy(dlg);
}

static void on_add_uca_clicked(GtkButton*, gpointer d) {
	show_uca_edit_dialog(static_cast<SettingsDialogCtx*>(d), -1);
}

static void on_edit_uca_clicked(GtkButton*, gpointer d) {
	auto* ctx = static_cast<SettingsDialogCtx*>(d);
	GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(ctx->uca_tree));
	GtkTreeIter iter;
	GtkTreeModel* model = nullptr;
	if (gtk_tree_selection_get_selected(sel, &model, &iter)) {
		int idx = -1;
		gtk_tree_model_get(model, &iter, 3, &idx, -1);
		show_uca_edit_dialog(ctx, idx);
	}
}

static void on_del_uca_clicked(GtkButton*, gpointer d) {
	auto* ctx = static_cast<SettingsDialogCtx*>(d);
	GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(ctx->uca_tree));
	GtkTreeIter iter;
	GtkTreeModel* model = nullptr;
	if (gtk_tree_selection_get_selected(sel, &model, &iter)) {
		int idx = -1;
		gtk_tree_model_get(model, &iter, 3, &idx, -1);
		if (idx >= 0 && idx < static_cast<int>(ctx->uca->actions.size())) {
			ctx->uca->actions.erase(ctx->uca->actions.begin() + idx);
			ctx->uca->save();
			refresh_uca_store(ctx);
		}
	}
}

static bool is_desktop_launcher_installed() {
	const char* home = std::getenv("HOME");
	if (!home) return false;
	std::error_code ec;
	return fs::exists(fs::path(home) / ".local/share/applications/thunar-cpp.desktop", ec);
}

static bool is_xfce_default_file_manager() {
	const char* home = std::getenv("HOME");
	if (!home) return false;
	std::error_code ec;
	fs::path helpers = fs::path(home) / ".config/xfce4/helpers.rc";
	if (fs::exists(helpers, ec)) {
		std::ifstream in(helpers);
		std::string line;
		while (std::getline(in, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
			if (line == "FileManager=thunar-cpp") return true;
		}
	}
	return false;
}

static bool is_xfce_default_desktop() {
	const char* home = std::getenv("HOME");
	if (!home) return false;
	std::error_code ec;
	return fs::exists(fs::path(home) / ".config/autostart/thunar-cpp-desktop.desktop", ec);
}

static void uninstall_desktop_launcher() {
	const char* home = std::getenv("HOME");
	if (!home) return;
	std::error_code ec;
	fs::path apps_dir = fs::path(home) / ".local/share/applications";
	fs::remove(apps_dir / "thunar-cpp.desktop", ec);
	fs::remove(fs::path(home) / ".local/share/xfce4/helpers/thunar-cpp.desktop", ec);
	std::string apps_str = apps_dir.string();
	gchar* upd_argv[] = { const_cast<gchar*>("update-desktop-database"), const_cast<gchar*>(apps_str.c_str()), nullptr };
	g_spawn_async(nullptr, upd_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);
}

static bool install_desktop_launcher() {
	const char* home = std::getenv("HOME");
	if (!home) return false;

	std::string exe = get_self_exe_path();
	std::string exec_cmd = (exe.find(' ') != std::string::npos) ? ("\"" + exe + "\"") : exe;
	std::string bin_name = fs::path(exe).filename().string();

	fs::path apps_dir = fs::path(home) / ".local/share/applications";
	std::error_code ec;
	fs::create_directories(apps_dir, ec);

	fs::path desktop_file = apps_dir / "thunar-cpp.desktop";
	std::ofstream out(desktop_file);
	if (!out) return false;

	out << "[Desktop Entry]\n";
	out << "Version=1.0\n";
	out << "Type=Application\n";
	out << "Name=Thunar++\n";
	out << "GenericName=File Manager\n";
	out << "Comment=Fast C++17 / GTK3 File Manager for XFCE4\n";
	out << "TryExec=" << exe << "\n";
	out << "Exec=" << exec_cmd << " %U\n";
	out << "Icon=system-file-manager\n";
	out << "Terminal=false\n";
	out << "StartupNotify=true\n";
	out << "Categories=XFCE;GTK;System;Core;FileTools;FileManager;\n";
	out << "MimeType=inode/directory;\n";
	out.close();

	// Also install an XFCE4 Preferred Applications helper (.desktop) so XFCE lists Thunar++
	fs::path helpers_dir = fs::path(home) / ".local/share/xfce4/helpers";
	fs::create_directories(helpers_dir, ec);
	fs::path helper_file = helpers_dir / "thunar-cpp.desktop";
	std::ofstream hout(helper_file);
	if (hout) {
		hout << "[Desktop Entry]\n";
		hout << "Version=1.0\n";
		hout << "Icon=system-file-manager\n";
		hout << "Type=X-XFCE-Helper\n";
		hout << "Name=Thunar++\n";
		hout << "StartupNotify=true\n";
		hout << "X-XFCE-Binaries=" << bin_name << ";\n";
		hout << "X-XFCE-Category=FileManager\n";
		hout << "X-XFCE-Commands=" << exec_cmd << ";\n";
		hout << "X-XFCE-CommandsWithParameter=" << exec_cmd << " \"%s\";\n";
		hout.close();
	}

	std::string apps_str = apps_dir.string();
	gchar* upd_argv[] = { const_cast<gchar*>("update-desktop-database"), const_cast<gchar*>(apps_str.c_str()), nullptr };
	g_spawn_async(nullptr, upd_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);
	return true;
}

static std::string escape_bre_pattern(const std::string& s) {
	std::string out;
	out.reserve(s.size() * 2);
	for (char c : s) {
		if (c == '.' || c == '[' || c == ']' || c == '*' || c == '^' || c == '$' || c == '\\') {
			out += '\\';
		}
		out += c;
	}
	return out;
}

static void set_xfce_default_desktop(bool use_cpp) {
	const char* home = std::getenv("HOME");
	if (!home) return;

	std::string exe = get_self_exe_path();
	std::string exec_cmd = (exe.find(' ') != std::string::npos) ? ("\"" + exe + "\"") : exe;
	std::string bre_pat = shell_quote_arg(escape_bre_pattern(exe) + ".*(-d|--desktop)");

	fs::path autostart_dir = fs::path(home) / ".config/autostart";
	std::error_code ec;
	fs::create_directories(autostart_dir, ec);

	fs::path tpp_desk_auto = autostart_dir / "thunar-cpp-desktop.desktop";
	fs::path xfd_mask_auto = autostart_dir / "xfdesktop.desktop";

	if (use_cpp) {
		std::ofstream mask_out(xfd_mask_auto);
		if (mask_out) {
			mask_out << "[Desktop Entry]\n";
			mask_out << "Type=Application\n";
			mask_out << "Name=Desktop\n";
			mask_out << "Hidden=true\n";
		}

		std::ofstream out(tpp_desk_auto);
		if (out) {
			out << "[Desktop Entry]\n";
			out << "Version=1.0\n";
			out << "Type=Application\n";
			out << "Name=Thunar++ Desktop\n";
			out << "Comment=Desktop Icons & Wallpaper Manager\n";
			out << "TryExec=" << exe << "\n";
			out << "Exec=" << exec_cmd << " -d\n";
			out << "Icon=preferences-desktop-wallpaper\n";
			out << "Terminal=false\n";
			out << "OnlyShowIn=XFCE;\n";
			out << "X-XFCE-Autostart-Override=true\n";
		}

		std::string live_cmd = "xfdesktop --quit >/dev/null 2>&1 || pkill -x xfdesktop >/dev/null 2>&1; "
		                       "sleep 0.2; nohup " + exec_cmd + " -d >/dev/null 2>&1 &";
		gchar* sh_argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(live_cmd.c_str()), nullptr };
		g_spawn_async(nullptr, sh_argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	} else {
		fs::remove(tpp_desk_auto, ec);
		fs::remove(xfd_mask_auto, ec);

		std::string rev_cmd = "pkill -f " + bre_pat + " >/dev/null 2>&1; "
		                      "pgrep -x xfdesktop >/dev/null 2>&1 || (xfdesktop >/dev/null 2>&1 &)";
		gchar* sh_argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(rev_cmd.c_str()), nullptr };
		g_spawn_async(nullptr, sh_argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

static void set_xfce_default_file_manager(bool use_cpp) {
	const char* home = std::getenv("HOME");
	if (!home) return;

	std::error_code ec;
	if (use_cpp) {
		install_desktop_launcher();
		gchar* xm_argv[] = { const_cast<gchar*>("xdg-mime"), const_cast<gchar*>("default"), const_cast<gchar*>("thunar-cpp.desktop"), const_cast<gchar*>("inode/directory"), nullptr };
		g_spawn_async(nullptr, xm_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);

		gchar* gio_argv[] = { const_cast<gchar*>("gio"), const_cast<gchar*>("mime"), const_cast<gchar*>("inode/directory"), const_cast<gchar*>("thunar-cpp.desktop"), nullptr };
		g_spawn_async(nullptr, gio_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);

		fs::path xfce_cfg = fs::path(home) / ".config/xfce4";
		fs::create_directories(xfce_cfg, ec);
		fs::path helpers = xfce_cfg / "helpers.rc";

		std::vector<std::string> lines;
		bool found = false;
		if (fs::exists(helpers, ec)) {
			std::ifstream in(helpers);
			std::string line;
			while (std::getline(in, line)) {
				if (line.rfind("FileManager=", 0) == 0) {
					lines.push_back("FileManager=thunar-cpp");
					found = true;
				} else {
					lines.push_back(line);
				}
			}
		}
		if (!found) lines.push_back("FileManager=thunar-cpp");
		std::ofstream out(helpers);
		for (const auto& l : lines) out << l << "\n";
	} else {
		gchar* xm_argv[] = { const_cast<gchar*>("xdg-mime"), const_cast<gchar*>("default"), const_cast<gchar*>("thunar.desktop"), const_cast<gchar*>("inode/directory"), nullptr };
		g_spawn_async(nullptr, xm_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);

		gchar* gio_argv[] = { const_cast<gchar*>("gio"), const_cast<gchar*>("mime"), const_cast<gchar*>("inode/directory"), const_cast<gchar*>("thunar.desktop"), nullptr };
		g_spawn_async(nullptr, gio_argv, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr);

		fs::path helpers = fs::path(home) / ".config/xfce4/helpers.rc";
		if (fs::exists(helpers, ec)) {
			std::vector<std::string> lines;
			std::ifstream in(helpers);
			std::string line;
			while (std::getline(in, line)) {
				if (line.rfind("FileManager=", 0) == 0) lines.push_back("FileManager=Thunar");
				else lines.push_back(line);
			}
			std::ofstream out(helpers);
			for (const auto& l : lines) out << l << "\n";
		}
	}
}

static void refresh_sendto_store(SettingsDialogCtx* ctx) {
	if (!ctx || !ctx->sendto_store || !ctx->sendto) return;
	gtk_list_store_clear(ctx->sendto_store);
	for (size_t i = 0; i < ctx->sendto->items.size(); ++i) {
		const auto& it = ctx->sendto->items[i];
		const char* tlbl = (it.kind == "desktop_link") ? "Desktop Link"
			: ((it.kind == "bookmark") ? "Side Pane Bookmark"
			: ((it.kind == "bluetooth") ? "Bluetooth"
			: ((it.kind == "mail") ? "Mail"
			: ((it.kind == "folder") ? "Folder" : "Command"))));
		std::string dlbl = it.target.empty() ? "(Built-in)" : it.target;
		GtkTreeIter iter;
		gtk_list_store_append(ctx->sendto_store, &iter);
		gtk_list_store_set(ctx->sendto_store, &iter, 0, it.name.c_str(), 1, tlbl, 2, dlbl.c_str(), 3, static_cast<int>(i), -1);
	}
}

static void show_sendto_edit_dialog(SettingsDialogCtx* ctx, int edit_idx) {
	bool is_edit = (edit_idx >= 0 && edit_idx < static_cast<int>(ctx->sendto->items.size()));
	SendToTarget cur = is_edit ? ctx->sendto->items[edit_idx] : SendToTarget{"", "folder-symbolic", "folder", ""};
	GtkWidget* dlg = gtk_dialog_new_with_buttons(is_edit ? "Edit Send To Location" : "Add Send To Location",
		ctx->parent_win, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

	GtkWidget* e_name = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_name), cur.name.c_str());
	gtk_widget_set_size_request(e_name, 280, -1);

	GtkWidget* kind_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Destination Folder (Copy)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Custom Command (%F / %f)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Desktop (Create Link)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Side Pane (Create Bookmark)");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Bluetooth Device");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(kind_combo), "Mail Recipient");
	int k_idx = (cur.kind == "command") ? 1 : (cur.kind == "desktop_link") ? 2 : (cur.kind == "bookmark") ? 3 : (cur.kind == "bluetooth") ? 4 : (cur.kind == "mail") ? 5 : 0;
	gtk_combo_box_set_active(GTK_COMBO_BOX(kind_combo), k_idx);

	GtkWidget* e_target = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_target), cur.target.c_str());
	GtkWidget* browse_btn = gtk_button_new_with_label("Browse...");
	g_signal_connect(browse_btn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer d) {
		GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(btn));
		GtkWindow* win = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr;
		GtkWidget* fc = gtk_file_chooser_dialog_new("Select Folder", win, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
			"_Cancel", GTK_RESPONSE_CANCEL, "_Select", GTK_RESPONSE_ACCEPT, nullptr);
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
			if (fn) { gtk_entry_set_text(GTK_ENTRY(d), fn); g_free(fn); }
		}
		gtk_widget_destroy(fc);
	}), e_target);

	GtkWidget* e_icon = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(e_icon), cur.icon.empty() ? "folder-symbolic" : cur.icon.c_str());
	GtkWidget* tbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_pack_start(GTK_BOX(tbox), e_target, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(tbox), browse_btn, FALSE, FALSE, 0);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Menu Label:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_name, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Action Type:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), kind_combo, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Folder / Command:"), 0, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), tbox, 1, 2, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Icon Name:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), e_icon, 1, 3, 1, 1);

	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		SendToTarget next;
		next.name = gtk_entry_get_text(GTK_ENTRY(e_name));
		next.icon = gtk_entry_get_text(GTK_ENTRY(e_icon));
		next.target = gtk_entry_get_text(GTK_ENTRY(e_target));
		int sk = gtk_combo_box_get_active(GTK_COMBO_BOX(kind_combo));
		next.kind = (sk == 1) ? "command" : (sk == 2) ? "desktop_link" : (sk == 3) ? "bookmark" : (sk == 4) ? "bluetooth" : (sk == 5) ? "mail" : "folder";
		if (next.name.empty() && next.kind == "folder" && !next.target.empty()) next.name = fs::path(next.target).filename().string();
		if (!next.name.empty()) {
			if (is_edit) ctx->sendto->items[edit_idx] = std::move(next);
			else ctx->sendto->items.push_back(std::move(next));
			ctx->sendto->save();
			refresh_sendto_store(ctx);
		}
	}
	gtk_widget_destroy(dlg);
}

inline GtkWidget* build_help_tab_widget() {
	GtkWidget* nb = gtk_notebook_new();
	gtk_container_set_border_width(GTK_CONTAINER(nb), 8);
	GtkListStore* sc = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
	const std::pair<const char*, const char*> keys[] = {
		{"F1", "Open Settings -> Help, Keyboard Shortcuts & About"},
		{"Ctrl+1 / Ctrl+2 / Ctrl+3", "Switch to Icon / Details / Compact List View"},
		{"Ctrl++ / Ctrl+- / Ctrl+0", "Zoom In / Zoom Out / Reset Zoom (or Ctrl + Mouse Wheel)"},
		{"Ctrl+E", "Switch Side Panel between Places and Directory Tree"},
		{"Ctrl+B", "Show or Hide Side Panel"},
		{"Ctrl+P", "Toggle Right-Side File Preview Pane"},
		{"Ctrl+H", "Toggle Hidden Files"},
		{"Ctrl+F / F3", "Toggle Centered Search & Date Filter Bar"},
		{"Ctrl+L", "Toggle Editable Location Bar / Overflow Breadcrumbs (Tab completion)"},
		{"Ctrl+T / Ctrl+W", "New Tab / Close Current Tab (Right-click tab to Pin)"},
		{"Ctrl+Tab / Alt+1..9", "Cycle Tabs Forward/Backward (Ctrl+Shift+Tab) or Jump Directly to Tab 1–9"},
		{"Ctrl+N", "Open New Window"},
		{"F4 / Alt+S", "Toggle Dual-Pane Split View / Switch Active Split Pane"},
		{"F5 / F6", "Copy / Move Selected Items to Opposite Split Pane (or Refresh)"},
		{"Ctrl+Shift+N", "Create New Folder"},
		{"F2", "Rename File (or Bulk Rename when multiple items are selected)"},
		{"Ctrl+S", "Select Items by Wildcard Pattern (e.g. *.jpg, *.zip)"},
		{"Ctrl+Shift+Space", "Toggle Selection Span (<=>) between first and last selected items"},
		{"Ctrl+A", "Select All Items in Active View"},
		{"Ctrl+X / Ctrl+C / Ctrl+V", "Cut / Copy / Paste Items"},
		{"Ctrl+Shift+C", "Copy Selected Full File Path(s) to System Clipboard"},
		{"Ctrl+M", "Create Symbolic Link"},
		{"Ctrl+D", "Add Current Folder to GTK3 Bookmarks"},
		{"Alt+Left / Alt+Right / Alt+Up", "Back / Forward / Parent Directory (also BackSpace & Mouse 8/9)"},
		{"Delete / Shift+Delete", "Move to Trash / Permanently Delete"},
		{"Super+P / XF86Display", "Open Multi-Monitor Display Mode Switcher (PC Screen Only / Duplicate / Extend / Second Screen)"},
		{"Arrow Keys (Desktop Mode)", "Navigate Desktop Grid Icons (Shift extends selection, Enter opens)"},
		{"Type Any Characters", "Type-Ahead Jump-to-File (Esc or 1.2s timeout resets)"}
	};
	for (const auto& kv : keys) {
		GtkTreeIter it; gtk_list_store_append(sc, &it);
		gtk_list_store_set(sc, &it, 0, kv.first, 1, kv.second, -1);
	}
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(sc));
	g_object_unref(sc);
	GtkCellRenderer* rk = gtk_cell_renderer_text_new();
	g_object_set(rk, "weight", PANGO_WEIGHT_BOLD, nullptr);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Shortcut", rk, "text", 0, nullptr);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "Action", gtk_cell_renderer_text_new(), "text", 1, nullptr);
	GtkWidget* sc_w = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc_w), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(sc_w), FALSE);
	gtk_widget_set_margin_bottom(tv, 18);
	gtk_container_add(GTK_CONTAINER(sc_w), tv);
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), sc_w, gtk_label_new("Keyboard Shortcuts"));
	GtkWidget* ft = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(ft), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(ft), FALSE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(ft), GTK_WRAP_WORD);
	gtk_text_view_set_left_margin(GTK_TEXT_VIEW(ft), 12);
	gtk_text_view_set_right_margin(GTK_TEXT_VIEW(ft), 12);
	gtk_text_view_set_top_margin(GTK_TEXT_VIEW(ft), 10);
	gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(ft), 10);
	gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ft)),
		"Thunar++ (thunar-cpp v1.0.44) — Fast C++17 / GTK3 / GIO File & Desktop Manager\n\n"
		"• Views & Viewport-Lazy Thumbnails:\n"
		"  Icon View, Details View (with toggleable Type, Date Created, Permissions & Owner columns), and Compact List View with unified zoom and D-Bus tumblerd thumbnail batching.\n\n"
		"• Windows 7 Drive & NTFS Partition View (-driveview / computer:///):\n"
		"  Displays Linux / alongside Windows-style (C:), (D:) NTFS partitions with used-space progress bars (red at >= 90%), Mount/Unmount actions, and a Cairo used/free pie chart in the Preview Pane.\n\n"
		"• In-Place Archive Browsing & Writable .zip/.tar/.tar.gz (archive://):\n"
		"  Browse .zip, .tar, .tar.gz, .tgz, .tar.xz, .tar.bz2, .tar.zst, .deb (with built-in apt Package Installer), .7z, .rar, .iso, and .squashfs/.sb archives directly inside tabs with breadcrumb navigation, text/image previewing, Copy-to-Extract, and one-click Extract All.\n\n"
		"• Opera/Chromium Titlebar Tabs, Pinning & Dual-Pane Split View:\n"
		"  Titlebar-mixed tabs with horizontal scrolling, drag-to-reorder, middle-click close, file drop with hover-switch, right-click Tab Pinning with startup session restore, and Split View (F4 / Alt+S) with F5 Copy / F6 Move.\n\n"
		"• Side Panel (Places & Lazy Directory Tree):\n"
		"  Switch between Places/Bookmarks/Devices and an expandable Folder Tree (Ctrl+E), toggle visibility (Ctrl+B), or inspect files in the right-side Preview Pane (Ctrl+P).\n\n"
		"• Fast Loading, Search & Pattern Selection:\n"
		"  dir_fd-relative statx + openat MIME sniffing, LRU folder cache (0–50 folders), async recursive search with Modified/Created date filters, Select/Filter by Pattern, and <=> endpoint span selection.\n\n"
		"• System Monitor, Live DiskMon & Live NetMon:\n"
		"  Taskbar System Monitor plugin (CPU, RAM, Disk, and Network throughput + live 4-trace Activity Graph), fanotify Live Disk Activity Monitor (CREATE/WRITE/DELETE/RENAME/READ across overlayfs, squashfs, ext3 & NTFS with CSV export), and Live Network Activity Monitor (per-process TCP/UDP sockets, async reverse DNS, and per-interface RX/TX speeds).\n\n"
		"• Threaded File Operations, Custom Actions & Multi-WM Desktop Session:\n"
		"  128 KB POSIX sequential Copy/Move engine with conflict resolution, Pause/Resume/Cancel, atomic two-phase Bulk Rename, ~/.config/Thunar/uca.xml custom actions, Send To targets, native thunarx-3 .so plugins, Windows 7 Aero themes, and Multi-WM Desktop Session (thunarcpp-xsession with live Openbox / IceWM / Fluxbox switching).", -1);
	GtkWidget* ft_w = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(ft_w), ft);
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), ft_w, gtk_label_new("Features"));
	GtkWidget* ab = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(ab), 24);
	GtkWidget* tl = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(tl), "<span size='xx-large' weight='bold'>Thunar++ (v1.0.44)</span>");
	GtkWidget* sub = gtk_label_new("Lightweight C++17 / GTK3 / GIO File Manager & Desktop Icon Manager for XFCE4");
	gtk_label_set_line_wrap(GTK_LABEL(sub), TRUE);
	GtkWidget* au = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(au), "<b>Author:</b> Mayur-hot");
	GtkWidget* lnk = gtk_link_button_new_with_label("https://github.com", "GitHub Repository: https://github.com");
	gtk_box_pack_start(GTK_BOX(ab), gtk_image_new_from_icon_name("system-file-manager", GTK_ICON_SIZE_DIALOG), FALSE, FALSE, 4);
	gtk_box_pack_start(GTK_BOX(ab), tl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ab), sub, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(ab), au, FALSE, FALSE, 6);
	gtk_box_pack_start(GTK_BOX(ab), lnk, FALSE, FALSE, 0);
	gtk_notebook_append_page(GTK_NOTEBOOK(nb), ab, gtk_label_new("About & Author"));
	return nb;
}


inline void show_plugins_and_uca_dialog(GtkWindow* parent, ThunarxHost* host, PluginConfigManager* pcfg, UcaManager* uca, SendToManager* sendto, ThunarConfig* tcfg = nullptr, std::function<void()> on_cfg_changed = nullptr, bool open_help_tab = false) {
	static GtkWidget* active_settings_dlg = nullptr;
	if (active_settings_dlg && GTK_IS_WINDOW(active_settings_dlg)) {
		if (open_help_tab) {
			if (GtkWidget* nb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(active_settings_dlg), "settings_nb")); GTK_IS_NOTEBOOK(nb))
				gtk_notebook_set_current_page(GTK_NOTEBOOK(nb), gtk_notebook_get_n_pages(GTK_NOTEBOOK(nb)) - 1);
		}
		gtk_window_present(GTK_WINDOW(active_settings_dlg));
		return;
	}
	GtkWidget* dialog = gtk_dialog_new_with_buttons("Thunar++ Settings", parent,
		static_cast<GtkDialogFlags>(0), "_Close", GTK_RESPONSE_CLOSE, nullptr);
	active_settings_dlg = dialog;
	g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (active_settings_dlg == w) active_settings_dlg = nullptr; }), nullptr);
	gtk_window_set_icon_name(GTK_WINDOW(dialog), gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "preferences-system") ? "preferences-system" : "emblem-system");
	gtk_window_set_type_hint(GTK_WINDOW(dialog), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dialog), FALSE);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 640, 460);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	GtkWidget* notebook = gtk_notebook_new();
	g_object_set_data(G_OBJECT(dialog), "settings_nb", notebook);
	gtk_container_set_border_width(GTK_CONTAINER(notebook), 8);
	gtk_box_pack_start(GTK_BOX(content), notebook, TRUE, TRUE, 0);

	if (host && host->is_available()) {
	GtkWidget* plug_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(plug_vbox), 12);
	std::string pdir = detect_thunarx_extensions_dir();
	GtkWidget* info_lbl = gtk_label_new(("Enable or disable Thunarx-3 (.so) extensions in " + pdir + ":").c_str());
	gtk_widget_set_halign(info_lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(plug_vbox), info_lbl, FALSE, FALSE, 0);

	GtkWidget* plug_list = gtk_list_box_new();
	std::error_code ec;
	if (fs::exists(pdir, ec)) {
		for (const auto& entry : fs::directory_iterator(pdir, ec)) {
			if (entry.path().extension() != ".so") continue;
			std::string fname = entry.path().filename().string();
			GtkWidget* chk = gtk_check_button_new_with_label(fname.c_str());
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), (pcfg->disabled_plugins.count(fname) == 0));
			struct PlugToggleData { ThunarxHost* host; PluginConfigManager* pcfg; std::string fname; };
			auto* data = new PlugToggleData{host, pcfg, fname};
			g_signal_connect_data(chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
				auto* p = static_cast<PlugToggleData*>(d);
				bool en = gtk_toggle_button_get_active(b);
				if (en) p->pcfg->disabled_plugins.erase(p->fname);
				else p->pcfg->disabled_plugins.insert(p->fname);
				p->pcfg->save();
				if (p->host) {
					p->host->disabled_set = p->pcfg->disabled_plugins;
					if (en && !p->host->last_dir.empty()) {
						p->host->load_directory(p->host->last_dir, p->pcfg->disabled_plugins);
					}
				}
			})), data, [](gpointer d, GClosure*) { delete static_cast<PlugToggleData*>(d); }, static_cast<GConnectFlags>(0));
			gtk_list_box_insert(GTK_LIST_BOX(plug_list), chk, -1);
		}
	}
	GtkWidget* plug_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(plug_scroll), plug_list);
	gtk_box_pack_start(GTK_BOX(plug_vbox), plug_scroll, TRUE, TRUE, 0);
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), plug_vbox, gtk_label_new("Thunarx Plugins"));
	}

	GtkWidget* uca_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(uca_vbox), 12);

	auto* sctx = new SettingsDialogCtx{host, pcfg, uca, sendto, nullptr, nullptr, nullptr, nullptr, GTK_WINDOW(dialog)};
	g_object_set_data_full(G_OBJECT(dialog), "sctx", sctx, [](gpointer d) { delete static_cast<SettingsDialogCtx*>(d); });
	sctx->uca_store = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
	sctx->uca_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(sctx->uca_store));
	g_object_unref(sctx->uca_store);
	GtkCellRenderer* rend = gtk_cell_renderer_text_new();
	g_object_set(rend, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
	const char* uca_titles[3] = {"Action Name", "Command", "Pattern"};
	const int uca_widths[3] = {170, 270, 100};
	for (int c = 0; c < 3; ++c) {
		GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(uca_titles[c], rend, "text", c, nullptr);
		gtk_tree_view_column_set_resizable(col, TRUE);
		gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
		gtk_tree_view_column_set_fixed_width(col, uca_widths[c]);
		gtk_tree_view_column_set_min_width(col, 60);
		gtk_tree_view_append_column(GTK_TREE_VIEW(sctx->uca_tree), col);
	}
	refresh_uca_store(sctx);

	GtkWidget* uca_scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(uca_scroll), sctx->uca_tree);
	gtk_box_pack_start(GTK_BOX(uca_vbox), uca_scroll, TRUE, TRUE, 0);

	g_signal_connect(sctx->uca_tree, "row-activated", G_CALLBACK(+[](GtkTreeView* tv, GtkTreePath* tp, GtkTreeViewColumn*, gpointer d) {
		auto* ctx = static_cast<SettingsDialogCtx*>(d);
		GtkTreeModel* mdl = gtk_tree_view_get_model(tv);
		GtkTreeIter iter;
		if (gtk_tree_model_get_iter(mdl, &iter, tp)) {
			int idx = -1;
			gtk_tree_model_get(mdl, &iter, 3, &idx, -1);
			show_uca_edit_dialog(ctx, idx);
		}
	}), sctx);

	GtkWidget* btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* add_btn = gtk_button_new_with_label("Add Custom Action...");
	GtkWidget* edit_btn = gtk_button_new_with_label("Edit Selected...");
	GtkWidget* del_btn = gtk_button_new_with_label("Delete Selected");
	g_signal_connect(add_btn, "clicked", G_CALLBACK(on_add_uca_clicked), sctx);
	g_signal_connect(edit_btn, "clicked", G_CALLBACK(on_edit_uca_clicked), sctx);
	g_signal_connect(del_btn, "clicked", G_CALLBACK(on_del_uca_clicked), sctx);
	gtk_box_pack_start(GTK_BOX(btn_box), add_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(btn_box), edit_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(btn_box), del_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(uca_vbox), btn_box, FALSE, FALSE, 0);

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), uca_vbox, gtk_label_new("Custom Actions (uca.xml)"));

	if (sendto) {
		GtkWidget* st_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
		gtk_container_set_border_width(GTK_CONTAINER(st_vbox), 12);
		sctx->sendto_store = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
		sctx->sendto_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(sctx->sendto_store));
		g_object_unref(sctx->sendto_store);
		GtkCellRenderer* sr = gtk_cell_renderer_text_new();
	g_object_set(sr, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
		const char* st_titles[3] = {"Name", "Type", "Destination / Command"};
		const int st_widths[3] = {180, 110, 250};
		for (int c = 0; c < 3; ++c) {
			GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(st_titles[c], sr, "text", c, nullptr);
			gtk_tree_view_column_set_resizable(col, TRUE);
			gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
			gtk_tree_view_column_set_fixed_width(col, st_widths[c]);
			gtk_tree_view_column_set_min_width(col, 60);
			gtk_tree_view_append_column(GTK_TREE_VIEW(sctx->sendto_tree), col);
		}
		refresh_sendto_store(sctx);

		GtkWidget* st_sc = gtk_scrolled_window_new(nullptr, nullptr);
		gtk_container_add(GTK_CONTAINER(st_sc), sctx->sendto_tree);
		gtk_box_pack_start(GTK_BOX(st_vbox), st_sc, TRUE, TRUE, 0);

		GtkWidget* st_btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		GtkWidget* st_add = gtk_button_new_with_label("Add...");
		GtkWidget* st_edit = gtk_button_new_with_label("Edit...");
		GtkWidget* st_del = gtk_button_new_with_label("Remove");
		GtkWidget* st_rst = gtk_button_new_with_label("Reset to Defaults");

		g_signal_connect(st_add, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			show_sendto_edit_dialog(static_cast<SettingsDialogCtx*>(d), -1);
		}), sctx);
		g_signal_connect(st_edit, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* c = static_cast<SettingsDialogCtx*>(d);
			GtkTreeIter it; GtkTreeModel* m = nullptr;
			if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(c->sendto_tree)), &m, &it)) {
				int idx = -1; gtk_tree_model_get(m, &it, 3, &idx, -1); show_sendto_edit_dialog(c, idx);
			}
		}), sctx);
		g_signal_connect(st_del, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* c = static_cast<SettingsDialogCtx*>(d);
			GtkTreeIter it; GtkTreeModel* m = nullptr;
			if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(c->sendto_tree)), &m, &it)) {
				int idx = -1; gtk_tree_model_get(m, &it, 3, &idx, -1);
				if (idx >= 0 && idx < static_cast<int>(c->sendto->items.size())) {
					c->sendto->items.erase(c->sendto->items.begin() + idx); c->sendto->save(); refresh_sendto_store(c);
				}
			}
		}), sctx);
		g_signal_connect(st_rst, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* c = static_cast<SettingsDialogCtx*>(d); c->sendto->reset_defaults(); refresh_sendto_store(c);
		}), sctx);

		gtk_box_pack_start(GTK_BOX(st_btns), st_add, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(st_btns), st_edit, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(st_btns), st_del, FALSE, FALSE, 0);
		gtk_box_pack_end(GTK_BOX(st_btns), st_rst, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(st_vbox), st_btns, FALSE, FALSE, 0);
		gtk_notebook_append_page(GTK_NOTEBOOK(notebook), st_vbox, gtk_label_new("Send To"));
	}

	GtkWidget* desk_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(desk_vbox), 16);

	GtkWidget* desk_lbl = gtk_label_new("Install Thunar++ into your XFCE4 Application Menu and register it as the default file manager for folders (inode/directory) and desktop icons:");
	gtk_label_set_line_wrap(GTK_LABEL(desk_lbl), TRUE);
	gtk_widget_set_halign(desk_lbl, GTK_ALIGN_START);

	GtkWidget* status_lbl = gtk_label_new(("Binary path: " + get_self_exe_path()).c_str());
	gtk_widget_set_halign(status_lbl, GTK_ALIGN_START);
	gtk_label_set_selectable(GTK_LABEL(status_lbl), TRUE);

	GtkWidget* inst_chk = gtk_check_button_new_with_label("Install Application Menu Launcher (.desktop)");
	GtkWidget* def_fm_chk = gtk_check_button_new_with_label("Use Thunar++ as Default XFCE4 File Manager");
	GtkWidget* def_desk_chk = gtk_check_button_new_with_label("Use Thunar++ as Default XFCE4 Desktop (Replace xfdesktop)");

	struct XfceToggleSync {
		GtkWidget* inst;
		GtkWidget* fm;
		GtkWidget* desk;
		GtkLabel* status;
		bool syncing = false;
	};
	auto* xsync = new XfceToggleSync{inst_chk, def_fm_chk, def_desk_chk, GTK_LABEL(status_lbl), true};
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(inst_chk), is_desktop_launcher_installed());
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(def_fm_chk), is_xfce_default_file_manager());
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(def_desk_chk), is_xfce_default_desktop());
	xsync->syncing = false;
	g_object_set_data_full(G_OBJECT(desk_vbox), "xfce_toggle_sync", xsync, [](gpointer d) {
		delete static_cast<XfceToggleSync*>(d);
	});

	g_signal_connect(inst_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* s = static_cast<XfceToggleSync*>(d);
		if (s->syncing) return;
		s->syncing = true;
		bool on = gtk_toggle_button_get_active(b);
		if (on) {
			if (install_desktop_launcher()) {
				gtk_label_set_text(s->status, "Installed ~/.local/share/applications/thunar-cpp.desktop");
			}
		} else {
			if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->fm))) {
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->fm), FALSE);
				set_xfce_default_file_manager(false);
			}
			uninstall_desktop_launcher();
			gtk_label_set_text(s->status, "Removed ~/.local/share/applications/thunar-cpp.desktop");
		}
		s->syncing = false;
	})), xsync);

	g_signal_connect(def_fm_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* s = static_cast<XfceToggleSync*>(d);
		if (s->syncing) return;
		s->syncing = true;
		bool on = gtk_toggle_button_get_active(b);
		set_xfce_default_file_manager(on);
		if (on) {
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->inst), TRUE);
			gtk_label_set_text(s->status, "Thunar++ is now your default XFCE4 file manager!");
		} else {
			gtk_label_set_text(s->status, "Restored official Thunar as default file manager.");
		}
		s->syncing = false;
	})), xsync);

	g_signal_connect(def_desk_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
		auto* s = static_cast<XfceToggleSync*>(d);
		if (s->syncing) return;
		s->syncing = true;
		bool on = gtk_toggle_button_get_active(b);
		set_xfce_default_desktop(on);
		if (on) {
			gtk_label_set_text(s->status, "Thunar++ Desktop is active and set as default for XFCE4 login!");
		} else {
			gtk_label_set_text(s->status, "Restored official xfdesktop as default XFCE4 desktop.");
		}
		s->syncing = false;
	})), xsync);

	gtk_box_pack_start(GTK_BOX(desk_vbox), desk_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(desk_vbox), inst_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(desk_vbox), def_fm_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(desk_vbox), def_desk_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(desk_vbox), status_lbl, FALSE, FALSE, 4);

	if (tcfg) {
		gtk_box_pack_start(GTK_BOX(desk_vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 6);
		GtkWidget* unm_chk = gtk_check_button_new_with_label("Show unmounted volumes and partitions in sidebar");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(unm_chk), tcfg->show_unmounted_volumes);
		auto* cb_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(unm_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->show_unmounted_volumes = gtk_toggle_button_get_active(b);
			ThunarConfig::set_ini_bool("/misc-show-unmounted-volumes", p->first->show_unmounted_volumes);
			if (p->second) p->second();
		})), cb_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(desk_vbox), unm_chk, FALSE, FALSE, 0);

		GtkWidget* hdrv_chk = gtk_check_button_new_with_label("Show hidden drives in Computer view, Desktop & Sidebar");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hdrv_chk), tcfg->show_hidden_drives);
		auto* hd_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(hdrv_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->show_hidden_drives = gtk_toggle_button_get_active(b);
			ThunarConfig::set_ini_bool("/misc-show-hidden-drives", p->first->show_hidden_drives);
			if (p->second) p->second();
		})), hd_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(desk_vbox), hdrv_chk, FALSE, FALSE, 0);

		GtkWidget* sess_chk = gtk_check_button_new_with_label("Restore previous open tabs on startup");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sess_chk), tcfg->restore_session_tabs);
		auto* sess_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(sess_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->restore_session_tabs = gtk_toggle_button_get_active(b);
			ThunarConfig::set_ini_bool("/misc-restore-session-tabs", p->first->restore_session_tabs);
			if (p->second) p->second();
		})), sess_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(desk_vbox), sess_chk, FALSE, FALSE, 0);

		GtkWidget* last_tab_chk = gtk_check_button_new_with_label("Close Thunar++ when closing the last tab (Ctrl+W)");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(last_tab_chk), tcfg->close_window_on_last_tab);
		auto* lt_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(last_tab_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->close_window_on_last_tab = gtk_toggle_button_get_active(b);
			ThunarConfig::set_ini_bool("/misc-close-window-on-last-tab", p->first->close_window_on_last_tab);
			if (p->second) p->second();
		})), lt_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(desk_vbox), last_tab_chk, FALSE, FALSE, 0);
		GtkWidget* del_ctx_chk = gtk_check_button_new_with_label("Show \"Delete Permanently\" in right-click menu");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(del_ctx_chk), tcfg->show_delete_in_context_menu);
		auto* dc_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(del_ctx_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->show_delete_in_context_menu = gtk_toggle_button_get_active(b);
			ThunarConfig::set_ini_bool("/misc-show-delete-in-context-menu", p->first->show_delete_in_context_menu);
			if (p->second) p->second();
		})), dc_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(desk_vbox), del_ctx_chk, FALSE, FALSE, 0);

		GtkWidget* cache_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		GtkWidget* cache_lbl = gtk_label_new("Cached folder history limit (0 = off, max 50):");
		gtk_widget_set_halign(cache_lbl, GTK_ALIGN_START);
		GtkWidget* cache_spin = gtk_spin_button_new_with_range(0, 50, 1);
		gtk_spin_button_set_value(GTK_SPIN_BUTTON(cache_spin), tcfg->dir_cache_max);
		auto* cache_pair = new std::pair<ThunarConfig*, std::function<void()>>(tcfg, on_cfg_changed);
		g_signal_connect_data(cache_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer d) {
			auto* p = static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d);
			p->first->dir_cache_max = gtk_spin_button_get_value_as_int(sb);
			ThunarConfig::set_ini_int("/misc-dir-cache-max", p->first->dir_cache_max);
			if (p->second) p->second();
		})), cache_pair, [](gpointer d, GClosure*) { delete static_cast<std::pair<ThunarConfig*, std::function<void()>>*>(d); }, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(cache_hbox), cache_lbl, TRUE, TRUE, 0);
		gtk_box_pack_start(GTK_BOX(cache_hbox), cache_spin, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(desk_vbox), cache_hbox, FALSE, FALSE, 0);


	}

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), desk_vbox, gtk_label_new("XFCE4 Integration"));

	if (tcfg) {
		GtkWidget* dbg_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
		gtk_container_set_border_width(GTK_CONTAINER(dbg_vbox), 16);

		GtkWidget* dbg_info = gtk_label_new("Simulate slower disk/network transfer speeds to test the File Operations progress bar, ETA, Pause/Resume, and Cancel controls:");
		gtk_label_set_line_wrap(GTK_LABEL(dbg_info), TRUE);
		gtk_widget_set_halign(dbg_info, GTK_ALIGN_START);

		GtkWidget* dbg_chk = gtk_check_button_new_with_label("Enable simulated copy speed limit (Debug)");
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dbg_chk), tcfg->debug_copy_throttle);

		GtkWidget* spd_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		GtkWidget* spd_lbl = gtk_label_new("Max copy speed (1 KB/s to 1024 KB/s [1 MB/s]):");
		gtk_widget_set_halign(spd_lbl, GTK_ALIGN_START);
		GtkWidget* spd_spin = gtk_spin_button_new_with_range(1, 1024, 1);
		gtk_spin_button_set_value(GTK_SPIN_BUTTON(spd_spin), tcfg->debug_copy_kbps);
		gtk_widget_set_sensitive(spd_hbox, tcfg->debug_copy_throttle);

		struct DbgSyncCtx { ThunarConfig* cfg; GtkWidget* row; std::function<void()> cb; };
		auto* dctx1 = new DbgSyncCtx{tcfg, spd_hbox, on_cfg_changed};
		g_signal_connect_data(dbg_chk, "toggled", G_CALLBACK((+[](GtkToggleButton* b, gpointer d) {
			auto* c = static_cast<DbgSyncCtx*>(d);
			c->cfg->debug_copy_throttle = gtk_toggle_button_get_active(b);
			gtk_widget_set_sensitive(c->row, c->cfg->debug_copy_throttle);
			ThunarConfig::set_ini_bool("/misc-debug-copy-throttle", c->cfg->debug_copy_throttle);
			if (c->cb) c->cb();
		})), dctx1, [](gpointer d, GClosure*) { delete static_cast<DbgSyncCtx*>(d); }, static_cast<GConnectFlags>(0));

		auto* dctx2 = new DbgSyncCtx{tcfg, spd_hbox, on_cfg_changed};
		g_signal_connect_data(spd_spin, "value-changed", G_CALLBACK((+[](GtkSpinButton* sb, gpointer d) {
			auto* c = static_cast<DbgSyncCtx*>(d);
			c->cfg->debug_copy_kbps = gtk_spin_button_get_value_as_int(sb);
			ThunarConfig::set_ini_int("/misc-debug-copy-kbps", c->cfg->debug_copy_kbps);
			if (c->cb) c->cb();
		})), dctx2, [](gpointer d, GClosure*) { delete static_cast<DbgSyncCtx*>(d); }, static_cast<GConnectFlags>(0));

		gtk_box_pack_start(GTK_BOX(spd_hbox), spd_lbl, TRUE, TRUE, 0);
		gtk_box_pack_start(GTK_BOX(spd_hbox), spd_spin, FALSE, FALSE, 0);

		gtk_box_pack_start(GTK_BOX(dbg_vbox), dbg_info, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(dbg_vbox), dbg_chk, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(dbg_vbox), spd_hbox, FALSE, FALSE, 0);
		gtk_notebook_append_page(GTK_NOTEBOOK(notebook), dbg_vbox, gtk_label_new("Debug"));
	}

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_help_tab_widget(), gtk_label_new("Help"));
	gtk_widget_show_all(dialog);
	if (open_help_tab) gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook)) - 1);
	g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	gtk_window_present(GTK_WINDOW(dialog));
}

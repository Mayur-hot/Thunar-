#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <vector>
#include <string>
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <unistd.h>
#include "thunarx_host.hpp"

namespace fs = std::filesystem;

struct BulkRenameCtx {
	std::vector<std::string> paths;
	ThunarxHost* host;
	std::vector<ThunarxRenamer*> active_renamers;
	GtkNotebook* notebook;
	GtkListStore* preview_store;
	GtkWidget* search_entry;
	GtkWidget* replace_entry;
	GtkWidget* prefix_entry;
	GtkWidget* suffix_entry;
	GtkWidget* num_check;
	GtkWidget* start_spin;
	GtkWidget* pad_spin;
	GtkWidget* case_combo;
	GtkWidget* scope_combo;
};

static std::string apply_case_mode(const std::string& str, int mode) {
	if (mode == 0) return str;
	std::string out = str;
	if (mode == 1) {
		std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
	} else if (mode == 2) {
		std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::toupper(c); });
	} else if (mode == 3) {
		bool cap = true;
		for (size_t i = 0; i < out.size(); ++i) {
			unsigned char c = static_cast<unsigned char>(out[i]);
			if (std::isspace(c) || c == '_' || c == '-' || c == '.') {
				cap = true;
			} else if (cap) {
				out[i] = static_cast<char>(std::toupper(c));
				cap = false;
			} else {
				out[i] = static_cast<char>(std::tolower(c));
			}
		}
	}
	return out;
}

static std::string compute_bulk_new_name(BulkRenameCtx* ctx, const fs::path& p, size_t index) {
	int active_page = gtk_notebook_get_current_page(ctx->notebook);
	if (active_page > 0 && static_cast<size_t>(active_page - 1) < ctx->active_renamers.size()) {
		ThunarxRenamer* ren = ctx->active_renamers[active_page - 1];
		ThunarxFileInfo* fi = cpp_thunarx_file_info_new(p.string());
		std::string orig_full = p.filename().string();
		const auto* api = get_thunarx_api();
		gchar* res = (api && fi) ? api->renamer_process(ren, fi, orig_full.c_str(), static_cast<guint>(index)) : nullptr;
		g_object_unref(fi);
		if (res) {
			std::string s(res);
			g_free(res);
			return s;
		}
	}

	std::string full_name = p.filename().string();
	std::error_code ec;
	bool is_dir = fs::is_directory(p, ec);
	bool is_dotfile = (!is_dir && full_name.size() > 1 && full_name[0] == '.' && full_name.find('.', 1) == std::string::npos);
	std::string stem = (is_dir || is_dotfile) ? full_name : p.stem().string();
	std::string ext = (is_dir || is_dotfile) ? "" : p.extension().string();
	if (!is_dir && !is_dotfile) {
		std::string low_fn = full_name;
		std::transform(low_fn.begin(), low_fn.end(), low_fn.begin(), [](unsigned char c) { return std::tolower(c); });
		for (const char* cext : {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst"}) {
			size_t cl = std::strlen(cext);
			if (low_fn.size() > cl && low_fn.compare(low_fn.size() - cl, cl, cext) == 0) {
				stem = full_name.substr(0, full_name.size() - cl);
				ext = full_name.substr(full_name.size() - cl);
				break;
			}
		}
	}

	std::string find_s = gtk_entry_get_text(GTK_ENTRY(ctx->search_entry));
	std::string repl_s = gtk_entry_get_text(GTK_ENTRY(ctx->replace_entry));
	int scope = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->scope_combo));

	auto do_rep = [&](std::string& target) {
		if (find_s.empty()) return;
		size_t pos = 0;
		while ((pos = target.find(find_s, pos)) != std::string::npos) {
			target.replace(pos, find_s.length(), repl_s);
			pos += repl_s.length();
		}
	};

	if (scope == 0) do_rep(stem);
	else if (scope == 1) do_rep(ext);
	else {
		std::string combined = stem + ext;
		do_rep(combined);
		bool comb_dot = (!is_dir && combined.size() > 1 && combined[0] == '.' && combined.find('.', 1) == std::string::npos);
		if (is_dir || comb_dot) { stem = combined; ext.clear(); }
		else {
			fs::path np(combined);
			stem = np.stem().string();
			ext = np.extension().string();
			std::string clow = combined;
			std::transform(clow.begin(), clow.end(), clow.begin(), [](unsigned char c) { return std::tolower(c); });
			for (const char* cext : {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst"}) {
				size_t cl = std::strlen(cext);
				if (clow.size() > cl && clow.compare(clow.size() - cl, cl, cext) == 0) {
					stem = combined.substr(0, combined.size() - cl);
					ext = combined.substr(combined.size() - cl);
					break;
				}
			}
		}
	}

	std::string pref = gtk_entry_get_text(GTK_ENTRY(ctx->prefix_entry));
	std::string suff = gtk_entry_get_text(GTK_ENTRY(ctx->suffix_entry));
	stem = pref + stem + suff;

	if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ctx->num_check))) {
		int start_num = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->start_spin));
		int pad = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->pad_spin));
		std::ostringstream oss;
		oss << std::setw(pad) << std::setfill('0') << (start_num + static_cast<int>(index));
		stem += "_" + oss.str();
	}

	int case_mode = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->case_combo));
	if (scope == 0) stem = apply_case_mode(stem, case_mode);
	else if (scope == 1) ext = apply_case_mode(ext, case_mode);
	else {
		stem = apply_case_mode(stem, case_mode);
		ext = apply_case_mode(ext, case_mode);
	}

	return stem + ext;
}

static void refresh_bulk_preview(BulkRenameCtx* ctx) {
	gtk_list_store_clear(ctx->preview_store);
	for (size_t i = 0; i < ctx->paths.size(); ++i) {
		fs::path p(ctx->paths[i]);
		std::string orig = p.filename().string();
		std::string next_n = compute_bulk_new_name(ctx, p, i);
		GtkTreeIter iter;
		gtk_list_store_append(ctx->preview_store, &iter);
		gtk_list_store_set(ctx->preview_store, &iter, 0, orig.c_str(), 1, next_n.c_str(), -1);
	}
}

static bool show_bulk_rename_dialog(GtkWindow* parent, const std::vector<std::string>& paths, ThunarxHost* host, std::vector<std::pair<std::string, std::string>>* out_renamed = nullptr) {
	if (paths.empty()) return false;

	GtkWidget* dialog = gtk_dialog_new_with_buttons(
		("Bulk Rename (" + std::to_string(paths.size()) + " items)").c_str(),
		parent,
		GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL,
		"_Rename Files", GTK_RESPONSE_ACCEPT,
		nullptr
	);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 620, 480);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	auto* ctx = new BulkRenameCtx();
	ctx->paths = paths;
	ctx->host = host;

	GtkWidget* notebook = gtk_notebook_new();
	ctx->notebook = GTK_NOTEBOOK(notebook);
	gtk_container_set_border_width(GTK_CONTAINER(notebook), 8);

	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

	ctx->search_entry = gtk_entry_new();
	ctx->replace_entry = gtk_entry_new();
	ctx->prefix_entry = gtk_entry_new();
	ctx->suffix_entry = gtk_entry_new();
	ctx->num_check = gtk_check_button_new_with_label("Append Sequence Number");
	ctx->start_spin = gtk_spin_button_new_with_range(0, 999999, 1);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(ctx->start_spin), 1);
	ctx->pad_spin = gtk_spin_button_new_with_range(1, 8, 1);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(ctx->pad_spin), 2);

	ctx->case_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->case_combo), "Keep Original Case");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->case_combo), "lowercase");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->case_combo), "UPPERCASE");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->case_combo), "Title Case");
	gtk_combo_box_set_active(GTK_COMBO_BOX(ctx->case_combo), 0);

	ctx->scope_combo = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->scope_combo), "Name only");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->scope_combo), "Extension only");
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->scope_combo), "Name and Extension");
	gtk_combo_box_set_active(GTK_COMBO_BOX(ctx->scope_combo), 0);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Search For:"), 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->search_entry, 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Replace With:"), 2, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->replace_entry, 3, 0, 1, 1);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Prefix:"), 0, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->prefix_entry, 1, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Suffix:"), 2, 1, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->suffix_entry, 3, 1, 1, 1);

	gtk_grid_attach(GTK_GRID(grid), ctx->num_check, 0, 2, 2, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Start / Digits:"), 2, 2, 1, 1);
	GtkWidget* spin_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_box_pack_start(GTK_BOX(spin_box), ctx->start_spin, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(spin_box), ctx->pad_spin, TRUE, TRUE, 0);
	gtk_grid_attach(GTK_GRID(grid), spin_box, 3, 2, 1, 1);

	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Case:"), 0, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->case_combo, 1, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Apply To:"), 2, 3, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), ctx->scope_combo, 3, 3, 1, 1);

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), grid, gtk_label_new("Pattern & Replace"));

	ctx->preview_store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);

	if (host) {
		for (size_t idx = 0; idx < host->renamers.size(); ++idx) {
			if (idx < host->renamer_files.size() && !host->is_so_enabled(host->renamer_files[idx])) continue;
			ThunarxRenamer* ren = host->renamers[idx];
			g_object_ref(ren);
			ctx->active_renamers.push_back(ren);
			const auto* api = get_thunarx_api();
			const gchar* rname = api ? api->renamer_get_name(ren) : nullptr;
			gtk_notebook_append_page(GTK_NOTEBOOK(notebook), GTK_WIDGET(ren), gtk_label_new(rname ? rname : "Plugin Renamer"));
			g_signal_connect_swapped(ren, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
		}
	}
	GtkWidget* tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(ctx->preview_store));
	g_object_unref(ctx->preview_store);
	GtkCellRenderer* rend = gtk_cell_renderer_text_new();
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tree), -1, "Original Name", rend, "text", 0, nullptr);
	gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tree), -1, "New Name (Preview)", rend, "text", 1, nullptr);

	GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(scroll), tree);

	gtk_box_pack_start(GTK_BOX(content), notebook, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(content), scroll, TRUE, TRUE, 6);

	g_signal_connect_swapped(ctx->search_entry, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->replace_entry, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->prefix_entry, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->suffix_entry, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->num_check, "toggled", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->start_spin, "value-changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->pad_spin, "value-changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->case_combo, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect_swapped(ctx->scope_combo, "changed", G_CALLBACK(refresh_bulk_preview), ctx);
	g_signal_connect(notebook, "switch-page", G_CALLBACK(+[](GtkNotebook*, GtkWidget*, guint, gpointer d) {
		refresh_bulk_preview(static_cast<BulkRenameCtx*>(d));
	}), ctx);

	refresh_bulk_preview(ctx);
	gtk_widget_show_all(dialog);

	bool did_rename = false;
	if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
		std::error_code ec;
		struct PendingRen { fs::path orig; fs::path tmp; fs::path final_dst; };
		std::vector<PendingRen> plan;

		std::unordered_set<std::string> orig_set;
		for (const auto& op : ctx->paths) orig_set.insert(fs::path(op).string());
		std::unordered_set<std::string> seen_targets;
		std::string conflict_msg;
		for (size_t i = 0; i < ctx->paths.size(); ++i) {
			fs::path p(ctx->paths[i]);
			std::string new_name = compute_bulk_new_name(ctx, p, i);
			if (new_name.empty() || new_name == "." || new_name == ".." || new_name.find('/') != std::string::npos) continue;
			fs::path final_dst = p.parent_path() / new_name;
			if (!seen_targets.insert(final_dst.string()).second) {
				conflict_msg = "Two or more items resolve to the same filename: " + new_name;
				break;
			}
			if (new_name != p.filename().string() && !orig_set.count(final_dst.string())) {
				ec.clear();
				auto est = fs::symlink_status(final_dst, ec);
				if (est.type() != fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
					std::error_code eq_ec;
					if (!fs::equivalent(p, final_dst, eq_ec)) {
						conflict_msg = "Destination already exists on disk: " + new_name;
						break;
					}
				}
			}
			if (new_name != p.filename().string()) {
				fs::path tmp_p;
				for (unsigned nonce = 0; nonce < 10000; ++nonce) {
					fs::path cand = p.parent_path() / (".tpp_" + std::to_string(getpid()) + "_" + std::to_string(i) + "_" + std::to_string(nonce));
					ec.clear();
					auto st = fs::symlink_status(cand, ec);
					if (st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
						tmp_p = std::move(cand);
						break;
					}
				}
				if (!tmp_p.empty()) plan.push_back({p, std::move(tmp_p), std::move(final_dst)});
			}
		}
		if (!conflict_msg.empty()) {
			plan.clear();
			GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s", conflict_msg.c_str());
			gtk_dialog_run(GTK_DIALOG(md));
			gtk_widget_destroy(md);
		}

		bool phase1_ok = true;
		for (size_t k = 0; k < plan.size(); ++k) {
			ec.clear();
			fs::rename(plan[k].orig, plan[k].tmp, ec);
			if (ec) {
				phase1_ok = false;
				for (size_t r = k; r > 0; --r) {
					ec.clear();
					fs::rename(plan[r - 1].tmp, plan[r - 1].orig, ec);
				}
				plan.clear();
				break;
			}
		}
		if (!phase1_ok) {
			GtkWidget* md = gtk_message_dialog_new(
				GTK_WINDOW(dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
				"Bulk rename aborted; all items were restored.");
			gtk_dialog_run(GTK_DIALOG(md));
			gtk_widget_destroy(md);
		}

		for (auto& item : plan) {
			if (item.tmp.empty()) continue;
			ec.clear();
			auto dst_st = fs::symlink_status(item.final_dst, ec);
			if (dst_st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
				ec.clear();
				fs::rename(item.tmp, item.final_dst, ec);
				if (!ec) { did_rename = true; if (out_renamed) out_renamed->emplace_back(item.orig.string(), item.final_dst.string()); }
				else { ec.clear(); fs::rename(item.tmp, item.orig, ec); }
			} else {
				ec.clear();
				fs::rename(item.tmp, item.orig, ec);
			}
		}
	}

	for (auto* ren : ctx->active_renamers) {
		g_signal_handlers_disconnect_by_data(ren, ctx);
		GtkWidget* par = gtk_widget_get_parent(GTK_WIDGET(ren));
		if (par) gtk_container_remove(GTK_CONTAINER(par), GTK_WIDGET(ren));
		g_object_unref(ren);
	}

	gtk_widget_destroy(dialog);
	delete ctx;
	return did_rename;
}

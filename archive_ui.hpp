#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct ArchiveEntry {
	std::string name;
	std::string inner_path;
	bool is_dir = false;
	uint64_t size = 0;
	uint64_t comp_size = 0;
	time_t mtime = 0;
	uint16_t method = 0;
	uint16_t gp_flag = 0;
	uint32_t lhoff = 0;
};

namespace archive_vfs {

enum class ArcConflictMode { RENAME, OVERWRITE, SKIP };

std::string get_archive_password(const std::string& arc);
void set_archive_password(const std::string& arc, const std::string& pw);
void clear_all_archive_passwords();
bool is_archive_uri(const std::string& p);
std::pair<std::string, std::string> split_archive_uri(const std::string& uri);
std::string sanitize_archive_relpath(const std::string& raw);
std::string make_archive_uri(const std::string& arc_file, const std::string& inner = "");
bool has_cli(const char* bin);
std::string detect_7z_cli();
bool is_browsable_archive(const std::string& path);
bool try_list_cached_folder(const std::string& arc_path, const std::string& inner_dir, std::vector<ArchiveEntry>& out);
std::vector<ArchiveEntry> list_folder_entries(const std::string& arc_path, const std::string& inner_dir);
bool extract_single_entry(const std::string& arc_path, const std::string& inner_target, std::vector<uint8_t>& out_bytes);
std::vector<ArchiveEntry> list_all_entries(const std::string& arc_path);
size_t extract_uris_to_dir(
	const std::vector<std::string>& uris,
	const std::string& dest_dir,
	std::function<bool(size_t done, size_t total, const std::string& cur_name)> on_progress = nullptr,
	ArcConflictMode conflict_mode = ArcConflictMode::RENAME
);
bool is_writable_archive(const std::string& arc_path);
void invalidate_archive_cache(const std::string& arc_path);
bool add_paths_to_archive(const std::string& arc_path, const std::string& inner_dir, const std::vector<std::string>& src_paths);
bool delete_from_archive(const std::string& arc_path, const std::vector<std::string>& inner_targets);

} // namespace archive_vfs
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <algorithm>
#include <unistd.h>
#include "app_state.hpp"
#include "unity_service.hpp"

namespace fs = std::filesystem;

void app_refresh_active_dir(AppState* app);
void show_desktop_osd(AppState* app, const std::string& msg);

inline bool prompt_archive_password_ui(GtkWindow* parent, const std::string& arc_path) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Archive Password Required", parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Unlock", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
	GtkWidget* lbl = gtk_label_new(("Enter password for " + fs::path(arc_path).filename().string() + ":").c_str());
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	GtkWidget* ent = gtk_entry_new();
	gtk_entry_set_visibility(GTK_ENTRY(ent), FALSE);
	gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
	gtk_box_pack_start(GTK_BOX(vb), lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), ent, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb);
	gtk_widget_show_all(dlg);
	bool ok = false;
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string pw = gtk_entry_get_text(GTK_ENTRY(ent));
		if (!pw.empty()) { archive_vfs::set_archive_password(arc_path, pw); ok = true; }
	}
	gtk_widget_destroy(dlg);
	return ok;
}

inline void paste_archive_uris_async(AppState* app, std::vector<std::string> arc_uris, const std::string& dest_dir,
                                     const std::function<void(const std::string&)>& invalidate_cache = nullptr) {
	if (!app || arc_uris.empty() || dest_dir.empty()) return;
	archive_vfs::ArcConflictMode cmode = archive_vfs::ArcConflictMode::RENAME;
	std::error_code cec;
	std::string first_conflict;
	for (const auto& u : arc_uris) {
		auto [af, in_p] = archive_vfs::split_archive_uri(u);
		std::string bn = in_p.empty() ? fs::path(af).stem().string() : fs::path(in_p).filename().string();
		if (fs::symlink_status(fs::path(dest_dir) / bn, cec).type() != fs::file_type::not_found) { first_conflict = bn; break; }
	}
	if (!first_conflict.empty()) {
		GtkWidget* cdlg = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
			"\"%s\" already exists in \"%s\".\nHow would you like to extract conflicting items?",
			first_conflict.c_str(), fs::path(dest_dir).filename().c_str());
		gtk_dialog_add_buttons(GTK_DIALOG(cdlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Skip", 1, "_Keep Both (Rename)", 2, "_Overwrite", 3, nullptr);
		gint resp = gtk_dialog_run(GTK_DIALOG(cdlg));
		gtk_widget_destroy(cdlg);
		if (resp == 3) cmode = archive_vfs::ArcConflictMode::OVERWRITE;
		else if (resp == 2) cmode = archive_vfs::ArcConflictMode::RENAME;
		else if (resp == 1) cmode = archive_vfs::ArcConflictMode::SKIP;
		else return;
	}
	struct ArcProgressState {
		std::atomic<bool> cancel{false}, done{false};
		std::atomic<size_t> cur{0}, total{1}, extracted{0};
		std::mutex mtx;
		std::string cur_name;
	};
	auto st = std::make_shared<ArcProgressState>();
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Extracting from Archive", GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, nullptr);
	gtk_window_set_type_hint(GTK_WINDOW(dlg), GDK_WINDOW_TYPE_HINT_NORMAL);
	gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dlg), FALSE);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 380, 120);
	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);
	GtkWidget* lbl = gtk_label_new("Preparing extraction...");
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
	GtkWidget* pbar = gtk_progress_bar_new();
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(pbar), TRUE);
	gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), pbar, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box);
	gtk_widget_show_all(dlg);
	g_signal_connect(dlg, "response", G_CALLBACK((+[](GtkDialog*, gint, gpointer d) { static_cast<ArcProgressState*>(d)->cancel.store(true); })), st.get());
	g_signal_connect(dlg, "delete-event", G_CALLBACK((+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean { static_cast<ArcProgressState*>(d)->cancel.store(true); return TRUE; })), st.get());
	std::thread([st, cmode, uris = std::move(arc_uris), dest_dir]() {
		size_t n = archive_vfs::extract_uris_to_dir(uris, dest_dir, [&](size_t done, size_t tot, const std::string& name) {
			st->cur.store(done); st->total.store(tot);
			{ std::lock_guard<std::mutex> lk(st->mtx); st->cur_name = name; }
			return !st->cancel.load();
		}, cmode);
		st->extracted.store(n);
		st->done.store(true);
	}).detach();
	struct PollCtx { AppState* app; GtkWidget* win; GtkWidget* dlg; GtkWidget* lbl; GtkWidget* pbar; std::string dest; std::shared_ptr<ArcProgressState> st; uintptr_t xid; std::function<void(const std::string&)> inv; std::vector<std::string> uris; };
	auto* pc = new PollCtx{app, app->window, dlg, lbl, pbar, dest_dir, st, 0, invalidate_cache, arc_uris};
	if (pc->win) g_object_add_weak_pointer(G_OBJECT(pc->win), reinterpret_cast<gpointer*>(&pc->win));
	if (pc->dlg) g_object_add_weak_pointer(G_OBJECT(pc->dlg), reinterpret_cast<gpointer*>(&pc->dlg));
	g_timeout_add_full(G_PRIORITY_DEFAULT, 60, +[](gpointer d) -> gboolean {
		auto* c = static_cast<PollCtx*>(d);
		if (!c->st->done.load()) {
			if (!c->dlg) return G_SOURCE_CONTINUE;
			size_t cur = c->st->cur.load(), tot = std::max<size_t>(1, c->st->total.load());
			double frac = std::clamp(static_cast<double>(cur) / tot, 0.0, 1.0);
			if (GdkWindow* gw = gtk_widget_get_window(c->dlg); gw && GDK_IS_X11_WINDOW(gw)) c->xid = GDK_WINDOW_XID(gw);
			if (c->xid) unity_service::set_window_progress(c->xid, true, frac, false);
			gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(c->pbar), frac);
			gtk_progress_bar_set_text(GTK_PROGRESS_BAR(c->pbar), (std::to_string(cur) + " / " + std::to_string(tot)).c_str());
			std::string nm; { std::lock_guard<std::mutex> lk(c->st->mtx); nm = c->st->cur_name; }
			if (!nm.empty()) gtk_label_set_text(GTK_LABEL(c->lbl), ("Extracting: " + nm).c_str());
			return G_SOURCE_CONTINUE;
		}
		if (c->xid) { unity_service::set_window_progress(c->xid, false, 0.0, false); c->xid = 0; }
		if (c->dlg) { g_object_remove_weak_pointer(G_OBJECT(c->dlg), reinterpret_cast<gpointer*>(&c->dlg)); gtk_widget_destroy(c->dlg); c->dlg = nullptr; }
		if (c->win) {
			g_object_remove_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(&c->win));
			if (c->app && c->app->window == c->win) {
				if (c->inv) c->inv(c->dest);
				app_refresh_active_dir(c->app);
				if (!c->st->cancel.load() && c->st->extracted.load() == 0 && !c->uris.empty()) {
					auto [af, _] = archive_vfs::split_archive_uri(c->uris[0]);
					if (!af.empty() && prompt_archive_password_ui(GTK_IS_WINDOW(c->win) ? GTK_WINDOW(c->win) : nullptr, af)) {
						paste_archive_uris_async(c->app, std::move(c->uris), c->dest, c->inv);
						return G_SOURCE_REMOVE;
					}
				}
				std::string msg = c->st->cancel.load() ? "Archive extraction cancelled" : ("Extracted " + std::to_string(c->st->extracted.load()) + " item(s) from archive");
				show_desktop_osd(c->app, msg);
				if (c->app->statusbar) { gtk_statusbar_pop(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx); gtk_statusbar_push(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx, msg.c_str()); }
			}
		}
		return G_SOURCE_REMOVE;
	}, pc, [](gpointer d) { delete static_cast<PollCtx*>(d); });
}

inline void add_files_to_archive_async(AppState* app, const std::string& arc_uri, std::vector<std::string> src_paths) {
	if (!app || !archive_vfs::is_archive_uri(arc_uri) || src_paths.empty()) return;
	auto [arc_f, inner_dir] = archive_vfs::split_archive_uri(arc_uri);
	if (!archive_vfs::is_writable_archive(arc_f)) return;
	if (app->statusbar) {
		gtk_statusbar_pop(GTK_STATUSBAR(app->statusbar), app->status_ctx);
		gtk_statusbar_push(GTK_STATUSBAR(app->statusbar), app->status_ctx, "Updating archive...");
	}
	struct ArcModCtx { AppState* app; GtkWidget* win; std::string arc; std::string inner; std::vector<std::string> srcs; bool ok = false; };
	auto* ctx = new ArcModCtx{app, app->window, arc_f, inner_dir, std::move(src_paths), false};
	if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
	std::thread([ctx]() {
		ctx->ok = archive_vfs::add_paths_to_archive(ctx->arc, ctx->inner, ctx->srcs);
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<ArcModCtx> h(static_cast<ArcModCtx*>(d));
			if (h->win) {
				g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
				if (h->app && h->app->window == h->win) {
					app_refresh_active_dir(h->app);
					if (h->app->statusbar) {
						gtk_statusbar_pop(GTK_STATUSBAR(h->app->statusbar), h->app->status_ctx);
						gtk_statusbar_push(GTK_STATUSBAR(h->app->statusbar), h->app->status_ctx, h->ok ? "Archive updated" : "Failed to update archive");
					}
				}
			}
			return G_SOURCE_REMOVE;
		}, ctx);
	}).detach();
}

inline void delete_archive_uris_async(AppState* app, std::vector<std::string> arc_uris) {
	if (!app || arc_uris.empty()) return;
	auto [arc_f, _] = archive_vfs::split_archive_uri(arc_uris[0]);
	if (!archive_vfs::is_writable_archive(arc_f)) return;
	GtkWidget* dlg = gtk_message_dialog_new(GTK_WINDOW(app->window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
		"Remove %zu selected item(s) from \"%s\"?", arc_uris.size(), fs::path(arc_f).filename().c_str());
	gtk_dialog_add_buttons(GTK_DIALOG(dlg), "_Cancel", GTK_RESPONSE_CANCEL, "_Delete", GTK_RESPONSE_ACCEPT, nullptr);
	gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
	gtk_widget_destroy(dlg);
	if (resp != GTK_RESPONSE_ACCEPT) return;
	std::vector<std::string> targets;
	for (const auto& u : arc_uris) {
		auto [af, in_p] = archive_vfs::split_archive_uri(u);
		if (af == arc_f && !in_p.empty()) targets.push_back(std::move(in_p));
	}
	if (targets.empty()) return;
	struct ArcDelCtx { AppState* app; GtkWidget* win; std::string arc; std::vector<std::string> tgts; bool ok = false; };
	auto* ctx = new ArcDelCtx{app, app->window, arc_f, std::move(targets), false};
	if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
	std::thread([ctx]() {
		ctx->ok = archive_vfs::delete_from_archive(ctx->arc, ctx->tgts);
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<ArcDelCtx> h(static_cast<ArcDelCtx*>(d));
			if (h->win) {
				g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
				if (h->app && h->app->window == h->win) {
					app_refresh_active_dir(h->app);
					if (h->app->statusbar) {
						gtk_statusbar_pop(GTK_STATUSBAR(h->app->statusbar), h->app->status_ctx);
						gtk_statusbar_push(GTK_STATUSBAR(h->app->statusbar), h->app->status_ctx, h->ok ? "Removed item(s) from archive" : "Failed to remove item(s) from archive");
					}
				}
			}
			return G_SOURCE_REMOVE;
		}, ctx);
	}).detach();
}

inline void create_folder_in_archive_prompt(AppState* app, const std::string& arc_uri) {
	if (!app || !archive_vfs::is_archive_uri(arc_uri)) return;
	GtkWidget* dlg = gtk_dialog_new_with_buttons("New Folder in Archive", GTK_WINDOW(app->window),
		GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Create", GTK_RESPONSE_ACCEPT, nullptr);
	GtkWidget* ent = gtk_entry_new();
	gtk_entry_set_text(GTK_ENTRY(ent), "New Folder");
	gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), ent);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string fn = gtk_entry_get_text(GTK_ENTRY(ent));
		if (!fn.empty() && fn != "." && fn != ".." && fn.find('/') == std::string::npos) {
			std::error_code ec;
			fs::path base_tmp = fs::temp_directory_path(ec) / ("tpp_arc_mk_" + std::to_string(getpid()) + "_" + std::to_string(g_get_monotonic_time()));
			fs::path tmp = base_tmp / fn;
			fs::create_directories(tmp, ec);
			auto [af, in_d] = archive_vfs::split_archive_uri(arc_uri);
			struct MkArcCtx { AppState* app; GtkWidget* win; std::string arc; std::string inner; std::string item; fs::path cleanup; };
			auto* mctx = new MkArcCtx{app, app->window, af, in_d, tmp.string(), base_tmp};
			if (mctx->win) g_object_add_weak_pointer(G_OBJECT(mctx->win), reinterpret_cast<gpointer*>(&mctx->win));
			std::thread([mctx]() {
				archive_vfs::add_paths_to_archive(mctx->arc, mctx->inner, {mctx->item});
				std::error_code lec;
				fs::remove_all(mctx->cleanup, lec);
				g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
					std::unique_ptr<MkArcCtx> h(static_cast<MkArcCtx*>(d));
					if (h->win) {
						g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
						if (h->app && h->app->window == h->win) app_refresh_active_dir(h->app);
					}
					return G_SOURCE_REMOVE;
				}, mctx);
			}).detach();
		}
	}
	gtk_widget_destroy(dlg);
}

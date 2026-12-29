#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <filesystem>
#include <string>
#include <vector>
#include <sstream>
#include <memory>
#include <thread>
#include <functional>
#include <cstring>
#include "desktop_panel.hpp"
bool prompt_root_auth_password(GtkWindow* parent, const std::string& command_desc, std::string& out_pass);

namespace fs = std::filesystem;

inline std::string query_deb_markup(const std::string& deb_path) {
	const gchar* argv[] = {"dpkg-deb", "-f", deb_path.c_str(), "Package", "Version", "Architecture", "Installed-Size", "Description", nullptr};
	gchar* out = nullptr;
	std::string pkg = fs::path(deb_path).stem().string(), ver, arch, sz, desc;
	if (g_spawn_sync(nullptr, const_cast<gchar**>(argv), nullptr,
	                 static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
	                 nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
		std::istringstream iss(out); std::string ln;
		while (std::getline(iss, ln)) {
			if (ln.rfind("Package: ", 0) == 0) pkg = ln.substr(9);
			else if (ln.rfind("Version: ", 0) == 0) ver = ln.substr(9);
			else if (ln.rfind("Architecture: ", 0) == 0) arch = ln.substr(14);
			else if (ln.rfind("Installed-Size: ", 0) == 0) sz = ln.substr(16) + " KB";
			else if (ln.rfind("Description: ", 0) == 0) desc = ln.substr(13);
		}
	}
	g_free(out);
	gchar *ep = g_markup_escape_text(pkg.c_str(), -1), *ev = g_markup_escape_text(ver.c_str(), -1),
	      *ea = g_markup_escape_text(arch.c_str(), -1), *es = g_markup_escape_text(sz.c_str(), -1),
	      *ed = g_markup_escape_text(desc.c_str(), -1);
	std::string inst_ver;
	if (!pkg.empty()) {
		const gchar* qav[] = {"dpkg-query", "-W", "-f=${Status}\t${Version}", pkg.c_str(), nullptr};
		gchar* qout = nullptr;
		if (g_spawn_sync(nullptr, const_cast<gchar**>(qav), nullptr,
		                 static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
		                 nullptr, nullptr, &qout, nullptr, nullptr, nullptr) && qout) {
			std::string qs(qout);
			if (qs.rfind("install ok installed\t", 0) == 0) inst_ver = qs.substr(21);
		}
		g_free(qout);
	}
	std::string mk = std::string("<span size='large' weight='bold'>") + ep + "</span>";
	if (!ver.empty()) mk += std::string("\n<b>Version:</b> ") + ev;
	if (!arch.empty()) mk += std::string("   <b>Arch:</b> ") + ea;
	if (!sz.empty()) mk += std::string("   <b>Size:</b> ") + es;
	if (!inst_ver.empty()) {
		gchar* eiv = g_markup_escape_text(inst_ver.c_str(), -1);
		mk += std::string("\n<b>Status:</b> Already installed (") + eiv + " — will reinstall)";
		g_free(eiv);
	}
	if (!desc.empty()) mk += std::string("\n<b>Description:</b> ") + ed;
	g_free(ep); g_free(ev); g_free(ea); g_free(es); g_free(ed);
	return mk;
}

inline void show_deb_install_dialog(GtkWindow* parent, const std::string& deb_path) {
	std::error_code ec;
	std::string abs_deb = fs::weakly_canonical(deb_path, ec).string();
	if (abs_deb.empty()) abs_deb = deb_path;

	GtkWidget* dlg = gtk_dialog_new_with_buttons(
		("Install Package - " + fs::path(abs_deb).filename().string()).c_str(),
		parent, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 500, 340);
	GtkWidget* close_btn = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_CLOSE);
	GtkWidget* inst_btn = gtk_button_new_with_label("Install Package");
	gtk_style_context_add_class(gtk_widget_get_style_context(inst_btn), "suggested-action");
	gtk_dialog_add_action_widget(GTK_DIALOG(dlg), inst_btn, GTK_RESPONSE_NONE);

	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(box), 12);

	GtkWidget* hdr_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget* pkg_ico = gtk_image_new_from_icon_name("package-x-generic", GTK_ICON_SIZE_DIALOG);
	gtk_image_set_pixel_size(GTK_IMAGE(pkg_ico), 48);
	gtk_widget_set_valign(pkg_ico, GTK_ALIGN_START);
	GtkWidget* info_lbl = gtk_label_new("Reading package metadata...");
	g_object_ref(info_lbl);
	std::thread([info_lbl, abs_deb]() {
		std::string mk = query_deb_markup(abs_deb);
		struct DebMetaRes { GtkWidget* lbl; std::string mk; };
		auto* res = new DebMetaRes{info_lbl, std::move(mk)};
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<DebMetaRes> h(static_cast<DebMetaRes*>(d));
			if (GTK_IS_LABEL(h->lbl)) gtk_label_set_markup(GTK_LABEL(h->lbl), h->mk.c_str());
			g_object_unref(h->lbl);
			return G_SOURCE_REMOVE;
		}, res);
	}).detach();
	gtk_label_set_line_wrap(GTK_LABEL(info_lbl), TRUE);
	gtk_widget_set_halign(info_lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(hdr_box), pkg_ico, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(hdr_box), info_lbl, TRUE, TRUE, 0);

	GtkWidget* status_lbl = gtk_label_new("Ready to install via apt.");
	gtk_widget_set_halign(status_lbl, GTK_ALIGN_START);

	GtkWidget* pbar = gtk_progress_bar_new();
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(pbar), TRUE);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(pbar), "Idle");

	GtkWidget* tv = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sc), GTK_SHADOW_IN);
	gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sc), 140);
	gtk_widget_set_vexpand(sc, TRUE);
	gtk_widget_set_vexpand(box, TRUE);
	gtk_widget_set_hexpand(box, TRUE);
	gtk_container_add(GTK_CONTAINER(sc), tv);

	gtk_box_pack_start(GTK_BOX(box), hdr_box, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(box), status_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), pbar, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), sc, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box);
	gtk_widget_show_all(dlg);

	GtkTextBuffer* tbuf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
	GtkTextIter init_end; gtk_text_buffer_get_end_iter(tbuf, &init_end);
	GtkTextMark* end_mark = gtk_text_buffer_create_mark(tbuf, "end", &init_end, FALSE);
	struct DebInstallCtx {
		std::string deb;
		GtkWidget* dlg; GtkWidget* inst_btn; GtkWidget* close_btn;
		GtkWidget* status; GtkWidget* pbar; GtkWidget* tv; GtkTextBuffer* buf; GtkTextMark* end_mark;
		guint pulse_id = 0; bool alive = true;
	};
	auto ctx = std::make_shared<DebInstallCtx>(DebInstallCtx{abs_deb, dlg, inst_btn, close_btn, status_lbl, pbar, tv, tbuf, end_mark});
	auto* ctx_destroy = new std::shared_ptr<DebInstallCtx>(ctx);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) {
		auto& c = *static_cast<std::shared_ptr<DebInstallCtx>*>(d);
		c->alive = false;
		if (c->pulse_id) { g_source_remove(c->pulse_id); c->pulse_id = 0; }
	}), ctx_destroy, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DebInstallCtx>*>(d); }, static_cast<GConnectFlags>(0));

	auto on_inst = +[](GtkButton*, gpointer d) {
		auto c = *static_cast<std::shared_ptr<DebInstallCtx>*>(d);
		gtk_widget_set_sensitive(c->inst_btn, FALSE);
		gtk_widget_set_sensitive(c->close_btn, FALSE);
		gtk_label_set_text(GTK_LABEL(c->status), "Authenticating & installing...");
		gtk_progress_bar_set_text(GTK_PROGRESS_BAR(c->pbar), "Running apt-get...");
		c->pulse_id = g_timeout_add(90, +[](gpointer p) -> gboolean {
			auto* x = static_cast<DebInstallCtx*>(p);
			if (!x->alive) return G_SOURCE_REMOVE;
			gtk_progress_bar_pulse(GTK_PROGRESS_BAR(x->pbar));
			return G_SOURCE_CONTINUE;
		}, c.get());

		std::string deb_arg = (!c->deb.empty() && c->deb[0] == '/') ? c->deb : ("./" + c->deb);
		std::string pass;
		if (!prompt_root_auth_password(GTK_WINDOW(c->dlg), "apt-get install " + fs::path(deb_arg).filename().string(), pass)) {
			if (c->pulse_id) { g_source_remove(c->pulse_id); c->pulse_id = 0; }
			gtk_label_set_text(GTK_LABEL(c->status), "Authentication cancelled.");
			gtk_progress_bar_set_text(GTK_PROGRESS_BAR(c->pbar), "Idle");
			gtk_widget_set_sensitive(c->inst_btn, TRUE);
			gtk_widget_set_sensitive(c->close_btn, TRUE);
			return;
		}
		const gchar* argv[] = {"sudo", "-u", "root", "-S", "-p", "", "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "--reinstall", "--allow-downgrades", "--", deb_arg.c_str(), nullptr};
		GError* err = nullptr;
		GSubprocess* sp = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE), &err);
		if (!sp) {
			secure_wipe_string(pass);
			if (c->pulse_id) { g_source_remove(c->pulse_id); c->pulse_id = 0; }
			gtk_label_set_text(GTK_LABEL(c->status), err ? err->message : "Failed to start sudo");
			if (err) g_error_free(err);
			gtk_widget_set_sensitive(c->inst_btn, TRUE);
			gtk_widget_set_sensitive(c->close_btn, TRUE);
			return;
		}
		if (GOutputStream* sin = g_subprocess_get_stdin_pipe(sp)) {
			std::string pw_line = pass + "\n";
			g_output_stream_write_all(sin, pw_line.data(), pw_line.size(), nullptr, nullptr, nullptr);
			g_output_stream_close(sin, nullptr, nullptr);
			secure_wipe_string(pw_line);
		}
		secure_wipe_string(pass);
		GDataInputStream* dis = g_data_input_stream_new(g_subprocess_get_stdout_pipe(sp));
		g_object_set_data_full(G_OBJECT(dis), "ctx", new std::shared_ptr<DebInstallCtx>(c),
		                       [](gpointer p) { delete static_cast<std::shared_ptr<DebInstallCtx>*>(p); });
		static GAsyncReadyCallback on_line = nullptr;
		on_line = +[](GObject* src, GAsyncResult* res, gpointer) {
			gsize len = 0; char* line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, &len, nullptr);
			if (line) {
				auto* x = static_cast<std::shared_ptr<DebInstallCtx>*>(g_object_get_data(src, "ctx"));
				gchar* valid = g_utf8_make_valid(line, static_cast<gssize>(len));
				std::string clean(valid ? valid : "");
				g_free(valid);
				while (!clean.empty() && (clean.back() == '\r' || clean.back() == ' ')) clean.pop_back();
				if (size_t cr = clean.rfind('\r'); cr != std::string::npos) clean = clean.substr(cr + 1);
				if (x && (*x)->alive && !clean.empty()) {
					GtkTextIter end; gtk_text_buffer_get_end_iter((*x)->buf, &end);
					gtk_text_buffer_insert((*x)->buf, &end, clean.c_str(), -1);
					gtk_text_buffer_insert((*x)->buf, &end, "\n", 1);
					gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW((*x)->tv), (*x)->end_mark);
				}
				g_free(line);
				g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(src), G_PRIORITY_DEFAULT, nullptr, on_line, nullptr);
			} else {
				g_object_unref(src);
			}
		};
		g_data_input_stream_read_line_async(dis, G_PRIORITY_DEFAULT, nullptr, on_line, nullptr);

		g_subprocess_wait_check_async(sp, nullptr, +[](GObject* src, GAsyncResult* res, gpointer ud) {
			std::unique_ptr<std::shared_ptr<DebInstallCtx>> h(static_cast<std::shared_ptr<DebInstallCtx>*>(ud));
			auto& x = *h;
			GError* werr = nullptr;
			bool ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, &werr);
			if (x->alive) {
				if (x->pulse_id) { g_source_remove(x->pulse_id); x->pulse_id = 0; }
				gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(x->pbar), ok ? 1.0 : 0.0);
				gtk_progress_bar_set_text(GTK_PROGRESS_BAR(x->pbar), ok ? "100% Complete" : "Failed");
				gtk_label_set_text(GTK_LABEL(x->status), ok ? "Package installed successfully! Please log out and log back in." : (werr ? werr->message : "Installation failed."));
				gtk_widget_set_sensitive(x->close_btn, TRUE);
				gtk_widget_set_sensitive(x->inst_btn, !ok);
				if (ok && fs::path(x->deb).filename().string().find("thunarcpp") != std::string::npos) {
					GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(x->dlg), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_NONE,
						"Thunar++ has been installed/updated.\n\nPlease log out and log back in for all session changes to take effect.");
					gtk_dialog_add_buttons(GTK_DIALOG(md), "_Cancel", GTK_RESPONSE_CANCEL, "_Reload Now", 1, nullptr);
					gint r = gtk_dialog_run(GTK_DIALOG(md));
					gtk_widget_destroy(md);
					if (r == 1) g_spawn_command_line_async("/usr/bin/thunarcpp --reload", nullptr);
				}
			}
			if (werr) g_error_free(werr);
			g_object_unref(src);
		}, new std::shared_ptr<DebInstallCtx>(c));
	};
	auto* ctx_btn = new std::shared_ptr<DebInstallCtx>(ctx);
	g_signal_connect_data(inst_btn, "clicked", G_CALLBACK(on_inst), ctx_btn,
	                      [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<DebInstallCtx>*>(d); }, static_cast<GConnectFlags>(0));

	g_signal_connect(dlg, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
		return GTK_IS_WIDGET(d) && !gtk_widget_get_sensitive(GTK_WIDGET(d));
	}), close_btn);
	while (ctx->alive && GTK_IS_WIDGET(dlg) && gtk_main_level() > 0) {
		gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
		if (!ctx->alive || !GTK_IS_WIDGET(close_btn) || gtk_main_level() == 0) break;
		if ((resp == GTK_RESPONSE_CLOSE || resp == GTK_RESPONSE_DELETE_EVENT) && gtk_widget_get_sensitive(close_btn)) break;
	}
	if (GTK_IS_WIDGET(dlg)) gtk_widget_destroy(dlg);
}

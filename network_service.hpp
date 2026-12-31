#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <string>
#include <functional>
#include <memory>
#include "x11_utils.hpp"

namespace network_service {

inline bool& enabled_ref() { static bool e = false; return e; }

inline void mount_and_open_uri(
	GtkWindow* parent,
	const std::string& uri,
	const std::function<void(const std::string& path)>& on_open_path,
	const std::function<void(const std::string& msg)>& on_status = nullptr
) {
	if (uri.empty()) return;
	GFile* gf = g_file_new_for_uri(uri.c_str());
	if (char* local_p = g_file_get_path(gf)) {
		std::string lp(local_p);
		g_free(local_p);
		g_object_unref(gf);
		if (on_open_path) on_open_path(lp);
		return;
	}
	if (on_status) on_status("Connecting to " + uri + "...");
	GMountOperation* op = gtk_mount_operation_new(parent);
	struct NetMountCtx {
		GtkWidget* win;
		std::string uri;
		std::function<void(const std::string&)> open_cb;
	};
	if (parent) set_window_busy_cursor(GTK_WIDGET(parent), true);
	auto* ctx = new NetMountCtx{parent ? GTK_WIDGET(parent) : nullptr, uri, on_open_path};
	if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
	g_file_mount_enclosing_volume(gf, G_MOUNT_MOUNT_NONE, op, nullptr, +[](GObject* src, GAsyncResult* res, gpointer d) {
		std::unique_ptr<NetMountCtx> c(static_cast<NetMountCtx*>(d));
		GtkWidget* wref = c->win;
		if (wref) {
			set_window_busy_cursor(wref, false);
			g_object_remove_weak_pointer(G_OBJECT(wref), reinterpret_cast<gpointer*>(&c->win));
		}
		GError* err = nullptr;
		GFile* f = G_FILE(src);
		bool ok = g_file_mount_enclosing_volume_finish(f, res, &err);
		if (err && (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED) ||
		            g_error_matches(err, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))) {
			g_error_free(err); err = nullptr; ok = true;
		}
		if (ok) {
			struct FuserPoll { GtkWidget* win; GFile* f; std::string uri; std::function<void(const std::string&)> cb; int tries = 0; };
			auto* fp = new FuserPoll{wref, G_FILE(g_object_ref(f)), std::move(c->uri), std::move(c->open_cb), 0};
			if (fp->win) g_object_add_weak_pointer(G_OBJECT(fp->win), reinterpret_cast<gpointer*>(&fp->win));
			g_timeout_add_full(G_PRIORITY_DEFAULT, 40, +[](gpointer d) -> gboolean {
				auto* p = static_cast<FuserPoll*>(d);
				std::string resolved;
				if (char* lp = g_file_get_path(p->f)) { resolved = lp; g_free(lp); }
				if (resolved.empty()) {
					if (GMount* mnt = g_file_find_enclosing_mount(p->f, nullptr, nullptr)) {
						if (GFile* rt = g_mount_get_root(mnt)) {
							if (char* mp = g_file_get_path(rt)) { resolved = mp; g_free(mp); }
							g_object_unref(rt);
						}
						g_object_unref(mnt);
					}
				}
				if (!resolved.empty()) { if (p->cb) p->cb(resolved); return G_SOURCE_REMOVE; }
				if (++p->tries < 15) return G_SOURCE_CONTINUE;
				GtkWidget* md = gtk_message_dialog_new(p->win && GTK_IS_WINDOW(p->win) ? GTK_WINDOW(p->win) : nullptr,
					GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
					"Connected to %s, but GVFS FUSE mount path was not found.\n\nInstall gvfs-fuse (and gvfs-backends) and restart session.",
					p->uri.c_str());
				gtk_dialog_run(GTK_DIALOG(md)); gtk_widget_destroy(md);
				return G_SOURCE_REMOVE;
			}, fp, +[](gpointer d) {
				auto* p = static_cast<FuserPoll*>(d);
				if (p->win) g_object_remove_weak_pointer(G_OBJECT(p->win), reinterpret_cast<gpointer*>(&p->win));
				g_object_unref(p->f); delete p;
			});
		} else if (err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			GtkWidget* md = gtk_message_dialog_new(wref && GTK_IS_WINDOW(wref) ? GTK_WINDOW(wref) : nullptr,
				GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
				"Failed to connect to %s:\n%s",
				c->uri.c_str(), err->message);
			gtk_dialog_run(GTK_DIALOG(md));
			gtk_widget_destroy(md);
		}
		if (err) g_error_free(err);
	}, ctx);
	g_object_unref(op);
	g_object_unref(gf);
}

inline void show_connect_dialog(
	GtkWindow* parent,
	const std::function<void(const std::string& path)>& on_open_path,
	const std::function<void(const std::string& msg)>& on_status = nullptr
) {
	GtkWidget* dlg = gtk_dialog_new_with_buttons("Connect to Server", parent, GTK_DIALOG_MODAL,
		"_Cancel", GTK_RESPONSE_CANCEL, "_Connect", GTK_RESPONSE_ACCEPT, nullptr);
	gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
	GtkWidget* lbl = gtk_label_new("Enter server address (SMB, SFTP/SSH, FTP, WebDAV, NFS):");
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	GtkWidget* ent = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "e.g. smb://192.168.1.10/Share or sftp://user@192.168.1.20");
	gtk_entry_set_activates_default(GTK_ENTRY(ent), TRUE);
	gtk_widget_set_size_request(ent, 380, -1);
	gtk_box_pack_start(GTK_BOX(vb), lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), ent, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), vb);
	gtk_widget_show_all(dlg);
	if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
		std::string uri = gtk_entry_get_text(GTK_ENTRY(ent));
		size_t a = uri.find_first_not_of(" \t");
		if (a != std::string::npos) {
			uri = uri.substr(a, uri.find_last_not_of(" \t") - a + 1);
			if (uri.find("://") == std::string::npos) uri = "smb://" + uri;
			mount_and_open_uri(parent, uri, on_open_path, on_status);
		}
	}
	gtk_widget_destroy(dlg);
}

} // namespace network_service

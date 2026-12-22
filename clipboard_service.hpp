#pragma once
#include <gtk/gtk.h>
#include <string>
#include <deque>
#include <algorithm>
#include "xfce_integration.hpp"

namespace clipboard_service {

inline bool& enabled_ref() { static bool e = false; return e; }
inline bool& ignore_next_ref() { static bool ig = false; return ig; }
inline gulong& sig_id_ref() { static gulong id = 0; return id; }
inline GtkWidget*& panel_btn_ref() { static GtkWidget* b = nullptr; return b; }
inline std::deque<std::string>& history() { static std::deque<std::string> h; return h; }

inline void record_text(const std::string& txt) {
	if (!enabled_ref() || txt.empty() || txt.size() > 65536) return;
	auto& h = history();
	h.erase(std::remove(h.begin(), h.end(), txt), h.end());
	h.push_front(txt);
	while (h.size() > 20) h.pop_back();
}

inline void on_owner_change(GtkClipboard* cb, GdkEvent*, gpointer) {
	if (!enabled_ref()) return;
	gtk_clipboard_request_text(cb, +[](GtkClipboard*, const gchar* text, gpointer) {
		if (ignore_next_ref()) { ignore_next_ref() = false; return; }
		if (text && *text) record_text(text);
	}, nullptr);
}

inline void show_popup_menu(GtkWidget* btn, GdkEventButton* ev) {
	GtkWidget* menu = create_self_unreffing_menu();
	auto& h = history();
	if (h.empty()) {
		GtkWidget* empty = gtk_menu_item_new_with_label("(Clipboard history is empty)");
		gtk_widget_set_sensitive(empty, FALSE);
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), empty);
	} else {
		for (size_t i = 0; i < h.size(); ++i) {
			std::string lbl;
			for (char c : h[i]) {
				if (c == '\n' || c == '\r' || c == '\t') lbl += ' ';
				else lbl += c;
				if (lbl.size() >= 56) { lbl += "..."; break; }
			}
			GtkWidget* it = gtk_menu_item_new_with_label(lbl.c_str());
			auto* copy_s = new std::string(h[i]);
			g_signal_connect_data(it, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
				std::string val = *static_cast<std::string*>(d);
				ignore_next_ref() = true;
				gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), val.c_str(), static_cast<gint>(val.size()));
				record_text(val);
			})), copy_s, [](gpointer d, GClosure*) { delete static_cast<std::string*>(d); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
		}
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		GtkWidget* clr = gtk_menu_item_new_with_label("Clear History");
		g_signal_connect(clr, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer) { history().clear(); })), nullptr);
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), clr);
	}
	gtk_widget_show_all(menu);
	if (ev) gtk_menu_popup_at_pointer(GTK_MENU(menu), reinterpret_cast<GdkEvent*>(ev));
	else gtk_menu_popup_at_widget(GTK_MENU(menu), btn, GDK_GRAVITY_NORTH_WEST, GDK_GRAVITY_SOUTH_WEST, nullptr);
}

inline void attach_panel_button(GtkWidget* btn) {
	if (panel_btn_ref()) g_object_remove_weak_pointer(G_OBJECT(panel_btn_ref()), reinterpret_cast<gpointer*>(&panel_btn_ref()));
	panel_btn_ref() = btn;
	if (!btn) return;
	g_object_add_weak_pointer(G_OBJECT(btn), reinterpret_cast<gpointer*>(&panel_btn_ref()));
	if (GtkWidget* ch = gtk_bin_get_child(GTK_BIN(btn))) gtk_widget_show(ch);
	gtk_widget_set_no_show_all(btn, TRUE);
	gtk_widget_set_visible(btn, enabled_ref());
}

inline void set_enabled(bool en) {
	enabled_ref() = en;
	GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
	if (!en) {
		if (cb && sig_id_ref() != 0 && g_signal_handler_is_connected(cb, sig_id_ref()))
			g_signal_handler_disconnect(cb, sig_id_ref());
		sig_id_ref() = 0;
		std::deque<std::string>().swap(history());
		if (panel_btn_ref() && GTK_IS_WIDGET(panel_btn_ref())) gtk_widget_hide(panel_btn_ref());
		return;
	}
	if (cb && sig_id_ref() == 0)
		sig_id_ref() = g_signal_connect(cb, "owner-change", G_CALLBACK(on_owner_change), nullptr);
	if (panel_btn_ref() && GTK_IS_WIDGET(panel_btn_ref())) {
		if (GtkWidget* ch = gtk_bin_get_child(GTK_BIN(panel_btn_ref()))) gtk_widget_show(ch);
		gtk_widget_show(panel_btn_ref());
	}
}

} // namespace clipboard_service

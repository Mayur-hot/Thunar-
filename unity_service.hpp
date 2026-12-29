#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <unistd.h>
#include "xfce_integration.hpp"

struct UnityEntryState {
	double progress = 0.0;
	bool progress_visible = false;
	bool urgent = false;
	int64_t count = 0;
	bool count_visible = false;
};

namespace unity_service {

inline bool& enabled_ref() { static bool en = false; return en; }


inline std::unordered_map<std::string, UnityEntryState>& entries() {
	static std::unordered_map<std::string, UnityEntryState> m;
	return m;
}
inline std::unordered_map<uintptr_t, UnityEntryState>& win_entries() {
	static std::unordered_map<uintptr_t, UnityEntryState> m;
	return m;
}
inline bool& debug_log_ref() { static bool d = false; return d; }

inline std::string normalize_app_key(std::string raw) {
	if (raw.rfind("application://", 0) == 0) raw.erase(0, 14);
	if (raw.size() > 8 && raw.compare(raw.size() - 8, 8, ".desktop") == 0) raw.resize(raw.size() - 8);
	raw = to_lower(std::move(raw));
	if (raw.find("chrome") != std::string::npos) return "chrome";
	if (raw.find("chromium") != std::string::npos) return "chromium";
	if (raw.find("firefox") != std::string::npos || raw.find("librewolf") != std::string::npos) return "firefox";
	if (raw.find("opera") != std::string::npos) return "opera";
	if (raw.find("brave") != std::string::npos) return "brave";
	if (raw.find("vivaldi") != std::string::npos) return "vivaldi";
	if (raw.find("edge") != std::string::npos) return "edge";
	if (raw.find("thunar") != std::string::npos) return "thunar";
	return raw;
}

inline bool find_matching_state(const std::string& wm_class, UnityEntryState& out) {
	if (wm_class.empty()) return false;
	std::string wkey = normalize_app_key(wm_class);
	auto& m = entries();
	auto check = [&](const UnityEntryState& st) { return st.progress_visible || st.urgent; };
	auto it = m.find(wkey);
	if (it != m.end() && check(it->second)) { out = it->second; return true; }
	for (const auto& kv : m) {
		if (!check(kv.second)) continue;
		if (!kv.first.empty() && (wkey.find(kv.first) != std::string::npos || kv.first.find(wkey) != std::string::npos)) {
			out = kv.second;
			return true;
		}
	}
	return false;
}

inline bool find_group_window_state(GtkWidget* w, UnityEntryState& out, std::unordered_set<uintptr_t>* alive = nullptr) {
	auto* gvec = static_cast<std::vector<uintptr_t>*>(g_object_get_data(G_OBJECT(w), "group_xids"));
	if (!gvec || gvec->empty()) return false;
	auto& wm = win_entries();
	bool found = false;
	for (uintptr_t gx : *gvec) {
		if (alive && gx != 0) alive->insert(gx);
		auto wit = wm.find(gx);
		if (wit != wm.end() && (wit->second.progress_visible || wit->second.urgent)) {
			if (!found || wit->second.progress > out.progress || wit->second.urgent) out = wit->second;
			found = true;
		}
	}
	return found;
}

inline gboolean on_task_btn_draw_progress(GtkWidget* w, cairo_t* cr, gpointer) {
	uintptr_t xid = reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(w), "x11_win"));
	const char* wcls = static_cast<const char*>(g_object_get_data(G_OBJECT(w), "wm_cls"));
	UnityEntryState st{};
	auto& wm = win_entries();
	if (auto wit = wm.find(xid); xid != 0 && wit != wm.end() && (wit->second.progress_visible || wit->second.urgent)) {
		st = wit->second;
	} else if (!find_group_window_state(w, st) && (!enabled_ref() || !wcls || !find_matching_state(wcls, st))) {
		return FALSE;
	}
	int aw = gtk_widget_get_allocated_width(w);
	int ah = gtk_widget_get_allocated_height(w);
	if (aw <= 6 || ah <= 6) return FALSE;
	double frac = std::clamp(st.progress, 0.0, 1.0);
	if (st.urgent && frac <= 0.01) frac = 1.0;
	double fill_w = std::max(4.0, (aw - 4.0) * frac);
	cairo_save(cr);
	cairo_rectangle(cr, 2.0, 2.0, fill_w, ah - 4.0);
	if (st.urgent) cairo_set_source_rgba(cr, 0.94, 0.65, 0.10, 0.36);
	else cairo_set_source_rgba(cr, 0.18, 0.76, 0.34, 0.36);
	cairo_fill(cr);
	cairo_rectangle(cr, 2.0, ah - 4.0, fill_w, 3.0);
	if (st.urgent) cairo_set_source_rgba(cr, 0.98, 0.72, 0.12, 0.98);
	else cairo_set_source_rgba(cr, 0.22, 0.88, 0.40, 0.98);
	cairo_fill(cr);
	cairo_restore(cr);
	return FALSE;
}

inline GDBusConnection*& bus_ref() { static GDBusConnection* c = nullptr; return c; }
inline guint& sub_id_ref() { static guint id = 0; return id; }
inline guint& name_id_ref() { static guint id = 0; return id; }
inline GtkWidget*& task_box_ref() { static GtkWidget* tb = nullptr; return tb; }
inline void set_task_box(GtkWidget* tb) {
	if (task_box_ref() == tb) return;
	if (task_box_ref()) g_object_remove_weak_pointer(G_OBJECT(task_box_ref()), reinterpret_cast<gpointer*>(&task_box_ref()));
	task_box_ref() = tb;
	if (tb) g_object_add_weak_pointer(G_OBJECT(tb), reinterpret_cast<gpointer*>(&task_box_ref()));
}


inline bool has_button_progress(GtkWidget* btn) {
	if (!btn) return false;
	uintptr_t xid = reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(btn), "x11_win"));
	const char* wcls = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "wm_cls"));
	auto& wm = win_entries();
	if (auto wit = wm.find(xid); xid != 0 && wit != wm.end() && (wit->second.progress_visible || wit->second.urgent)) return true;
	UnityEntryState st{};
	return find_group_window_state(btn, st) || (enabled_ref() && wcls && find_matching_state(wcls, st));
}

inline void refresh_task_buttons_visuals() {
	GtkWidget* tb = task_box_ref();
	if (!tb || !GTK_IS_WIDGET(tb) || !GTK_IS_CONTAINER(tb)) { task_box_ref() = nullptr; return; }
	std::unordered_set<uintptr_t> alive_xids;
	GList* ch = gtk_container_get_children(GTK_CONTAINER(tb));
	for (GList* l = ch; l; l = l->next) {
		GtkWidget* btn = GTK_WIDGET(l->data);
		if (!GTK_IS_BUTTON(btn)) continue;
		gtk_widget_queue_draw(btn);
		const char* base_t = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "win_title"));
		const char* wcls = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "wm_cls"));
		if (!base_t) continue;
		uintptr_t xid = reinterpret_cast<uintptr_t>(g_object_get_data(G_OBJECT(btn), "x11_win"));
		if (xid != 0) alive_xids.insert(xid);
		UnityEntryState st{};
		auto& wm = win_entries();
		bool has_win = (xid != 0 && wm.count(xid) && (wm[xid].progress_visible || wm[xid].urgent));
		if (has_win) st = wm[xid];
		else has_win = find_group_window_state(btn, st, &alive_xids);
		if (has_win || (wcls && find_matching_state(wcls, st))) {
			int pct = static_cast<int>(std::clamp(st.progress, 0.0, 1.0) * 100.0 + 0.5);
			std::string tip = std::string(base_t) + "  [" + std::to_string(pct) + "%" + (st.urgent ? " - Paused" : "") + "]";
			gtk_widget_set_tooltip_text(btn, tip.c_str());
		} else {
			gtk_widget_set_tooltip_text(btn, base_t);
		}
	}
	g_list_free(ch);
	if (!alive_xids.empty()) {
		auto& wm_all = win_entries();
		for (auto it = wm_all.begin(); it != wm_all.end(); ) it = (!alive_xids.count(it->first)) ? wm_all.erase(it) : std::next(it);
	}
}

inline void attach_task_button(GtkWidget* btn) {
	if (!btn || g_object_get_data(G_OBJECT(btn), "unity_draw_hooked")) return;
	g_object_set_data(G_OBJECT(btn), "unity_draw_hooked", GINT_TO_POINTER(1));
	g_signal_connect_after(btn, "draw", G_CALLBACK(on_task_btn_draw_progress), nullptr);
}

inline void stop() {
	if (sub_id_ref() != 0 && bus_ref()) {
		g_dbus_connection_signal_unsubscribe(bus_ref(), sub_id_ref());
		sub_id_ref() = 0;
	}
	if (name_id_ref() != 0) { g_bus_unown_name(name_id_ref()); name_id_ref() = 0; }
	if (bus_ref()) { g_object_unref(bus_ref()); bus_ref() = nullptr; }
	entries().clear();
	win_entries().clear();
	refresh_task_buttons_visuals();
}

inline void start(GDBusConnection* conn, GtkWidget* task_box) {
	if (conn && bus_ref() != conn) {
		if (bus_ref()) g_object_unref(bus_ref());
		bus_ref() = G_DBUS_CONNECTION(g_object_ref(conn));
	}
	if (task_box) set_task_box(task_box);
	refresh_task_buttons_visuals();
	if (!enabled_ref() || !bus_ref() || sub_id_ref() != 0) return;
	name_id_ref() = g_bus_own_name_on_connection(bus_ref(), "com.canonical.Unity", G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
	sub_id_ref() = g_dbus_connection_signal_subscribe(
		bus_ref(), nullptr, "com.canonical.Unity.LauncherEntry", "Update", nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
		+[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* params, gpointer) {
			const gchar* app_uri = nullptr;
			GVariantIter* props = nullptr;
			g_variant_get(params, "(&sa{sv})", &app_uri, &props);
			if (app_uri && props) {
				std::string key = normalize_app_key(app_uri);
				auto& st = entries()[key];
				const gchar* k = nullptr; GVariant* v = nullptr;
				while (g_variant_iter_loop(props, "{&sv}", &k, &v)) {
					if (g_strcmp0(k, "progress") == 0 && g_variant_is_of_type(v, G_VARIANT_TYPE_DOUBLE)) st.progress = g_variant_get_double(v);
					else if (g_strcmp0(k, "progress-visible") == 0 && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN)) st.progress_visible = g_variant_get_boolean(v);
					else if (g_strcmp0(k, "urgent") == 0 && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN)) st.urgent = g_variant_get_boolean(v);
					else if (g_strcmp0(k, "count") == 0 && g_variant_is_of_type(v, G_VARIANT_TYPE_INT64)) st.count = g_variant_get_int64(v);
					else if (g_strcmp0(k, "count-visible") == 0 && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN)) st.count_visible = g_variant_get_boolean(v);
				}
				if (debug_log_ref()) std::fprintf(stderr, "[libunity] %s -> key=%s vis=%d prog=%.2f urgent=%d\n", app_uri, key.c_str(), st.progress_visible, st.progress, st.urgent);
				if (!st.progress_visible && !st.count_visible && !st.urgent) entries().erase(key);
				refresh_task_buttons_visuals();
			}
			if (props) g_variant_iter_free(props);
		}, nullptr, nullptr);
}

inline bool ensure_libunity_shim(bool enable) {
	std::string dir = std::string(g_get_user_data_dir()) + "/thunarcpp-unity";
#ifdef THUNARCPP_UNITY_SHIM_DIR
	if (g_file_test(THUNARCPP_UNITY_SHIM_DIR "/libunity.so.9", G_FILE_TEST_EXISTS)) dir = THUNARCPP_UNITY_SHIM_DIR;
#endif
	if (char self_exe[4096] = {0}; readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1) > 0) {
		std::string bdir = std::filesystem::path(self_exe).parent_path().string();
		if (g_file_test((bdir + "/libunity.so.9").c_str(), G_FILE_TEST_EXISTS)) dir = bdir;
	}
	std::string so_path = dir + "/libunity.so.9";
	std::string ld_cur = g_getenv("LD_LIBRARY_PATH") ? g_getenv("LD_LIBRARY_PATH") : "";
	auto strip_dir = [&](std::string val) {
		std::string out; size_t pos = 0;
		while (pos <= val.size()) {
			size_t col = val.find(':', pos);
			std::string tok = (col == std::string::npos) ? val.substr(pos) : val.substr(pos, col - pos);
			if (!tok.empty() && tok != dir) { if (!out.empty()) out += ':'; out += tok; }
			if (col == std::string::npos) break;
			pos = col + 1;
		}
		return out;
	};
	std::string clean_ld = strip_dir(ld_cur);
	auto sync_dbus_env = []() {
		g_spawn_command_line_async("dbus-update-activation-environment XDG_CURRENT_DESKTOP LD_LIBRARY_PATH 2>/dev/null; [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd XDG_CURRENT_DESKTOP LD_LIBRARY_PATH", nullptr);
	};
	const char* xdg_cur = g_getenv("XDG_CURRENT_DESKTOP");
	if (!enable) {
		bool xdg_changed = false;
		if (xdg_cur && (std::strcmp(xdg_cur, "Unity") == 0 || std::strcmp(xdg_cur, "Unity:Thunar++:XFCE") == 0)) {
			setenv("XDG_CURRENT_DESKTOP", "Thunar++:XFCE", 1);
			xdg_changed = true;
		}
		if (clean_ld != ld_cur) {
			if (clean_ld.empty()) unsetenv("LD_LIBRARY_PATH");
			else setenv("LD_LIBRARY_PATH", clean_ld.c_str(), 1);
			xdg_changed = true;
		}
		if (xdg_changed) sync_dbus_env();
		return true;
	}
	if (!xdg_cur || !*xdg_cur || std::strcmp(xdg_cur, "XFCE") == 0 || std::strcmp(xdg_cur, "Unity") == 0 || std::strstr(xdg_cur, "Thunar++") != nullptr)
		setenv("XDG_CURRENT_DESKTOP", "Unity:Thunar++:XFCE", 1);
	g_mkdir_with_parents(dir.c_str(), 0755);
	std::string next_ld = clean_ld.empty() ? dir : (dir + ":" + clean_ld);
	setenv("LD_LIBRARY_PATH", next_ld.c_str(), 1);
	sync_dbus_env();
	return g_file_test(so_path.c_str(), G_FILE_TEST_EXISTS);
}

inline void set_window_progress(uintptr_t xid, bool visible, double progress, bool urgent = false) {
	if (xid == 0) return;
	if (!visible && !urgent) {
		win_entries().erase(xid);
	} else {
		auto& st = win_entries()[xid];
		st.progress = std::clamp(progress, 0.0, 1.0);
		st.progress_visible = visible;
		st.urgent = urgent;
	}
	refresh_task_buttons_visuals();
}

inline void set_enabled(bool en, GDBusConnection* conn = nullptr, GtkWidget* task_box = nullptr) {
	enabled_ref() = en;
	if (conn && bus_ref() != conn) {
		if (bus_ref()) g_object_unref(bus_ref());
		bus_ref() = G_DBUS_CONNECTION(g_object_ref(conn));
	}
	if (task_box) set_task_box(task_box);
	ensure_libunity_shim(en);
	if (en) start(bus_ref(), task_box_ref());
	else stop();
}

} // namespace unity_service

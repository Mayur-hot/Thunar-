#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sys/statvfs.h>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include "app_state.hpp"
#include "xfce_integration.hpp"

struct DrivePrefEntry {
	bool automount = false;
	bool hidden = false;
};

inline std::unordered_map<std::string, DrivePrefEntry>& get_drive_prefs_map() {
	static std::unordered_map<std::string, DrivePrefEntry> m;
	static fs::file_time_type last_mt{};
	static bool loaded = false;
	fs::path dp_path = ThunarConfig::get_ini_path().parent_path() / "drive_prefs.ini";
	std::error_code ec;
	auto cur_mt = fs::exists(dp_path, ec) ? fs::last_write_time(dp_path, ec) : fs::file_time_type{};
	if (!loaded || cur_mt != last_mt) {
		loaded = true;
		last_mt = cur_mt;
		m.clear();
		std::ifstream in(dp_path);
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			size_t t1 = ln.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : ln.find('\t', t1 + 1);
			if (t2 == std::string::npos) continue;
			std::string id = ln.substr(0, t1);
			bool am = (ln.substr(t1 + 1, t2 - t1 - 1) == "1");
			bool hd = (ln.substr(t2 + 1) == "1");
			if (!id.empty() && (am || hd)) m[id] = {am && !hd, hd};
		}
	}
	return m;
}

inline void save_drive_prefs_map() {
	std::ostringstream out;
	for (const auto& kv : get_drive_prefs_map()) {
		if (kv.second.automount || kv.second.hidden)
			out << kv.first << "\t" << (kv.second.automount ? "1" : "0") << "\t" << (kv.second.hidden ? "1" : "0") << "\n";
	}
	atomic_write_file(ThunarConfig::get_ini_path().parent_path() / "drive_prefs.ini", out.str());
}

inline std::string get_gvolume_pref_id(GVolume* vol) {
	if (!vol) return "";
	char* id = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UUID);
	if (!id || !*id) { g_free(id); id = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE); }
	std::string res = id ? id : "";
	g_free(id);
	return res;
}

inline bool is_gvolume_user_hidden(GVolume* vol, bool show_hidden_drives = false) {
	if (show_hidden_drives || !vol) return false;
	std::string id = get_gvolume_pref_id(vol);
	if (id.empty()) return false;
	const auto& m = get_drive_prefs_map();
	auto it = m.find(id);
	return (it != m.end() && it->second.hidden);
}

inline void trigger_lazy_automount_volumes(GVolumeMonitor* shared_vmon = nullptr) {
	GVolumeMonitor* vmon = shared_vmon ? G_VOLUME_MONITOR(g_object_ref(shared_vmon)) : g_volume_monitor_get();
	GList* vols = g_volume_monitor_get_volumes(vmon);
	const auto& m = get_drive_prefs_map();
	for (GList* l = vols; l != nullptr; l = l->next) {
		GVolume* vol = G_VOLUME(l->data);
		GMount* mnt = g_volume_get_mount(vol);
		if (mnt) { g_object_unref(mnt); continue; }
		if (!g_volume_can_mount(vol) || g_object_get_data(G_OBJECT(vol), "tpp_automounted") || g_object_get_data(G_OBJECT(vol), "tpp_mounting")) continue;
		std::string id = get_gvolume_pref_id(vol);
		auto it = m.find(id);
		if (it != m.end() && it->second.automount && !it->second.hidden) {
			g_object_set_data(G_OBJECT(vol), "tpp_automounted", GINT_TO_POINTER(1));
			g_object_set_data(G_OBJECT(vol), "tpp_mounting", GINT_TO_POINTER(1));
			g_volume_mount(vol, G_MOUNT_MOUNT_NONE, nullptr, nullptr, +[](GObject* src, GAsyncResult* res, gpointer) {
				GError* err = nullptr;
				g_volume_mount_finish(G_VOLUME(src), res, &err);
				if (err) g_error_free(err);
				g_object_set_data(src, "tpp_mounting", nullptr);
			}, nullptr);
		}
	}
	g_list_free_full(vols, g_object_unref);
	g_object_unref(vmon);
}

struct DriveTileEntry {
	std::string display_name;
	std::string mount_path;
	std::string device_path;
	std::string fs_type;
	bool is_linux_root = false;
	bool is_removable = false;
	bool is_mounted = false;
	uintmax_t total_bytes = 0;
	uintmax_t free_bytes = 0;
	std::string vol_id;
	bool automount = false;
	bool is_hidden = false;
	GVolume* volume = nullptr;
};

std::string fmt_drive_gb(uintmax_t bytes);
bool query_real_statvfs(const std::string& path, struct statvfs& vfs);
bool is_hidden_gvolume(GVolume* vol);
std::vector<DriveTileEntry> collect_win7_drives(GVolumeMonitor* shared_vmon = nullptr, SortField sort_field = SortField::NAME, bool sort_asc = true, bool show_hidden_drives = false);
GdkPixbuf* render_drive_pie_pixbuf(uintmax_t used_b, uintmax_t free_b, uintmax_t total_b);
GtkWidget* build_win7_drive_view(AppState* app, TabContext* tab);

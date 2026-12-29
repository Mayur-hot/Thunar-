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
#include "unity_service.hpp"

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

inline std::unordered_set<std::string>& automount_attempted_ids() {
	static std::unordered_set<std::string> s;
	return s;
}

inline void trigger_lazy_automount_volumes(GVolumeMonitor* shared_vmon = nullptr, bool force_retry = false) {
	GVolumeMonitor* vmon = shared_vmon ? G_VOLUME_MONITOR(g_object_ref(shared_vmon)) : g_volume_monitor_get();
	if (!vmon) return;
	GList* vols = g_volume_monitor_get_volumes(vmon);
	const auto m = get_drive_prefs_map();
	auto& attempted = automount_attempted_ids();
	std::unordered_set<std::string> proc_mounted_devs;
	{
		std::ifstream pm("/proc/mounts");
		std::string pdev, pmnt, pfst;
		while (pm >> pdev >> pmnt >> pfst) {
			if (pdev.rfind("/dev/", 0) == 0) proc_mounted_devs.insert(pdev);
			pm.ignore(4096, '\n');
		}
	}
	for (GList* l = vols; l != nullptr; l = l->next) {
		GVolume* vol = G_VOLUME(l->data);
		if (!vol || !G_IS_VOLUME(vol)) continue;
		GMount* mnt = g_volume_get_mount(vol);
		if (mnt) { g_object_unref(mnt); continue; }
		if (char* udev = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE)) {
			bool already = proc_mounted_devs.count(udev) > 0;
			if (already && unity_service::debug_log_ref())
				std::fprintf(stderr, "[automount] %s is already mounted in /proc/mounts\n", udev);
			g_free(udev);
			if (already) continue;
		}
		if (!g_volume_can_mount(vol)) continue;
		std::string id = get_gvolume_pref_id(vol);
		if (id.empty()) continue;
		auto it = m.find(id);
		if (it == m.end() || !it->second.automount || it->second.hidden) continue;
		if (!force_retry && attempted.count(id)) continue;
		attempted.insert(id);
		GMountOperation* op = g_mount_operation_new();
		g_mount_operation_set_anonymous(op, TRUE);
		g_signal_connect(op, "ask-password", G_CALLBACK(+[](GMountOperation* o, const gchar*, const gchar*, const gchar*, GAskPasswordFlags, gpointer) {
			g_mount_operation_reply(o, G_MOUNT_OPERATION_ABORTED);
		}), nullptr);
		g_signal_connect(op, "ask-question", G_CALLBACK(+[](GMountOperation* o, const gchar*, const gchar**, gpointer) {
			g_mount_operation_reply(o, G_MOUNT_OPERATION_ABORTED);
		}), nullptr);
		GCancellable* canc = g_cancellable_new();
		guint tid = g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 8, +[](gpointer c) -> gboolean {
			g_cancellable_cancel(G_CANCELLABLE(c));
			return G_SOURCE_REMOVE;
		}, g_object_ref(canc), g_object_unref);
		struct AutoMntCtx { GVolume* vol; GCancellable* canc; guint tid; };
		auto* amc = new AutoMntCtx{G_VOLUME(g_object_ref(vol)), canc, tid};
		g_volume_mount(vol, G_MOUNT_MOUNT_NONE, op, canc, +[](GObject* src, GAsyncResult* res, gpointer d) {
			auto* c = static_cast<AutoMntCtx*>(d);
			if (c->tid != 0) g_source_remove(c->tid);
			GError* err = nullptr;
			if (!g_volume_mount_finish(G_VOLUME(src), res, &err) && err) {
				if (unity_service::debug_log_ref())
					std::fprintf(stderr, "[automount] mount error: %s\n", err->message);
				g_error_free(err);
			}
			g_object_unref(c->canc);
			g_object_unref(c->vol);
			delete c;
		}, amc);
		g_object_unref(op);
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

#include "drive_view.hpp"
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <memory>
#include <thread>
#include <filesystem>
#include "app_state.hpp"
#include "i18n.hpp"

namespace fs = std::filesystem;

void navigate_to(AppState* app, TabContext* tab, const std::string& path);
void refresh_sidebar(AppState* app);
void create_new_tab(AppState* app, const std::string& path);
void show_multi_properties_dialog(AppState* app, const std::vector<std::string>& paths);
void update_addressbar(AppState* app, const std::string& path);
void eject_or_unmount_path_volume(AppState* app, const std::string& mount_path, bool eject);
GtkWidget* add_menu_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data, const char* icon_name);
void set_preview_pixbuf(AppState* app, GdkPixbuf* pb);
void set_preview_icon(AppState* app, const char* icon_name);


std::string fmt_drive_gb(uintmax_t bytes) {
	const char* u[] = {"B", "KB", "MB", "GB", "TB"};
	int i = 0;
	double v = static_cast<double>(bytes);
	while (v >= 1024.0 && i < 4) { v /= 1024.0; ++i; }
	char buf[48];
	snprintf(buf, sizeof(buf), (i >= 2 ? "%.1f %s" : "%.0f %s"), v, u[i]);
	return buf;
}

bool query_real_statvfs(const std::string& path, struct statvfs& vfs) {
	if (path.empty() || path.find("/gvfs") != std::string::npos) return false;
	struct stat st_p{};
	static std::unordered_map<dev_t, std::pair<guint64, struct statvfs>> sv_cache;
	guint64 now_us = g_get_monotonic_time();
	bool has_dev = (stat(path.c_str(), &st_p) == 0);
	if (has_dev) {
		auto cit = sv_cache.find(st_p.st_dev);
		if (cit != sv_cache.end() && (now_us - cit->second.first) < 3000000ULL) {
			vfs = cit->second.second;
			return true;
		}
	}
	if (statvfs(path.c_str(), &vfs) != 0 || vfs.f_blocks == 0) return false;
	uintmax_t tot = static_cast<uintmax_t>(vfs.f_blocks) * vfs.f_frsize;
	if (tot >= (64ULL << 40)) {
		for (const char* cand : {"/run/initramfs/memory/data", "/lib/live/mount/medium", "/cdrom"}) {
			struct statvfs cv{};
			if (statvfs(cand, &cv) == 0 && cv.f_blocks > 0 && (static_cast<uintmax_t>(cv.f_blocks) * cv.f_frsize) < (64ULL << 40)) {
				vfs = cv;
				break;
			}
		}
	}
	uintmax_t real_tot = static_cast<uintmax_t>(vfs.f_blocks) * vfs.f_frsize;
	bool ok = (real_tot > 0 && real_tot < (64ULL << 40));
	if (ok && has_dev) {
		if (sv_cache.size() > 64) sv_cache.clear();
		sv_cache[st_p.st_dev] = {now_us, vfs};
	}
	return ok;
}

void fill_statvfs_space(DriveTileEntry& d) {
	struct statvfs vfs{};
	if (d.is_mounted && query_real_statvfs(d.mount_path, vfs)) {
		d.total_bytes = static_cast<uintmax_t>(vfs.f_blocks) * vfs.f_frsize;
		d.free_bytes = static_cast<uintmax_t>(vfs.f_bavail) * vfs.f_frsize;
	}
}

bool is_hidden_system_partition(const std::string& dev_path, const std::string& mpath, std::string& out_fstype) {
	if (!mpath.empty()) {
		if (mpath == "/" || mpath == "/boot" || mpath.rfind("/boot/", 0) == 0 ||
		    mpath == "/efi" || mpath.rfind("/efi/", 0) == 0 ||
		    mpath == "/recovery" || mpath.rfind("/snap/", 0) == 0 ||
		    mpath.rfind("/var/snap/", 0) == 0 || mpath.rfind("/sys/", 0) == 0 ||
		    mpath.rfind("/run/", 0) == 0) return true;
	}
	struct stat st{};
	if (dev_path.empty() || stat(dev_path.c_str(), &st) != 0 || !S_ISBLK(st.st_mode)) return false;
	char udev_p[64];
	snprintf(udev_p, sizeof(udev_p), "/run/udev/data/b%u:%u", major(st.st_rdev), minor(st.st_rdev));
	std::ifstream uf(udev_p);
	std::string line, part_type, part_name, fs_label, usage, pflags;
	bool udisks_ignore = false;
	while (std::getline(uf, line)) {
		if (line.rfind("E:ID_FS_TYPE=", 0) == 0 && out_fstype.empty()) out_fstype = line.substr(13);
		else if (line.rfind("E:ID_FS_USAGE=", 0) == 0) usage = line.substr(14);
		else if (line.rfind("E:ID_PART_ENTRY_TYPE=", 0) == 0) part_type = line.substr(21);
		else if (line.rfind("E:ID_PART_ENTRY_NAME=", 0) == 0) part_name = line.substr(21);
		else if (line.rfind("E:ID_FS_LABEL=", 0) == 0) fs_label = line.substr(14);
		else if (line.rfind("E:ID_PART_ENTRY_FLAGS=", 0) == 0) pflags = line.substr(22);
		else if (line == "E:UDISKS_IGNORE=1") udisks_ignore = true;
	}
	if (udisks_ignore) return true;
	if (!usage.empty() && usage != "filesystem") return true;
	for (char& c : part_type) c = static_cast<char>(g_ascii_tolower(c));
	if (part_type == "c12a7328-f81f-11d2-ba4b-00a0c93ec93b" || // EFI System Partition
	    part_type == "e3c9e316-0b5c-4db8-817d-f92df00215ae" || // Microsoft Reserved (MSR)
	    part_type == "de94bba4-06d1-4d40-a16a-bfd50179d6ac" || // Windows Recovery (WinRE)
	    part_type == "21686148-6449-6e6f-744e-656564454649" || // BIOS boot
	    part_type == "0xef" || part_type == "0x27" || part_type == "0x1b" ||
	    part_type == "0x1c" || part_type == "0x1e" || part_type == "0x11" ||
	    part_type == "0x14" || part_type == "0x16") return true;
	if (!pflags.empty()) {
		uint64_t fl = std::strtoull(pflags.c_str(), nullptr, 0);
		if (fl & ((1ULL << 62) | (1ULL << 63))) return true; // GPT Hidden / No-Automount
	}
	std::string tag = part_name + " " + fs_label;
	for (char& c : tag) c = static_cast<char>(g_ascii_tolower(c));
	std::string lbl_low = fs_label;
	for (char& c : lbl_low) c = static_cast<char>(g_ascii_tolower(c));
	if (tag.find("efi") != std::string::npos || tag.find("system reserved") != std::string::npos ||
	    tag.find("microsoft reserved") != std::string::npos || tag.find("recovery") != std::string::npos ||
	    tag.find("winre") != std::string::npos || tag.find("bios_rvy") != std::string::npos ||
	    tag.find("hp_tools") != std::string::npos || lbl_low == "rec") return true;
	return false;
}

bool is_hidden_gvolume(GVolume* vol) {
	if (!vol) return false;
	char* did = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
	std::string dpath = did ? did : "";
	g_free(did);
	std::string mchk, dfst;
	if (GMount* mnt = g_volume_get_mount(vol)) {
		if (GFile* r0 = g_mount_get_root(mnt)) {
			if (char* p0 = g_file_get_path(r0)) { mchk = p0; g_free(p0); }
			g_object_unref(r0);
		}
		g_object_unref(mnt);
	}
	return is_hidden_system_partition(dpath, mchk, dfst);
}

std::string get_dev_fstype_fast(const std::string& dev_path, const std::unordered_map<std::string, std::string>& mounts_map) {
	auto mit = mounts_map.find(dev_path);
	if (mit != mounts_map.end()) return mit->second;
	std::string fst;
	is_hidden_system_partition(dev_path, "", fst);
	return fst;
}

std::unordered_map<std::string, std::string> read_dev_fstypes() {
	std::unordered_map<std::string, std::string> out;
	std::ifstream m("/proc/mounts");
	std::string dev, mnt, fst;
	while (m >> dev >> mnt >> fst) {
		if (dev.rfind("/dev/", 0) == 0) out[dev] = fst;
		m.ignore(4096, '\n');
	}
	return out;
}

std::vector<DriveTileEntry> collect_win7_drives(GVolumeMonitor* shared_vmon, SortField sort_field, bool sort_asc, bool show_hidden_drives) {
	std::vector<DriveTileEntry> result;
	auto fstypes = read_dev_fstypes();

	DriveTileEntry linux_root;
	linux_root.display_name = "Linux /";
	linux_root.mount_path = "/";
	{ std::ifstream pm("/proc/mounts"); std::string d, m, t; while (pm >> d >> m >> t) { if (m == "/" && d != "rootfs") linux_root.fs_type = t; pm.ignore(4096, '\n'); } if (linux_root.fs_type.empty()) linux_root.fs_type = "linux"; }
	linux_root.is_linux_root = true;
	linux_root.is_mounted = true;
	fill_statvfs_space(linux_root);
	result.push_back(std::move(linux_root));

	std::vector<DriveTileEntry> ntfs_drives;
	GVolumeMonitor* vmon = shared_vmon ? G_VOLUME_MONITOR(g_object_ref(shared_vmon)) : g_volume_monitor_get();
	GList* vols = g_volume_monitor_get_volumes(vmon);
	for (GList* l = vols; l != nullptr; l = l->next) {
		GVolume* vol = G_VOLUME(l->data);
		char* dev_id = g_volume_get_identifier(vol, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
		std::string dev = dev_id ? dev_id : "";
		g_free(dev_id);

		GMount* mnt = g_volume_get_mount(vol);
		std::string mpath;
		if (mnt) {
			GFile* rt = g_mount_get_root(mnt);
			char* mp = rt ? g_file_get_path(rt) : nullptr;
			if (mp) { mpath = mp; g_free(mp); }
			if (rt) g_object_unref(rt);
		}
		if (mpath == "/") { if (mnt) g_object_unref(mnt); continue; }

		std::string fst = !dev.empty() ? get_dev_fstype_fast(dev, fstypes) : "";
		if (is_hidden_system_partition(dev, mpath, fst)) { if (mnt) g_object_unref(mnt); continue; }
		std::string vid = get_gvolume_pref_id(vol);
		auto dpit = get_drive_prefs_map().find(vid);
		bool u_hidden = (dpit != get_drive_prefs_map().end() && dpit->second.hidden);
		bool u_auto = (dpit != get_drive_prefs_map().end() && dpit->second.automount && !u_hidden);
		if (u_hidden && !show_hidden_drives) { if (mnt) g_object_unref(mnt); continue; }
		bool is_real_fs = (!fst.empty() && fst != "swap" && fst != "squashfs" && fst != "iso9660" &&
		                   dev.rfind("/dev/loop", 0) != 0 && dev.rfind("/dev/zram", 0) != 0);
		if (!is_real_fs) { if (mnt) g_object_unref(mnt); continue; }

		char* vn = g_volume_get_name(vol);
		std::string base_lbl = (vn && *vn) ? vn : "Local Disk";
		g_free(vn);

		std::string disp_fs = (fst == "ntfs" || fst == "ntfs3" || fst == "fuseblk") ? "NTFS"
		                    : (fst == "vfat" ? "FAT32" : fst);
		if (disp_fs == fst) for (char& c : disp_fs) c = static_cast<char>(g_ascii_toupper(c));

		DriveTileEntry d;
		d.display_name = base_lbl;
		d.mount_path = mpath;
		d.device_path = dev;
		d.fs_type = disp_fs;
		d.is_mounted = !mpath.empty();
		GDrive* drv = g_volume_get_drive(vol);
		d.is_removable = drv ? g_drive_is_removable(drv) : false;
		if (drv) g_object_unref(drv);
		d.vol_id = vid;
		d.automount = u_auto;
		d.is_hidden = u_hidden;
		if (!d.is_mounted) d.volume = G_VOLUME(g_object_ref(vol));
		fill_statvfs_space(d);
		ntfs_drives.push_back(std::move(d));
		if (mnt) g_object_unref(mnt);
	}
	g_list_free_full(vols, g_object_unref);
	g_object_unref(vmon);

	std::sort(ntfs_drives.begin(), ntfs_drives.end(), [](const DriveTileEntry& a, const DriveTileEntry& b) {
		gchar* ka = g_utf8_collate_key_for_filename(a.device_path.c_str(), -1);
		gchar* kb = g_utf8_collate_key_for_filename(b.device_path.c_str(), -1);
		int cmp = (ka && kb) ? std::strcmp(ka, kb) : a.device_path.compare(b.device_path);
		g_free(ka); g_free(kb);
		return cmp < 0;
	});
	char letter = 'C';
	for (auto& d : ntfs_drives) {
		if (letter <= 'Z') {
			d.display_name += std::string(" (") + letter + ":)";
			++letter;
		}
		result.push_back(std::move(d));
	}
	if (result.size() > 2) {
		std::sort(result.begin() + 1, result.end(), [sort_field, sort_asc](const DriveTileEntry& a, const DriveTileEntry& b) {
			int cmp = 0;
			if (sort_field == SortField::SIZE) {
				cmp = (a.total_bytes < b.total_bytes) ? -1 : (a.total_bytes > b.total_bytes ? 1 : 0);
			}
			if (cmp == 0) cmp = g_ascii_strcasecmp(a.display_name.c_str(), b.display_name.c_str());
			return sort_asc ? (cmp < 0) : (cmp > 0);
		});
	}
	return result;
}


double get_effective_ui_dpi() {
	if (GtkSettings* gs = gtk_settings_get_default()) {
		gint xft = 0;
		g_object_get(gs, "gtk-xft-dpi", &xft, nullptr);
		if (xft > 0) return static_cast<double>(xft) / 1024.0;
	}
	if (GdkScreen* scr = gdk_screen_get_default()) {
		double r = gdk_screen_get_resolution(scr);
		if (r > 0.0) return r;
	}
	return 96.0;
}

GdkPixbuf* render_drive_pie_pixbuf(uintmax_t used_b, uintmax_t free_b, uintmax_t total_b) {
	double sc = std::clamp(get_effective_ui_dpi() / 96.0, 1.0, 3.0) * 2.0;
	const int W = static_cast<int>(220 * sc + 0.5), H = static_cast<int>(142 * sc + 0.5);
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
	cairo_t* cr = cairo_create(surf);

	double frac = (total_b > 0) ? std::clamp(static_cast<double>(used_b) / static_cast<double>(total_b), 0.0, 1.0) : 0.0;
	const double cx = W * 0.5, cy = 54.0 * sc, r = 44.0 * sc;
	const double start_a = -M_PI * 0.5;
	const double used_a = start_a + frac * 2.0 * M_PI;

	// Free slice (classic Windows Properties magenta-violet)
	cairo_move_to(cr, cx, cy);
	cairo_arc(cr, cx, cy, r, used_a, start_a + 2.0 * M_PI);
	cairo_close_path(cr);
	cairo_set_source_rgb(cr, 0.72, 0.34, 0.78);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.55);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);

	// Used slice (Windows blue, or red >= 90%)
	if (frac > 0.002) {
		cairo_move_to(cr, cx, cy);
		cairo_arc(cr, cx, cy, r, start_a, used_a);
		cairo_close_path(cr);
		if (frac >= 0.90) cairo_set_source_rgb(cr, 0.85, 0.22, 0.22);
		else cairo_set_source_rgb(cr, 0.16, 0.49, 0.84);
		cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.55);
		cairo_set_line_width(cr, 1.2);
		cairo_stroke(cr);
	}

	// Legend swatches
	const double sw = 10.0 * sc, ly = 112.0 * sc, ty = 121.0 * sc;
	cairo_rectangle(cr, 12.0 * sc, ly, sw, sw);
	if (frac >= 0.90) cairo_set_source_rgb(cr, 0.85, 0.22, 0.22);
	else cairo_set_source_rgb(cr, 0.16, 0.49, 0.84);
	cairo_fill(cr);

	cairo_rectangle(cr, 114.0 * sc, ly, sw, sw);
	cairo_set_source_rgb(cr, 0.72, 0.34, 0.78);
	cairo_fill(cr);

	cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 10.5 * sc);
	cairo_set_source_rgb(cr, 0.45, 0.50, 0.56);
	std::string u_lbl = "Used: " + fmt_drive_gb(used_b);
	std::string f_lbl = "Free: " + fmt_drive_gb(free_b);
	cairo_move_to(cr, 25.0 * sc, ty);
	cairo_show_text(cr, u_lbl.c_str());
	cairo_move_to(cr, 127.0 * sc, ty);
	cairo_show_text(cr, f_lbl.c_str());

	cairo_destroy(cr);
	GdkPixbuf* pb = gdk_pixbuf_get_from_surface(surf, 0, 0, W, H);
	cairo_surface_destroy(surf);
	return pb;
}

void defer_navigate_drive(AppState* app, uint64_t tid, const std::string& mpath) {
	if (!app || tid == 0 || mpath.empty()) return;
	if (app->window && GTK_IS_WIDGET(app->window)) pulse_window_launch_cursor(app->window, 650);
	struct NavReq { AppState* app; uint64_t tid; std::string path; };
	auto* req = new NavReq{app, tid, mpath};
	g_idle_add(+[](gpointer d) -> gboolean {
		std::unique_ptr<NavReq> h(static_cast<NavReq*>(d));
		if (h->app && h->app->window) {
			auto it = h->app->tabs_by_id.find(h->tid);
			if (it != h->app->tabs_by_id.end()) navigate_to(h->app, it->second, h->path);
		}
		return G_SOURCE_REMOVE;
	}, req);
}

void mount_and_open_drive_tile(AppState* app, uint64_t tab_id, GVolume* vol) {
	if (!app || !vol) return;
	if (GMount* existing = g_volume_get_mount(vol)) {
		if (GFile* rt = g_mount_get_root(existing)) {
			if (char* mp = g_file_get_path(rt)) { defer_navigate_drive(app, tab_id, mp); g_free(mp); }
			g_object_unref(rt);
		}
		g_object_unref(existing);
		return;
	}
	if (g_object_get_data(G_OBJECT(vol), "tpp_mounting")) return;
	g_object_set_data(G_OBJECT(vol), "tpp_mounting", GINT_TO_POINTER(1));
	if (app->window && GTK_IS_WIDGET(app->window)) set_window_busy_cursor(app->window, true);
	GtkWindow* pwin = (app->window && GTK_IS_WINDOW(app->window)) ? GTK_WINDOW(app->window) : nullptr;
	GMountOperation* op = gtk_mount_operation_new(pwin);
	struct MountOpenCtx { AppState* app; GtkWidget* win; uint64_t tid; GVolume* vol; };
	auto* ctx = new MountOpenCtx{app, app->window, tab_id, G_VOLUME(g_object_ref(vol))};
	if (ctx->win) g_object_add_weak_pointer(G_OBJECT(ctx->win), reinterpret_cast<gpointer*>(&ctx->win));
	g_volume_mount(vol, G_MOUNT_MOUNT_NONE, op, nullptr, +[](GObject* src, GAsyncResult* res, gpointer d) {
		std::unique_ptr<MountOpenCtx> c(static_cast<MountOpenCtx*>(d));
		GtkWidget* wref = c->win;
		if (wref) g_object_remove_weak_pointer(G_OBJECT(wref), reinterpret_cast<gpointer*>(&c->win));
		GVolume* v = G_VOLUME(src);
		GError* err = nullptr;
		if (g_volume_mount_finish(v, res, &err)) {
			if (GMount* mnt = g_volume_get_mount(v)) {
				GFile* rt = g_mount_get_root(mnt);
				if (char* mp = rt ? g_file_get_path(rt) : nullptr) {
					if (wref && GTK_IS_WINDOW(wref) && c->app && c->app->window == wref) {
						auto it = c->app->tabs_by_id.find(c->tid);
						if (c->tid != 0 && it != c->app->tabs_by_id.end()) defer_navigate_drive(c->app, c->tid, mp);
					}
					g_free(mp);
				}
				if (rt) g_object_unref(rt);
				g_object_unref(mnt);
			}
		} else if (err) {
			if (wref && GTK_IS_WINDOW(wref) && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
				std::string emsg = err->message ? err->message : "Unknown error";
				if (emsg.find("Windows is hibernated") != std::string::npos || emsg.find("refused to mount") != std::string::npos) {
					emsg += "\n\nTip: Disable Windows Fast Startup or run: sudo ntfsfix /dev/sdXN";
				}
				GtkWidget* md = gtk_message_dialog_new(GTK_WINDOW(wref), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
					"Unable to mount drive: %s", emsg.c_str());
				gtk_dialog_run(GTK_DIALOG(md));
				gtk_widget_destroy(md);
			}
			g_error_free(err);
		}
		if (wref && GTK_IS_WIDGET(wref)) set_window_busy_cursor(wref, false);
		g_object_set_data(G_OBJECT(c->vol), "tpp_mounting", nullptr);
		g_object_unref(c->vol);
	}, ctx);
	g_object_unref(op);
}

GtkWidget* build_win7_drive_view(AppState* app, TabContext* tab) {
	if (app && app->window) set_window_busy_cursor(app->window, true);
	struct DvBusyGuard { GtkWidget* w; ~DvBusyGuard() { set_window_busy_cursor(w, false); } } _dvg{app ? app->window : nullptr};
	GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

	GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_container_set_border_width(GTK_CONTAINER(outer), 18);

	GtkWidget* hdr = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(hdr), "<span size='large' weight='bold'>Hard Disk Drives &amp; Devices</span>");
	gtk_widget_set_halign(hdr, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(outer), hdr, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	GtkWidget* loading_lbl = gtk_label_new("Scanning drives & partitions...");
	gtk_widget_set_halign(loading_lbl, GTK_ALIGN_START);
	gtk_widget_set_opacity(loading_lbl, 0.75);
	gtk_box_pack_start(GTK_BOX(outer), loading_lbl, FALSE, FALSE, 4);
	gtk_container_add(GTK_CONTAINER(scroll), outer);
	gtk_widget_show_all(scroll);

	struct AsyncDriveScan {
		AppState* app;
		GtkWidget* win;
		GtkWidget* outer;
		GtkWidget* loading;
		uint64_t tab_id;
		GVolumeMonitor* vmon;
		SortField sf;
		bool asc;
		bool show_hid;
		std::vector<DriveTileEntry> drives;
	};
	auto* scan = new AsyncDriveScan{
		app, app ? app->window : nullptr, outer, loading_lbl, tab ? tab->id : 0,
		(app && app->volume_monitor) ? G_VOLUME_MONITOR(g_object_ref(app->volume_monitor)) : nullptr,
		app ? app->sort_field : SortField::NAME, app ? app->sort_ascending : true,
		app && app->config.show_hidden_drives, {}
	};
	if (scan->win) g_object_add_weak_pointer(G_OBJECT(scan->win), reinterpret_cast<gpointer*>(&scan->win));
	g_object_add_weak_pointer(G_OBJECT(scan->outer), reinterpret_cast<gpointer*>(&scan->outer));

	std::thread([scan]() {
		scan->drives = collect_win7_drives(scan->vmon, scan->sf, scan->asc, scan->show_hid);
		g_main_context_invoke(nullptr, +[](gpointer ptr) -> gboolean {
			std::unique_ptr<AsyncDriveScan> h(static_cast<AsyncDriveScan*>(ptr));
			if (h->vmon) g_object_unref(h->vmon);
			GtkWidget* wref = h->win;
			GtkWidget* oref = h->outer;
			if (wref) g_object_remove_weak_pointer(G_OBJECT(wref), reinterpret_cast<gpointer*>(&h->win));
			if (oref) g_object_remove_weak_pointer(G_OBJECT(oref), reinterpret_cast<gpointer*>(&h->outer));
			if (!wref || !oref || !GTK_IS_WIDGET(oref) || !h->app || h->app->window != wref) return G_SOURCE_REMOVE;
			if (h->loading && GTK_IS_WIDGET(h->loading)) gtk_widget_destroy(h->loading);
			AppState* app = h->app;
			GtkWidget* outer = oref;
			uint64_t scan_tid = h->tab_id;
			auto& drives = h->drives;
	bool any_hidden_shown = false;
	for (const auto& dr : drives) if (dr.is_hidden) { any_hidden_shown = true; break; }
	if (app && app->config.show_hidden_drives && any_hidden_shown) {
		GtkWidget* hbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		gtk_style_context_add_class(gtk_widget_get_style_context(hbar), "info");
		gtk_box_pack_start(GTK_BOX(hbar), gtk_image_new_from_icon_name("dialog-information-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
		GtkWidget* hlbl = gtk_label_new("Hidden drives are currently shown (marked Hidden below).");
		gtk_widget_set_halign(hlbl, GTK_ALIGN_START);
		GtkWidget* hbtn = gtk_button_new_with_label(tr("Hide Hidden Drives"));
		auto* hctx = new std::pair<AppState*, GtkWidget*>(app, app->window);
		if (hctx->second) g_object_add_weak_pointer(G_OBJECT(hctx->second), reinterpret_cast<gpointer*>(&hctx->second));
		g_signal_connect_data(hbtn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* pr = static_cast<std::pair<AppState*, GtkWidget*>*>(d);
			if (!pr->second || !pr->first || pr->first->window != pr->second) return;
			AppState* a = pr->first;
			a->config.show_hidden_drives = false;
			ThunarConfig::set_ini_bool("/misc-show-hidden-drives", false);
			refresh_sidebar(a);
			std::vector<uint64_t> comp_tids;
			for (const auto& kv : a->tabs_by_id) if (kv.second && kv.second->current_path == "computer:///") comp_tids.push_back(kv.first);
			for (uint64_t tid : comp_tids) { auto it = a->tabs_by_id.find(tid); if (it != a->tabs_by_id.end()) navigate_to(a, it->second, "computer:///"); }
		})), hctx, [](gpointer d, GClosure*) {
			auto* pr = static_cast<std::pair<AppState*, GtkWidget*>*>(d);
			if (pr->second) g_object_remove_weak_pointer(G_OBJECT(pr->second), reinterpret_cast<gpointer*>(&pr->second));
			delete pr;
		}, static_cast<GConnectFlags>(0));
		gtk_box_pack_start(GTK_BOX(hbar), hlbl, TRUE, TRUE, 0);
		gtk_box_pack_end(GTK_BOX(hbar), hbtn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(outer), hbar, FALSE, FALSE, 2);
	}

	GtkWidget* flow = gtk_flow_box_new();
	gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(flow), app && app->config.single_click_to_open);
	gtk_widget_set_valign(flow, GTK_ALIGN_START);
	gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 6);
	gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 12);
	gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 12);
	gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_SINGLE);

	struct TileClickCtx {
		AppState* app;
		GtkWidget* win;
		uint64_t tab_id;
		std::string mpath;
		GVolume* vol;
		bool is_root;
		std::string disp_name;
		std::string dev_path;
		std::string fs_type;
		uintmax_t total_b;
		uintmax_t free_b;
		std::string vol_id;
		bool automount;
		bool is_hidden;
	};
	auto show_drive_preview = [](TileClickCtx* c) {
		if (!c || !c->win || !c->app || c->app->window != c->win) return;
		std::string sb_msg = c->disp_name;
		if (!c->mpath.empty() && c->total_b > 0)
			sb_msg += "  |  " + fmt_drive_gb(c->free_b) + " free of " + fmt_drive_gb(c->total_b);
		else
			sb_msg += "  |  " + c->fs_type + " (Unmounted)";
		if (c->app->statusbar) {
			gtk_statusbar_pop(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx);
			gtk_statusbar_push(GTK_STATUSBAR(c->app->statusbar), c->app->status_ctx, sb_msg.c_str());
		}
		if (!c->app->preview_revealer || !gtk_revealer_get_reveal_child(GTK_REVEALER(c->app->preview_revealer))) return;
		c->app->media_player.stop();
		gtk_widget_show(c->app->preview_image);
		gtk_widget_hide(c->app->preview_text_scroll);
		gtk_label_set_text(GTK_LABEL(c->app->preview_title), c->disp_name.c_str());
		std::ostringstream meta;
		meta << "File system: " << c->fs_type;
		if (!c->dev_path.empty()) meta << "\nDevice: " << c->dev_path;
		if (!c->mpath.empty() && c->total_b > 0) {
			uintmax_t used = (c->total_b >= c->free_b) ? (c->total_b - c->free_b) : 0;
			if (GdkPixbuf* pie = render_drive_pie_pixbuf(used, c->free_b, c->total_b)) {
				set_preview_pixbuf(c->app, pie);
				g_object_unref(pie);
			}
			int pct = static_cast<int>((used * 100ULL) / c->total_b);
			meta << "\nMount point: " << c->mpath
			     << "\n\nUsed space: " << fmt_drive_gb(used) << " (" << pct << "%)"
			     << "\nFree space: " << fmt_drive_gb(c->free_b)
			     << "\nCapacity: " << fmt_drive_gb(c->total_b);
		} else {
			const char* ico = c->is_root ? "drive-harddisk-system" : "drive-harddisk";
			set_preview_icon(c->app, ico);
			meta << "\nStatus: Unmounted\n\nDouble-click to mount this drive.";
		}
		gtk_label_set_text(GTK_LABEL(c->app->preview_meta), meta.str().c_str());
	};
	for (auto& d : drives) {
		GtkWidget* ebox = gtk_event_box_new();
		gtk_widget_set_size_request(ebox, 275, 76);
		GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
		gtk_container_set_border_width(GTK_CONTAINER(hbox), 8);

		const char* ico_name = d.is_linux_root ? "drive-harddisk-system" : (d.is_removable ? "drive-removable-media" : "drive-harddisk");
		GtkWidget* ico = gtk_image_new_from_icon_name(ico_name, GTK_ICON_SIZE_DIALOG);
		gtk_image_set_pixel_size(GTK_IMAGE(ico), 48);

		GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
		gtk_widget_set_valign(vbox, GTK_ALIGN_CENTER);
		GtkWidget* title = gtk_label_new(nullptr);
		gchar* esc = g_markup_escape_text(d.display_name.c_str(), -1);
		gchar* mk = g_strdup_printf(d.is_hidden ? "<b>%s</b> <span alpha='65%%'>[Hidden]</span>" : "<b>%s</b>", esc);
		gtk_label_set_markup(GTK_LABEL(title), mk);
		gtk_widget_set_halign(title, GTK_ALIGN_START);
		g_free(esc); g_free(mk);
		gtk_box_pack_start(GTK_BOX(vbox), title, FALSE, FALSE, 0);

		if (d.is_mounted && d.total_bytes > 0) {
			uintmax_t used = (d.total_bytes >= d.free_bytes) ? (d.total_bytes - d.free_bytes) : 0;
			double frac = std::clamp(static_cast<double>(used) / static_cast<double>(d.total_bytes), 0.0, 1.0);
			GtkWidget* pbar = gtk_progress_bar_new();
			gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(pbar), frac);
			gtk_widget_set_size_request(pbar, 185, 13);
			GtkStyleContext* psc = gtk_widget_get_style_context(pbar);
			gtk_style_context_add_class(psc, "win7-drive-bar");
			if (frac >= 0.90) gtk_style_context_add_class(psc, "win7-drive-bar-full");
			gtk_box_pack_start(GTK_BOX(vbox), pbar, FALSE, FALSE, 1);

			std::string sub_txt = fmt_drive_gb(d.free_bytes) + " free of " + fmt_drive_gb(d.total_bytes) + (d.is_hidden ? " • Hidden" : "");
			GtkWidget* sub = gtk_label_new(sub_txt.c_str());
			gtk_widget_set_halign(sub, GTK_ALIGN_START);
			gtk_widget_set_opacity(sub, 0.80);
			gtk_box_pack_start(GTK_BOX(vbox), sub, FALSE, FALSE, 0);
		} else {
			GtkWidget* sub = gtk_label_new((d.fs_type + (d.is_hidden ? " Partition • Hidden" : " Partition • Double-click to mount")).c_str());
			gtk_widget_set_halign(sub, GTK_ALIGN_START);
			gtk_widget_set_opacity(sub, 0.70);
			gtk_box_pack_start(GTK_BOX(vbox), sub, FALSE, FALSE, 0);
		}

		gtk_box_pack_start(GTK_BOX(hbox), ico, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(hbox), vbox, TRUE, TRUE, 0);
		gtk_container_add(GTK_CONTAINER(ebox), hbox);

		auto* tctx = new TileClickCtx{app, app ? app->window : nullptr, scan_tid, d.mount_path, d.volume, d.is_linux_root, d.display_name, d.device_path, d.fs_type, d.total_bytes, d.free_bytes, d.vol_id, d.automount, d.is_hidden};
		if (tctx->win) g_object_add_weak_pointer(G_OBJECT(tctx->win), reinterpret_cast<gpointer*>(&tctx->win));
		g_object_set_data_full(G_OBJECT(ebox), "tctx", tctx, [](gpointer p) {
			auto* c = static_cast<TileClickCtx*>(p);
			if (c->win) g_object_remove_weak_pointer(G_OBJECT(c->win), reinterpret_cast<gpointer*>(&c->win));
			if (c->vol) g_object_unref(c->vol);
			delete c;
		});
		gtk_widget_add_events(ebox, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
		if (app && app->config.single_click_to_open) {
			g_signal_connect(ebox, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer) {
				if (GdkWindow* gw = gtk_widget_get_window(w)) {
					GdkCursor* c = gdk_cursor_new_from_name(gdk_window_get_display(gw), "pointer");
					gdk_window_set_cursor(gw, c); if (c) g_object_unref(c);
				}
			}), nullptr);
			g_signal_connect(ebox, "enter-notify-event", G_CALLBACK((+[](GtkWidget* w, GdkEventCrossing*, gpointer) -> gboolean {
				GtkWidget* par = gtk_widget_get_parent(w);
				GtkWidget* fb = par ? gtk_widget_get_parent(par) : nullptr;
				if (!fb || !GTK_IS_FLOW_BOX(fb) || !GTK_IS_FLOW_BOX_CHILD(par)) return FALSE;
				g_object_set_data(G_OBJECT(fb), "hover_child", par);
				struct HD { GtkWidget* fb; GtkWidget* ch; };
				auto* hd = new HD{fb, par};
				g_object_add_weak_pointer(G_OBJECT(fb), (gpointer*)&hd->fb);
				g_object_add_weak_pointer(G_OBJECT(par), (gpointer*)&hd->ch);
				g_timeout_add_full(G_PRIORITY_DEFAULT, 220, +[](gpointer d) -> gboolean {
					auto* h = static_cast<HD*>(d);
					if (h->fb && h->ch && GTK_IS_FLOW_BOX(h->fb) && g_object_get_data(G_OBJECT(h->fb), "hover_child") == h->ch)
						gtk_flow_box_select_child(GTK_FLOW_BOX(h->fb), GTK_FLOW_BOX_CHILD(h->ch));
					return G_SOURCE_REMOVE;
				}, hd, [](gpointer d) {
					auto* h = static_cast<HD*>(d);
					if (h->fb) g_object_remove_weak_pointer(G_OBJECT(h->fb), (gpointer*)&h->fb);
					if (h->ch) g_object_remove_weak_pointer(G_OBJECT(h->ch), (gpointer*)&h->ch);
					delete h;
				});
				return FALSE;
			})), nullptr);
			g_signal_connect(ebox, "leave-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventCrossing*, gpointer) -> gboolean {
				GtkWidget* par = gtk_widget_get_parent(w);
				GtkWidget* fb = par ? gtk_widget_get_parent(par) : nullptr;
				if (fb && GTK_IS_FLOW_BOX(fb) && g_object_get_data(G_OBJECT(fb), "hover_child") == par)
					g_object_set_data(G_OBJECT(fb), "hover_child", nullptr);
				return FALSE;
			}), nullptr);
		}
		g_signal_connect(ebox, "button-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventButton* ev, gpointer p) -> gboolean {
			auto* c = static_cast<TileClickCtx*>(p);
			if (GtkWidget* par = gtk_widget_get_parent(w); par && GTK_IS_FLOW_BOX_CHILD(par)) {
				if (GtkWidget* fb = gtk_widget_get_parent(par); fb && GTK_IS_FLOW_BOX(fb)) {
					gtk_flow_box_select_child(GTK_FLOW_BOX(fb), GTK_FLOW_BOX_CHILD(par));
					gtk_widget_grab_focus(par);
				}
			}
			if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
				return FALSE;
			}
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 3) {
				GtkWidget* menu = create_self_unreffing_menu();
				auto* mc = new TileClickCtx(*c);
				if (mc->win) g_object_add_weak_pointer(G_OBJECT(mc->win), reinterpret_cast<gpointer*>(&mc->win));
				if (mc->vol) g_object_ref(mc->vol);
				g_object_set_data_full(G_OBJECT(menu), "mctx", mc, [](gpointer ptr) {
					auto* x = static_cast<TileClickCtx*>(ptr);
					if (x->win) g_object_remove_weak_pointer(G_OBJECT(x->win), reinterpret_cast<gpointer*>(&x->win));
					if (x->vol) g_object_unref(x->vol);
					delete x;
				});
				if (!c->mpath.empty()) {
					add_menu_item(menu, "Open", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d); defer_navigate_drive(x->app, x->tab_id, x->mpath);
					}), mc, "document-open-symbolic");
					add_menu_item(menu, "Open in New Tab", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d); create_new_tab(x->app, x->mpath);
					}), mc, "tab-new-symbolic");
					if (!c->is_root) {
						gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
						add_menu_item(menu, "Unmount Volume", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
							auto* x = static_cast<TileClickCtx*>(d);
							if (!x || !x->app || x->mpath.empty()) return;
							struct UnmountReq { AppState* app; GtkWidget* win; std::string mpath; };
							auto* req = new UnmountReq{x->app, x->app->window, x->mpath};
							if (req->win) g_object_add_weak_pointer(G_OBJECT(req->win), reinterpret_cast<gpointer*>(&req->win));
							g_idle_add(+[](gpointer p) -> gboolean {
								std::unique_ptr<UnmountReq> h(static_cast<UnmountReq*>(p));
								if (h->win) {
									g_object_remove_weak_pointer(G_OBJECT(h->win), reinterpret_cast<gpointer*>(&h->win));
									if (h->app && h->app->window == h->win) eject_or_unmount_path_volume(h->app, h->mpath, false);
								}
								return G_SOURCE_REMOVE;
							}, req);
						})), mc, "media-eject-symbolic");
					}
					gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
					add_menu_item(menu, "Properties...", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d); show_multi_properties_dialog(x->app, {x->mpath});
					}), mc, "document-properties-symbolic");
				} else if (c->vol) {
					add_menu_item(menu, "Mount Volume", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d); mount_and_open_drive_tile(x->app, 0, x->vol);
					}), mc, "media-mount-symbolic");
					add_menu_item(menu, "Mount and Open", G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d); mount_and_open_drive_tile(x->app, x->tab_id, x->vol);
					}), mc, "document-open-symbolic");
				}
				if (!c->is_root && !c->vol_id.empty()) {
					gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
					auto& cur_prefs = get_drive_prefs_map();
					bool cur_am = (cur_prefs.count(c->vol_id) && cur_prefs[c->vol_id].automount && !c->is_hidden);
					GtkWidget* am_item = add_menu_item(menu, cur_am ? tr("Disable Automount") : tr("Automount"), G_CALLBACK(+[](GtkMenuItem*, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d);
						auto& pref = get_drive_prefs_map()[x->vol_id];
						bool next_on = !(pref.automount && !pref.hidden);
						pref.automount = next_on && !pref.hidden;
						x->automount = pref.automount;
						save_drive_prefs_map();
						if (pref.automount) {
							automount_attempted_ids().erase(x->vol_id);
							g_idle_add(+[](gpointer) -> gboolean {
								trigger_lazy_automount_volumes(nullptr, true);
								return G_SOURCE_REMOVE;
							}, nullptr);
						}
					}), mc, cur_am ? "process-stop-symbolic" : "media-mount-symbolic");
					gtk_widget_set_sensitive(am_item, !c->is_hidden);

					GtkWidget* hd_chk = gtk_check_menu_item_new_with_label(tr("Hide Drive"));
					gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(hd_chk), c->is_hidden);
					g_signal_connect(hd_chk, "toggled", G_CALLBACK(+[](GtkCheckMenuItem* ci, gpointer d) {
						auto* x = static_cast<TileClickCtx*>(d);
						bool hide = gtk_check_menu_item_get_active(ci);
						auto& pref = get_drive_prefs_map()[x->vol_id];
						pref.hidden = hide;
						if (hide) pref.automount = false;
						save_drive_prefs_map();
						if (x->app && x->app->window && GTK_IS_WINDOW(x->app->window)) {
							refresh_sidebar(x->app);
							if (hide && x->app->config.show_hidden_drives && x->app->statusbar) {
								gtk_statusbar_pop(GTK_STATUSBAR(x->app->statusbar), x->app->status_ctx);
								gtk_statusbar_push(GTK_STATUSBAR(x->app->statusbar), x->app->status_ctx, "Drive marked Hidden (still visible while 'Show Hidden Drives' is enabled)");
							}
							auto it = x->app->tabs_by_id.find(x->tab_id);
							if (it != x->app->tabs_by_id.end()) navigate_to(x->app, it->second, "computer:///");
						}
					}), mc);
					gtk_menu_shell_append(GTK_MENU_SHELL(menu), hd_chk);
				}
				gtk_widget_show_all(menu);
				safe_popup_menu_at_pointer(menu, ev);
				return TRUE;
			}
			return FALSE;
		}), tctx);

		gtk_flow_box_insert(GTK_FLOW_BOX(flow), ebox, -1);
	}

	auto* fb_alive = new std::shared_ptr<bool>(std::make_shared<bool>(true));
	g_object_set_data_full(G_OBJECT(flow), "fb_alive", fb_alive, [](gpointer d) {
		auto* sp = static_cast<std::shared_ptr<bool>*>(d);
		**sp = false;
		delete sp;
	});
	gulong sel_hid = g_signal_connect(flow, "selected-children-changed", G_CALLBACK(+[](GtkFlowBox* fb, gpointer d) {
		if (!GTK_IS_FLOW_BOX(fb) || !gtk_widget_get_mapped(GTK_WIDGET(fb)) || g_object_get_data(G_OBJECT(fb), "tearing_down")) return;
		auto* alive_sp = static_cast<std::shared_ptr<bool>*>(g_object_get_data(G_OBJECT(fb), "fb_alive"));
		if (!alive_sp || !(**alive_sp)) return;
		auto fn = reinterpret_cast<void(*)(TileClickCtx*)>(d);
		GList* sel = gtk_flow_box_get_selected_children(fb);
		if (sel) {
			GtkWidget* eb = GTK_IS_BIN(sel->data) ? gtk_bin_get_child(GTK_BIN(sel->data)) : nullptr;
			if (eb && GTK_IS_WIDGET(eb)) {
				if (auto* c = static_cast<TileClickCtx*>(g_object_get_data(G_OBJECT(eb), "tctx"))) fn(c);
			}
			g_list_free(sel);
		}
	}), reinterpret_cast<gpointer>(+show_drive_preview));
	g_signal_connect(flow, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
		g_object_set_data(G_OBJECT(w), "tearing_down", GINT_TO_POINTER(1));
		if (auto* alive_sp = static_cast<std::shared_ptr<bool>*>(g_object_get_data(G_OBJECT(w), "fb_alive"))) **alive_sp = false;
		gulong id = static_cast<gulong>(reinterpret_cast<uintptr_t>(d));
		if (g_signal_handler_is_connected(w, id)) g_signal_handler_disconnect(w, id);
	}), reinterpret_cast<gpointer>(static_cast<uintptr_t>(sel_hid)));
	g_signal_connect(flow, "child-activated", G_CALLBACK(+[](GtkFlowBox* fb, GtkFlowBoxChild* child, gpointer) {
		if (!GTK_IS_FLOW_BOX(fb) || g_object_get_data(G_OBJECT(fb), "tearing_down") || g_object_get_data(G_OBJECT(fb), "navigating")) return;
		auto* alive_sp = static_cast<std::shared_ptr<bool>*>(g_object_get_data(G_OBJECT(fb), "fb_alive"));
		if (!alive_sp || !(**alive_sp) || !GTK_IS_BIN(child)) return;
		GtkWidget* eb = gtk_bin_get_child(GTK_BIN(child));
		auto* c = (eb && GTK_IS_WIDGET(eb)) ? static_cast<TileClickCtx*>(g_object_get_data(G_OBJECT(eb), "tctx")) : nullptr;
		if (!c || !c->win || !GTK_IS_WINDOW(c->win) || !c->app || c->app->window != c->win) return;
		pulse_window_launch_cursor(c->win, 650);
		g_object_set_data(G_OBJECT(fb), "navigating", GINT_TO_POINTER(1));
		AppState* app_p = c->app; uint64_t tid = c->tab_id; std::string mp = c->mpath;
		GVolume* vref = c->vol ? G_VOLUME(g_object_ref(c->vol)) : nullptr;
		if (!mp.empty()) defer_navigate_drive(app_p, tid, mp);
		else if (vref) { mount_and_open_drive_tile(app_p, tid, vref); g_object_unref(vref); }
	}), nullptr);
	gtk_box_pack_start(GTK_BOX(outer), flow, FALSE, FALSE, 0);
	gtk_widget_show_all(outer);
			return G_SOURCE_REMOVE;
		}, scan);
	}).detach();
	return scroll;
}

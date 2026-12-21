#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sys/statvfs.h>
#include <cstdint>
#include <string>
#include <vector>
#include "app_state.hpp"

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
	GVolume* volume = nullptr;
};

std::string fmt_drive_gb(uintmax_t bytes);
bool query_real_statvfs(const std::string& path, struct statvfs& vfs);
bool is_hidden_gvolume(GVolume* vol);
std::vector<DriveTileEntry> collect_win7_drives(GVolumeMonitor* shared_vmon = nullptr, SortField sort_field = SortField::NAME, bool sort_asc = true);
GdkPixbuf* render_drive_pie_pixbuf(uintmax_t used_b, uintmax_t free_b, uintmax_t total_b);
GtkWidget* build_win7_drive_view(AppState* app, TabContext* tab);

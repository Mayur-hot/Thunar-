#pragma once
#ifndef THUNAR_CPP_VERSION
#define THUNAR_CPP_VERSION "1.0.63"
#endif
#include <string>
#include <mutex>
#include <cstdint>
#include <charconv>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <csignal>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gio/gio.h>

namespace fs = std::filesystem;

inline std::unordered_set<std::string> scan_running_proc_comms() {
	std::unordered_set<std::string> procs;
	DIR* dp = opendir("/proc");
	if (!dp) return procs;
	int dfd = dirfd(dp);
	struct dirent* de = nullptr;
	char pbuf[300], cbuf[64];
	while ((de = readdir(dp)) != nullptr) {
		const char* fn = de->d_name;
		if (fn[0] < '0' || fn[0] > '9') continue;
		std::snprintf(pbuf, sizeof(pbuf), "%s/comm", fn);
		int fd = openat(dfd, pbuf, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			ssize_t r = read(fd, cbuf, sizeof(cbuf) - 1);
			close(fd);
			if (r > 0) {
				while (r > 0 && (cbuf[r - 1] == '\n' || cbuf[r - 1] == '\r')) --r;
				cbuf[r] = '\0';
				procs.insert(cbuf);
			}
		}
	}
	closedir(dp);
	return procs;
}

inline void force_menu_mnemonics_visible(GtkWidget* menu) {
	if (!menu || !GTK_IS_WIDGET(menu)) return;
	if (g_object_get_data(G_OBJECT(menu), "tpp_alt_mnem_hooked")) return;
	g_object_set_data(G_OBJECT(menu), "tpp_alt_mnem_hooked", GINT_TO_POINTER(1));
	auto reveal_on_alt = +[](GtkWidget* m, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Alt_L || ev->keyval == GDK_KEY_Alt_R ||
		    ev->keyval == GDK_KEY_Meta_L || ev->keyval == GDK_KEY_Meta_R) {
			if (GtkWidget* top = gtk_widget_get_toplevel(m); GTK_IS_WINDOW(top)) {
				gboolean cur = gtk_window_get_mnemonics_visible(GTK_WINDOW(top));
				gtk_window_set_mnemonics_visible(GTK_WINDOW(top), !cur);
			}
			return TRUE;
		}
		return FALSE;
	};
	g_signal_connect(menu, "key-press-event", G_CALLBACK(reveal_on_alt), nullptr);
	gtk_container_foreach(GTK_CONTAINER(menu), +[](GtkWidget* child, gpointer) {
		if (GTK_IS_MENU_ITEM(child)) {
			if (GtkWidget* sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(child)); sub && GTK_IS_MENU(sub))
				force_menu_mnemonics_visible(sub);
		}
	}, nullptr);
}

inline void safe_popup_menu_at_pointer(GtkWidget* menu, GdkEventButton* ev) {
	if (!menu || !GTK_IS_MENU(menu)) return;
	force_menu_mnemonics_visible(menu);
	if (ev && ev->window && GDK_IS_WINDOW(ev->window) && !gdk_window_is_destroyed(ev->window) && gdk_window_get_screen(ev->window)) {
		gtk_menu_popup_at_pointer(GTK_MENU(menu), reinterpret_cast<GdkEvent*>(ev));
		return;
	}
	if (GdkDisplay* gd = gdk_display_get_default()) {
		if (GdkSeat* seat = gdk_display_get_default_seat(gd)) {
			if (GdkDevice* ptr = gdk_seat_get_pointer(seat)) {
				GdkScreen* scr = nullptr;
				gint px = 0, py = 0;
				gdk_device_get_position(ptr, &scr, &px, &py);
				GdkWindow* rw = scr ? gdk_screen_get_root_window(scr) : gdk_get_default_root_window();
				if (rw && GDK_IS_WINDOW(rw)) {
					GdkRectangle rect{px, py, 1, 1};
					gtk_menu_popup_at_rect(GTK_MENU(menu), rw, &rect, GDK_GRAVITY_SOUTH_EAST, GDK_GRAVITY_NORTH_WEST, nullptr);
					return;
				}
			}
		}
	}
}

inline GtkWidget* create_self_unreffing_menu() {
	GtkWidget* m = gtk_menu_new();
	g_object_ref_sink(m);
	g_signal_connect(m, "deactivate", G_CALLBACK(+[](GtkMenuShell* ms, gpointer) {
		g_idle_add(+[](gpointer x) -> gboolean { g_object_unref(x); return G_SOURCE_REMOVE; }, ms);
	}), nullptr);
	return m;
}

inline bool wm_switcher_service_active_check() {
	std::error_code ec;
	return fs::is_regular_file(fs::path(g_get_user_config_dir()) / "thunar-cpp/wm/openbox/rc.xml", ec);
}

inline fs::path openbox_rc_path() {
	std::error_code ec;
	if (DIR* dp = opendir("/proc")) {
		struct dirent* de = nullptr;
		char cpath[280];
		while ((de = readdir(dp)) != nullptr) {
			if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
			std::snprintf(cpath, sizeof(cpath), "/proc/%s/cmdline", de->d_name);
			int fd = open(cpath, O_RDONLY | O_CLOEXEC);
			if (fd < 0) continue;
			char buf[2048];
			ssize_t nr = read(fd, buf, sizeof(buf) - 1);
			close(fd);
			if (nr <= 0) continue;
			std::vector<std::string> args;
			for (ssize_t i = 0; i < nr; ) {
				size_t len = strnlen(buf + i, static_cast<size_t>(nr - i));
				if (len > 0) args.emplace_back(buf + i, len);
				i += static_cast<ssize_t>(len) + 1;
			}
			if (!args.empty() && fs::path(args[0]).filename() == "openbox") {
				for (size_t k = 1; k < args.size(); ++k) {
					std::string cfg_arg;
					if (args[k] == "--config-file" && k + 1 < args.size()) cfg_arg = args[k + 1];
					else if (args[k].rfind("--config-file=", 0) == 0) cfg_arg = args[k].substr(14);
					if (!cfg_arg.empty() && fs::is_regular_file(cfg_arg, ec)) {
						closedir(dp);
						return fs::weakly_canonical(cfg_arg, ec);
					}
				}
			}
		}
		closedir(dp);
	}
	if (std::getenv("TPP_XSESSION") || wm_switcher_service_active_check()) {
		fs::path iso = fs::path(g_get_user_config_dir()) / "thunar-cpp/wm/openbox/rc.xml";
		if (!fs::is_regular_file(iso, ec)) {
			fs::create_directories(iso.parent_path(), ec);
			for (const char* src : {"/etc/xdg/openbox/rc.xml", "/usr/share/openbox/rc.xml", "/usr/local/etc/xdg/openbox/rc.xml"}) {
				if (fs::is_regular_file(src, ec)) { fs::copy_file(src, iso, ec); break; }
			}
		}
		return iso;
	}
	fs::path rc = fs::path(g_get_user_config_dir()) / "openbox/rc.xml";
	if (fs::is_symlink(rc, ec)) {
		fs::path canon = fs::weakly_canonical(rc, ec);
		if (!ec && !canon.empty()) rc = canon;
	}
	return rc;
}

inline void secure_wipe_string(std::string& s) {
	volatile char* p = const_cast<volatile char*>(s.data());
	for (size_t i = 0; i < s.size(); ++i) p[i] = 0;
	s.clear();
}

inline std::string read_openbox_rc() {
	fs::path rc = openbox_rc_path();
	std::error_code ec;
	if (!fs::is_regular_file(rc, ec)) {
		for (const char* sys_rc : {"/etc/xdg/openbox/rc.xml", "/usr/share/openbox/rc.xml", "/usr/local/etc/xdg/openbox/rc.xml"}) {
			if (fs::is_regular_file(sys_rc, ec)) {
				fs::create_directories(rc.parent_path(), ec);
				fs::copy_file(sys_rc, rc, fs::copy_options::overwrite_existing, ec);
				break;
			}
		}
	}
	if (!fs::is_regular_file(rc, ec)) return "";
	std::ifstream in(rc);
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

inline void reconfigure_openbox() {
	if (GdkDisplay* gd = gdk_display_get_default(); gd && GDK_IS_X11_DISPLAY(gd)) {
		GdkScreen* scr = gdk_display_get_default_screen(gd);
		const char* wm_nm = scr ? gdk_x11_screen_get_window_manager_name(scr) : nullptr;
		if (wm_nm && g_ascii_strcasecmp(wm_nm, "Openbox") != 0) return;
	}
	DIR* dp = opendir("/proc");
	if (!dp) return;
	struct dirent* de = nullptr;
	char pbuf[300], cbuf[32];
	while ((de = readdir(dp)) != nullptr) {
		if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
		std::snprintf(pbuf, sizeof(pbuf), "/proc/%s/comm", de->d_name);
		int fd = open(pbuf, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			ssize_t r = read(fd, cbuf, sizeof(cbuf) - 1);
			close(fd);
			if (r >= 7 && std::strncmp(cbuf, "openbox", 7) == 0 && (r == 7 || cbuf[7] == '\n'))
				kill(static_cast<pid_t>(std::atoi(de->d_name)), SIGUSR2);
		}
	}
	closedir(dp);
}

inline bool atomic_write_file(const fs::path& target, const std::string& content);

inline bool is_valid_openbox_xml(const std::string& xml) {
	if (xml.find("<openbox_config") == std::string::npos || xml.find("</openbox_config>") == std::string::npos) return false;
	return true;
}

inline bool write_openbox_rc(const std::string& xml, bool reload = true) {
	if (!is_valid_openbox_xml(xml)) return false;
	fs::path target = openbox_rc_path();
	std::string xl_bin;
	if (gchar* xl = g_find_program_in_path("xmllint")) { xl_bin = xl; g_free(xl); }
	if (xl_bin.empty()) {
		if (!atomic_write_file(target, xml)) return false;
		if (reload) reconfigure_openbox();
		return true;
	}
	std::thread([xml, target, xl_bin, reload]() {
		fs::path chk = target.string() + ".chk." + std::to_string(g_get_monotonic_time());
		if (!atomic_write_file(chk, xml)) return;
		std::error_code ec;
		gchar* av[] = { const_cast<gchar*>(xl_bin.c_str()), const_cast<gchar*>("--noout"), const_cast<gchar*>(chk.c_str()), nullptr };
		gint st = 0;
		bool ok = g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, nullptr, nullptr, &st, nullptr) && st == 0;
		if (!ok) { fs::remove(chk, ec); return; }
		fs::rename(chk, target, ec);
		if (ec) { fs::remove(chk, ec); return; }
		if (reload) g_idle_add(+[](gpointer) -> gboolean { reconfigure_openbox(); return G_SOURCE_REMOVE; }, nullptr);
	}).detach();
	return true;
}

inline bool atomic_write_file(const fs::path& target, const std::string& content) {
	std::error_code ec;
	if (fs::is_regular_file(target, ec) && fs::file_size(target, ec) == content.size()) {
		std::ifstream chk(target, std::ios::binary);
		std::string existing(content.size(), '\0');
		if (chk && chk.read(existing.data(), static_cast<std::streamsize>(existing.size())) && existing == content) return true;
	}
	fs::create_directories(target.parent_path(), ec);
	fs::path tmp = target.string() + ".tmp." + std::to_string(g_get_monotonic_time());
	std::ofstream out(tmp, std::ios::binary);
	if (!out) return false;
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
	out.close();
	fs::rename(tmp, target, ec);
	if (ec) { fs::remove(tmp, ec); return false; }
	return true;
}

struct DebouncedDiskFile {
	fs::path path;
	std::string pending;
	std::string flushed;
	guint tid = 0;
	bool dirty = false;

	~DebouncedDiskFile() {
		if (tid != 0) { g_source_remove(tid); tid = 0; }
		auto& r = registry();
		r.erase(std::remove(r.begin(), r.end(), this), r.end());
	}
	static std::vector<DebouncedDiskFile*>& registry() {
		static auto* r = new std::vector<DebouncedDiskFile*>();
		return *r;
	}
	static void flush_all() {
		for (auto* f : registry()) f->flush_now();
	}
	void flush_now() {
		if (tid != 0) { g_source_remove(tid); tid = 0; }
		if (!dirty || pending == flushed) { dirty = false; return; }
		if (atomic_write_file(path, pending)) { flushed = pending; dirty = false; }
	}
	void queue(const fs::path& target, std::string content) {
		path = target;
		if (content == flushed && !dirty) return;
		pending = std::move(content);
		dirty = true;
		static bool reg_done = false;
		if (!reg_done) { reg_done = true; std::atexit(flush_all); }
		if (std::find(registry().begin(), registry().end(), this) == registry().end()) registry().push_back(this);
		if (tid != 0) g_source_remove(tid);
		tid = g_timeout_add_seconds(2, +[](gpointer p) -> gboolean {
			auto* self = static_cast<DebouncedDiskFile*>(p);
			self->tid = 0; self->flush_now(); return G_SOURCE_REMOVE;
		}, this);
	}
};

struct DevInoKey {
	uint64_t dev;
	uint64_t ino;
	bool operator==(const DevInoKey& o) const { return dev == o.dev && ino == o.ino; }
};
struct DevInoKeyHash {
	size_t operator()(const DevInoKey& k) const {
		return std::hash<uint64_t>{}(k.dev) ^ (std::hash<uint64_t>{}(k.ino) * 11400714819323198485ULL);
	}
};

inline bool has_program_in_path(const char* bin) {
	if (!bin || !*bin) return false;
	static std::mutex mtx;
	static std::unordered_map<std::string, bool> cache;
	std::lock_guard<std::mutex> lk(mtx);
	auto it = cache.find(bin);
	if (it != cache.end()) return it->second;
	gchar* f = g_find_program_in_path(bin);
	bool ok = (f != nullptr);
	g_free(f);
	return cache.emplace(bin, ok).first->second;
}

inline std::string to_lower(std::string s) {
	for (char& c : s) {
		if (static_cast<unsigned char>(c - 'A') <= ('Z' - 'A')) c += ('a' - 'A');
	}
	return s;
}

inline bool str_ends_with(const std::string& s, const char* suffix) {
	size_t n = std::strlen(suffix);
	return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

struct StandardPlaceItem {
	std::string name;
	std::string path;
	const char* icon;
};

inline std::vector<StandardPlaceItem> get_standard_places(bool include_network = false) {
	const char* home = std::getenv("HOME");
	std::string h = (home && *home) ? home : g_get_home_dir();
	auto xdg = [&](GUserDirectory d, const char* fallback) {
		const char* p = g_get_user_special_dir(d);
		return (p && *p && std::string(p) != h) ? std::string(p) : (h + "/" + fallback);
	};
	std::vector<StandardPlaceItem> out = {
		{"Home", h, "user-home-symbolic"},
		{"Desktop", xdg(G_USER_DIRECTORY_DESKTOP, "Desktop"), "user-desktop-symbolic"},
		{"Downloads", xdg(G_USER_DIRECTORY_DOWNLOAD, "Downloads"), "folder-download-symbolic"},
		{"Documents", xdg(G_USER_DIRECTORY_DOCUMENTS, "Documents"), "folder-documents-symbolic"},
		{"Pictures", xdg(G_USER_DIRECTORY_PICTURES, "Pictures"), "folder-pictures-symbolic"},
		{"Music", xdg(G_USER_DIRECTORY_MUSIC, "Music"), "folder-music-symbolic"},
		{"Videos", xdg(G_USER_DIRECTORY_VIDEOS, "Videos"), "folder-videos-symbolic"},
		{"Computer", "computer:///", "computer-symbolic"},
		{"File System", "/", "drive-harddisk-symbolic"},
		{"Trash", "trash:///", "user-trash-symbolic"}
	};
	if (include_network) out.insert(out.end() - 1, {"Network", "network:///", "network-workgroup-symbolic"});
	return out;
}

inline fs::path make_unique_renamed_path(const fs::path& dst, bool force_dir = false) {
	std::error_code ec;
	fs::path dir = dst.parent_path();
	auto dst_st = fs::symlink_status(dst, ec);
	bool is_dir = force_dir || (!ec && dst_st.type() == fs::file_type::directory);
	std::string stem = is_dir ? dst.filename().string() : dst.stem().string();
	std::string ext = is_dir ? "" : dst.extension().string();
	int idx = 2;
	fs::path candidate = dst;
	while (idx < 100000) {
		ec.clear();
		auto st = fs::symlink_status(candidate, ec);
		if (st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) break;
		if (ec && ec != std::errc::no_such_file_or_directory) break;
		candidate = dir / (stem + " (" + std::to_string(idx++) + ")" + ext);
	}
	return candidate;
}

inline GdkPixbuf* make_circular_pixbuf(GdkPixbuf* src, int sz) {
	if (!src || sz <= 0) return nullptr;
	GdkPixbuf* sc = gdk_pixbuf_scale_simple(src, sz, sz, GDK_INTERP_BILINEAR);
	if (!sc) return nullptr;
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
	cairo_t* cr = cairo_create(surf);
	double r = sz * 0.5;
	cairo_arc(cr, r, r, r - 0.5, 0, 6.2831853);
	cairo_clip(cr);
	gdk_cairo_set_source_pixbuf(cr, sc, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	g_object_unref(sc);
	GdkPixbuf* out = gdk_pixbuf_get_from_surface(surf, 0, 0, sz, sz);
	cairo_surface_destroy(surf);
	return out;
}

inline GdkPixbuf* composite_icon_emblem(GdkPixbuf* base, const char* emblem_name, double scale = 0.45) {
	if (!base) return nullptr;
	int w = gdk_pixbuf_get_width(base), h = gdk_pixbuf_get_height(base);
	int emb_sz = std::clamp(static_cast<int>(std::min(w, h) * scale), 10, 36);
	GdkPixbuf* emb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), emblem_name, emb_sz, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);
	if (!emb) return GDK_PIXBUF(g_object_ref(base));
	GdkPixbuf* out = gdk_pixbuf_copy(base);
	int ew = gdk_pixbuf_get_width(emb), eh = gdk_pixbuf_get_height(emb);
	int ox = std::max(0, w - ew), oy = std::max(0, h - eh);
	gdk_pixbuf_composite(emb, out, ox, oy, ew, eh, ox, oy, 1.0, 1.0, GDK_INTERP_BILINEAR, 255);
	g_object_unref(emb);
	return out;
}

inline std::pair<std::string, std::string> split_compound_filename(const std::string& full_name) {
	std::string low = to_lower(full_name);
	for (const char* cext : {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst"}) {
		size_t cl = std::strlen(cext);
		if (low.size() > cl && low.compare(low.size() - cl, cl, cext) == 0)
			return {full_name.substr(0, full_name.size() - cl), full_name.substr(full_name.size() - cl)};
	}
	size_t dot = full_name.rfind('.');
	if (dot != std::string::npos && dot > 0) return {full_name.substr(0, dot), full_name.substr(dot)};
	return {full_name, ""};
}

inline bool is_archive_filename(const std::string& filename) {
	std::string low = to_lower(filename);
	for (const char* ext : {".zip", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.bz2", ".tbz2", ".tar.zst", ".tzst", ".gz", ".bz2", ".7z", ".rar"}) {
		size_t n = std::strlen(ext);
		if (low.size() > n && low.compare(low.size() - n, n, ext) == 0) return true;
	}
	return false;
}

inline std::string get_self_exe_path() {
	static std::string cached;
	if (!cached.empty()) return cached;
	char buf[4096] = {0};
	ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (len > 0) { buf[len] = '\0'; return cached = std::string(buf, len); }
	return "thunarcpp";
}

inline std::string format_compact_file_size(uintmax_t bytes) {
	if (bytes < 1024) return std::to_string(bytes) + " B";
	const char* u[] = {"B", "KB", "MB", "GB", "TB"};
	int i = 0;
	double v = static_cast<double>(bytes);
	while (v >= 1024.0 && i < 4) { v /= 1024.0; ++i; }
	char buf[32];
	std::snprintf(buf, sizeof(buf), (i >= 2 || v < 10.0) ? "%.1f %s" : "%.0f %s", v, u[i]);
	return buf;
}

inline std::string tpp_base64_encode(const std::string& in) {
    if (in.empty()) return "";
    gchar* enc = g_base64_encode(reinterpret_cast<const guchar*>(in.data()), in.size());
    std::string out(enc ? enc : "");
    g_free(enc);
    return out;
}

inline std::string tpp_base64_decode(const std::string& b64) {
    if (b64.empty()) return "";
    gsize len = 0;
    guchar* dec = g_base64_decode(b64.c_str(), &len);
    std::string out(dec ? reinterpret_cast<const char*>(dec) : "", len);
    g_free(dec);
    return out;
}

inline std::string shell_quote_arg(const std::string& arg) {
	gchar* q = g_shell_quote(arg.c_str());
	std::string out = q ? q : arg;
	g_free(q);
	return out;
}

inline bool xfce4_terminal_supports_disable_server() {
	static int cached = -1;
	if (cached != -1) return cached == 1;
	cached = 0;
	if (!has_program_in_path("xfce4-terminal")) return false;
	for (const char* flag : {"--help", "--help-all"}) {
		gchar* out = nullptr;
		gchar* av[] = { const_cast<gchar*>("xfce4-terminal"), const_cast<gchar*>(flag), nullptr };
		if (g_spawn_sync(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out, nullptr, nullptr, nullptr) && out) {
			if (std::strstr(out, "--disable-server") != nullptr) { cached = 1; g_free(out); break; }
		}
		g_free(out);
	}
	return cached == 1;
}

inline bool has_live_dbus_session() {
	const char* addr = std::getenv("DBUS_SESSION_BUS_ADDRESS");
	if (!addr || !*addr) return false;
	if (std::strncmp(addr, "unix:path=", 10) == 0) {
		std::string sock(addr + 10);
		size_t comma = sock.find(',');
		if (comma != std::string::npos) sock.resize(comma);
		return !sock.empty() && g_file_test(sock.c_str(), G_FILE_TEST_EXISTS);
	}
	return true;
}

inline std::string xfce4_terminal_launch_prefix() {
	const char* dis_flag = xfce4_terminal_supports_disable_server() ? "xfce4-terminal --disable-server" : "xfce4-terminal";
	if (std::getenv("TPP_XSESSION")) return dis_flag;
	const char* disp = std::getenv("DISPLAY");
	if (!disp || !*disp) return dis_flag;
	const char* bus = std::getenv("DBUS_SESSION_BUS_ADDRESS");
	if (!bus || !*bus || !has_live_dbus_session()) return dis_flag;
	static int cached_ok = -1;
	static gint64 last_chk_us = 0;
	gint64 now_us = g_get_monotonic_time();
	if (cached_ok != -1 && (now_us - last_chk_us) < 5000000LL)
		return cached_ok ? "xfce4-terminal" : dis_flag;
	GCancellable* cancel = g_cancellable_new();
	g_object_ref(cancel);
	auto done = std::make_shared<std::atomic<bool>>(false);
	std::thread([cancel, done]() {
		for (int i = 0; i < 20 && !done->load(std::memory_order_acquire); ++i) usleep(10000);
		if (!done->load(std::memory_order_acquire)) g_cancellable_cancel(cancel);
		g_object_unref(cancel);
	}).detach();
	GError* err = nullptr;
	GDBusConnection* conn = g_bus_get_sync(G_BUS_TYPE_SESSION, cancel, &err);
	done->store(true, std::memory_order_release);
	g_object_unref(cancel);
	last_chk_us = g_get_monotonic_time();
	if (conn && !g_dbus_connection_is_closed(conn)) {
		g_object_unref(conn);
		cached_ok = 1;
		return "xfce4-terminal";
	}
	if (conn) g_object_unref(conn);
	if (err) g_error_free(err);
	cached_ok = 0;
	return dis_flag;
}

inline std::string& preferred_terminal_ref() {
	static std::string term = "auto";
	static bool init = false;
	if (!init) {
		init = true;
		std::ifstream in(fs::path(g_get_user_config_dir()) / "thunar-cpp/settings.ini");
		std::string ln;
		while (std::getline(in, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
			if (ln.rfind("/misc-default-terminal=", 0) == 0 && ln.size() > 23) term = ln.substr(23);
		}
	}
	return term;
}

inline std::vector<std::string> installed_terminals() {
	std::vector<std::string> out;
	for (const char* t : {"xfce4-terminal", "gnome-terminal", "konsole", "ptyxis", "kgx", "mate-terminal", "qterminal", "lxterminal", "tilix", "terminator", "sakura", "kitty", "alacritty", "wezterm", "foot", "urxvt", "xterm"}) {
		if (has_program_in_path(t)) out.emplace_back(t);
	}
	return out;
}

inline std::string resolve_terminal_bin() {
	const std::string& pref = preferred_terminal_ref();
	if (!pref.empty() && pref != "auto" && has_program_in_path(pref.c_str())) return pref;
	if (const char* env_t = std::getenv("TERMINAL"); env_t && *env_t) {
		std::string tstr(env_t);
		std::string tbin = tstr.substr(0, tstr.find(' '));
		if (has_program_in_path(tbin.c_str())) return tbin;
	}
	for (const char* t : {"xfce4-terminal", "gnome-terminal", "konsole", "ptyxis", "kgx", "mate-terminal", "qterminal", "lxterminal", "tilix", "terminator", "sakura", "foot", "kitty", "alacritty", "wezterm", "urxvt", "xterm", "x-terminal-emulator"}) {
		if (has_program_in_path(t)) return t;
	}
	return "xterm";
}

inline std::string format_terminal_dir_cmd(const std::string& tbin, const std::string& qwd) {
	if (tbin == "xfce4-terminal") {
		std::string pfx = xfce4_terminal_launch_prefix();
		return (pfx == "xfce4-terminal --disable-server")
			? ("(xfce4-terminal --disable-server --working-directory=" + qwd + " || xfce4-terminal --working-directory=" + qwd + ")")
			: ("(xfce4-terminal --working-directory=" + qwd + " || xfce4-terminal --disable-server --working-directory=" + qwd + ")");
	}
	if (tbin == "gnome-terminal" || tbin == "ptyxis" || tbin == "kgx" || tbin == "mate-terminal" ||
	    tbin == "tilix" || tbin == "terminator" || tbin == "lxterminal" || tbin == "sakura")
		return tbin + " --working-directory=" + qwd;
	if (tbin == "konsole" || tbin == "qterminal") return tbin + " --workdir " + qwd;
	if (tbin == "kitty" || tbin == "alacritty") return tbin + " --working-directory " + qwd;
	if (tbin == "wezterm") return "wezterm start --cwd " + qwd;
	if (tbin == "foot") return "foot --working-directory=" + qwd;
	return tbin;
}

inline void open_terminal_in_dir(const std::string& dir) {
	std::string wd = dir.empty() ? g_get_home_dir() : dir;
	std::string qwd = shell_quote_arg(wd);
	std::string tbin = resolve_terminal_bin();
	std::string cmd = format_terminal_dir_cmd(tbin, qwd);
	if (tbin != "xterm" && has_program_in_path("xterm"))
		cmd = "(" + cmd + ") || exec xterm";
	gchar* argv[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
	g_spawn_async(wd.c_str(), argv, nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
}

inline std::string build_terminal_exec_cmd(const std::string& shell_cmd, bool hold = false, const std::string& title = "") {
	std::string eff_sh = hold ? (shell_cmd + "; printf '\n[Process exited - press Enter to close]'; read -r _") : shell_cmd;
	std::string q_sh = shell_quote_arg(eff_sh);
	std::string q_raw = shell_quote_arg(shell_cmd);
	std::string q_t = title.empty() ? "" : shell_quote_arg(title);
	const std::string& pref = preferred_terminal_ref();
	auto fmt_for_bin = [&](const std::string& tbin) -> std::string {
		if (tbin == "xfce4-terminal") {
			std::string flags = (hold ? " --hold" : "") + (title.empty() ? "" : (" --title=" + q_t)) + " -x /bin/sh -c " + (hold ? q_raw : q_sh);
			std::string pfx = xfce4_terminal_launch_prefix();
			std::string pair = (pfx == "xfce4-terminal --disable-server")
				? ("xfce4-terminal --disable-server" + flags + " || xfce4-terminal" + flags)
				: ("xfce4-terminal" + flags + " || xfce4-terminal --disable-server" + flags);
			return "/bin/sh -c " + shell_quote_arg(pair);
		}
		if (tbin == "konsole") return std::string("konsole") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -p tabtitle=" + q_t)) + " -e /bin/sh -c " + q_raw;
		if (tbin == "gnome-terminal") return std::string("gnome-terminal") + (title.empty() ? "" : (" --title=" + q_t)) + " -- /bin/sh -c " + q_sh;
		if (tbin == "kgx") return std::string("kgx") + (title.empty() ? "" : (" --title=" + q_t)) + " -e /bin/sh -c " + q_sh;
		if (tbin == "mate-terminal") return std::string("mate-terminal") + (title.empty() ? "" : (" -t " + q_t)) + " -e /bin/sh -c " + q_sh;
		if (tbin == "kitty") return std::string("kitty") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " -- /bin/sh -c " + q_raw;
		if (tbin == "alacritty") return std::string("alacritty") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " -e /bin/sh -c " + q_raw;
		if (tbin == "ptyxis") return std::string("ptyxis") + (title.empty() ? "" : (" --title=" + q_t)) + " -- /bin/sh -c " + q_sh;
		if (tbin == "sakura") return std::string("sakura") + (hold ? " -h" : "") + (title.empty() ? "" : (" -t " + q_t)) + " -x /bin/sh -c " + q_raw;
		if (tbin == "wezterm") return "wezterm start -- /bin/sh -c " + q_sh;
		if (tbin == "foot") return std::string("foot") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " /bin/sh -c " + q_raw;
		if (tbin == "tilix") return std::string("tilix") + (title.empty() ? "" : (" -t " + q_t)) + " -e /bin/sh -c " + q_sh;
		if (tbin == "terminator") return std::string("terminator") + (title.empty() ? "" : (" -T " + q_t)) + " -x /bin/sh -c " + q_sh;
		if (tbin == "lxterminal") return std::string("lxterminal") + (title.empty() ? "" : (" -t " + q_t)) + " -e " + shell_quote_arg("/bin/sh -c " + q_sh);
		return tbin + " -e /bin/sh -c " + q_sh;
	};
	if (!pref.empty() && pref != "auto" && has_program_in_path(pref.c_str())) return fmt_for_bin(pref);
	if (const char* env_t = std::getenv("TERMINAL"); env_t && *env_t) {
		std::string tstr(env_t);
		std::string tbin = tstr.substr(0, tstr.find(' '));
		if (has_program_in_path(tbin.c_str())) {
			return tstr + " -e /bin/sh -c " + q_sh;
		}
	}
	if (has_program_in_path("xfce4-terminal")) return fmt_for_bin("xfce4-terminal");
	if (has_program_in_path("konsole")) {
		return std::string("konsole") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -p tabtitle=" + q_t)) + " -e /bin/sh -c " + q_raw;
	}
	if (has_program_in_path("gnome-terminal")) {
		return std::string("gnome-terminal") + (title.empty() ? "" : (" --title=" + q_t)) + " -- /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("kgx")) {
		return std::string("kgx") + (title.empty() ? "" : (" --title=" + q_t)) + " -e /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("mate-terminal")) {
		return std::string("mate-terminal") + (title.empty() ? "" : (" -t " + q_t)) + " -e /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("qterminal")) return std::string("qterminal -e /bin/sh -c ") + q_sh;
	if (has_program_in_path("kitty")) {
		return std::string("kitty") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " -- /bin/sh -c " + q_raw;
	}
	if (has_program_in_path("alacritty")) {
		return std::string("alacritty") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " -e /bin/sh -c " + q_raw;
	}
	if (has_program_in_path("ptyxis")) {
		return std::string("ptyxis") + (title.empty() ? "" : (" --title=" + q_t)) + " -- /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("sakura")) {
		return std::string("sakura") + (hold ? " -h" : "") + (title.empty() ? "" : (" -t " + q_t)) + " -x /bin/sh -c " + q_raw;
	}
	if (has_program_in_path("wezterm")) return "wezterm start -- /bin/sh -c " + q_sh;
	if (has_program_in_path("foot")) {
		return std::string("foot") + (hold ? " --hold" : "") + (title.empty() ? "" : (" -T " + q_t)) + " /bin/sh -c " + q_raw;
	}
	if (has_program_in_path("tilix")) {
		return std::string("tilix") + (title.empty() ? "" : (" -t " + q_t)) + " -e /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("terminator")) {
		return std::string("terminator") + (title.empty() ? "" : (" -T " + q_t)) + " -x /bin/sh -c " + q_sh;
	}
	if (has_program_in_path("lxterminal")) {
		std::string inner = shell_quote_arg("/bin/sh -c " + q_sh);
		return std::string("lxterminal") + (title.empty() ? "" : (" -t " + q_t)) + " -e " + inner;
	}
	for (const char* term : {"xdg-terminal-exec", "urxvt", "xterm", "x-terminal-emulator"}) {
		if (has_program_in_path(term)) {
			std::string tflag = (!title.empty() && (std::string(term) == "xterm" || std::string(term) == "urxvt")) ? (" -T " + q_t) : "";
			return std::string(term) + tflag + " -e /bin/sh -c " + q_sh;
		}
	}
	return "xterm -e /bin/sh -c " + q_sh;
}

inline std::string detect_default_terminal_cmd() {
	const std::string& pref = preferred_terminal_ref();
	if (!pref.empty() && pref != "auto" && has_program_in_path(pref.c_str())) {
		return (pref == "xfce4-terminal") ? xfce4_terminal_launch_prefix() : pref;
	}
	if (const char* env_t = std::getenv("TERMINAL"); env_t && *env_t) {
		std::string tstr(env_t);
		std::string bin = tstr.substr(0, tstr.find(' '));
		if (has_program_in_path(bin.c_str())) return tstr;
	}
	if (!std::getenv("TPP_XSESSION")) {
		if (has_program_in_path("xdg-terminal-exec")) return "xdg-terminal-exec";
		if (has_program_in_path("x-terminal-emulator")) return "x-terminal-emulator";
	}
	if (has_program_in_path("xfce4-terminal")) return xfce4_terminal_launch_prefix();
	for (const char* term : {"ptyxis", "konsole", "gnome-terminal", "kgx", "mate-terminal", "qterminal", "lxterminal", "tilix", "terminator", "sakura", "foot", "kitty", "alacritty", "wezterm", "urxvt", "xterm", "x-terminal-emulator"}) {
		if (has_program_in_path(term)) return term;
	}
	return "xterm";
}


inline std::string detect_thunarx_extensions_dir() {
	std::vector<std::string> candidates;
#ifdef THUNARX_EXTENSIONS_DIR
	candidates.emplace_back(THUNARX_EXTENSIONS_DIR);
#endif
	for (const char* arch : {"x86_64-linux-gnu", "aarch64-linux-gnu", "riscv64-linux-gnu", "arm-linux-gnueabihf", "i386-linux-gnu"})
		candidates.emplace_back(std::string("/usr/lib/") + arch + "/thunarx-3");
	candidates.emplace_back("/usr/lib64/thunarx-3");
	candidates.emplace_back("/usr/lib/thunarx-3");
	candidates.emplace_back("/usr/local/lib64/thunarx-3");
	candidates.emplace_back("/usr/local/lib/thunarx-3");

	std::error_code ec;
	for (const auto& dir : candidates) {
		if (!dir.empty() && fs::exists(dir, ec) && fs::is_directory(dir, ec)) return dir;
		ec.clear();
	}
	for (const auto& dir : candidates) {
		if (!dir.empty()) return dir;
	}
	return "/usr/lib/thunarx-3";
}

inline int& user_date_format_ref() { static int f = 0; return f; }
inline int& user_time_format_ref() { static int f = 0; return f; }

inline std::string format_user_datetime(time_t t) {
	struct tm tb{}; localtime_r(&t, &tb);
	const char* dfmt = (user_date_format_ref() == 1) ? "%d/%m/%Y"
	                 : (user_date_format_ref() == 2) ? "%m/%d/%Y"
	                 : (user_date_format_ref() == 3) ? "%d %b %Y" : "%Y-%m-%d";
	const char* tfmt = (user_time_format_ref() == 1) ? "%H:%M"
	                 : (user_time_format_ref() == 2) ? "%I:%M:%S %p"
	                 : (user_time_format_ref() == 3) ? "%H:%M:%S" : "%I:%M %p";
	char d[48], tm_s[32];
	std::strftime(d, sizeof(d), dfmt, &tb);
	std::strftime(tm_s, sizeof(tm_s), tfmt, &tb);
	return std::string(d) + " " + tm_s;
}

inline std::string format_panel_date_str(const struct tm& tb, bool is24) {
	const char* dfmt = (user_date_format_ref() == 1) ? "%a %d/%m/%Y"
	                 : (user_date_format_ref() == 2) ? "%a %m/%d/%Y"
	                 : (user_date_format_ref() == 3) ? "%a %d %b %Y" : "%a %d %b";
	char dbuf[48] = "";
	std::strftime(dbuf, sizeof(dbuf), dfmt, &tb);
	return is24 ? std::string(dbuf) : (std::string("• ") + dbuf);
}

inline std::string format_lock_datetime_markup(const struct tm& tb, bool fallback_24h) {
	int tf = user_time_format_ref();
	bool is24 = (tf == 1 || tf == 3) || (tf == 0 && fallback_24h);
	bool sec = (tf == 2 || tf == 3);
	const char* tfmt = is24 ? (sec ? "%H:%M:%S" : "%H:%M") : (sec ? "%I:%M:%S %p" : "%I:%M %p");
	const char* dfmt = (user_date_format_ref() == 1) ? "%A, %d/%m/%Y"
	                 : (user_date_format_ref() == 2) ? "%A, %m/%d/%Y"
	                 : (user_date_format_ref() == 3) ? "%A, %d %b %Y" : "%A, %d %B %Y";
	char tbuf[64], dbuf[96];
	std::strftime(tbuf, sizeof(tbuf), tfmt, &tb);
	std::strftime(dbuf, sizeof(dbuf), dfmt, &tb);
	return std::string("<span size='xx-large' weight='bold' foreground='#ffffff'>") + tbuf +
	       "</span>\n<span foreground='#cbd5e1'>" + dbuf + "</span>";
}

struct ThunarConfig {
	bool show_hidden = false;
	bool show_unmounted_volumes = false;
	bool show_hidden_drives = false;
	bool close_window_on_last_tab = true;
	bool restore_session_tabs = false;
	bool show_delete_in_context_menu = false;
	bool show_preview_pane = true;
	bool media_autoplay = false;
	int media_repeat_mode = 0;
	int icon_size = 48;
	std::string view_mode = "icon";
	std::string side_pane_mode = "places";
	int window_width = 1024;
	int window_height = 650;
	bool window_maximized = false;
	int separator_position = 200;
	int preview_width = 260;
	int dir_cache_max = 5;
	bool debug_copy_throttle = false;
	int debug_copy_kbps = 100;
	bool col_show_type = false;
	bool col_show_created = false;
	bool col_show_perms = false;
	bool col_show_owner = false;
	int col_w_name = 260, col_w_size = 100, col_w_date = 160;
	int col_w_type = 150, col_w_created = 150, col_w_perms = 105, col_w_owner = 130;
	bool double_click_empty_go_up = true;
	bool single_click_to_open = false;

	static fs::path get_ini_path() {
		const char* xdg = std::getenv("XDG_CONFIG_HOME");
		if (xdg && *xdg) return fs::path(xdg) / "thunar-cpp/settings.ini";
		const char* home = std::getenv("HOME");
		return fs::path(home ? home : "/tmp") / ".config/thunar-cpp/settings.ini";
	}

	static std::unordered_map<std::string, std::string>& mem_ini_cache() {
		static std::unordered_map<std::string, std::string> cache;
		static bool loaded = false;
		if (!loaded) {
			loaded = true;
			std::ifstream in(get_ini_path());
			std::string line;
			while (std::getline(in, line)) {
				while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
				if (line.empty() || line[0] == '#' || line[0] == '[') continue;
				size_t eq = line.find('=');
				if (eq != std::string::npos) cache[line.substr(0, eq)] = line.substr(eq + 1);
			}
		}
		return cache;
	}
	static DebouncedDiskFile& ini_disk_file() { static DebouncedDiskFile f; return f; }
	static void flush_ini_now() { ini_disk_file().flush_now(); }
	static std::unordered_map<std::string, std::string> read_ini_map() { return mem_ini_cache(); }

	static bool& safe_mode_ref() { static bool sm = false; return sm; }
	static void write_ini_value(const std::string& prop, const std::string& val) {
		auto& kv = mem_ini_cache();
		auto it = kv.find(prop);
		if (it != kv.end() && it->second == val) return;
		kv[prop] = val;
		std::vector<std::string> keys; keys.reserve(kv.size());
		for (const auto& e : kv) keys.push_back(e.first);
		std::sort(keys.begin(), keys.end());
		std::ostringstream out; out << "[thunar]\n";
		for (const auto& k : keys) out << k << "=" << kv.at(k) << "\n";
		if (!safe_mode_ref()) ini_disk_file().queue(get_ini_path(), out.str());
	}

	static void set_ini_int(const std::string& prop, int val) {
		write_ini_value(prop, std::to_string(val));
	}

	static void set_ini_bool(const std::string& prop, bool val) {
		write_ini_value(prop, val ? "true" : "false");
	}

	static void set_ini_string(const std::string& prop, const std::string& val) {
		write_ini_value(prop, val);
	}

	void load() {
		auto props = read_ini_map();

		if (!props.empty()) {
			auto get_p = [&](const std::string& k) -> std::string {
				auto it = props.find(k);
				return (it != props.end()) ? it->second : "";
			};
			if (auto v = get_p("/last-show-hidden"); !v.empty()) show_hidden = (v == "true");
			if (auto v = get_p("/misc-show-unmounted-volumes"); !v.empty()) show_unmounted_volumes = (v == "true");
			if (auto v = get_p("/misc-show-hidden-drives"); !v.empty()) show_hidden_drives = (v == "true");
			if (auto v = get_p("/misc-close-window-on-last-tab"); !v.empty()) close_window_on_last_tab = (v == "true");
			if (auto v = get_p("/misc-restore-session-tabs"); !v.empty()) restore_session_tabs = (v == "true");
			if (auto v = get_p("/misc-show-delete-in-context-menu"); !v.empty()) show_delete_in_context_menu = (v == "true");
			if (auto v = get_p("/misc-show-preview-pane"); !v.empty()) show_preview_pane = (v == "true");
			if (auto v = get_p("/misc-media-autoplay"); !v.empty()) media_autoplay = (v == "true");
			if (auto v = get_p("/misc-media-repeat-mode"); !v.empty()) { int tmp = 0; if (std::from_chars(v.data(), v.data() + v.size(), tmp).ec == std::errc{}) media_repeat_mode = std::clamp(tmp, 0, 2); }
			auto parse_i = [](const std::string& str, int& out) {
				int tmp = 0;
				if (!str.empty() && std::from_chars(str.data(), str.data() + str.size(), tmp).ec == std::errc{}) out = tmp;
			};
			parse_i(get_p("/last-window-width"), window_width); window_width = std::max(400, window_width);
			parse_i(get_p("/last-window-height"), window_height); window_height = std::max(300, window_height);
			if (auto v = get_p("/last-window-maximized"); !v.empty()) window_maximized = (v == "true");
			parse_i(get_p("/last-separator-position"), separator_position); separator_position = std::max(100, separator_position);
			parse_i(get_p("/last-preview-width"), preview_width); preview_width = std::clamp(preview_width, 180, 1200);
			parse_i(get_p("/misc-dir-cache-max"), dir_cache_max); dir_cache_max = std::clamp(dir_cache_max, 0, 50);
			if (auto v = get_p("/misc-debug-copy-throttle"); !v.empty()) debug_copy_throttle = (v == "true");
			parse_i(get_p("/misc-debug-copy-kbps"), debug_copy_kbps); debug_copy_kbps = std::clamp(debug_copy_kbps, 1, 1024);
			if (auto v = get_p("/misc-col-type"); !v.empty()) col_show_type = (v == "true");
			if (auto v = get_p("/misc-col-created"); !v.empty()) col_show_created = (v == "true");
			if (auto v = get_p("/misc-col-perms"); !v.empty()) col_show_perms = (v == "true");
			if (auto v = get_p("/misc-col-owner"); !v.empty()) col_show_owner = (v == "true");
			parse_i(get_p("/misc-col-w-name"), col_w_name); col_w_name = std::clamp(col_w_name, 80, 1200);
			parse_i(get_p("/misc-col-w-size"), col_w_size); col_w_size = std::clamp(col_w_size, 50, 600);
			parse_i(get_p("/misc-col-w-date"), col_w_date); col_w_date = std::clamp(col_w_date, 80, 600);
			parse_i(get_p("/misc-col-w-type"), col_w_type); col_w_type = std::clamp(col_w_type, 60, 600);
			parse_i(get_p("/misc-col-w-created"), col_w_created); col_w_created = std::clamp(col_w_created, 80, 600);
			parse_i(get_p("/misc-col-w-perms"), col_w_perms); col_w_perms = std::clamp(col_w_perms, 60, 400);
			parse_i(get_p("/misc-col-w-owner"), col_w_owner); col_w_owner = std::clamp(col_w_owner, 60, 500);
			if (auto v = get_p("/misc-double-click-empty-go-up"); !v.empty()) double_click_empty_go_up = (v == "true");
			if (auto v = get_p("/misc-single-click-to-open"); !v.empty()) single_click_to_open = (v == "true");
			parse_i(get_p("/misc-date-format"), user_date_format_ref()); user_date_format_ref() = std::clamp(user_date_format_ref(), 0, 3);
			parse_i(get_p("/misc-time-format"), user_time_format_ref()); user_time_format_ref() = std::clamp(user_time_format_ref(), 0, 3);
			if (auto v = get_p("/last-view"); !v.empty()) {
				if (v == "ThunarDetailsView") view_mode = "details";
				else if (v == "ThunarCompactView") view_mode = "compact";
				else view_mode = "icon";
			}
			if (auto v = get_p("/last-side-pane"); !v.empty()) {
				if (v == "ThunarTreeView" || v == "tree") side_pane_mode = "tree";
				else if (v == "void" || v == "hidden" || v == "none") side_pane_mode = "hidden";
				else side_pane_mode = "places";
			}
		}
	}

	void save_window_state() const {
		std::string thunar_v = (view_mode == "details") ? "ThunarDetailsView"
			: ((view_mode == "compact") ? "ThunarCompactView" : "ThunarIconView");
		std::string sp = (side_pane_mode == "tree") ? "ThunarTreeView"
			: ((side_pane_mode == "hidden") ? "void" : "ThunarShortcutsView");
		write_ini_value("/last-window-width", std::to_string(window_width));
		write_ini_value("/last-window-height", std::to_string(window_height));
		write_ini_value("/last-window-maximized", window_maximized ? "true" : "false");
		write_ini_value("/last-separator-position", std::to_string(separator_position));
		write_ini_value("/last-preview-width", std::to_string(preview_width));
		write_ini_value("/last-view", thunar_v);
		write_ini_value("/last-side-pane", sp);
	}

	void save_side_pane() const {
		std::string sp = (side_pane_mode == "tree") ? "ThunarTreeView"
			: ((side_pane_mode == "hidden") ? "void" : "ThunarShortcutsView");
		set_ini_string("/last-side-pane", sp);
	}

	void save() const {
		set_ini_bool("/last-show-hidden", show_hidden);
	}
};

namespace filemanager1_service {

inline guint& owner_id_ref() { static guint id = 0; return id; }
inline guint& reg_id_ref() { static guint id = 0; return id; }
inline GDBusConnection*& bus_ref() { static GDBusConnection* c = nullptr; return c; }
inline std::function<void(const std::string& dir, const std::string& select_file)>& open_cb_ref() {
	static std::function<void(const std::string&, const std::string&)> cb;
	return cb;
}

inline void stop() {
	if (reg_id_ref() && bus_ref()) { g_dbus_connection_unregister_object(bus_ref(), reg_id_ref()); reg_id_ref() = 0; }
	if (owner_id_ref()) { g_bus_unown_name(owner_id_ref()); owner_id_ref() = 0; }
	if (bus_ref()) { g_object_unref(bus_ref()); bus_ref() = nullptr; }
}

inline void set_enabled(bool en) {
	fs::path svc_file = fs::path(g_get_user_data_dir()) / "dbus-1/services/org.freedesktop.FileManager1.service";
	std::error_code ec;
	if (!en) {
		stop();
		fs::remove(svc_file, ec);
		return;
	}
	std::string bin = get_self_exe_path();
	std::string qbin = (bin.find(' ') != std::string::npos) ? ("\"" + bin + "\"") : bin;
	atomic_write_file(svc_file, "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=" + qbin + " %U\n");
	if (owner_id_ref() != 0) return;
	owner_id_ref() = g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1",
		static_cast<GBusNameOwnerFlags>(G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE),
		+[](GDBusConnection* conn, const gchar*, gpointer) {
			static const gchar* xml =
				"<node><interface name='org.freedesktop.FileManager1'>"
				"<method name='ShowFolders'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"<method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"<method name='ShowItemProperties'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"</interface></node>";
			GDBusNodeInfo* ni = g_dbus_node_info_new_for_xml(xml, nullptr);
			if (!ni) return;
			static const GDBusInterfaceVTable vt = {
				+[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* params, GDBusMethodInvocation* inv, gpointer) {
					GVariantIter* it = nullptr; const gchar* sid = nullptr;
					g_variant_get(params, "(as&s)", &it, &sid);
					std::vector<std::string> paths;
					const gchar* u = nullptr;
					while (it && g_variant_iter_loop(it, "&s", &u)) {
						if (g_str_has_prefix(u, "file://")) {
							if (gchar* lp = g_filename_from_uri(u, nullptr, nullptr)) { paths.emplace_back(lp); g_free(lp); }
						} else if (u && *u == '/') paths.emplace_back(u);
					}
					if (it) g_variant_iter_free(it);
					bool select_item = (g_strcmp0(method, "ShowItems") == 0);
					for (const auto& p : paths) {
						std::error_code lec;
						if (select_item && fs::exists(p, lec) && !fs::is_directory(p, lec)) {
							if (open_cb_ref()) open_cb_ref()(fs::path(p).parent_path().string(), p);
						} else {
							if (open_cb_ref()) open_cb_ref()(p, "");
						}
					}
					g_dbus_method_invocation_return_value(inv, nullptr);
				}, nullptr, nullptr, {nullptr}
			};
			if (bus_ref()) g_object_unref(bus_ref());
			bus_ref() = G_DBUS_CONNECTION(g_object_ref(conn));
			reg_id_ref() = g_dbus_connection_register_object(conn, "/org/freedesktop/FileManager1", ni->interfaces[0], &vt, nullptr, nullptr, nullptr);
			g_dbus_node_info_unref(ni);
		}, nullptr, nullptr, nullptr, nullptr);
}

} // namespace filemanager1_service

namespace folder_color_service {

inline bool& enabled_ref() { static bool e = false; return e; }
inline bool& loaded_ref() { static bool l = false; return l; }
inline std::unordered_map<std::string, std::string>& colors_map() {
	static std::unordered_map<std::string, std::string> m;
	return m;
}
inline DebouncedDiskFile& disk_file() { static DebouncedDiskFile f; return f; }

inline fs::path ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "folder_colors.ini";
}

inline void load() {
	colors_map().clear();
	loaded_ref() = true;
	std::ifstream in(ini_path());
	std::string line;
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		size_t tab = line.find('\t');
		if (tab == std::string::npos || tab == 0) continue;
		std::string col = line.substr(0, tab), p = line.substr(tab + 1);
		if (!col.empty() && !p.empty()) colors_map()[p] = col;
	}
}

inline void save() {
	std::ostringstream out;
	for (const auto& kv : colors_map()) out << kv.second << "\t" << kv.first << "\n";
	disk_file().queue(ini_path(), out.str());
}

inline void set_enabled(bool en) {
	enabled_ref() = en;
	if (en && !loaded_ref()) load();
	if (!en) { colors_map().clear(); loaded_ref() = false; }
}

inline std::string get_color(const std::string& path) {
	if (!enabled_ref()) return "";
	if (!loaded_ref()) load();
	auto it = colors_map().find(path);
	return (it != colors_map().end()) ? it->second : "";
}

inline void set_color(const std::string& path, const std::string& color) {
	if (!enabled_ref() || path.empty()) return;
	if (!loaded_ref()) load();
	if (color.empty()) colors_map().erase(path);
	else colors_map()[path] = color;
	save();
}

inline GdkPixbuf* tint_folder_pixbuf(GdkPixbuf* base, const std::string& color) {
	if (!base || color.empty()) return nullptr;
	double tr = 1.0, tg = 1.0, tb = 1.0;
	if (color == "blue")        { tr = 0.28; tg = 0.58; tb = 0.96; }
	else if (color == "green")  { tr = 0.24; tg = 0.78; tb = 0.48; }
	else if (color == "orange") { tr = 0.96; tg = 0.56; tb = 0.16; }
	else if (color == "purple") { tr = 0.68; tg = 0.36; tb = 0.88; }
	else if (color == "red")    { tr = 0.92; tg = 0.28; tb = 0.30; }
	else return nullptr;
	GdkPixbuf* out = gdk_pixbuf_copy(base);
	if (!out) return nullptr;
	int w = gdk_pixbuf_get_width(out), h = gdk_pixbuf_get_height(out);
	int rs = gdk_pixbuf_get_rowstride(out), nc = gdk_pixbuf_get_n_channels(out);
	guchar* px = gdk_pixbuf_get_pixels(out);
	for (int y = 0; y < h; ++y) {
		guchar* row = px + y * rs;
		for (int x = 0; x < w; ++x) {
			guchar* p = row + x * nc;
			if (nc == 4 && p[3] == 0) continue;
			double lum = (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0;
			double boost = std::min(1.0, lum * 1.25);
			p[0] = static_cast<guchar>(std::clamp(boost * tr * 255.0, 0.0, 255.0));
			p[1] = static_cast<guchar>(std::clamp(boost * tg * 255.0, 0.0, 255.0));
			p[2] = static_cast<guchar>(std::clamp(boost * tb * 255.0, 0.0, 255.0));
		}
	}
	return out;
}

} // namespace folder_color_service

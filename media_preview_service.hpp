#pragma once
#include <sys/wait.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <filesystem>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>
#include <memory>
#include <thread>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <cstring>
#include <cmath>
#include "xfce_integration.hpp"
#include "x11_utils.hpp"


inline bool is_mpv_media_ext(const std::string& ext_in) {
	std::string e = to_lower(ext_in);
	static const char* exts[] = {
		".mp3", ".ogg", ".opus", ".flac", ".wav", ".m4a", ".aac", ".wma",
		".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".flv", ".ts", ".mpg", ".mpeg"
	};
	for (const char* x : exts) if (e == x) return true;
	return false;
}

inline bool is_mpv_video_ext(const std::string& ext_in) {
	std::string e = to_lower(ext_in);
	static const char* exts[] = {".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".flv", ".ts", ".mpg", ".mpeg"};
	for (const char* x : exts) if (e == x) return true;
	return false;
}

namespace media_preview_service {
inline bool& enabled_ref() { static bool e = false; return e; }
inline bool& keys_enabled_ref() { static bool e = false; return e; }
inline std::string& backend_ref() { static std::string b = "mpv"; return b; }
inline std::function<void(bool active)>& on_tray_state_ref() { static std::function<void(bool)> cb; return cb; }
inline std::function<void(const std::string& path)>& on_restore_request_ref() { static std::function<void(const std::string&)> cb; return cb; }
inline std::function<void(const std::string& msg)>& on_media_osd_ref() { static std::function<void(const std::string&)> cb; return cb; }
inline bool has_bin(const char* name) { return has_program_in_path(name); }
inline bool has_backend(const std::string& b) {
	return (b == "vlc") ? (has_bin("cvlc") || has_bin("vlc")) : has_bin("mpv");
}
inline bool is_ready() {
	return enabled_ref() && has_backend(backend_ref());
}
} // namespace media_preview_service

struct MpvPreviewPlayer {
	GtkWidget* container = nullptr;
	GtkWidget* video_box = nullptr;
	GtkWidget* video_area = nullptr;
	GtkWidget* seek_scale = nullptr;
	GtkWidget* time_lbl = nullptr;
	GtkWidget* play_btn = nullptr;
	GtkWidget* ext_btn = nullptr;
	GtkWidget* track_lbl = nullptr;
	GPid pid = 0;
	std::string active_backend;
	bool minimized_to_tray = false;
	GtkWidget* tray_seek_scale = nullptr;
	GtkWidget* tray_time_lbl = nullptr;
	GtkWidget* tray_play_btn = nullptr;
	GtkWidget* rep_btn = nullptr;
	GtkWidget* tray_rep_btn = nullptr;
	GtkWidget* tray_title_lbl = nullptr;
	GtkWidget* tray_art_img = nullptr;
	GtkWidget* tray_speed_btn = nullptr;
	GtkWidget* tray_pitch_btn = nullptr;
	double speed = 1.0;
	int pitch_st = 0;
	int aspect_idx = 0;
	bool sub_on = true;
	GtkWidget* pip_asp_btn = nullptr;
	GtkWidget* pip_sub_btn = nullptr;

	void apply_pip_video_prefs() {
		static const char* kAspLbl[4] = {"Auto", "16:9", "4:3", "21:9"};
		static const char* kMpvAsp[4] = {"-1", "16:9", "4:3", "21:9"};
		static const char* kVlcAsp[4] = {"default", "16:9", "4:3", "21:9"};
		if (pip_asp_btn && GTK_IS_BUTTON(pip_asp_btn))
			gtk_button_set_label(GTK_BUTTON(pip_asp_btn), kAspLbl[aspect_idx & 3]);
		if (pip_sub_btn && GTK_IS_TOGGLE_BUTTON(pip_sub_btn))
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pip_sub_btn), sub_on);
		if (pid <= 0) return;
		if (active_backend == "vlc") {
			ipc_cmd(std::string("aspect ") + kVlcAsp[aspect_idx & 3]);
			ipc_cmd(sub_on ? "strack 0" : "strack -1");
		} else {
			ipc_cmd(std::string("{\"command\":[\"set_property\",\"video-aspect-override\",\"") + kMpvAsp[aspect_idx & 3] + "\"]}");
			ipc_cmd(std::string("{\"command\":[\"set_property\",\"sub-visibility\",") + (sub_on ? "true" : "false") + "]}");
		}
	}
	GtkWidget* pip_win = nullptr;
	GtkWidget* pip_video_area = nullptr;
	std::string sock_path;
	std::vector<std::string> playlist;
	int cur_idx = 0;
	bool paused = false;
	bool autoplay = false;
	int repeat_mode = 0; // 0=Off, 1=Repeat One, 2=Repeat All
	bool seeking = false;
	guint64 seek_guard_until_us = 0;
	std::shared_ptr<std::atomic<bool>> ipc_inflight = std::make_shared<std::atomic<bool>>(false);
	double duration = 0.0;
	guint poll_id = 0;
	std::function<void(bool)> on_autoplay_changed;
	std::function<void(int)> on_repeat_changed;
	std::function<void(const std::string&)> on_track_changed;
	std::shared_ptr<bool> alive = std::make_shared<bool>(true);
	~MpvPreviewPlayer() {
		*alive = false;
		if (minimized_to_tray) transfer_to_tray_singleton();
		else { stop(); playlist.clear(); playlist.shrink_to_fit(); }
	}

	static MpvPreviewPlayer& tray_singleton() { static MpvPreviewPlayer inst; return inst; }

	static GdkPixbuf* decode_art_bytes(const unsigned char* data, size_t len, int sz) {
		if (!data || len < 16 || len > (8ULL << 20)) return nullptr;
		GdkPixbufLoader* ldr = gdk_pixbuf_loader_new();
		gdk_pixbuf_loader_set_size(ldr, sz, sz);
		GdkPixbuf* out = nullptr;
		bool wr_ok = gdk_pixbuf_loader_write(ldr, data, len, nullptr); bool cl_ok = gdk_pixbuf_loader_close(ldr, nullptr); if (wr_ok && cl_ok) {
			if (GdkPixbuf* pb = gdk_pixbuf_loader_get_pixbuf(ldr)) out = GDK_PIXBUF(g_object_ref(pb));
		}
		g_object_unref(ldr);
		return out;
	}

	static GdkPixbuf* extract_embedded_art(const std::string& media_path, int sz) {
		std::ifstream f(media_path, std::ios::binary);
		if (!f) return nullptr;
		unsigned char h[10] = {0};
		if (!f.read(reinterpret_cast<char*>(h), 10)) return nullptr;
		if (std::memcmp(h, "ID3", 3) == 0 && (h[3] == 3 || h[3] == 4)) {
			size_t tsz = ((h[6]&0x7F)<<21)|((h[7]&0x7F)<<14)|((h[8]&0x7F)<<7)|(h[9]&0x7F);
			size_t lim = std::min<size_t>(tsz, 4ULL << 20);
			std::vector<unsigned char> b(lim);
			if (!f.read(reinterpret_cast<char*>(b.data()), lim)) return nullptr;
			for (size_t i = 0; i + 10 <= lim; ) {
				if (b[i] == 0) break;
				size_t fsz = (h[3] == 4) ? (((b[i+4]&0x7F)<<21)|((b[i+5]&0x7F)<<14)|((b[i+6]&0x7F)<<7)|(b[i+7]&0x7F))
				                         : ((size_t(b[i+4])<<24)|(size_t(b[i+5])<<16)|(size_t(b[i+6])<<8)|b[i+7]);
				size_t p = i + 10;
				if (fsz == 0 || p + fsz > lim) break;
				if (std::memcmp(&b[i], "APIC", 4) == 0 && fsz > 16) {
					for (size_t k = p + 1; k + 16 < p + fsz; ++k)
						if ((b[k] == 0xFF && b[k+1] == 0xD8 && b[k+2] == 0xFF) || (b[k] == 0x89 && b[k+1] == 'P' && b[k+2] == 'N' && b[k+3] == 'G'))
							return decode_art_bytes(&b[k], (p + fsz) - k, sz);
				}
				i = p + fsz;
			}
		} else if (std::memcmp(h, "fLaC", 4) == 0) {
			f.seekg(4);
			for (bool last = false; f && !last; ) {
				unsigned char bh[4]; if (!f.read(reinterpret_cast<char*>(bh), 4)) break;
				last = (bh[0] & 0x80) != 0; uint8_t bt = bh[0] & 0x7F;
				size_t bl = (size_t(bh[1])<<16)|(size_t(bh[2])<<8)|bh[3];
				if (bt == 6 && bl > 32 && bl <= (4ULL << 20)) {
					std::vector<unsigned char> b(bl); f.read(reinterpret_cast<char*>(b.data()), bl);
					auto r32 = [&](size_t o) { return (size_t(b[o])<<24)|(size_t(b[o+1])<<16)|(size_t(b[o+2])<<8)|b[o+3]; };
					size_t o = 4; if (o + 4 <= bl) o += 4 + r32(o); if (o + 4 <= bl) o += 4 + r32(o); o += 16;
					if (o + 4 <= bl) { size_t ilen = r32(o); o += 4; if (o + ilen <= bl) return decode_art_bytes(&b[o], ilen, sz); }
				} else f.seekg(bl, std::ios::cur);
			}
		} else if (std::memcmp(h + 4, "ftyp", 4) == 0) {
			f.seekg(0, std::ios::end);
			size_t fsz = static_cast<size_t>(f.tellg()), pos = 0;
			auto be32 = [](const unsigned char* q) { return (size_t(q[0])<<24)|(size_t(q[1])<<16)|(size_t(q[2])<<8)|q[3]; };
			while (pos + 8 <= fsz) {
				f.seekg(pos); unsigned char bh[8]; if (!f.read(reinterpret_cast<char*>(bh), 8)) break;
				size_t bsz = be32(bh); if (bsz < 8 || pos + bsz > fsz) break;
				if (std::memcmp(bh + 4, "moov", 4) == 0 && bsz <= (8ULL << 20)) {
					std::vector<unsigned char> mv(bsz - 8); f.read(reinterpret_cast<char*>(mv.data()), mv.size());
					for (size_t k = 0; k + 24 <= mv.size(); ++k) {
						if (std::memcmp(&mv[k], "covr", 4) == 0 && k >= 4) {
							size_t csz = be32(&mv[k - 4]);
							if (csz > 24 && k - 4 + csz <= mv.size() && std::memcmp(&mv[k + 8], "data", 4) == 0)
								return decode_art_bytes(&mv[k + 20], csz - 24, sz);
						}
					}
					break;
				}
				pos += bsz;
			}
		} else if (std::memcmp(h, "OggS", 4) == 0) {
			f.seekg(0);
			std::vector<char> ob(262144);
			f.read(ob.data(), ob.size());
			std::string_view sv(ob.data(), static_cast<size_t>(f.gcount()));
			size_t mp = sv.find("METADATA_BLOCK_PICTURE=");
			if (mp != std::string_view::npos) {
				mp += 23;
				std::string b64;
				for (size_t i = mp; i < sv.size(); ++i) {
					unsigned char c = static_cast<unsigned char>(sv[i]);
					if (g_ascii_isalnum(c) || c == '+' || c == '/' || c == '=') b64.push_back(sv[i]);
					else if (sv[i] == 'O' && i + 4 <= sv.size() && sv.substr(i, 4) == "OggS") { i += 27; }
					else break;
				}
				gsize blen = 0;
				if (guchar* dec = g_base64_decode(b64.c_str(), &blen)) {
					GdkPixbuf* res = nullptr;
					if (blen > 32) {
						auto r32 = [&](size_t o) { return (size_t(dec[o])<<24)|(size_t(dec[o+1])<<16)|(size_t(dec[o+2])<<8)|dec[o+3]; };
						size_t o = 4; if (o + 4 <= blen) o += 4 + r32(o); if (o + 4 <= blen) o += 4 + r32(o); o += 16;
						if (o + 4 <= blen) { size_t il = r32(o); o += 4; if (o + il <= blen) res = decode_art_bytes(dec + o, il, sz); }
					}
					g_free(dec);
					if (res) return res;
				}
			}
		}
		return nullptr;
	}

	static GdkPixbuf* load_album_art(const std::string& media_path, int sz) {
		fs::path mp(media_path), dir = mp.parent_path();
		std::error_code ec;
		for (const char* name : {"cover.jpg", "cover.png", "folder.jpg", "folder.png", "front.jpg", "album.jpg", "Cover.jpg", "Folder.jpg"}) {
			fs::path cand = dir / name;
			if (fs::is_regular_file(cand, ec))
				if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(cand.c_str(), sz, sz, TRUE, nullptr)) return pb;
		}
		if (GdkPixbuf* epb = extract_embedded_art(media_path, sz)) return epb;
		return gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), is_mpv_video_ext(mp.extension().string()) ? "video-x-generic" : "audio-x-generic", sz, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr);
	}

	static GtkWidget* make_backend_icon_widget(bool use_vlc, int sz) {
		const char* nm = use_vlc ? "vlc" : "mpv";
		GtkIconTheme* th = gtk_icon_theme_get_default();
		if (th && gtk_icon_theme_has_icon(th, nm)) {
			if (GdkPixbuf* pb = gtk_icon_theme_load_icon(th, nm, sz, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr)) {
				GtkWidget* im = gtk_image_new_from_pixbuf(pb); g_object_unref(pb); return im;
			}
		}
		const char* paths_vlc[] = {"/usr/share/icons/hicolor/48x48/apps/vlc.png", "/usr/share/icons/hicolor/32x32/apps/vlc.png", "/usr/share/icons/hicolor/scalable/apps/vlc.svg", "/usr/share/pixmaps/vlc.png", "/usr/share/pixmaps/vlc.xpm"};
		const char* paths_mpv[] = {"/usr/share/icons/hicolor/48x48/apps/mpv.png", "/usr/share/icons/hicolor/32x32/apps/mpv.png", "/usr/share/icons/hicolor/64x64/apps/mpv.png", "/usr/share/icons/hicolor/scalable/apps/mpv.svg", "/usr/share/pixmaps/mpv.png"};
		for (const char* fp : (use_vlc ? paths_vlc : paths_mpv)) {
			if (g_file_test(fp, G_FILE_TEST_EXISTS)) {
				if (GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(fp, sz, sz, TRUE, nullptr)) {
					GtkWidget* im = gtk_image_new_from_pixbuf(pb); g_object_unref(pb); return im;
				}
			}
		}
		GtkWidget* fb = gtk_image_new_from_icon_name("multimedia-player-symbolic", GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(fb), sz);
		return fb;
	}

	static std::string fmt_t(double sec) {
		if (sec < 0 || std::isnan(sec)) sec = 0;
		int s = static_cast<int>(sec);
		char buf[32];
		if (s >= 3600) std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", s / 3600, (s % 3600) / 60, s % 60);
		else std::snprintf(buf, sizeof(buf), "%02d:%02d", s / 60, s % 60);
		return buf;
	}

	void ipc_cmd(const std::string& json_line) {
		if (sock_path.empty() || pid <= 0) return;
		std::string sp = sock_path;
		std::string msg = json_line + "\n";
		std::thread([sp = std::move(sp), msg = std::move(msg)]() {
			int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			if (fd < 0) return;
			timeval stv{0, 250000};
			setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &stv, sizeof(stv));
			sockaddr_un addr{}; addr.sun_family = AF_UNIX;
			std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
			if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
				ssize_t wr = write(fd, msg.data(), msg.size()); (void)wr;
			}
			close(fd);
		}).detach();
	}

	static MpvPreviewPlayer*& active_player() { static MpvPreviewPlayer* ap = nullptr; return ap; }

	void ensure_pip_window(bool show_vid) {
		if (!show_vid && !minimized_to_tray) {
			if (pip_win && GTK_IS_WIDGET(pip_win)) {
				GtkWidget* old_pip = pip_win;
				pip_win = nullptr;
				pip_video_area = nullptr;
				gtk_widget_hide(old_pip);
				g_idle_add(+[](gpointer w) -> gboolean {
					if (GTK_IS_WIDGET(w)) gtk_widget_destroy(GTK_WIDGET(w));
					return G_SOURCE_REMOVE;
				}, old_pip);
			}
			return;
		}
		if (!pip_win || !GTK_IS_WIDGET(pip_win)) {
			pip_win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
			gtk_window_set_title(GTK_WINDOW(pip_win), "Thunar++ PiP");
			gtk_window_set_decorated(GTK_WINDOW(pip_win), FALSE);
			gtk_window_set_keep_above(GTK_WINDOW(pip_win), TRUE);
			gtk_window_set_skip_taskbar_hint(GTK_WINDOW(pip_win), TRUE);
			gtk_window_set_resizable(GTK_WINDOW(pip_win), TRUE);
			gtk_widget_set_size_request(pip_win, 220, 124);
			gtk_window_set_default_size(GTK_WINDOW(pip_win), 340, 195);
			GdkRectangle mg = get_primary_monitor_rect(false);
			int pip_w = std::min(340, std::max(220, mg.width - 24));
			int pip_h = (pip_w * 9) / 16;
			gtk_window_set_default_size(GTK_WINDOW(pip_win), pip_w, pip_h);
			gtk_window_move(GTK_WINDOW(pip_win), std::max(mg.x, mg.x + mg.width - pip_w - 16), std::max(mg.y, mg.y + mg.height - pip_h - 55));
			GtkWidget* frame = gtk_frame_new(nullptr);
			GtkWidget* pip_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
			GtkWidget* pip_hdr = gtk_event_box_new();
			gtk_widget_add_events(pip_hdr, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
			GtkWidget* hdr_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			gtk_container_set_border_width(GTK_CONTAINER(hdr_hbox), 2);
			GtkWidget* hdr_lbl = gtk_label_new("Picture-in-Picture (Drag to move)");
			gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
			gtk_label_set_ellipsize(GTK_LABEL(hdr_lbl), PANGO_ELLIPSIZE_END);
			GtkWidget* hdr_fs = gtk_button_new_from_icon_name("view-fullscreen-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(hdr_fs), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(hdr_fs, "Full Screen (Press Esc to exit)");
			auto enter_pip_fs = +[](GtkWidget* w, gpointer) {
				GtkWindow* tw = GTK_WINDOW(gtk_widget_get_toplevel(w));
				if (GtkWidget* hb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(tw), "pip_hdr_ref"))) gtk_widget_hide(hb);
				gtk_window_fullscreen(tw);
				g_object_set_data(G_OBJECT(tw), "pip_fs", GINT_TO_POINTER(1));
			};
			g_signal_connect(hdr_fs, "clicked", G_CALLBACK(enter_pip_fs), nullptr);
			auto on_pip_key = +[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
				if (ev->keyval == GDK_KEY_Escape && g_object_get_data(G_OBJECT(w), "pip_fs")) {
					gtk_window_unfullscreen(GTK_WINDOW(w));
					g_object_set_data(G_OBJECT(w), "pip_fs", nullptr);
					if (GtkWidget* hb = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(w), "pip_hdr_ref"))) gtk_widget_show(hb);
					return TRUE;
				}
				return FALSE;
			};
			g_signal_connect(pip_win, "key-press-event", G_CALLBACK(on_pip_key), nullptr);
			GtkWidget* hdr_cls = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(hdr_cls), GTK_RELIEF_NONE);
			g_signal_connect_swapped(hdr_cls, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* self){ self->stop(); }), this);
			pip_asp_btn = gtk_button_new_with_label("Auto");
			gtk_button_set_relief(GTK_BUTTON(pip_asp_btn), GTK_RELIEF_NONE);
			gtk_widget_set_tooltip_text(pip_asp_btn, "Cycle Video Aspect Ratio (Auto / 16:9 / 4:3 / 21:9)");
			g_signal_connect_swapped(pip_asp_btn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){
				s->aspect_idx = (s->aspect_idx + 1) % 4; s->apply_pip_video_prefs();
			}), this);
			pip_sub_btn = gtk_toggle_button_new_with_label("CC");
			gtk_button_set_relief(GTK_BUTTON(pip_sub_btn), GTK_RELIEF_NONE);
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pip_sub_btn), sub_on);
			gtk_widget_set_tooltip_text(pip_sub_btn, tr("Toggle Subtitles"));
			g_signal_connect_swapped(pip_sub_btn, "toggled", G_CALLBACK(+[](MpvPreviewPlayer* s){
				s->sub_on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->pip_sub_btn)); s->apply_pip_video_prefs();
			}), this);
			gtk_box_pack_start(GTK_BOX(hdr_hbox), hdr_lbl, TRUE, TRUE, 4);
			gtk_box_pack_end(GTK_BOX(hdr_hbox), hdr_cls, FALSE, FALSE, 0);
			gtk_box_pack_end(GTK_BOX(hdr_hbox), hdr_fs, FALSE, FALSE, 0);
			gtk_box_pack_end(GTK_BOX(hdr_hbox), pip_sub_btn, FALSE, FALSE, 0);
			gtk_box_pack_end(GTK_BOX(hdr_hbox), pip_asp_btn, FALSE, FALSE, 0);
			gtk_container_add(GTK_CONTAINER(pip_hdr), hdr_hbox);
			g_object_set_data(G_OBJECT(pip_win), "pip_hdr_ref", pip_hdr);
			auto hdr_press = +[](GtkWidget* w, GdkEventButton* ev, gpointer) -> gboolean {
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
					GtkWidget* top = gtk_widget_get_toplevel(w);
					int wx = 0, wy = 0; gtk_window_get_position(GTK_WINDOW(top), &wx, &wy);
					g_object_set_data(G_OBJECT(w), "drag_on", GINT_TO_POINTER(1));
					g_object_set_data(G_OBJECT(w), "dx", GINT_TO_POINTER(static_cast<int>(ev->x_root) - wx));
					g_object_set_data(G_OBJECT(w), "dy", GINT_TO_POINTER(static_cast<int>(ev->y_root) - wy));
					return TRUE;
				}
				return FALSE;
			};
			auto hdr_rel = +[](GtkWidget* w, GdkEventButton*, gpointer) -> gboolean {
				g_object_set_data(G_OBJECT(w), "drag_on", nullptr); return FALSE;
			};
			auto hdr_mot = +[](GtkWidget* w, GdkEventMotion* ev, gpointer) -> gboolean {
				if (g_object_get_data(G_OBJECT(w), "drag_on")) {
					int dx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "dx"));
					int dy = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "dy"));
					gtk_window_move(GTK_WINDOW(gtk_widget_get_toplevel(w)), static_cast<int>(ev->x_root) - dx, static_cast<int>(ev->y_root) - dy);
					return TRUE;
				}
				return FALSE;
			};
			g_signal_connect(pip_hdr, "button-press-event", G_CALLBACK(hdr_press), nullptr);
			g_signal_connect(pip_hdr, "button-release-event", G_CALLBACK(hdr_rel), nullptr);
			g_signal_connect(pip_hdr, "motion-notify-event", G_CALLBACK(hdr_mot), nullptr);
			pip_video_area = gtk_event_box_new();
			gtk_widget_add_events(pip_video_area, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
			auto on_pip_motion = +[](GtkWidget* w, GdkEventMotion* ev, gpointer) -> gboolean {
				int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w), m = 10;
				bool l = ev->x <= m, r = ev->x >= aw - m, t = ev->y <= m, b = ev->y >= ah - m;
				const char* cn = (t&&l)?"nw-resize":(t&&r)?"ne-resize":(b&&l)?"sw-resize":(b&&r)?"se-resize":l?"w-resize":r?"e-resize":t?"n-resize":b?"s-resize":"default";
				if (GdkWindow* gw = gtk_widget_get_window(w))
					if (GdkCursor* cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), cn)) { gdk_window_set_cursor(gw, cur); g_object_unref(cur); }
				return FALSE;
			};
			auto on_pip_press = +[](GtkWidget* w, GdkEventButton* ev, gpointer) -> gboolean {
				GtkWindow* top = GTK_WINDOW(gtk_widget_get_toplevel(w));
				if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
					int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w), m = 10;
					bool l = ev->x <= m, r = ev->x >= aw - m, t = ev->y <= m, b = ev->y >= ah - m;
					if (l || r || t || b) {
						GdkWindowEdge ed = (t&&l)?GDK_WINDOW_EDGE_NORTH_WEST:(t&&r)?GDK_WINDOW_EDGE_NORTH_EAST:(b&&l)?GDK_WINDOW_EDGE_SOUTH_WEST:(b&&r)?GDK_WINDOW_EDGE_SOUTH_EAST:l?GDK_WINDOW_EDGE_WEST:r?GDK_WINDOW_EDGE_EAST:t?GDK_WINDOW_EDGE_NORTH:GDK_WINDOW_EDGE_SOUTH;
						gtk_window_begin_resize_drag(top, ed, ev->button, static_cast<gint>(ev->x_root), static_cast<gint>(ev->y_root), ev->time);
					} else {
						gtk_window_begin_move_drag(top, ev->button, static_cast<gint>(ev->x_root), static_cast<gint>(ev->y_root), ev->time);
					}
					return TRUE;
				}
				return FALSE;
			};
			auto on_pip_scroll = +[](GtkWidget* w, GdkEventScroll* ev, gpointer) -> gboolean {
				GtkWindow* top = GTK_WINDOW(gtk_widget_get_toplevel(w));
				int cw = 0, ch = 0; gtk_window_get_size(top, &cw, &ch);
				int dw = (ev->direction == GDK_SCROLL_UP || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y < 0)) ? 40
				       : (ev->direction == GDK_SCROLL_DOWN || (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y > 0)) ? -40 : 0;
				if (dw != 0) {
					int nw = std::clamp(cw + dw, 220, 880);
					gtk_window_resize(top, nw, (nw * 9) / 16);
					return TRUE;
				}
				return FALSE;
			};
			g_signal_connect(pip_video_area, "motion-notify-event", G_CALLBACK(on_pip_motion), nullptr);
			g_signal_connect(pip_video_area, "button-press-event", G_CALLBACK(on_pip_press), nullptr);
			g_signal_connect(pip_video_area, "scroll-event", G_CALLBACK(on_pip_scroll), nullptr);
			gtk_box_pack_start(GTK_BOX(pip_vbox), pip_hdr, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(pip_vbox), pip_video_area, TRUE, TRUE, 0);
			gtk_container_add(GTK_CONTAINER(frame), pip_vbox);
			gtk_container_add(GTK_CONTAINER(pip_win), frame);
			g_signal_connect(pip_win, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
				static_cast<MpvPreviewPlayer*>(d)->stop(); return TRUE;
			}), this);
		}
		if (show_vid) gtk_widget_show_all(pip_win);
		else gtk_widget_hide(pip_win);
	}

	void transfer_to_tray_singleton() {
		MpvPreviewPlayer& ts = tray_singleton();
		if (&ts == this || pid == 0 || playlist.empty()) return;
		double cur_pos = seek_scale ? gtk_range_get_value(GTK_RANGE(seek_scale)) : 0.0;
		std::string path = playlist[cur_idx];
		bool is_vid = is_mpv_video_ext(fs::path(path).extension().string());
		std::vector<std::string> pl = playlist;
		int idx = cur_idx;
		stop();
		ts.stop();
		ts.playlist = std::move(pl);
		ts.cur_idx = idx;
		ts.autoplay = true;
		ts.repeat_mode = repeat_mode;
		ts.minimized_to_tray = true;
		ts.ensure_pip_window(is_vid);
		ts.video_area = ts.pip_video_area;
		ts.play_track(idx);
		if (cur_pos > 1.0) {
			std::string seek_cmd = (ts.active_backend == "vlc")
				? ("seek " + std::to_string(static_cast<int>(cur_pos)))
				: ("{\"command\":[\"seek\"," + std::to_string(cur_pos) + ",\"absolute\"]}");
			auto* scmd = new std::string(std::move(seek_cmd));
			g_timeout_add_full(G_PRIORITY_DEFAULT, 350, +[](gpointer d) -> gboolean {
				auto* c = static_cast<std::string*>(d);
				tray_singleton().ipc_cmd(*c);
				return G_SOURCE_REMOVE;
			}, scmd, [](gpointer d){ delete static_cast<std::string*>(d); });
		}
		if (media_preview_service::on_tray_state_ref()) media_preview_service::on_tray_state_ref()(true);
	}

	void sync_tray_widgets() {
		if (playlist.empty()) return;
		const std::string& path = playlist[cur_idx];
		if (tray_title_lbl && GTK_IS_LABEL(tray_title_lbl)) {
			std::string fn = fs::path(path).filename().string();
			if (playlist.size() > 1) fn = "[" + std::to_string(cur_idx + 1) + "/" + std::to_string(playlist.size()) + "] " + fn;
			gtk_label_set_text(GTK_LABEL(tray_title_lbl), fn.c_str());
		}
		if (tray_play_btn && GTK_IS_BUTTON(tray_play_btn))
			gtk_button_set_image(GTK_BUTTON(tray_play_btn), gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_BUTTON));
		sync_repeat_buttons();
		char sb[32], pb[32];
		std::snprintf(sb, sizeof(sb), "Speed: %.2fx", speed);
		std::snprintf(pb, sizeof(pb), "Pitch: %+d st", pitch_st);
		if (tray_speed_btn && GTK_IS_BUTTON(tray_speed_btn)) gtk_button_set_label(GTK_BUTTON(tray_speed_btn), sb);
		if (tray_pitch_btn && GTK_IS_BUTTON(tray_pitch_btn)) gtk_button_set_label(GTK_BUTTON(tray_pitch_btn), pb);
		if (tray_art_img && GTK_IS_IMAGE(tray_art_img)) {
			if (GdkPixbuf* pb = load_album_art(path, 72)) { gtk_image_set_from_pixbuf(GTK_IMAGE(tray_art_img), pb); g_object_unref(pb); }
		}
	}

	void stop() {
		minimized_to_tray = false;
		if (pid > 0) {
			GPid old_pid = pid;
			pid = 0;
			kill(old_pid, SIGKILL);
		}
		ensure_pip_window(false);
		if (&tray_singleton() == this && media_preview_service::on_tray_state_ref()) {
			g_idle_add(+[](gpointer) -> gboolean {
				if (media_preview_service::on_tray_state_ref())
					media_preview_service::on_tray_state_ref()(tray_singleton().minimized_to_tray);
				return G_SOURCE_REMOVE;
			}, nullptr);
		}
		if (active_player() == this) active_player() = nullptr;
		if (poll_id) { g_source_remove(poll_id); poll_id = 0; }
		active_backend.clear();
		if (!sock_path.empty()) { unlink(sock_path.c_str()); sock_path.clear(); }
		duration = 0.0;
		if (seek_scale && GTK_IS_RANGE(seek_scale)) { gtk_range_set_range(GTK_RANGE(seek_scale), 0.0, 100.0); gtk_range_set_value(GTK_RANGE(seek_scale), 0.0); }
		if (time_lbl && GTK_IS_LABEL(time_lbl)) gtk_label_set_text(GTK_LABEL(time_lbl), "00:00 / 00:00");
		if (tray_art_img && GTK_IS_IMAGE(tray_art_img)) gtk_image_set_from_icon_name(GTK_IMAGE(tray_art_img), "audio-x-generic", GTK_ICON_SIZE_DIALOG);
		if (container && GTK_IS_WIDGET(container)) gtk_widget_hide(container);
		playlist.clear();
		playlist.shrink_to_fit();
		cur_idx = 0;
	}

	void apply_speed_pitch() {
		speed = std::clamp(speed, 0.5, 2.0);
		pitch_st = std::clamp(pitch_st, -12, 12);
		char sb[32], pb[32];
		std::snprintf(sb, sizeof(sb), "Speed: %.2fx", speed);
		std::snprintf(pb, sizeof(pb), "Pitch: %+d st", pitch_st);
		if (tray_speed_btn && GTK_IS_BUTTON(tray_speed_btn)) gtk_button_set_label(GTK_BUTTON(tray_speed_btn), sb);
		if (tray_pitch_btn && GTK_IS_BUTTON(tray_pitch_btn)) gtk_button_set_label(GTK_BUTTON(tray_pitch_btn), pb);
		if (pid <= 0) return;
		if (active_backend == "vlc") {
			char rcmd[64];
			std::snprintf(rcmd, sizeof(rcmd), "rate %.2f", speed);
			ipc_cmd(rcmd);
		} else {
			char scmd[96];
			std::snprintf(scmd, sizeof(scmd), "{\"command\":[\"set_property\",\"speed\",%.3f]}", speed);
			ipc_cmd(scmd);
			if (pitch_st == 0) {
				ipc_cmd("{\"command\":[\"af\",\"remove\",\"@tpp_pitch\"]}");
			} else {
				double pscale = std::pow(2.0, static_cast<double>(pitch_st) / 12.0);
				char pcmd[160];
				std::snprintf(pcmd, sizeof(pcmd), "{\"command\":[\"af\",\"set\",\"@tpp_pitch:rubberband=pitch-scale=%.5f\"]}", pscale);
				ipc_cmd(pcmd);
			}
		}
	}

	void sync_repeat_buttons() {
		const char* ico = (repeat_mode == 1) ? "media-playlist-repeat-song-symbolic"
		                : (repeat_mode == 2 ? "media-playlist-repeat-symbolic" : "media-playlist-consecutive-symbolic");
		const char* tip = (repeat_mode == 1) ? "Repeat: One (Loop Current Track)"
		                : (repeat_mode == 2 ? "Repeat: All (Loop Playlist)" : "Repeat: Off");
		if (rep_btn && GTK_IS_BUTTON(rep_btn)) {
			gtk_button_set_image(GTK_BUTTON(rep_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU));
			gtk_widget_set_tooltip_text(rep_btn, tip);
		}
		if (tray_rep_btn && GTK_IS_BUTTON(tray_rep_btn)) {
			gtk_button_set_image(GTK_BUTTON(tray_rep_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_BUTTON));
			gtk_widget_set_tooltip_text(tray_rep_btn, tip);
		}
	}

	void open_external_with_queue(double pos) {
		if (playlist.empty()) return;
		std::vector<std::string> pl = playlist;
		int idx = std::clamp(cur_idx, 0, static_cast<int>(pl.size()) - 1);
		double cur_spd = speed;
		stop();
		bool use_vlc = (media_preview_service::backend_ref() == "vlc" && media_preview_service::has_bin("vlc"));
		std::vector<std::string> args;
		if (use_vlc) {
			args = {"vlc", "--start-time=" + std::to_string(static_cast<int>(pos)), "--rate=" + std::to_string(cur_spd)};
			for (size_t k = 0; k < pl.size(); ++k) args.push_back(pl[(idx + k) % pl.size()]);
		} else {
			args = {"mpv", "--player-operation-mode=pseudo-gui", "--start=" + std::to_string(static_cast<int>(pos)),
			        "--speed=" + std::to_string(cur_spd), "--playlist-start=" + std::to_string(idx), "--"};
			for (const auto& f : pl) args.push_back(f);
		}
		std::vector<gchar*> av;
		for (auto& a : args) av.push_back(const_cast<gchar*>(a.c_str()));
		av.push_back(nullptr);
		g_spawn_async(nullptr, av.data(), nullptr, G_SPAWN_SEARCH_PATH, +[](gpointer) { setsid(); }, nullptr, nullptr, nullptr);
	}

	void cycle_repeat_mode() {
		repeat_mode = (repeat_mode + 1) % 3;
		sync_repeat_buttons();
		if (on_repeat_changed) on_repeat_changed(repeat_mode);
	}

	void toggle_pause() {
		paused = !paused;
		if (minimized_to_tray && !paused) autoplay = true;
		if (active_backend == "vlc") ipc_cmd("pause");
		else ipc_cmd(std::string("{\"command\":[\"set_property\",\"pause\",") + (paused ? "true" : "false") + "]}");
		if (play_btn) gtk_button_set_image(GTK_BUTTON(play_btn),
			gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_MENU));
		if (tray_play_btn && GTK_IS_BUTTON(tray_play_btn)) gtk_button_set_image(GTK_BUTTON(tray_play_btn),
			gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_BUTTON));
	}

	void play_track(int idx) {
		if (playlist.empty() || !media_preview_service::is_ready()) return;
		if (this != &tray_singleton() && tray_singleton().minimized_to_tray) return;
		if (active_player() && active_player() != this) active_player()->stop();
		active_player() = this;
		cur_idx = (idx + static_cast<int>(playlist.size())) % static_cast<int>(playlist.size());
		const std::string& path = playlist[cur_idx];
		bool is_vid = is_mpv_video_ext(fs::path(path).extension().string());
		if (minimized_to_tray) {
			ensure_pip_window(is_vid);
			video_area = pip_video_area;
			if (!is_vid && pip_win && GTK_IS_WIDGET(pip_win)) gtk_widget_hide(pip_win);
		} else if (container) {
			gtk_widget_show(container);
			gtk_widget_show_all(container);
			if (video_box) gtk_widget_set_visible(video_box, is_vid);
		}
		if (track_lbl) {
			std::string fn = fs::path(path).filename().string();
			if (playlist.size() > 1) fn = "[" + std::to_string(cur_idx + 1) + "/" + std::to_string(playlist.size()) + "] " + fn;
			gtk_label_set_text(GTK_LABEL(track_lbl), fn.c_str());
		}
		paused = !autoplay;
		if (play_btn) gtk_button_set_image(GTK_BUTTON(play_btn),
			gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_MENU));
		std::string want_be = media_preview_service::backend_ref();
		if (ext_btn && GTK_IS_BUTTON(ext_btn)) {
			bool use_vlc = (want_be == "vlc" && media_preview_service::has_bin("vlc"));
			gtk_button_set_image(GTK_BUTTON(ext_btn), make_backend_icon_widget(use_vlc, 16));
			gtk_widget_set_tooltip_text(ext_btn, use_vlc ? "Open in VLC" : "Open in mpv");
		}
		static bool last_was_vid = false;
		if (pid != 0 && (active_backend != want_be || last_was_vid != is_vid)) stop();
		last_was_vid = is_vid;
		if (pid == 0) {
			active_backend = want_be;
			GdkWindow* gw = nullptr;
			if (video_area && GTK_IS_WIDGET(video_area)) {
				gtk_widget_realize(video_area);
				gw = gtk_widget_get_window(video_area);
			}
			Window xid = (gw && GDK_IS_X11_WINDOW(gw)) ? GDK_WINDOW_XID(gw) : 0;
			bool use_vid = (is_vid && xid != 0);
			sock_path = "/tmp/tpp-m-" + std::to_string(getpid()) + "-" + std::to_string(g_get_monotonic_time()) + ".sock";
			std::vector<std::string> args;
			if (active_backend == "vlc") {
				const char* vbin = media_preview_service::has_bin("cvlc") ? "cvlc" : "vlc";
				args = {vbin, "--no-video-title-show", "--play-and-pause",
				        use_vid ? ("--drawable-xid=" + std::to_string(xid)) : "--no-video",
				        "--rate=" + std::to_string(speed), "--extraintf=rc", "--rc-unix=" + sock_path, path};
				if (pitch_st != 0) {
					args.insert(args.begin() + 1, "--audio-filter=scaletempo_pitch");
					args.insert(args.begin() + 2, "--pitch-shift=" + std::to_string(pitch_st));
				}
				if (paused) args.insert(args.begin() + 1, "--start-paused");
			} else {
				args = {"mpv", "--no-config", "--input-default-bindings=no",
				        "--ao=pipewire,pulse,alsa", "--audio-channels=stereo", "--audio-client-name=Thunar++",
				        use_vid ? "--vo=xv,x11,gpu" : "--vo=null",
				        use_vid ? "--hwdec=auto-safe" : "--vid=no",
				        "--idle=yes", "--keep-open=always",
				        "--speed=" + std::to_string(speed),
				        paused ? "--pause=yes" : "--pause=no",
				        use_vid ? ("--wid=" + std::to_string(xid)) : "--no-video",
				        "--input-ipc-server=" + sock_path, "--", path};
				if (pitch_st != 0) {
					double pscale = std::pow(2.0, static_cast<double>(pitch_st) / 12.0);
					args.insert(args.begin() + 1, "--af=rubberband=pitch-scale=" + std::to_string(pscale));
				}
			}
			std::vector<gchar*> av;
			for (auto& a : args) av.push_back(const_cast<gchar*>(a.c_str()));
			av.push_back(nullptr);
			if (g_spawn_async(nullptr, av.data(), nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &pid, nullptr)) {
				auto* wp = new std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>(this, alive);
				g_child_watch_add_full(G_PRIORITY_DEFAULT, pid, +[](GPid p, gint, gpointer d) {
					g_spawn_close_pid(p);
					auto* w = static_cast<std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>*>(d);
					if (*w->second && w->first->pid == p) {
						w->first->pid = 0;
						if (!w->first->sock_path.empty()) { unlink(w->first->sock_path.c_str()); w->first->sock_path.clear(); }
					}
				}, wp, [](gpointer d) { delete static_cast<std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>*>(d); });
			}
		} else if (active_backend == "vlc") {
			ipc_cmd("clear");
			ipc_cmd("add " + path);
			if (paused) ipc_cmd("pause");
		} else {
			std::string esc;
			for (char c : path) { if (c == '\\' || c == '"') esc += '\\'; esc += c; }
			ipc_cmd(std::string("{\"command\":[\"set_property\",\"pause\",") + (paused ? "true" : "false") + "]}");
			ipc_cmd("{\"command\":[\"loadfile\",\"" + esc + "\",\"replace\"]}");
		}
		if (on_track_changed) on_track_changed(path);

		sync_tray_widgets();
		apply_pip_video_prefs();
		start_poll_loop();
	}

	void start_poll_loop() {
		if (!poll_id) {
			auto* pctx = new std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>(this, alive);
			poll_id = g_timeout_add_full(G_PRIORITY_DEFAULT, 300, +[](gpointer d) -> gboolean {
			auto* pr = static_cast<std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>*>(d);
			if (!*pr->second) return G_SOURCE_REMOVE;
			auto* self = pr->first;
			if (!self->pid || self->sock_path.empty()) return G_SOURCE_CONTINUE;
			if (!self->minimized_to_tray && (!self->container || !gtk_widget_get_visible(self->container))) return G_SOURCE_CONTINUE;
			if (self->ipc_inflight->exchange(true)) return G_SOURCE_CONTINUE;
			struct PollRes { MpvPreviewPlayer* self; std::shared_ptr<bool> alive; std::shared_ptr<std::atomic<bool>> inflight; std::string sock; std::string be; double dur; double pos; int mpv_paused; };
			auto* req = new PollRes{self, self->alive, self->ipc_inflight, self->sock_path, self->active_backend, 0.0, -1.0, -1};
			std::thread([req]() {
				auto q_sock = [&](const std::string& line) -> std::string {
					int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
					if (fd < 0) return "";
					timeval tv{0, 25000};
					setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
					setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
					sockaddr_un addr{}; addr.sun_family = AF_UNIX;
					std::strncpy(addr.sun_path, req->sock.c_str(), sizeof(addr.sun_path) - 1);
					if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) { close(fd); return ""; }
					std::string msg = line + "\n";
					ssize_t wr = write(fd, msg.data(), msg.size()); (void)wr;
					char buf[512]; ssize_t n = read(fd, buf, sizeof(buf) - 1);
					close(fd);
					return (n > 0) ? std::string(buf, n) : std::string();
				};
				if (req->be == "vlc") {
					auto pnum = [](const std::string& s) { for (size_t i = 0; i < s.size(); ++i) if (s[i] >= '0' && s[i] <= '9') return std::atof(s.c_str() + i); return 0.0; };
					req->dur = pnum(q_sock("get_length"));
					req->pos = pnum(q_sock("get_time"));
				} else {
					std::string rd = q_sock("{\"command\":[\"get_property\",\"duration\"]}");
					std::string rp = q_sock("{\"command\":[\"get_property\",\"time-pos\"]}");
					std::string rpa = q_sock("{\"command\":[\"get_property\",\"pause\"]}");
					if (auto p = rd.find("\"data\":"); p != std::string::npos) req->dur = std::atof(rd.c_str() + p + 7);
					if (auto p = rp.find("\"data\":"); p != std::string::npos) req->pos = std::atof(rp.c_str() + p + 7);
					if (rpa.find("\"data\":true") != std::string::npos) req->mpv_paused = 1;
					else if (rpa.find("\"data\":false") != std::string::npos) req->mpv_paused = 0;
				}
				g_main_context_invoke(nullptr, +[](gpointer p) -> gboolean {
					std::unique_ptr<PollRes> h(static_cast<PollRes*>(p));
					h->inflight->store(false);
					if (!*h->alive || !h->self->pid) return G_SOURCE_REMOVE;
					auto* s = h->self;
					if (h->dur > 0.1) s->duration = h->dur;
					bool in_guard = s->seeking || (static_cast<guint64>(g_get_monotonic_time()) < s->seek_guard_until_us);
					if (!in_guard && h->mpv_paused >= 0 && (h->mpv_paused == 1) != s->paused) {
						s->paused = (h->mpv_paused == 1);
						const char* ico = s->paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic";
						if (s->play_btn && GTK_IS_BUTTON(s->play_btn)) gtk_button_set_image(GTK_BUTTON(s->play_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_MENU));
						if (s->tray_play_btn && GTK_IS_BUTTON(s->tray_play_btn)) gtk_button_set_image(GTK_BUTTON(s->tray_play_btn), gtk_image_new_from_icon_name(ico, GTK_ICON_SIZE_BUTTON));
					}
					if (!in_guard && s->duration > 0.1 && h->pos >= 0.0) {
						double cpos = std::clamp(h->pos, 0.0, s->duration);
						if (s->seek_scale && GTK_IS_RANGE(s->seek_scale)) { gtk_range_set_range(GTK_RANGE(s->seek_scale), 0.0, s->duration); gtk_range_set_value(GTK_RANGE(s->seek_scale), cpos); }
						if (s->tray_seek_scale && GTK_IS_RANGE(s->tray_seek_scale)) { gtk_range_set_range(GTK_RANGE(s->tray_seek_scale), 0.0, s->duration); gtk_range_set_value(GTK_RANGE(s->tray_seek_scale), cpos); }
					}
					double cur_p = (h->pos >= 0.0) ? h->pos : (s->seek_scale && GTK_IS_RANGE(s->seek_scale) ? gtk_range_get_value(GTK_RANGE(s->seek_scale)) : 0.0);
					double disp_pos = (in_guard && s->seek_scale && GTK_IS_RANGE(s->seek_scale)) ? gtk_range_get_value(GTK_RANGE(s->seek_scale)) : cur_p;
					std::string tstr = fmt_t(disp_pos) + " / " + fmt_t(s->duration);
					if (s->time_lbl && GTK_IS_LABEL(s->time_lbl)) gtk_label_set_text(GTK_LABEL(s->time_lbl), tstr.c_str());
					if (s->tray_time_lbl && GTK_IS_LABEL(s->tray_time_lbl)) gtk_label_set_text(GTK_LABEL(s->tray_time_lbl), tstr.c_str());
					if (!in_guard && !s->paused && s->duration > 0.5 && h->pos > 0.1 && h->pos >= s->duration - 0.35) {
						if (s->repeat_mode == 1) {
							s->seek_guard_until_us = static_cast<guint64>(g_get_monotonic_time()) + 450000ULL;
							if (s->active_backend == "vlc") s->ipc_cmd("seek 0");
							else s->ipc_cmd("{\"command\":[\"seek\",0,\"absolute\"]}");
						} else if (s->repeat_mode == 2 && !s->playlist.empty()) {
							s->play_track(s->cur_idx + 1);
						} else if (s->playlist.size() > 1 && s->cur_idx + 1 < static_cast<int>(s->playlist.size())) {
							s->play_track(s->cur_idx + 1);
						}
					}
					return G_SOURCE_REMOVE;
				}, req);
			}).detach();
			return G_SOURCE_CONTINUE;
		}, pctx, [](gpointer d) { delete static_cast<std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>*>(d); });
		}
	};
	GtkWidget* build_widget() {
		container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		gtk_widget_set_no_show_all(container, TRUE);
		video_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		video_area = gtk_event_box_new();
		gtk_event_box_set_visible_window(GTK_EVENT_BOX(video_area), TRUE);
		gtk_widget_set_size_request(video_area, 220, 145);
		GdkRGBA blk{0.05, 0.05, 0.07, 1.0};
		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		gtk_widget_override_background_color(video_area, GTK_STATE_FLAG_NORMAL, &blk);
		G_GNUC_END_IGNORE_DEPRECATIONS
		gtk_box_pack_start(GTK_BOX(video_box), video_area, TRUE, TRUE, 0);

		track_lbl = gtk_label_new("");
		gtk_label_set_ellipsize(GTK_LABEL(track_lbl), PANGO_ELLIPSIZE_MIDDLE);
		gtk_label_set_max_width_chars(GTK_LABEL(track_lbl), 26);

		seek_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
		gtk_scale_set_draw_value(GTK_SCALE(seek_scale), FALSE);
		g_signal_connect(seek_scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			if (!self->seeking) return;
			std::string tstr = fmt_t(gtk_range_get_value(r)) + " / " + fmt_t(self->duration);
			if (self->time_lbl && GTK_IS_LABEL(self->time_lbl)) gtk_label_set_text(GTK_LABEL(self->time_lbl), tstr.c_str());
		}), this);
		g_signal_connect(seek_scale, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
			static_cast<MpvPreviewPlayer*>(d)->seeking = true; return FALSE;
		}), this);
		g_signal_connect(seek_scale, "button-release-event", G_CALLBACK(+[](GtkWidget* w, GdkEventButton*, gpointer d) -> gboolean {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			self->seeking = false;
			self->seek_guard_until_us = static_cast<guint64>(g_get_monotonic_time()) + 450000ULL;
			double max_seek = (self->duration > 0.6) ? (self->duration - 0.5) : self->duration;
			double v = std::clamp(gtk_range_get_value(GTK_RANGE(w)), 0.0, std::max(0.0, max_seek));
			if (self->active_backend == "vlc") self->ipc_cmd("seek " + std::to_string(static_cast<int>(v)));
			else {
				self->ipc_cmd("{\"command\":[\"seek\"," + std::to_string(v) + ",\"absolute+exact\"]}");
				self->ipc_cmd(std::string("{\"command\":[\"set_property\",\"pause\",") + (self->paused ? "true" : "false") + "]}");
			}
			return FALSE;
		}), this);

		time_lbl = gtk_label_new("00:00 / 00:00");
		GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		gtk_widget_set_halign(ctrl, GTK_ALIGN_CENTER);
		GtkWidget* prev_b = gtk_button_new_from_icon_name("media-skip-backward-symbolic", GTK_ICON_SIZE_MENU);
		play_btn = gtk_button_new_from_icon_name("media-playback-start-symbolic", GTK_ICON_SIZE_MENU);
		GtkWidget* next_b = gtk_button_new_from_icon_name("media-skip-forward-symbolic", GTK_ICON_SIZE_MENU);
		bool init_vlc = (media_preview_service::backend_ref() == "vlc" && media_preview_service::has_bin("vlc"));
		GtkWidget* ext_b = gtk_button_new();
		gtk_button_set_relief(GTK_BUTTON(ext_b), GTK_RELIEF_NONE);
		gtk_container_add(GTK_CONTAINER(ext_b), make_backend_icon_widget(init_vlc, 16));
		ext_btn = ext_b;
		gtk_widget_set_tooltip_text(ext_b, init_vlc ? "Open in VLC" : "Open in mpv");
		g_signal_connect_swapped(prev_b, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->play_track(s->cur_idx - 1); }), this);
		g_signal_connect_swapped(play_btn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->toggle_pause(); }), this);
		g_signal_connect_swapped(next_b, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->play_track(s->cur_idx + 1); }), this);
		g_signal_connect_swapped(ext_b, "clicked", G_CALLBACK((+[](MpvPreviewPlayer* s){
			if (s->playlist.empty()) return;
			std::string cur_file = s->playlist[s->cur_idx];
			double pos = s->seek_scale ? gtk_range_get_value(GTK_RANGE(s->seek_scale)) : 0.0;
			s->stop();
			bool use_vlc = (media_preview_service::backend_ref() == "vlc" && media_preview_service::has_bin("vlc"));
			std::string st_arg = use_vlc ? ("--start-time=" + std::to_string(static_cast<int>(pos))) : ("--start=" + std::to_string(static_cast<int>(pos)));
			gchar* av[] = { const_cast<gchar*>(use_vlc ? "vlc" : "mpv"), const_cast<gchar*>(st_arg.c_str()), const_cast<gchar*>("--"), const_cast<gchar*>(cur_file.c_str()), nullptr };
			GPid ext_pid = 0;
			if (g_spawn_async(nullptr, av, nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD), nullptr, nullptr, &ext_pid, nullptr)) {
				struct ExtWatch { MpvPreviewPlayer* s; std::shared_ptr<bool> alive; std::string file; int idx; };
				auto* ew = new ExtWatch{s, s->alive, cur_file, s->cur_idx};
				g_child_watch_add_full(G_PRIORITY_DEFAULT, ext_pid, +[](GPid p, gint, gpointer d) {
					g_spawn_close_pid(p);
					auto* w = static_cast<ExtWatch*>(d);
					if (*w->alive && w->s->container && GTK_IS_WIDGET(w->s->container) &&
					    !w->s->playlist.empty() && w->idx < static_cast<int>(w->s->playlist.size()) &&
					    w->s->playlist[w->idx] == w->file && w->s->pid == 0) {
						bool prev_ap = w->s->autoplay;
						w->s->autoplay = false;
						w->s->play_track(w->idx);
						w->s->autoplay = prev_ap;
					}
				}, ew, [](gpointer d) { delete static_cast<ExtWatch*>(d); });
			}
		})), this);
		GtkWidget* tray_b = gtk_button_new_from_icon_name("go-bottom-symbolic", GTK_ICON_SIZE_MENU);
		gtk_widget_set_tooltip_text(tray_b, "Minimize Player to System Tray");
		g_signal_connect_swapped(tray_b, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->transfer_to_tray_singleton(); }), this);
		rep_btn = gtk_button_new_from_icon_name("media-playlist-consecutive-symbolic", GTK_ICON_SIZE_MENU);
		g_signal_connect_swapped(rep_btn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->cycle_repeat_mode(); }), this);
		sync_repeat_buttons();
		gtk_box_pack_start(GTK_BOX(ctrl), prev_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), play_btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), next_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), rep_btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), tray_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), ext_b, FALSE, FALSE, 0);

		GtkWidget* ap_chk = gtk_check_button_new_with_label("Autoplay");
		gtk_widget_set_halign(ap_chk, GTK_ALIGN_CENTER);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ap_chk), autoplay);
		g_signal_connect(ap_chk, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			self->autoplay = gtk_toggle_button_get_active(b);
			if (self->on_autoplay_changed) self->on_autoplay_changed(self->autoplay);
		}), this);

		gtk_box_pack_start(GTK_BOX(container), video_box, TRUE, TRUE, 0);
		gtk_box_pack_start(GTK_BOX(container), track_lbl, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(container), seek_scale, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(container), time_lbl, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(container), ctrl, FALSE, FALSE, 2);
		gtk_box_pack_start(GTK_BOX(container), ap_chk, FALSE, FALSE, 0);
		gtk_widget_show_all(video_box); gtk_widget_show_all(ctrl);
		gtk_widget_show(track_lbl); gtk_widget_show(seek_scale); gtk_widget_show(time_lbl); gtk_widget_show(ap_chk);
		g_signal_connect(container, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			self->container = self->video_box = self->video_area = self->seek_scale = self->time_lbl = self->play_btn = self->rep_btn = self->ext_btn = self->track_lbl = nullptr;
		}), this);
		return container;
	}

	GtkWidget* build_tray_popup_widget(const std::function<void()>& on_close_pop = nullptr) {
		GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
		gtk_container_set_border_width(GTK_CONTAINER(box), 10);
		gtk_widget_set_size_request(box, 280, -1);

		GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
		auto bind_weak = [](GtkWidget*& slot, GtkWidget* nw) {
			if (slot && G_IS_OBJECT(slot)) g_object_remove_weak_pointer(G_OBJECT(slot), reinterpret_cast<gpointer*>(&slot));
			slot = nw;
			if (slot) g_object_add_weak_pointer(G_OBJECT(slot), reinterpret_cast<gpointer*>(&slot));
		};
		GtkWidget* art_w = gtk_image_new_from_icon_name("audio-x-generic", GTK_ICON_SIZE_DIALOG);
		gtk_image_set_pixel_size(GTK_IMAGE(art_w), 72);
		bind_weak(tray_art_img, art_w);

		GtkWidget* info_vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		GtkWidget* ttl_w = gtk_label_new("No Track Playing");
		gtk_label_set_line_wrap(GTK_LABEL(ttl_w), TRUE);
		gtk_label_set_max_width_chars(GTK_LABEL(ttl_w), 22);
		gtk_widget_set_halign(ttl_w, GTK_ALIGN_START);
		bind_weak(tray_title_lbl, ttl_w);

		GtkWidget* tm_w = gtk_label_new("00:00 / 00:00");
		gtk_widget_set_halign(tm_w, GTK_ALIGN_START);
		bind_weak(tray_time_lbl, tm_w);

		gtk_box_pack_start(GTK_BOX(info_vb), tray_title_lbl, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(info_vb), tray_time_lbl, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(top), tray_art_img, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(top), info_vb, TRUE, TRUE, 0);

		GtkWidget* sk_w = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, std::max(1.0, duration), 1);
		gtk_scale_set_draw_value(GTK_SCALE(sk_w), FALSE);
		bind_weak(tray_seek_scale, sk_w);
		g_signal_connect(tray_seek_scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			if (!self->seeking) return;
			std::string tstr = fmt_t(gtk_range_get_value(r)) + " / " + fmt_t(self->duration);
			if (self->tray_time_lbl && GTK_IS_LABEL(self->tray_time_lbl)) gtk_label_set_text(GTK_LABEL(self->tray_time_lbl), tstr.c_str());
		}), this);
		g_signal_connect(tray_seek_scale, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
			static_cast<MpvPreviewPlayer*>(d)->seeking = true; return FALSE;
		}), this);
		g_signal_connect(tray_seek_scale, "button-release-event", G_CALLBACK(+[](GtkWidget* w, GdkEventButton*, gpointer d) -> gboolean {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			self->seeking = false;
			self->seek_guard_until_us = static_cast<guint64>(g_get_monotonic_time()) + 450000ULL;
			double max_seek = (self->duration > 0.6) ? (self->duration - 0.5) : self->duration;
			double v = std::clamp(gtk_range_get_value(GTK_RANGE(w)), 0.0, std::max(0.0, max_seek));
			if (self->active_backend == "vlc") self->ipc_cmd("seek " + std::to_string(static_cast<int>(v)));
			else self->ipc_cmd(R"({"command":["seek",)" + std::to_string(v) + R"(,"absolute+exact"]})");
			return FALSE;
		}), this);

		GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_widget_set_halign(ctrl, GTK_ALIGN_CENTER);
		GtkWidget* prev_b = gtk_button_new_from_icon_name("media-skip-backward-symbolic", GTK_ICON_SIZE_BUTTON);
		GtkWidget* pl_w = gtk_button_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_BUTTON);
		bind_weak(tray_play_btn, pl_w);
		GtkWidget* next_b = gtk_button_new_from_icon_name("media-skip-forward-symbolic", GTK_ICON_SIZE_BUTTON);
		GtkWidget* stop_b = gtk_button_new_from_icon_name("media-playback-stop-symbolic", GTK_ICON_SIZE_BUTTON);
		GtkWidget* open_b = gtk_button_new_from_icon_name("folder-open-symbolic", GTK_ICON_SIZE_BUTTON);
		gtk_widget_set_tooltip_text(open_b, "Show Track in File Manager");

		g_signal_connect_swapped(prev_b, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->play_track(s->cur_idx - 1); }), this);
		g_signal_connect_swapped(tray_play_btn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->toggle_pause(); }), this);
		g_signal_connect_swapped(next_b, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->play_track(s->cur_idx + 1); }), this);
		auto* close_cb_ptr = new std::function<void()>(on_close_pop);
		g_signal_connect_data(stop_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* cb = static_cast<std::function<void()>*>(d);
			if (*cb) (*cb)();
			g_idle_add(+[](gpointer) -> gboolean {
				MpvPreviewPlayer::tray_singleton().stop();
				return G_SOURCE_REMOVE;
			}, nullptr);
		})), close_cb_ptr, [](gpointer d, GClosure*){ delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));
		auto* open_cb_ptr = new std::function<void()>(on_close_pop);
		g_signal_connect_data(open_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* cb = static_cast<std::function<void()>*>(d);
			if (*cb) (*cb)();
			auto& ts = MpvPreviewPlayer::tray_singleton();
			if (!ts.playlist.empty() && media_preview_service::on_restore_request_ref())
				media_preview_service::on_restore_request_ref()(ts.playlist[ts.cur_idx]);
		})), open_cb_ptr, [](gpointer d, GClosure*){ delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));

		GtkWidget* rp_w = gtk_button_new_from_icon_name("media-playlist-consecutive-symbolic", GTK_ICON_SIZE_BUTTON);
		bind_weak(tray_rep_btn, rp_w);
		g_signal_connect_swapped(tray_rep_btn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->cycle_repeat_mode(); }), this);
		gtk_box_pack_start(GTK_BOX(ctrl), prev_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), tray_play_btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), next_b, FALSE, FALSE, 0);
		bool t_vlc = (media_preview_service::backend_ref() == "vlc" && media_preview_service::has_bin("vlc"));
		GtkWidget* text_b = gtk_button_new();
		gtk_button_set_relief(GTK_BUTTON(text_b), GTK_RELIEF_NONE);
		gtk_container_add(GTK_CONTAINER(text_b), make_backend_icon_widget(t_vlc, 16));
		gtk_widget_set_tooltip_text(text_b, t_vlc ? tr("Open Queue in VLC") : tr("Open Queue in mpv"));
		auto* ext_cb_ptr = new std::function<void()>(on_close_pop);
		g_signal_connect_data(text_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* cb = static_cast<std::function<void()>*>(d);
			auto& ts = MpvPreviewPlayer::tray_singleton();
			double pos = ts.tray_seek_scale ? gtk_range_get_value(GTK_RANGE(ts.tray_seek_scale)) : 0.0;
			if (*cb) (*cb)();
			ts.open_external_with_queue(pos);
		})), ext_cb_ptr, [](gpointer d, GClosure*){ delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));

		gtk_box_pack_start(GTK_BOX(ctrl), stop_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), tray_rep_btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), open_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), text_b, FALSE, FALSE, 0);

		GtkWidget* sp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		gtk_widget_set_halign(sp_row, GTK_ALIGN_CENTER);

		GtkWidget* spd_grp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_style_context_add_class(gtk_widget_get_style_context(spd_grp), "linked");
		GtkWidget* spd_dn = gtk_button_new_with_label("-");
		GtkWidget* spd_rst = gtk_button_new_with_label("Speed: 1.00x");
		GtkWidget* spd_up = gtk_button_new_with_label("+");
		gtk_widget_set_tooltip_text(spd_rst, "Reset Speed to 1.00x");
		bind_weak(tray_speed_btn, spd_rst);
		g_signal_connect_swapped(spd_dn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->speed -= 0.10; s->apply_speed_pitch(); }), this);
		g_signal_connect_swapped(spd_rst, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->speed = 1.0; s->apply_speed_pitch(); }), this);
		g_signal_connect_swapped(spd_up, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->speed += 0.10; s->apply_speed_pitch(); }), this);
		gtk_box_pack_start(GTK_BOX(spd_grp), spd_dn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(spd_grp), spd_rst, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(spd_grp), spd_up, FALSE, FALSE, 0);

		GtkWidget* pit_grp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
		gtk_style_context_add_class(gtk_widget_get_style_context(pit_grp), "linked");
		GtkWidget* pit_dn = gtk_button_new_with_label("-");
		GtkWidget* pit_rst = gtk_button_new_with_label("Pitch: +0 st");
		GtkWidget* pit_up = gtk_button_new_with_label("+");
		gtk_widget_set_tooltip_text(pit_rst, "Reset Pitch to 0 semitones");
		bind_weak(tray_pitch_btn, pit_rst);
		g_signal_connect_swapped(pit_dn, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->pitch_st -= 1; s->apply_speed_pitch(); }), this);
		g_signal_connect_swapped(pit_rst, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->pitch_st = 0; s->apply_speed_pitch(); }), this);
		g_signal_connect_swapped(pit_up, "clicked", G_CALLBACK(+[](MpvPreviewPlayer* s){ s->pitch_st += 1; s->apply_speed_pitch(); }), this);
		gtk_box_pack_start(GTK_BOX(pit_grp), pit_dn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(pit_grp), pit_rst, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(pit_grp), pit_up, FALSE, FALSE, 0);

		gtk_box_pack_start(GTK_BOX(sp_row), spd_grp, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(sp_row), pit_grp, FALSE, FALSE, 0);

		gtk_box_pack_start(GTK_BOX(box), top, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(box), tray_seek_scale, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(box), ctrl, FALSE, FALSE, 2);
		gtk_box_pack_start(GTK_BOX(box), sp_row, FALSE, FALSE, 2);
		sync_tray_widgets();
		return box;
	}
};

#pragma once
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
#include <cstdio>
#include <cstring>
#include <cmath>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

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
inline std::string& backend_ref() { static std::string b = "mpv"; return b; }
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
	GtkWidget* track_lbl = nullptr;
	GPid pid = 0;
	std::string active_backend;
	std::string sock_path;
	std::vector<std::string> playlist;
	int cur_idx = 0;
	bool paused = false;
	bool autoplay = false;
	bool seeking = false;
	double duration = 0.0;
	guint poll_id = 0;
	std::function<void(bool)> on_autoplay_changed;
	std::function<void(const std::string&)> on_track_changed;
	std::shared_ptr<bool> alive = std::make_shared<bool>(true);
	~MpvPreviewPlayer() { *alive = false; stop(); }

	static std::string fmt_t(double sec) {
		if (sec < 0 || std::isnan(sec)) sec = 0;
		int s = static_cast<int>(sec);
		char buf[32];
		if (s >= 3600) std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", s / 3600, (s % 3600) / 60, s % 60);
		else std::snprintf(buf, sizeof(buf), "%02d:%02d", s / 60, s % 60);
		return buf;
	}

	std::string ipc_cmd(const std::string& json_line, bool want_reply = false) {
		if (sock_path.empty()) return "";
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0) return "";
		sockaddr_un addr{}; addr.sun_family = AF_UNIX;
		std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
		if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) { close(fd); return ""; }
		std::string msg = json_line + "\n";
		ssize_t wr = write(fd, msg.data(), msg.size()); (void)wr;
		std::string out;
		if (want_reply) {
			timeval tv{0, 40000};
			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
			char buf[512];
			ssize_t n = read(fd, buf, sizeof(buf) - 1);
			if (n > 0) { buf[n] = '\0'; out = buf; }
		}
		close(fd);
		return out;
	}

	static MpvPreviewPlayer*& active_player() { static MpvPreviewPlayer* ap = nullptr; return ap; }

	void stop() {
		if (active_player() == this) active_player() = nullptr;
		if (poll_id) { g_source_remove(poll_id); poll_id = 0; }
		if (pid > 0) {
			if (active_backend == "vlc") ipc_cmd("quit");
			else ipc_cmd("{\"command\":[\"quit\"]}");
			kill(pid, SIGTERM);
			g_spawn_close_pid(pid);
			pid = 0;
		}
		active_backend.clear();
		if (!sock_path.empty()) { unlink(sock_path.c_str()); sock_path.clear(); }
		duration = 0.0;
		if (seek_scale && GTK_IS_RANGE(seek_scale)) { gtk_range_set_range(GTK_RANGE(seek_scale), 0.0, 100.0); gtk_range_set_value(GTK_RANGE(seek_scale), 0.0); }
		if (time_lbl && GTK_IS_LABEL(time_lbl)) gtk_label_set_text(GTK_LABEL(time_lbl), "00:00 / 00:00");
		if (container && GTK_IS_WIDGET(container)) gtk_widget_hide(container);
	}

	void toggle_pause() {
		paused = !paused;
		if (active_backend == "vlc") ipc_cmd("pause");
		else ipc_cmd(std::string("{\"command\":[\"set_property\",\"pause\",") + (paused ? "true" : "false") + "]}");
		if (play_btn) gtk_button_set_image(GTK_BUTTON(play_btn),
			gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_MENU));
	}

	void play_track(int idx) {
		if (playlist.empty() || !media_preview_service::is_ready()) return;
		if (active_player() && active_player() != this) active_player()->stop();
		active_player() = this;
		cur_idx = (idx + static_cast<int>(playlist.size())) % static_cast<int>(playlist.size());
		const std::string& path = playlist[cur_idx];
		bool is_vid = is_mpv_video_ext(fs::path(path).extension().string());
		gtk_widget_show(container);
		gtk_widget_show_all(container);
		if (video_box) gtk_widget_set_visible(video_box, is_vid);
		if (track_lbl) {
			std::string fn = fs::path(path).filename().string();
			if (playlist.size() > 1) fn = "[" + std::to_string(cur_idx + 1) + "/" + std::to_string(playlist.size()) + "] " + fn;
			gtk_label_set_text(GTK_LABEL(track_lbl), fn.c_str());
		}
		paused = !autoplay;
		if (play_btn) gtk_button_set_image(GTK_BUTTON(play_btn),
			gtk_image_new_from_icon_name(paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic", GTK_ICON_SIZE_MENU));
		std::string want_be = media_preview_service::backend_ref();
		if (pid != 0 && active_backend != want_be) stop();
		if (pid == 0) {
			active_backend = want_be;
			gtk_widget_realize(video_area);
			GdkWindow* gw = gtk_widget_get_window(video_area);
			Window xid = (gw && GDK_IS_X11_WINDOW(gw)) ? GDK_WINDOW_XID(gw) : 0;
			const char* rdir = g_get_user_runtime_dir();
			sock_path = std::string(rdir ? rdir : "/tmp") + "/tpp-media-" + std::to_string(getpid()) + "-" + std::to_string(g_get_monotonic_time()) + ".sock";
			std::vector<std::string> args;
			if (active_backend == "vlc") {
				const char* vbin = media_preview_service::has_bin("cvlc") ? "cvlc" : "vlc";
				args = {vbin, "--no-video-title-show", "--play-and-pause", "--drawable-xid=" + std::to_string(xid),
				        "--extraintf=rc", "--rc-unix=" + sock_path, path};
				if (paused) args.insert(args.begin() + 1, "--start-paused");
			} else {
				args = {"mpv", "--no-config", "--vo=x11,gpu", "--idle=yes", "--keep-open=yes",
				        paused ? "--pause=yes" : "--pause=no", "--wid=" + std::to_string(xid),
				        "--input-ipc-server=" + sock_path, "--", path};
			}
			std::vector<gchar*> av;
			for (auto& a : args) av.push_back(const_cast<gchar*>(a.c_str()));
			av.push_back(nullptr);
			if (g_spawn_async(nullptr, av.data(), nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &pid, nullptr)) {
				auto* wp = new std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>(this, alive);
				g_child_watch_add_full(G_PRIORITY_DEFAULT, pid, +[](GPid p, gint, gpointer d) {
					g_spawn_close_pid(p);
					auto* w = static_cast<std::pair<MpvPreviewPlayer*, std::shared_ptr<bool>>*>(d);
					if (*w->second && w->first->pid == p) w->first->pid = 0;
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

		if (!poll_id) poll_id = g_timeout_add(300, +[](gpointer d) -> gboolean {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			if (!self->pid || !self->container || !gtk_widget_get_visible(self->container)) return G_SOURCE_CONTINUE;
			double dur = 0, pos = 0;
			if (self->active_backend == "vlc") {
				std::string r_dur = self->ipc_cmd("get_length", true);
				std::string r_pos = self->ipc_cmd("get_time", true);
				auto parse_vlc_num = [](const std::string& s) -> double {
					for (size_t i = 0; i < s.size(); ++i) if (s[i] >= '0' && s[i] <= '9') return std::atof(s.c_str() + i);
					return 0.0;
				};
				dur = parse_vlc_num(r_dur);
				pos = parse_vlc_num(r_pos);
			} else {
				std::string r_dur = self->ipc_cmd("{\"command\":[\"get_property\",\"duration\"]}", true);
				std::string r_pos = self->ipc_cmd("{\"command\":[\"get_property\",\"time-pos\"]}", true);
				if (auto p = r_dur.find("\"data\":"); p != std::string::npos) dur = std::atof(r_dur.c_str() + p + 7);
				if (auto p = r_pos.find("\"data\":"); p != std::string::npos) pos = std::atof(r_pos.c_str() + p + 7);
			}
			if (dur > 0.1) self->duration = dur;
			if (!self->seeking && self->seek_scale && self->duration > 0.1) {
				gtk_range_set_range(GTK_RANGE(self->seek_scale), 0.0, self->duration);
				gtk_range_set_value(GTK_RANGE(self->seek_scale), std::clamp(pos, 0.0, self->duration));
			}
			if (self->time_lbl) gtk_label_set_text(GTK_LABEL(self->time_lbl), (fmt_t(pos) + " / " + fmt_t(self->duration)).c_str());
			if (!self->paused && self->duration > 0.5 && pos >= self->duration - 0.35 && self->playlist.size() > 1)
				self->play_track(self->cur_idx + 1);
			return G_SOURCE_CONTINUE;
		}, this);
	}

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
		g_signal_connect(seek_scale, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
			static_cast<MpvPreviewPlayer*>(d)->seeking = true; return FALSE;
		}), this);
		g_signal_connect(seek_scale, "button-release-event", G_CALLBACK(+[](GtkWidget* w, GdkEventButton*, gpointer d) -> gboolean {
			auto* self = static_cast<MpvPreviewPlayer*>(d);
			self->seeking = false;
			double v = gtk_range_get_value(GTK_RANGE(w));
			if (self->active_backend == "vlc") self->ipc_cmd("seek " + std::to_string(static_cast<int>(v)));
			else self->ipc_cmd("{\"command\":[\"seek\"," + std::to_string(v) + ",\"absolute\"]}");
			return FALSE;
		}), this);

		time_lbl = gtk_label_new("00:00 / 00:00");
		GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		gtk_widget_set_halign(ctrl, GTK_ALIGN_CENTER);
		GtkWidget* prev_b = gtk_button_new_from_icon_name("media-skip-backward-symbolic", GTK_ICON_SIZE_MENU);
		play_btn = gtk_button_new_from_icon_name("media-playback-start-symbolic", GTK_ICON_SIZE_MENU);
		GtkWidget* next_b = gtk_button_new_from_icon_name("media-skip-forward-symbolic", GTK_ICON_SIZE_MENU);
		GtkWidget* ext_b = gtk_button_new_from_icon_name("external-link-symbolic", GTK_ICON_SIZE_MENU);
		gtk_widget_set_tooltip_text(ext_b, "Open in MPV Window");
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
		gtk_box_pack_start(GTK_BOX(ctrl), prev_b, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), play_btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(ctrl), next_b, FALSE, FALSE, 0);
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
			self->container = self->video_box = self->video_area = self->seek_scale = self->time_lbl = self->play_btn = self->track_lbl = nullptr;
		}), this);
		return container;
	}
};

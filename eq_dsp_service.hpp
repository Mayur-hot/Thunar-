#pragma once
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

static constexpr uint32_t TPP_EQ_SHM_MAGIC = 0x54504551u;

struct EqShm {
    uint32_t magic; uint32_t gen; float pre; float bands[10];
    float gain_l; float gain_r;
    uint32_t dsp_gen; uint8_t eq_on; uint8_t vdc_on; uint8_t irs_on; uint8_t denoise_on; uint8_t mono_on;
    uint8_t swap_lr; uint8_t mute_l; uint8_t mute_r;
    char vdc_path[512]; char irs_path[512];
};

inline EqShm* tpp_open_eq_shm(bool rw) {
    char path[96]; std::snprintf(path, sizeof(path), "/dev/shm/tpp_eq_%u.bin", static_cast<unsigned>(getuid()));
    int fd = open(path, rw ? (O_CREAT | O_RDWR | O_CLOEXEC) : (O_RDONLY | O_CLOEXEC), 0600);
    if (fd < 0) return nullptr;
    if (rw && ftruncate(fd, sizeof(EqShm)) != 0) { close(fd); return nullptr; }
    void* p = mmap(nullptr, sizeof(EqShm), rw ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? nullptr : static_cast<EqShm*>(p);
}

#ifndef TPP_LADSPA_PLUGIN
#include <gtk/gtk.h>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <sys/wait.h>
#include <sys/prctl.h>
#include "xfce_integration.hpp"
#include "i18n.hpp"

namespace eq_dsp_service {

struct Config {
	bool eq_on = false;
	std::string preset = "Flat";
	double preamp = 0.0;
	double gain_l = 0.0;
	double gain_r = 0.0;
	bool link_lr = false;
	bool swap_lr = false;
	bool mute_l = false;
	bool mute_r = false;
	double bands[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	bool vdc_on = false; std::string vdc_path;
	bool irs_on = false; std::string irs_path;
	bool denoise_on = false;
	bool mono_on = false;
};

inline bool& enabled_ref() { static bool e = false; return e; }
inline Config& cfg_ref() { static Config c; return c; }
inline GtkWidget*& panel_btn_ref() { static GtkWidget* b = nullptr; return b; }

inline GdkPixbuf* make_eq_bars_pixbuf(int sz, bool active) {
	cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
	cairo_t* cr = cairo_create(surf);
	double alpha = active ? 1.0 : 0.45;
	double xs[3] = {sz * 0.22, sz * 0.50, sz * 0.78};
	double ys[3] = {sz * 0.32, sz * 0.68, sz * 0.42};
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_width(cr, std::max(1.8, sz * 0.10));
	for (int i = 0; i < 3; ++i) {
		if (active) cairo_set_source_rgba(cr, 0.22, 0.74, 0.97, 0.95);
		else cairo_set_source_rgba(cr, 0.65, 0.70, 0.78, alpha);
		cairo_move_to(cr, xs[i], sz * 0.16);
		cairo_line_to(cr, xs[i], sz * 0.84);
		cairo_stroke(cr);
		cairo_arc(cr, xs[i], ys[i], std::max(2.2, sz * 0.13), 0, 6.2832);
		cairo_fill(cr);
	}
	cairo_destroy(cr);
	GdkPixbuf* pb = gdk_pixbuf_get_from_surface(surf, 0, 0, sz, sz);
	cairo_surface_destroy(surf);
	return pb;
}

inline void sync_panel_icon() {
	GtkWidget* btn = panel_btn_ref();
	if (!btn || !GTK_IS_BUTTON(btn)) return;
	bool on = enabled_ref();
	int sz = 18;
	if (GtkWidget* old_im = gtk_button_get_image(GTK_BUTTON(btn)); old_im && GTK_IS_IMAGE(old_im)) {
		int psz = gtk_image_get_pixel_size(GTK_IMAGE(old_im));
		if (psz >= 14) sz = psz;
	}
	const char* themed = nullptr;
	if (GtkIconTheme* th = gtk_icon_theme_get_default()) {
		for (const char* cand : {
			"multimedia-equalizer-symbolic", "multimedia-equalizer",
			"audio-equalizer-symbolic", "audio-equalizer", "equalizer",
			"preferences-desktop-sound-symbolic", "preferences-desktop-sound",
			"audio-card-symbolic"
		}) {
			if (gtk_icon_theme_has_icon(th, cand)) { themed = cand; break; }
		}
	}
	if (themed) {
		GtkWidget* img = gtk_image_new_from_icon_name(themed, GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(img), sz);
		gtk_button_set_image(GTK_BUTTON(btn), img);
	} else if (GdkPixbuf* pb = make_eq_bars_pixbuf(sz, on)) {
		gtk_button_set_image(GTK_BUTTON(btn), gtk_image_new_from_pixbuf(pb));
		g_object_unref(pb);
	}
	gtk_widget_set_opacity(btn, on ? 1.0 : 0.55);
	gtk_widget_set_tooltip_text(btn, on ? "Equalizer & DSP (Active — Click to Open)" : "Equalizer & DSP (Off — Click to Open)");
}
inline GtkWidget*& dialog_ref() { static GtkWidget* d = nullptr; return d; }
inline GPid& pw_pid_ref() { static GPid p = 0; return p; }
inline std::string& hw_sink_ref() { static std::string s; return s; }

inline std::filesystem::path ini_path() {
	return std::filesystem::path(g_get_user_config_dir()) / "thunar-cpp" / "eq_dsp.ini";
}

inline bool import_jamesdsp_defaults() {
	Config& c = cfg_ref();
	c = Config{}; // Start from clean JamesDSP defaults
	std::filesystem::path jconf = std::filesystem::path(g_get_user_config_dir()) / "jamesdsp" / "audio.conf";
	std::ifstream in(jconf);
	if (!in) return false;
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		if (ln == "tone_enable=true") c.eq_on = true;
		else if (ln.rfind("master_postgain=", 0) == 0) c.preamp = std::clamp(std::atof(ln.c_str() + 16), -12.0, 12.0);
		else if (ln.rfind("tone_eq=", 0) == 0) {
			std::vector<double> vals; std::stringstream ss(ln.substr(8)); std::string t;
			while (std::getline(ss, t, ';')) vals.push_back(std::atof(t.c_str()));
			if (vals.size() >= 30) {
				// Map 15-band JamesDSP tone_eq gains (indices 15..29) onto our 10 ISO bands
				static constexpr int kMap[10] = {16, 18, 19, 21, 22, 24, 25, 27, 28, 29};
				for (int i = 0; i < 10; ++i) c.bands[i] = std::clamp(vals[kMap[i]], -12.0, 12.0);
				c.preset = "Custom";
			}
		}
		else if (ln == "ddc_enable=true") c.vdc_on = true;
		else if (ln.rfind("ddc_file=", 0) == 0) c.vdc_path = ln.substr(9);
		else if (ln == "convolver_enable=true") c.irs_on = true;
		else if (ln.rfind("convolver_file=", 0) == 0) c.irs_path = ln.substr(15);
		else if (ln == "liveprog_enable=true") c.denoise_on = true;
	}
	if (c.vdc_path.empty()) c.vdc_on = false;
	if (c.irs_path.empty()) c.irs_on = false;
	return true;
}

inline void save_cfg();
inline void load_cfg() {
	std::error_code ec;
	if (!std::filesystem::exists(ini_path(), ec)) { import_jamesdsp_defaults(); save_cfg(); return; }
	Config& c = cfg_ref();
	std::ifstream in(ini_path());
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		if (ln.rfind("eq_on=", 0) == 0) c.eq_on = (ln.substr(6) == "1");
		else if (ln.rfind("preset=", 0) == 0) c.preset = ln.substr(7);
		else if (ln.rfind("preamp=", 0) == 0) c.preamp = std::clamp(std::atof(ln.substr(7).c_str()), -12.0, 12.0);
		else if (ln.rfind("gain_l=", 0) == 0) c.gain_l = std::clamp(std::atof(ln.substr(7).c_str()), -24.0, 12.0);
		else if (ln.rfind("gain_r=", 0) == 0) c.gain_r = std::clamp(std::atof(ln.substr(7).c_str()), -24.0, 12.0);
		else if (ln.rfind("bands=", 0) == 0) {
			std::stringstream ss(ln.substr(6)); std::string t; int i = 0;
			while (std::getline(ss, t, ',') && i < 10) c.bands[i++] = std::clamp(std::atof(t.c_str()), -12.0, 12.0);
		}
		else if (ln.rfind("vdc_on=", 0) == 0) c.vdc_on = (ln.substr(7) == "1");
		else if (ln.rfind("vdc_path=", 0) == 0) c.vdc_path = ln.substr(9);
		else if (ln.rfind("irs_on=", 0) == 0) c.irs_on = (ln.substr(7) == "1");
		else if (ln.rfind("irs_path=", 0) == 0) c.irs_path = ln.substr(9);
		else if (ln.rfind("denoise_on=", 0) == 0) c.denoise_on = (ln.substr(11) == "1");
		else if (ln.rfind("mono_on=", 0) == 0) c.mono_on = (ln.substr(8) == "1");
		else if (ln.rfind("link_lr=", 0) == 0) c.link_lr = (ln.substr(8) == "1");
		else if (ln.rfind("swap_lr=", 0) == 0) c.swap_lr = (ln.substr(8) == "1");
		else if (ln.rfind("mute_l=", 0) == 0) c.mute_l = (ln.substr(7) == "1");
		else if (ln.rfind("mute_r=", 0) == 0) c.mute_r = (ln.substr(7) == "1");
	}
}

inline void save_cfg() {
	const Config& c = cfg_ref();
	std::ostringstream o;
	o << "eq_on=" << (c.eq_on ? "1" : "0") << "\npreset=" << c.preset << "\npreamp=" << c.preamp << "\ngain_l=" << c.gain_l << "\ngain_r=" << c.gain_r << "\nbands=";
	for (int i = 0; i < 10; ++i) { if (i) o << ","; o << c.bands[i]; }
	o << "\nvdc_on=" << (c.vdc_on ? "1" : "0") << "\nvdc_path=" << c.vdc_path
	  << "\nirs_on=" << (c.irs_on ? "1" : "0") << "\nirs_path=" << c.irs_path
	  << "\ndenoise_on=" << (c.denoise_on ? "1" : "0") << "\nmono_on=" << (c.mono_on ? "1" : "0") << "\nlink_lr=" << (c.link_lr ? "1" : "0") << "\nswap_lr=" << (c.swap_lr ? "1" : "0") << "\nmute_l=" << (c.mute_l ? "1" : "0") << "\nmute_r=" << (c.mute_r ? "1" : "0") << "\n";
	atomic_write_file(ini_path(), o.str());
}

inline std::string find_ladspa_plugin() {
	if (const char* lp = std::getenv("LADSPA_PATH"); lp && *lp) {
		std::stringstream ss(lp); std::string dir;
		while (std::getline(ss, dir, ':')) {
			if (!dir.empty()) {
				std::string p = dir + "/libtpp_eq.so";
				if (g_file_test(p.c_str(), G_FILE_TEST_EXISTS)) return p;
			}
		}
	}
	if (const char* hm = std::getenv("HOME"); hm && *hm) {
		std::string up = std::string(hm) + "/.ladspa/libtpp_eq.so";
		if (g_file_test(up.c_str(), G_FILE_TEST_EXISTS)) return up;
	}
	for (const char* cand : {
#ifdef THUNARCPP_LADSPA_DIR
		THUNARCPP_LADSPA_DIR "/libtpp_eq.so",
#endif
		"/usr/lib64/ladspa/libtpp_eq.so", "/usr/local/lib64/ladspa/libtpp_eq.so",
		"/usr/local/lib/ladspa/libtpp_eq.so", "/usr/lib/ladspa/libtpp_eq.so"
	}) { if (g_file_test(cand, G_FILE_TEST_EXISTS)) return cand; }
	return "";
}

inline bool check_runtime_deps(std::string* out_err = nullptr) {
	if (find_ladspa_plugin().empty()) {
		if (out_err) *out_err = "libtpp_eq.so LADSPA plugin not found (run sudo cmake --install build)";
		return false;
	}
	if (!has_program_in_path("pipewire") && !has_program_in_path("pw-loopback")) {
		if (out_err) *out_err = "pipewire not found (install pipewire / pipewire-bin)";
		return false;
	}
	if (!has_program_in_path("pactl")) {
		if (out_err) *out_err = "pactl not found (install pipewire-pulse or pulseaudio-utils)";
		return false;
	}
	return true;
}

inline std::string detect_hw_sink() {
	if (!has_program_in_path("pactl")) return "";
	gchar* out = nullptr; std::string def_s, bt_sink, first_sink;
	if (g_spawn_command_line_sync("pactl get-default-sink", &out, nullptr, nullptr, nullptr) && out) {
		def_s = out; while (!def_s.empty() && (def_s.back() == '\n' || def_s.back() == '\r')) def_s.pop_back();
	}
	g_free(out); out = nullptr;
	if (g_spawn_command_line_sync("pactl list sinks short", &out, nullptr, nullptr, nullptr) && out) {
		std::istringstream iss(out); std::string ln;
		while (std::getline(iss, ln)) {
			size_t t1 = ln.find('\t'); if (t1 == std::string::npos) continue;
			size_t t2 = ln.find('\t', t1 + 1);
			std::string nm = (t2 == std::string::npos) ? ln.substr(t1 + 1) : ln.substr(t1 + 1, t2 - t1 - 1);
			if (nm.empty() || nm == "tpp_eq_sink") continue;
			if (nm.rfind("bluez_", 0) == 0 && bt_sink.empty()) bt_sink = nm;
			if (first_sink.empty()) first_sink = nm;
		}
	}
	g_free(out);
	if (!bt_sink.empty()) return bt_sink;
	if (!def_s.empty() && def_s != "tpp_eq_sink") return def_s;
	return first_sink;
}

inline void write_shm(bool bump_dsp = false) {
	static EqShm* mapped = nullptr; static uint32_t gen = 1, dsp_g = 1;
	if (!mapped) mapped = tpp_open_eq_shm(true);
	if (!mapped) return;
	const Config& c = cfg_ref();
	mapped->pre = static_cast<float>(c.preamp);
	mapped->gain_l = static_cast<float>(c.gain_l);
	mapped->gain_r = static_cast<float>(c.gain_r);
	for (int i = 0; i < 10; ++i) mapped->bands[i] = static_cast<float>(c.bands[i]);
	mapped->eq_on = c.eq_on ? 1 : 0; mapped->vdc_on = c.vdc_on ? 1 : 0; mapped->irs_on = c.irs_on ? 1 : 0; mapped->denoise_on = c.denoise_on ? 1 : 0; mapped->mono_on = c.mono_on ? 1 : 0; mapped->swap_lr = c.swap_lr ? 1 : 0; mapped->mute_l = c.mute_l ? 1 : 0; mapped->mute_r = c.mute_r ? 1 : 0;
	std::strncpy(mapped->vdc_path, c.vdc_path.c_str(), sizeof(mapped->vdc_path) - 1); mapped->vdc_path[sizeof(mapped->vdc_path) - 1] = '\0';
	std::strncpy(mapped->irs_path, c.irs_path.c_str(), sizeof(mapped->irs_path) - 1); mapped->irs_path[sizeof(mapped->irs_path) - 1] = '\0';
	__atomic_thread_fence(__ATOMIC_RELEASE);
	if (bump_dsp || mapped->dsp_gen == 0) __atomic_store_n(&mapped->dsp_gen, dsp_g++, __ATOMIC_RELEASE);
	__atomic_store_n(&mapped->gen, gen++, __ATOMIC_RELEASE);
	__atomic_store_n(&mapped->magic, TPP_EQ_SHM_MAGIC, __ATOMIC_RELEASE);
}

inline void stop_backend(bool restore_sink = true) {
	GPid& pid = pw_pid_ref();
	if (pid > 0) {
		GPid old_p = pid;
		pid = 0;
		kill(old_p, SIGTERM);
		int st = 0;
		if (waitpid(old_p, &st, WNOHANG) == old_p) {
			g_spawn_close_pid(old_p);
		} else {
			g_child_watch_add(old_p, +[](GPid p, gint, gpointer) { g_spawn_close_pid(p); }, nullptr);
			g_timeout_add(300, +[](gpointer d) -> gboolean {
				GPid p = static_cast<GPid>(GPOINTER_TO_INT(d));
				if (p > 0 && kill(p, 0) == 0) kill(p, SIGKILL);
				return G_SOURCE_REMOVE;
			}, GINT_TO_POINTER(old_p));
		}
	}
	if (!restore_sink || !has_program_in_path("pactl")) return;
	if (hw_sink_ref().empty() || hw_sink_ref() == "tpp_eq_sink") hw_sink_ref() = detect_hw_sink();
	if (!hw_sink_ref().empty()) {
		gchar* qs = g_shell_quote(hw_sink_ref().c_str());
		std::string cmd = std::string("pactl set-default-sink ") + qs + " >/dev/null 2>&1 || true; pactl list sink-inputs short 2>/dev/null | awk '{print $1}' | while read -r i; do pactl move-sink-input \"$i\" " + qs + " >/dev/null 2>&1 || true; done";
		g_free(qs);
		gchar* av[] = { const_cast<gchar*>("/bin/sh"), const_cast<gchar*>("-c"), const_cast<gchar*>(cmd.c_str()), nullptr };
		g_spawn_async(nullptr, av, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr);
	}
}

inline void sync_backend(bool bump_dsp = false) {
	write_shm(bump_dsp);
	const Config& c = cfg_ref();
	bool want_active = enabled_ref() && (c.eq_on || (c.vdc_on && !c.vdc_path.empty()) || (c.irs_on && !c.irs_path.empty()) || c.denoise_on || c.mono_on || std::fabs(c.gain_l) > 0.01 || std::fabs(c.gain_r) > 0.01 || c.swap_lr || c.mute_l || c.mute_r);
	const char* pw_bin = has_program_in_path("pipewire") ? "pipewire" : (has_program_in_path("pw-loopback") ? "pw-loopback" : nullptr);
	if (!want_active || !pw_bin) { stop_backend(true); return; }
	if (pw_pid_ref() > 0) return;
	hw_sink_ref() = detect_hw_sink();
	if (hw_sink_ref().empty() || hw_sink_ref() == "tpp_eq_sink") return;
	std::string plugin_path = find_ladspa_plugin();
	if (plugin_path.empty()) return;
	std::filesystem::path cfg_dir = ini_path().parent_path();
	std::ostringstream conf;
	conf << "context.properties = { log.level = 0 }\ncontext.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert support.* = support/libspa-support }\ncontext.modules = [\n"
	     << "  { name = libpipewire-module-rt flags = [ ifexists nofail ] }\n  { name = libpipewire-module-protocol-native }\n  { name = libpipewire-module-client-node }\n"
	     << "  { name = libpipewire-module-client-device }\n  { name = libpipewire-module-adapter }\n  { name = libpipewire-module-metadata }\n  { name = libpipewire-module-session-manager }\n"
	     << "  { name = libpipewire-module-filter-chain args = { node.description = \"Thunar++ Equalizer\" media.name = \"Thunar++ Equalizer\"\n"
	     << "      filter.graph = { nodes = [ { type = ladspa name = eq plugin = \"" << plugin_path << "\" label = tpp_eq } ] }\n"
	     << "      capture.props = { node.name = \"tpp_eq_sink\" media.class = Audio/Sink audio.rate = 48000 audio.channels = 2 audio.position = [ FL FR ] node.latency = \"512/48000\" node.always-process = true node.pause-on-idle = false session.suspend-timeout-seconds = 0 }\n"
	     << "      playback.props = { node.name = \"tpp_eq_out\" node.passive = true node.always-process = true node.pause-on-idle = false session.suspend-timeout-seconds = 0 audio.rate = 48000 audio.channels = 2 audio.position = [ FL FR ]"
	     << (hw_sink_ref().empty() ? "" : (" node.target = \"" + hw_sink_ref() + "\" target.object = \"" + hw_sink_ref() + "\"")) << " } } }\n]\n";
	atomic_write_file(cfg_dir / "tpp-eq-client.conf", conf.str());
	std::string cdir_s = cfg_dir.string();
	gchar** envp = g_environ_setenv(g_environ_setenv(g_get_environ(), "PIPEWIRE_CONFIG_DIR", cdir_s.c_str(), TRUE), "PIPEWIRE_CONFIG_NAME", "tpp-eq-client.conf", TRUE);
	gchar* av_pw[] = { const_cast<gchar*>("pipewire"), const_cast<gchar*>("-c"), const_cast<gchar*>("tpp-eq-client.conf"), nullptr };
	gchar* av_lb[] = { const_cast<gchar*>("pw-loopback"), const_cast<gchar*>("-g"), const_cast<gchar*>("tpp_eq_grp"), const_cast<gchar*>("--capture-props={ node.autoconnect = false }"), const_cast<gchar*>("--playback-props={ node.autoconnect = false }"), nullptr };
	gchar** av = (std::strcmp(pw_bin, "pipewire") == 0) ? av_pw : av_lb;
	bool ok = g_spawn_async(nullptr, av, envp, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_DO_NOT_REAP_CHILD), +[](gpointer) { prctl(PR_SET_PDEATHSIG, SIGTERM); }, nullptr, &pw_pid_ref(), nullptr);
	g_strfreev(envp);
	if (ok) {
		gchar* qhw = g_shell_quote(hw_sink_ref().c_str());
		std::string sh = std::string("for _ in $(seq 1 30); do pactl list sinks short 2>/dev/null | grep -q 'tpp_eq_sink' && break; sleep 0.05; done; sleep 0.12; pactl set-default-sink tpp_eq_sink >/dev/null 2>&1 || true; pactl set-sink-volume tpp_eq_sink 100% >/dev/null 2>&1 || true; pactl set-sink-mute tpp_eq_sink 0 >/dev/null 2>&1 || true; ")
			+ R"SH(eq_out_ids=$(pactl list sink-inputs 2>/dev/null | awk '/^Sink Input #/{id=$3; sub("#","",id)} /node\.name = "tpp_eq_out"|media\.name = "Thunar\+\+ Equalizer"|application\.process\.binary = "(pipewire|pw-loopback)"/{if(id!="")print id}'); )SH"
			+ "if [ -n " + (qhw ? qhw : "''") + " ]; then for eid in $eq_out_ids; do pactl set-sink-input-volume \"$eid\" 100% >/dev/null 2>&1 || true; pactl set-sink-input-mute \"$eid\" 0 >/dev/null 2>&1 || true; pactl move-sink-input \"$eid\" " + (qhw ? qhw : "''") + " >/dev/null 2>&1 || true; done; fi; "
			+ "pactl list sink-inputs short 2>/dev/null | awk '{print $1}' | while read -r sid; do skip=0; for eid in $eq_out_ids; do [ \"$sid\" = \"$eid\" ] && skip=1; done; [ \"$skip\" -eq 0 ] && pactl move-sink-input \"$sid\" tpp_eq_sink >/dev/null 2>&1 || true; done";
		gchar* qsh = g_shell_quote(sh.c_str());
		g_spawn_command_line_async((std::string("/bin/sh -c ") + qsh).c_str(), nullptr);
		g_free(qhw); g_free(qsh);
	}
}

inline std::string target_hw_sink() {
	if (!enabled_ref() || pw_pid_ref() <= 0) return "";
	if (hw_sink_ref().empty() || hw_sink_ref() == "tpp_eq_sink") hw_sink_ref() = detect_hw_sink();
	return hw_sink_ref();
}

inline void on_hw_sink_changed() {
	if (!enabled_ref() || pw_pid_ref() <= 0) return;
	std::string latest = detect_hw_sink();
	if (!latest.empty() && latest != hw_sink_ref()) {
		hw_sink_ref() = latest;
		stop_backend(false);
		sync_backend(true);
	}
}

inline void show_dialog() {
	if (dialog_ref() && GTK_IS_WINDOW(dialog_ref())) { gtk_window_present(GTK_WINDOW(dialog_ref())); return; }
	Config& c = cfg_ref();
	GtkWidget* dlg = gtk_dialog_new_with_buttons(tr("Equalizer & DSP"), nullptr, static_cast<GtkDialogFlags>(0), "_Close", GTK_RESPONSE_CLOSE, nullptr);
	dialog_ref() = dlg;
	g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer) { if (dialog_ref() == w) dialog_ref() = nullptr; }), nullptr);
	gtk_window_set_icon_name(GTK_WINDOW(dlg), "multimedia-volume-control");
	gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
	gtk_window_set_default_size(GTK_WINDOW(dlg), 540, 420);
	GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(box), 10);
	std::string dep_err;
	if (!check_runtime_deps(&dep_err)) {
		GtkWidget* warn_lbl = gtk_label_new(nullptr);
		gchar* esc = g_markup_escape_text(dep_err.c_str(), -1);
		gchar* mk = g_strdup_printf("<span foreground='#f59e0b' weight='bold'>⚠ DSP Unavailable: %s</span>", esc);
		gtk_label_set_markup(GTK_LABEL(warn_lbl), mk);
		gtk_widget_set_halign(warn_lbl, GTK_ALIGN_START);
		g_free(esc); g_free(mk);
		gtk_box_pack_start(GTK_BOX(box), warn_lbl, FALSE, FALSE, 2);
	}
	GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	GtkWidget* sw = gtk_check_button_new_with_label(tr("Enable 10-Band Equalizer"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sw), c.eq_on);
	GtkWidget* pre_cb = gtk_combo_box_text_new();
	const char* pnames[10] = {"Flat","Rock","Pop","Jazz","Classical","Bass Boost","Treble Boost","Vocal","Electronic","Custom"};
	int ap = 0; for (int i = 0; i < 10; ++i) { gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(pre_cb), pnames[i]); if (c.preset == pnames[i]) ap = i; }
	gtk_combo_box_set_active(GTK_COMBO_BOX(pre_cb), ap);
	GtkWidget* rst = gtk_button_new_with_label(tr("Reset (0 dB)"));
	GtkWidget* j_rst = gtk_button_new_with_label(tr("Reset to JamesDSP"));
	gtk_box_pack_start(GTK_BOX(top), sw, FALSE, FALSE, 0); gtk_box_pack_end(GTK_BOX(top), j_rst, FALSE, FALSE, 0); gtk_box_pack_end(GTK_BOX(top), rst, FALSE, FALSE, 4);
	gtk_box_pack_end(GTK_BOX(top), pre_cb, FALSE, FALSE, 4); gtk_box_pack_end(GTK_BOX(top), gtk_label_new(tr("Preset:")), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), top, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	struct UiCtx { GtkWidget *cb, *sc[11], *lbl[11], *gl_sc, *gr_sc; bool sync = false; };
	auto* uctx = new UiCtx{pre_cb, {}, {}, nullptr, nullptr, false};
	g_object_set_data_full(G_OBJECT(dlg), "uctx", uctx, [](gpointer d){ delete static_cast<UiCtx*>(d); });
	GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4); gtk_box_set_homogeneous(GTK_BOX(srow), TRUE);
	const char* bn[11] = {"Preamp","60","170","310","600","1K","3K","6K","12K","14K","16K"};
	for (int i = 0; i < 11; ++i) {
		GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
		double iv = (i == 0) ? c.preamp : c.bands[i - 1];
		char db[24]; std::snprintf(db, sizeof(db), "%+.1f", iv);
		GtkWidget* dl = gtk_label_new(db);
		GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_VERTICAL, -12.0, 12.0, 0.5);
		gtk_range_set_inverted(GTK_RANGE(sc), TRUE); gtk_scale_set_draw_value(GTK_SCALE(sc), FALSE);
		gtk_scale_add_mark(GTK_SCALE(sc), 0.0, GTK_POS_RIGHT, nullptr); gtk_range_set_value(GTK_RANGE(sc), iv);
		gtk_widget_set_size_request(sc, -1, 180);
		gtk_box_pack_start(GTK_BOX(col), dl, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(col), sc, TRUE, TRUE, 0);
		gtk_box_pack_start(GTK_BOX(col), gtk_label_new(bn[i]), FALSE, FALSE, 0);
		uctx->sc[i] = sc; uctx->lbl[i] = dl; g_object_set_data(G_OBJECT(sc), "bi", GINT_TO_POINTER(i));
		g_signal_connect(sc, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
			auto* u = static_cast<UiCtx*>(d); int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "bi"));
			double v = gtk_range_get_value(r); char b[24]; std::snprintf(b, sizeof(b), "%+.1f", v); gtk_label_set_text(GTK_LABEL(u->lbl[idx]), b);
			if (u->sync) return;
			Config& cfg = cfg_ref(); if (idx == 0) cfg.preamp = v; else cfg.bands[idx - 1] = v;
			cfg.preset = "Custom"; u->sync = true; gtk_combo_box_set_active(GTK_COMBO_BOX(u->cb), 9); u->sync = false;
			save_cfg(); write_shm(false);
		}), uctx);
		gtk_box_pack_start(GTK_BOX(srow), col, TRUE, TRUE, 0);
		if (i == 0) gtk_box_pack_start(GTK_BOX(srow), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
	}
	gtk_box_pack_start(GTK_BOX(box), srow, TRUE, TRUE, 2);
	GtkWidget* lr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	auto add_lr_gain = [&](const char* title, double* val, GtkWidget** out_sc) {
		gtk_box_pack_start(GTK_BOX(lr_row), gtk_label_new(tr(title)), FALSE, FALSE, 0);
		GtkWidget* sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -24.0, 12.0, 0.5);
		gtk_scale_set_value_pos(GTK_SCALE(sc), GTK_POS_RIGHT);
		gtk_range_set_value(GTK_RANGE(sc), *val);
		*out_sc = sc;
		g_object_set_data(G_OBJECT(sc), "u", uctx);
		g_signal_connect(sc, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
			auto* u = static_cast<UiCtx*>(g_object_get_data(G_OBJECT(r), "u"));
			if (u && u->sync) return;
			double nv = gtk_range_get_value(r);
			*static_cast<double*>(d) = nv;
			if (u && cfg_ref().link_lr) {
				u->sync = true;
				cfg_ref().gain_l = nv; cfg_ref().gain_r = nv;
				if (u->gl_sc) gtk_range_set_value(GTK_RANGE(u->gl_sc), nv);
				if (u->gr_sc) gtk_range_set_value(GTK_RANGE(u->gr_sc), nv);
				u->sync = false;
			}
			save_cfg(); sync_backend(false);
		}), val);
		gtk_box_pack_start(GTK_BOX(lr_row), sc, TRUE, TRUE, 0);
	};
	add_lr_gain("Left Gain (dB):", &c.gain_l, &uctx->gl_sc);
	add_lr_gain("Right Gain (dB):", &c.gain_r, &uctx->gr_sc);
	auto add_lr_chk = [&](const char* lbl, bool* flag) {
		GtkWidget* b = gtk_toggle_button_new_with_label(tr(lbl));
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), *flag);
		g_signal_connect(b, "toggled", G_CALLBACK(+[](GtkToggleButton* w, gpointer d) {
			*static_cast<bool*>(d) = gtk_toggle_button_get_active(w);
			save_cfg(); sync_backend(false);
		}), flag);
		gtk_box_pack_start(GTK_BOX(lr_row), b, FALSE, FALSE, 0);
	};
	add_lr_chk("Link", &c.link_lr);
	add_lr_chk("Swap L/R", &c.swap_lr);
	add_lr_chk("Mute L", &c.mute_l);
	add_lr_chk("Mute R", &c.mute_r);
	gtk_box_pack_start(GTK_BOX(box), lr_row, FALSE, FALSE, 2);
	g_signal_connect(sw, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer) { cfg_ref().eq_on = gtk_toggle_button_get_active(b); save_cfg(); sync_backend(false); }), nullptr);
	g_signal_connect(pre_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		auto* u = static_cast<UiCtx*>(d); int pi = gtk_combo_box_get_active(cb); if (u->sync || pi < 0 || pi >= 9) return;
		static const double kPre[9] = {0,-1,-1,0,0,-2.5,-2,-1,-2};
		static const double kB[9][10] = {{0,0,0,0,0,0,0,0,0,0},{4.5,3,-2.5,-4,-1.5,2,4.5,6,6.5,6.5},{-1.5,2.5,4,4.5,3,0,-1.5,-1.5,-1,-1},{3.5,2.5,1,1.5,-1.5,-1.5,0,1.5,3,3.5},{4,3,2,1,-1,-1,0,2,3,4},{6.5,5,3.5,1.5,0,0,0,0,0,0},{0,0,0,0,0,1.5,3.5,5.5,6.5,7},{-2,-2.5,-1.5,1.5,4.5,4.5,3,1,0,-1},{5,4,1,0,-2,1.5,0.5,3.5,5,5.5}};
		gchar* pn = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(cb)); cfg_ref().preset = pn ? pn : "Flat"; g_free(pn);
		u->sync = true; cfg_ref().preamp = kPre[pi]; gtk_range_set_value(GTK_RANGE(u->sc[0]), kPre[pi]);
		for (int i = 0; i < 10; ++i) { cfg_ref().bands[i] = kB[pi][i]; gtk_range_set_value(GTK_RANGE(u->sc[i + 1]), kB[pi][i]); }
		if (pi == 0) { cfg_ref().gain_l = 0.0; cfg_ref().gain_r = 0.0; if (u->gl_sc) gtk_range_set_value(GTK_RANGE(u->gl_sc), 0.0); if (u->gr_sc) gtk_range_set_value(GTK_RANGE(u->gr_sc), 0.0); }
		u->sync = false; save_cfg(); write_shm(false);
	})), uctx);
	g_signal_connect(rst, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) { gtk_combo_box_set_active(GTK_COMBO_BOX(static_cast<UiCtx*>(d)->cb), 0); }), uctx);
	g_signal_connect(j_rst, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
		import_jamesdsp_defaults(); save_cfg(); sync_backend(true);
		if (GtkWidget* w = gtk_widget_get_toplevel(GTK_WIDGET(b)); GTK_IS_WINDOW(w)) gtk_widget_destroy(w);
		show_dialog();
	}), nullptr);

	gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
	auto add_dsp_row = [&](const char* lbl, const char* pat, const char* sub, bool init_on, const std::string& init_p, int kind) {
		GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget* chk = gtk_check_button_new_with_label(lbl);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), init_on && !init_p.empty());
		gtk_widget_set_sensitive(chk, !init_p.empty());
		std::string bn = init_p.empty() ? tr("Select file...") : std::filesystem::path(init_p).filename().string();
		GtkWidget* pick = gtk_button_new_with_label(bn.c_str());
		gtk_widget_set_tooltip_text(pick, init_p.empty() ? "Browse" : init_p.c_str());
		GtkWidget* clr = gtk_button_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_MENU);
		struct RCtx { int kind; std::string pat, sub; GtkWidget *chk, *pick; };
		auto* rc = new RCtx{kind, pat, sub, chk, pick};
		g_object_set_data_full(G_OBJECT(row), "rc", rc, [](gpointer d){ delete static_cast<RCtx*>(d); });
		g_signal_connect(chk, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer d) {
			auto* r = static_cast<RCtx*>(d); bool on = gtk_toggle_button_get_active(b); Config& g = cfg_ref();
			if (r->kind == 0) g.vdc_on = on; else g.irs_on = on;
			save_cfg(); sync_backend(true);
		}), rc);
		g_signal_connect(pick, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer d) {
			auto* r = static_cast<RCtx*>(d);
			GtkWidget* fc = gtk_file_chooser_dialog_new(tr("Select DSP File"), GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(b))),
				GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
			GtkFileFilter* flt = gtk_file_filter_new();
			gtk_file_filter_set_name(flt, r->pat.c_str()); gtk_file_filter_add_pattern(flt, r->pat.c_str());
			gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), flt);
			std::filesystem::path jd = std::filesystem::path(g_get_user_config_dir()) / "jamesdsp" / r->sub;
			std::error_code ec;
			if (std::filesystem::is_directory(jd, ec)) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), jd.c_str());
			if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
				if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) {
					Config& g = cfg_ref();
					if (r->kind == 0) { g.vdc_path = fn; g.vdc_on = true; }
					else { g.irs_path = fn; g.irs_on = true; }
					gtk_widget_set_sensitive(r->chk, TRUE);
					gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r->chk), TRUE);
					gtk_button_set_label(GTK_BUTTON(r->pick), std::filesystem::path(fn).filename().c_str());
					gtk_widget_set_tooltip_text(r->pick, fn);
					save_cfg(); sync_backend(true); g_free(fn);
				}
			}
			gtk_widget_destroy(fc);
		}), rc);
		g_signal_connect(clr, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* r = static_cast<RCtx*>(d); Config& g = cfg_ref();
			if (r->kind == 0) { g.vdc_path.clear(); g.vdc_on = false; }
			else { g.irs_path.clear(); g.irs_on = false; }
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r->chk), FALSE);
			gtk_widget_set_sensitive(r->chk, FALSE);
			gtk_button_set_label(GTK_BUTTON(r->pick), tr("Select file..."));
			gtk_widget_set_tooltip_text(r->pick, "Browse");
			save_cfg(); sync_backend(true);
		}), rc);
		gtk_box_pack_start(GTK_BOX(row), chk, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(row), pick, TRUE, TRUE, 0);
		gtk_box_pack_end(GTK_BOX(row), clr, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
	};
	add_dsp_row(tr("DDC (.vdc):"), "*.vdc", "vdc", c.vdc_on, c.vdc_path, 0);
	add_dsp_row(tr("Convolver (.irs):"), "*.irs", "irs", c.irs_on, c.irs_path, 1);
	GtkWidget* extra_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	GtkWidget* dn_chk = gtk_check_button_new_with_label(tr("STFT Denoiser (Background Noise Reduction)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dn_chk), c.denoise_on);
	g_signal_connect(dn_chk, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer) {
		cfg_ref().denoise_on = gtk_toggle_button_get_active(b);
		save_cfg();
		sync_backend(true);
	}), nullptr);
	GtkWidget* mono_chk = gtk_check_button_new_with_label(tr("Mono Downmix (L+R)"));
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mono_chk), c.mono_on);
	g_signal_connect(mono_chk, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer) {
		cfg_ref().mono_on = gtk_toggle_button_get_active(b);
		save_cfg();
		sync_backend(false);
	}), nullptr);
	gtk_box_pack_start(GTK_BOX(extra_row), dn_chk, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(extra_row), mono_chk, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(box), extra_row, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	g_signal_connect(dlg, "key-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; } return FALSE;
	}), nullptr);
	gtk_widget_show_all(dlg);
	gtk_window_present(GTK_WINDOW(dlg));
}

inline void set_enabled(bool on) {
	g_idle_add(+[](gpointer) -> gboolean { sync_panel_icon(); return G_SOURCE_REMOVE; }, nullptr);
	if (on && !check_runtime_deps()) on = false;
	enabled_ref() = on;
	if (on) { load_cfg(); sync_backend(true); }
	else { if (dialog_ref() && GTK_IS_WINDOW(dialog_ref())) gtk_widget_destroy(dialog_ref()); stop_backend(true); }
	if (panel_btn_ref() && GTK_IS_WIDGET(panel_btn_ref())) gtk_widget_set_visible(panel_btn_ref(), on);
}

inline void attach_panel_button(GtkWidget* btn) {
	g_idle_add(+[](gpointer) -> gboolean { sync_panel_icon(); return G_SOURCE_REMOVE; }, nullptr);
	if (panel_btn_ref()) g_object_remove_weak_pointer(G_OBJECT(panel_btn_ref()), reinterpret_cast<gpointer*>(&panel_btn_ref()));
	panel_btn_ref() = btn;
	if (btn) g_object_add_weak_pointer(G_OBJECT(btn), reinterpret_cast<gpointer*>(&panel_btn_ref()));
}

} // namespace eq_dsp_service

#endif // TPP_LADSPA_PLUGIN

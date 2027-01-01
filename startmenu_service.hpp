#pragma once
#include <gtk/gtk.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <cmath>
#include <ctime>
#include <malloc.h>
#include "xfce_integration.hpp"

namespace startmenu_service {

struct Config {
	bool enabled = false;
	bool notes = false;
	bool calculator = false;
	bool alarm = false;
	bool alarm_actions = false;
	bool timer = false;
	bool android_menu = false;
	bool web_search = false;
	std::string web_engine = "google";
	bool world_clock = false;
	bool translator = false;
};

inline Config& cfg() { static Config c; return c; }
inline bool& is_24h_ref() { static bool b = false; return b; }
inline std::string format_alarm_time(int hh, int mm) {
	char b[32];
	if (is_24h_ref()) { std::snprintf(b, sizeof(b), "%02d:%02d", hh, mm); return b; }
	int h12 = (hh % 12 == 0) ? 12 : (hh % 12);
	std::snprintf(b, sizeof(b), "%02d:%02d %s", h12, mm, hh >= 12 ? "PM" : "AM");
	return b;
}
inline std::function<void(const std::string&)>& osd_cb() { static std::function<void(const std::string&)> f; return f; }
inline std::function<void(const std::string&)>& launch_cb() { static std::function<void(const std::string&)> f; return f; }
inline std::function<void(const std::string&)>& action_cb() { static std::function<void(const std::string&)> f; return f; }
inline void notify(const std::string& m) { if (osd_cb()) osd_cb()(m); }

struct StickyNote { std::string color = "#fef08a"; std::string text; };
inline std::vector<StickyNote>& notes_list() { static std::vector<StickyNote> v; return v; }
inline std::unordered_map<std::string, int>& app_priorities() { static std::unordered_map<std::string, int> m; return m; }


inline std::string web_engine_label(const std::string& id) {
	if (id == "duckduckgo") return "DuckDuckGo";
	if (id == "bing") return "Bing";
	if (id == "brave") return "Brave Search";
	if (id == "wikipedia") return "Wikipedia";
	return "Google";
}

inline std::string build_web_search_url(const std::string& query) {
	gchar* esc = g_uri_escape_string(query.c_str(), nullptr, TRUE);
	std::string q = esc ? esc : query; g_free(esc);
	const std::string& eng = cfg().web_engine;
	if (eng == "duckduckgo") return tpp_base64_decode("aHR0cHM6Ly9kdWNrZHVja2dvLmNvbS8/cT0=") + q;
	if (eng == "bing")       return tpp_base64_decode("aHR0cHM6Ly93d3cuYmluZy5jb20vc2VhcmNoP3E9") + q;
	if (eng == "brave")      return tpp_base64_decode("aHR0cHM6Ly9zZWFyY2guYnJhdmUuY29tL3NlYXJjaD9xPQ==") + q;
	if (eng == "wikipedia")  return tpp_base64_decode("aHR0cHM6Ly9lbi53aWtpcGVkaWEub3JnL3cvaW5kZXgucGhwP3NlYXJjaD0=") + q;
	return tpp_base64_decode("aHR0cHM6Ly93d3cuZ29vZ2xlLmNvbS9zZWFyY2g/cT0=") + q;
}

inline void open_web_search(const std::string& query) {
	if (query.empty()) return;
	std::string url = build_web_search_url(query);
	if (!g_app_info_launch_default_for_uri(url.c_str(), nullptr, nullptr)) {
		gchar* qu = g_shell_quote(url.c_str());
		g_spawn_command_line_async((std::string("xdg-open ") + (qu ? qu : url)).c_str(), nullptr);
		g_free(qu);
	}
}

inline std::vector<std::string> fetch_web_suggestions(const std::string& query) {
	std::vector<std::string> out;
	if (query.size() < 2) return out;
	gchar* esc = g_uri_escape_string(query.c_str(), nullptr, TRUE);
	std::string q = esc ? esc : query; g_free(esc);
	std::string api = (cfg().web_engine == "duckduckgo")
		? (tpp_base64_decode("aHR0cHM6Ly9kdWNrZHVja2dvLmNvbS9hYy8/cT0=") + q + "&type=list")
		: (tpp_base64_decode("aHR0cHM6Ly9zdWdnZXN0cXVlcmllcy5nb29nbGUuY29tL2NvbXBsZXRlL3NlYXJjaD9jbGllbnQ9ZmlyZWZveCZxPQ==") + q);
	gchar* qa = g_shell_quote(api.c_str());
	std::string cmd = std::string("curl -fsSL --max-time 2 ") + (qa ? qa : api) + " 2>/dev/null || wget -qO- -T 2 " + (qa ? qa : api) + " 2>/dev/null";
	g_free(qa);
	gchar* raw = nullptr;
	if (g_spawn_command_line_sync(("/bin/sh -c " + shell_quote_arg(cmd)).c_str(), &raw, nullptr, nullptr, nullptr) && raw) {
		std::string s(raw);
		size_t b1 = s.find('[');
		size_t b2 = (b1 != std::string::npos) ? s.find('[', b1 + 1) : std::string::npos;
		size_t e2 = (b2 != std::string::npos) ? s.find(']', b2) : std::string::npos;
		if (b2 != std::string::npos && e2 != std::string::npos) {
			std::string arr = s.substr(b2 + 1, e2 - b2 - 1);
			size_t pos = 0;
			while (out.size() < 4 && (pos = arr.find('"', pos)) != std::string::npos) {
				size_t endq = arr.find('"', pos + 1);
				if (endq == std::string::npos) break;
				std::string item = arr.substr(pos + 1, endq - pos - 1);
				if (!item.empty() && item != query) out.push_back(std::move(item));
				pos = endq + 1;
			}
		}
	}
	g_free(raw);
	return out;
}

inline fs::path data_dir() { return ThunarConfig::get_ini_path().parent_path(); }

inline void save_notes() {
	if (ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	for (size_t i = 0; i < notes_list().size() && i < 10; ++i) {
		gchar* esc = g_uri_escape_string(notes_list()[i].text.c_str(), nullptr, TRUE);
		out << notes_list()[i].color << "|" << (esc ? esc : "") << "\n";
		g_free(esc);
	}
	static DebouncedDiskFile df;
	df.queue(data_dir() / "notes.ini", out.str());
}

inline void load_notes() {
	notes_list().clear();
	std::ifstream in(data_dir() / "notes.ini");
	std::string ln;
	while (std::getline(in, ln) && notes_list().size() < 10) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		size_t bar = ln.find('|');
		if (bar == std::string::npos) continue;
		std::string col = ln.substr(0, bar);
		gchar* un = g_uri_unescape_string(ln.substr(bar + 1).c_str(), nullptr);
		notes_list().push_back({col.empty() ? "#fef08a" : col, un ? un : ""});
		g_free(un);
	}
}

inline void save_priorities() {
	if (ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	for (const auto& kv : app_priorities()) if (kv.second != 0) out << kv.second << "\t" << kv.first << "\n";
	static DebouncedDiskFile pf;
	pf.queue(data_dir() / "app_priority.ini", out.str());
}


struct WorldCity { std::string label; std::string tz; };
inline std::vector<WorldCity>& world_cities() { static std::vector<WorldCity> v; return v; }

inline void save_world_cities() {
	if (ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	for (const auto& c : world_cities()) out << c.label << "\t" << c.tz << "\n";
	static DebouncedDiskFile wf;
	wf.queue(data_dir() / "world_clocks.ini", out.str());
}

inline void load_world_cities() {
	world_cities().clear();
	std::ifstream in(data_dir() / "world_clocks.ini");
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		size_t tab = ln.find('\t');
		if (tab != std::string::npos && tab > 0)
			world_cities().push_back({ln.substr(0, tab), ln.substr(tab + 1)});
	}
	if (world_cities().empty()) {
		world_cities() = {
			{"Ahmedabad / India", "Asia/Kolkata"},
			{"London", "Europe/London"},
			{"New York", "America/New_York"},
			{"Tokyo", "Asia/Tokyo"}
		};
	}
}

inline std::string format_city_time(const std::string& tz) {
	const char* old_tz = std::getenv("TZ");
	std::string saved_tz = old_tz ? old_tz : "";
	bool had_tz = (old_tz != nullptr);
	setenv("TZ", tz.c_str(), 1); tzset();
	time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
	char tbuf[64], zbuf[32];
	std::strftime(tbuf, sizeof(tbuf), is_24h_ref() ? "%H:%M:%S  (%a, %d %b)" : "%I:%M:%S %p  (%a, %d %b)", &tb);
	std::strftime(zbuf, sizeof(zbuf), "UTC%z", &tb);
	if (had_tz) setenv("TZ", saved_tz.c_str(), 1); else unsetenv("TZ");
	tzset();
	return std::string(tbuf) + "  •  " + zbuf;
}

inline void load_priorities() {
	app_priorities().clear();
	std::ifstream in(data_dir() / "app_priority.ini");
	std::string ln;
	while (std::getline(in, ln)) {
		size_t tab = ln.find('\t');
		if (tab != std::string::npos && tab > 0)
			app_priorities()[ln.substr(tab + 1)] = std::atoi(ln.substr(0, tab).c_str());
	}
}

inline void show_notes_window() {
	static GtkWidget* win = nullptr;
	if (win && GTK_IS_WINDOW(win)) { gtk_window_present(GTK_WINDOW(win)); return; }
	if (notes_list().empty()) load_notes();
	win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "Sticky Notes (Max 10)");
	gtk_window_set_icon_name(GTK_WINDOW(win), "accessories-text-editor");
	gtk_window_set_default_size(GTK_WINDOW(win), 420, 460);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	gtk_style_context_add_class(gtk_widget_get_style_context(win), "tpp-win7-calc");
	static bool calc_css_init = false;
	if (!calc_css_init) {
		calc_css_init = true;
		GtkCssProvider* ccss = gtk_css_provider_new();
		gtk_css_provider_load_from_data(ccss, "window.tpp-win7-calc entry { font-size: 18px; font-weight: bold; padding: 6px 8px; }", -1, nullptr);
		gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(ccss), GTK_STYLE_PROVIDER_PRIORITY_USER);
		g_object_unref(ccss);
	}

	GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_container_set_border_width(GTK_CONTAINER(outer), 8);
	GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* cnt_lbl = gtk_label_new("");
	GtkWidget* add_btn = gtk_button_new_with_label("+ New Note");
	gtk_box_pack_start(GTK_BOX(top), add_btn, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(top), cnt_lbl, FALSE, FALSE, 0);
	GtkWidget* list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sc), list_box);
	gtk_box_pack_start(GTK_BOX(outer), top, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(outer), sc, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(win), outer);

	struct NotesUI { GtkWidget *list, *lbl, *add; void (*rebuild)(NotesUI*) = nullptr; };
	auto* ui = new NotesUI{list_box, cnt_lbl, add_btn, nullptr};
	g_object_set_data_full(G_OBJECT(win), "nui", ui, [](gpointer d){ delete static_cast<NotesUI*>(d); });
	ui->rebuild = +[](NotesUI* u) {
		GList* ch = gtk_container_get_children(GTK_CONTAINER(u->list));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		auto& nl = notes_list();
		gtk_label_set_text(GTK_LABEL(u->lbl), (std::to_string(nl.size()) + " / 10 Notes").c_str());
		gtk_widget_set_sensitive(u->add, nl.size() < 10);
		static const char* cols[5] = {"#fef08a", "#bbf7d0", "#bae6fd", "#fecdd3", "#e9d5ff"};
		static const char* dot_cols[5] = {"#ca8a04", "#16a34a", "#0284c7", "#e11d48", "#9333ea"};
		static const char* col_names[5] = {"Yellow", "Mint Green", "Sky Blue", "Rose Pink", "Lavender"};
		for (size_t i = 0; i < nl.size(); ++i) {
			GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
			static std::unordered_map<std::string, GtkCssProvider*> note_css_cache;
			GtkCssProvider*& cp = note_css_cache[nl[i].color];
			if (!cp) {
				cp = gtk_css_provider_new();
				std::string css = "box, textview, text { background-color: " + nl[i].color + "; color: #1e293b; border-radius: 6px; padding: 4px; }";
				gtk_css_provider_load_from_data(cp, css.c_str(), -1, nullptr);
			}
			gtk_style_context_add_provider(gtk_widget_get_style_context(card), GTK_STYLE_PROVIDER(cp), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
			GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
			for (int c = 0; c < 5; ++c) {
				bool is_cur = (nl[i].color == cols[c]);
				GtkWidget* cb = gtk_button_new();
				gtk_button_set_relief(GTK_BUTTON(cb), GTK_RELIEF_NONE);
				gtk_widget_set_tooltip_text(cb, col_names[c]);
				GtkWidget* dlbl = gtk_label_new(nullptr);
				std::string mk = std::string("<span foreground='") + dot_cols[c] + "' size='large' weight='bold'>" + (is_cur ? "◉" : "●") + "</span>";
				gtk_label_set_markup(GTK_LABEL(dlbl), mk.c_str());
				gtk_container_add(GTK_CONTAINER(cb), dlbl);
				struct ColPick { NotesUI* u; size_t idx; const char* hex; };
				g_signal_connect_data(cb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
					auto* x = static_cast<ColPick*>(d);
					if (x->idx < notes_list().size()) { notes_list()[x->idx].color = x->hex; save_notes(); x->u->rebuild(x->u); }
				})), new ColPick{u, i, cols[c]}, [](gpointer d, GClosure*){ delete static_cast<ColPick*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(bar), cb, FALSE, FALSE, 0);
			}
			GtkWidget* del = gtk_button_new_from_icon_name("user-trash-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(del), GTK_RELIEF_NONE);
			struct DelNote { NotesUI* u; size_t idx; };
			g_signal_connect_data(del, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				auto* x = static_cast<DelNote*>(d);
				if (x->idx < notes_list().size()) { notes_list().erase(notes_list().begin() + x->idx); save_notes(); x->u->rebuild(x->u); }
			})), new DelNote{u, i}, [](gpointer d, GClosure*){ delete static_cast<DelNote*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_end(GTK_BOX(bar), del, FALSE, FALSE, 0);
			GtkWidget* tv = gtk_text_view_new();
			gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
			gtk_widget_set_size_request(tv, -1, 78);
			GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
			gtk_text_buffer_set_text(buf, nl[i].text.c_str(), -1);
			struct EditNote { size_t idx; };
			g_signal_connect_data(buf, "changed", G_CALLBACK((+[](GtkTextBuffer* b, gpointer d) {
				auto* x = static_cast<EditNote*>(d);
				if (x->idx < notes_list().size()) {
					GtkTextIter s, e; gtk_text_buffer_get_bounds(b, &s, &e);
					gchar* t = gtk_text_buffer_get_text(b, &s, &e, FALSE);
					notes_list()[x->idx].text = t ? t : ""; g_free(t); save_notes();
				}
			})), new EditNote{i}, [](gpointer d, GClosure*){ delete static_cast<EditNote*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(card), bar, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(card), tv, TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(u->list), card, FALSE, FALSE, 0);
		}
		gtk_widget_show_all(u->list);
	};
	g_signal_connect(add_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* u = static_cast<NotesUI*>(d);
		if (notes_list().size() < 10) { notes_list().push_back({"#fef08a", ""}); save_notes(); u->rebuild(u); }
	})), ui);
	g_signal_connect(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer) { save_notes(); DebouncedDiskFile::flush_all(); win = nullptr; })), nullptr);
	ui->rebuild(ui);
	gtk_widget_show_all(win);
}

inline void show_calculator_window() {
	static GtkWidget* win = nullptr;
	if (win && GTK_IS_WINDOW(win)) { gtk_window_present(GTK_WINDOW(win)); return; }
	win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "Calculator (Win7 Style)");
	gtk_window_set_icon_name(GTK_WINDOW(win), "accessories-calculator");
	gtk_window_set_default_size(GTK_WINDOW(win), 340, 440);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	g_signal_connect(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer) { win = nullptr; })), nullptr);

	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 8);
	GtkWidget* mode_cb = gtk_combo_box_text_new();
	for (const char* m : {"Standard", "Scientific", "Programmer", "Unit Conversion", "Birthday / Date Calc"})
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode_cb), m);
	auto ini_m = ThunarConfig::read_ini_map();
	int saved_mode = 0, saved_base = 10, saved_bits = 64, saved_ucat = 0;
	if (auto it = ini_m.find("/misc-calc-mode"); it != ini_m.end()) saved_mode = std::clamp(std::atoi(it->second.c_str()), 0, 4);
	if (auto it = ini_m.find("/misc-calc-base"); it != ini_m.end()) { int b = std::atoi(it->second.c_str()); if (b == 2 || b == 8 || b == 10 || b == 16) saved_base = b; }
	if (auto it = ini_m.find("/misc-calc-bits"); it != ini_m.end()) { int w = std::atoi(it->second.c_str()); if (w == 8 || w == 16 || w == 32 || w == 64) saved_bits = w; }
	if (auto it = ini_m.find("/misc-calc-unit-cat"); it != ini_m.end()) saved_ucat = std::clamp(std::atoi(it->second.c_str()), 0, 14);
	gtk_combo_box_set_active(GTK_COMBO_BOX(mode_cb), saved_mode);

	GtkWidget* hist_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(hist_cb), "History Tape (Select to recall)...");
	gtk_combo_box_set_active(GTK_COMBO_BOX(hist_cb), 0);
	GtkWidget* disp_box = gtk_frame_new(nullptr);
	GtkWidget* disp_vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget* expr_lbl = gtk_label_new("");
	gtk_widget_set_halign(expr_lbl, GTK_ALIGN_END);
	gtk_widget_set_margin_end(expr_lbl, 8);
	gtk_widget_set_margin_top(expr_lbl, 4);
	gtk_widget_set_opacity(expr_lbl, 0.68);
	GtkWidget* disp = gtk_entry_new();
	gtk_entry_set_has_frame(GTK_ENTRY(disp), FALSE);
	gtk_entry_set_alignment(GTK_ENTRY(disp), 1.0f);
	gtk_entry_set_text(GTK_ENTRY(disp), "0");
	gtk_editable_set_editable(GTK_EDITABLE(disp), FALSE);
	gtk_box_pack_start(GTK_BOX(disp_vb), expr_lbl, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(disp_vb), disp, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(disp_box), disp_vb);
	g_signal_connect(hist_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		if (gtk_combo_box_get_active(cb) <= 0) return;
		gchar* txt = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(cb));
		if (txt) {
			std::string s(txt); size_t eq = s.rfind('=');
			if (eq != std::string::npos) gtk_entry_set_text(GTK_ENTRY(d), s.substr(eq + 2).c_str());
			g_free(txt);
		}
	})), disp);

	GtkWidget* base_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* rb_hex = gtk_radio_button_new_with_label(nullptr, "HEX");
	GtkWidget* rb_dec = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(rb_hex), "DEC");
	GtkWidget* rb_oct = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(rb_hex), "OCT");
	GtkWidget* rb_bin = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(rb_hex), "BIN");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rb_dec), TRUE);
	GtkWidget* base_lbl = gtk_label_new("HEX: 0  |  DEC: 0  |  OCT: 0  |  BIN: 0");
	gtk_box_pack_start(GTK_BOX(base_row), rb_hex, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(base_row), rb_dec, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(base_row), rb_oct, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(base_row), rb_bin, FALSE, FALSE, 0);
	gtk_box_pack_end(GTK_BOX(base_row), base_lbl, TRUE, TRUE, 0);
	gtk_widget_set_no_show_all(base_row, TRUE);

	struct CalcState { double acc = 0, mem = 0; char op = 0; int base = 10; int bits = 64; bool rad = false; bool fresh = true; guint lazy_tid = 0; GtkWidget *disp, *blbl, *hcb, *elbl, *pgrid; };
	auto* cs = new CalcState{0, 0, 0, 10, 64, false, true, 0, disp, base_lbl, hist_cb, expr_lbl, nullptr};
	g_object_set_data_full(G_OBJECT(win), "cs", cs, [](gpointer d){
		auto* c = static_cast<CalcState*>(d);
		if (c->lazy_tid) { g_source_remove(c->lazy_tid); c->lazy_tid = 0; }
		delete c;
	});

	auto parse_val = +[](CalcState* s) -> double {
		const char* txt = gtk_entry_get_text(GTK_ENTRY(s->disp));
		if (s->base == 10) return std::atof(txt);
		return static_cast<double>(std::strtoll(txt, nullptr, s->base));
	};
	auto sync_disp = +[](CalcState* s, double v) {
		double clamped_v = std::isfinite(v) ? std::clamp(v, -9.0e18, 9.0e18) : 0.0;
		uint64_t mask = (s->bits == 8) ? 0xFFULL : (s->bits == 16 ? 0xFFFFULL : (s->bits == 32 ? 0xFFFFFFFFULL : ~0ULL));
		long long iv = static_cast<long long>(static_cast<uint64_t>(static_cast<long long>(clamped_v)) & mask);
		if (s->base != 10) v = static_cast<double>(iv);
		char b[64];
		if (s->base == 16) std::snprintf(b, sizeof(b), "%llX", iv);
		else if (s->base == 8) std::snprintf(b, sizeof(b), "%llo", iv);
		else if (s->base == 2) { std::string bs; for (int k = 15; k >= 0; --k) if (!bs.empty() || ((iv >> k) & 1) || k == 0) bs += ((iv >> k) & 1) ? '1' : '0'; std::snprintf(b, sizeof(b), "%s", bs.c_str()); }
		else std::snprintf(b, sizeof(b), "%.12g", v);
		gtk_entry_set_text(GTK_ENTRY(s->disp), b);
		char bb[128]; std::snprintf(bb, sizeof(bb), "HEX:%llX  DEC:%lld  OCT:%llo", iv, iv, iv);
		gtk_label_set_text(GTK_LABEL(s->blbl), bb);
	};
	auto bind_base = [&](GtkWidget* rb, int bval) {
		struct BChg { CalcState* s; int b; double(*pv)(CalcState*); void(*sd)(CalcState*, double); };
		g_signal_connect_data(rb, "toggled", G_CALLBACK((+[](GtkToggleButton* t, gpointer d) {
			if (!gtk_toggle_button_get_active(t)) return;
			auto* x = static_cast<BChg*>(d);
			double v = x->pv(x->s); x->s->base = x->b; ThunarConfig::set_ini_int("/misc-calc-base", x->b); x->sd(x->s, v);
			if (x->s->pgrid && GTK_IS_CONTAINER(x->s->pgrid)) {
				GList* ch = gtk_container_get_children(GTK_CONTAINER(x->s->pgrid));
				for (GList* l = ch; l; l = l->next) {
					const char* id = static_cast<const char*>(g_object_get_data(G_OBJECT(l->data), "calc_bid"));
					if (!id) continue;
					std::string k(id);
					if (k == ".") gtk_widget_set_sensitive(GTK_WIDGET(l->data), x->b == 10);
					else if ((k.size() == 1 && ((k[0] >= '0' && k[0] <= '9') || (k[0] >= 'A' && k[0] <= 'F'))) || k == "C_hex") {
						char ch_d = (k == "C_hex") ? 'C' : k[0];
						int dig = (ch_d >= '0' && ch_d <= '9') ? (ch_d - '0') : (10 + ch_d - 'A');
						gtk_widget_set_sensitive(GTK_WIDGET(l->data), dig < x->b);
					}
				}
				g_list_free(ch);
			}
		})), new BChg{cs, bval, parse_val, sync_disp}, [](gpointer d, GClosure*){ delete static_cast<BChg*>(d); }, static_cast<GConnectFlags>(0));
	};
	bind_base(rb_hex, 16); bind_base(rb_dec, 10); bind_base(rb_oct, 8); bind_base(rb_bin, 2);

	GtkWidget* stack = gtk_stack_new();
	struct BtnSpec { const char* id; const char* lbl; int r, c, rs, cs; };
	auto make_win7_grid = [&](int mode) {
		GtkWidget* gr = gtk_grid_new();
		gtk_grid_set_row_spacing(GTK_GRID(gr), 4); gtk_grid_set_column_spacing(GTK_GRID(gr), 4);
		gtk_grid_set_row_homogeneous(GTK_GRID(gr), TRUE); gtk_grid_set_column_homogeneous(GTK_GRID(gr), TRUE);
		int off = (mode == 1) ? 5 : (mode == 2 ? 4 : 0);
		std::vector<BtnSpec> btns = {
			{"MC","MC",0,off+0,1,1},{"MR","MR",0,off+1,1,1},{"MS","MS",0,off+2,1,1},{"M+","M+",0,off+3,1,1},{"M-","M-",0,off+4,1,1},
			{"←","←",1,off+0,1,1},{"CE","CE",1,off+1,1,1},{"C","C",1,off+2,1,1},{"±","±",1,off+3,1,1},{"√","√",1,off+4,1,1},
			{"7","7",2,off+0,1,1},{"8","8",2,off+1,1,1},{"9","9",2,off+2,1,1},{"/","/",2,off+3,1,1},{"%","%",2,off+4,1,1},
			{"4","4",3,off+0,1,1},{"5","5",3,off+1,1,1},{"6","6",3,off+2,1,1},{"*","*",3,off+3,1,1},{"1/x","1/x",3,off+4,1,1},
			{"1","1",4,off+0,1,1},{"2","2",4,off+1,1,1},{"3","3",4,off+2,1,1},{"-","-",4,off+3,1,1},{"=","=",4,off+4,2,1},
			{"0","0",5,off+0,1,2},{".",".",5,off+2,1,1},{"+","+ ",5,off+3,1,1}
		};
		if (mode == 1) { // Windows 7 Scientific Left Panel (5 cols x 6 rows)
			std::vector<BtnSpec> sci = {
				{"Inv","Inv",0,0,1,1},{"ln","ln",0,1,1,1},{"(","(",0,2,1,1},{")",")",0,3,1,1},{"n!","n!",0,4,1,1},
				{"Int","Int",1,0,1,1},{"sinh","sinh",1,1,1,1},{"sin","sin",1,2,1,1},{"x²","x²",1,3,1,1},{"n!","n!",1,4,1,1},
				{"dms","dms",2,0,1,1},{"cosh","cosh",2,1,1,1},{"cos","cos",2,2,1,1},{"x^y","xʸ",2,3,1,1},{"y√x","ʸ√x",2,4,1,1},
				{"π","π",3,0,1,1},{"tanh","tanh",3,1,1,1},{"tan","tan",3,2,1,1},{"x³","x³",3,3,1,1},{"³√x","³√x",3,4,1,1},
				{"F-E","F-E",4,0,1,1},{"Exp","Exp",4,1,1,1},{"Mod","Mod",4,2,1,1},{"log","log",4,3,1,1},{"10^x","10ˣ",4,4,1,1},
				{"Deg","Deg",5,0,1,2},{"Rad","Rad",5,2,1,2},{"e","e",5,4,1,1}
			};
			btns.insert(btns.end(), sci.begin(), sci.end());
		} else if (mode == 2) { // Windows 7 Programmer Left Panel (4 cols x 6 rows)
			std::vector<BtnSpec> prg = {
				{"Mod","Mod",0,0,1,1},{"A","A",0,1,1,1},{"Lsh","Lsh",0,2,1,1},{"Rsh","Rsh",0,3,1,1},
				{"Or","Or",1,0,1,1},{"B","B",1,1,1,1},{"Xor","Xor",1,2,1,1},{"Not","Not",1,3,1,1},
				{"And","And",2,0,1,1},{"C_hex","C",2,1,1,1},{"RoL","RoL",2,2,1,1},{"RoR","RoR",2,3,1,1},
				{"Qword","Qword",3,0,1,1},{"D","D",3,1,1,1},{"Dword","Dword",3,2,1,2},
				{"Word","Word",4,0,1,1},{"E","E",4,1,1,1},{"Byte","Byte",4,2,1,2},
				{""," ",5,0,1,1},{"F","F",5,1,1,1},{""," ",5,2,1,2}
			};
			btns.insert(btns.end(), prg.begin(), prg.end());
		}

		for (const auto& b : btns) {
			GtkWidget* btn = gtk_button_new_with_label(b.lbl);
			g_object_set_data_full(G_OBJECT(btn), "calc_bid", g_strdup(b.id), g_free);
			GtkStyleContext* bsc = gtk_widget_get_style_context(btn);
			std::string bid(b.id);
			const char* bcss = "button { background-image: none; background-color: alpha(@theme_selected_bg_color, 0.16); }";
			if (bid == "=") { gtk_style_context_add_class(bsc, "suggested-action"); bcss = "button { font-weight: bold; font-size: 15px; background-image: none; background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; }"; }
			else if (bid == "C" || bid == "CE") { gtk_style_context_add_class(bsc, "destructive-action"); bcss = "button { font-weight: bold; background-image: none; background-color: alpha(#ef4444, 0.26); }"; }
			else if (bid == "MC" || bid == "MR" || bid == "MS" || bid == "M+" || bid == "M-" || bid == "Deg" || bid == "Rad" || bid == "Qword" || bid == "Dword" || bid == "Word" || bid == "Byte") bcss = "button { font-size: 11px; background-image: none; background-color: alpha(@theme_fg_color, 0.09); }";
			else if ((bid.size() == 1 && ((bid[0] >= '0' && bid[0] <= '9') || (bid[0] >= 'A' && bid[0] <= 'F'))) || bid == "C_hex" || bid == "." || bid == "±") bcss = "button { font-weight: bold; background-image: none; background-color: alpha(@theme_base_color, 0.78); }";
			GtkCssProvider* bp = gtk_css_provider_new();
			gtk_css_provider_load_from_data(bp, bcss, -1, nullptr);
			gtk_style_context_add_provider(bsc, GTK_STYLE_PROVIDER(bp), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
			g_object_unref(bp);
			if (bid.empty() || bid == "Inv" || bid == "dms" || bid == "F-E" || bid == "Exp" || bid == "RoL" || bid == "RoR" || bid == "(" || bid == ")")
				gtk_widget_set_sensitive(btn, FALSE);
			struct KeyCtx { CalcState* s; std::string k; double(*pv)(CalcState*); void(*sync)(CalcState*, double); };
			g_signal_connect_data(btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				auto* x = static_cast<KeyCtx*>(d); auto* s = x->s; const std::string& k = x->k;
				double cur = x->pv(s), ang = s->rad ? cur : (cur * M_PI / 180.0);
				bool is_hex = (k.size() == 1 && ((k[0] >= '0' && k[0] <= '9') || (k[0] >= 'A' && k[0] <= 'F'))) || k == "C_hex";
				if (is_hex || k == ".") {
					char ch = (k == "C_hex") ? 'C' : k[0];
					int dig = (ch >= '0' && ch <= '9') ? (ch - '0') : (ch >= 'A' && ch <= 'F' ? (10 + ch - 'A') : -1);
					if (dig >= s->base || (k == "." && s->base != 10)) return;
					std::string t = s->fresh ? "" : gtk_entry_get_text(GTK_ENTRY(s->disp));
					if (k == "." && t.find('.') != std::string::npos) return;
					t = (t == "0" && k != ".") ? std::string(1, ch) : (t + ch);
					gtk_entry_set_text(GTK_ENTRY(s->disp), t.c_str()); s->fresh = false; x->sync(s, x->pv(s));
					if (s->lazy_tid) { g_source_remove(s->lazy_tid); s->lazy_tid = 0; }
					if (s->elbl) {
						if (!s->op) {
							gtk_label_set_text(GTK_LABEL(s->elbl), t.c_str());
						} else {
							const char* op_imm = (s->op == 'M') ? "Mod" : (s->op == 'P' ? "^" : (s->op == '<' ? "Lsh" : (s->op == '>' ? "Rsh" : nullptr)));
							char ibuf[128];
							if (op_imm) std::snprintf(ibuf, sizeof(ibuf), "%.8g %s %s", s->acc, op_imm, t.c_str());
							else std::snprintf(ibuf, sizeof(ibuf), "%.8g %c %s", s->acc, s->op, t.c_str());
							gtk_label_set_text(GTK_LABEL(s->elbl), ibuf);
						}
					}
					if (s->op && s->elbl) {
						s->lazy_tid = g_timeout_add(1000, +[](gpointer p) -> gboolean {
							auto* st = static_cast<CalcState*>(p); st->lazy_tid = 0;
							if (!st->op || st->fresh || !GTK_IS_ENTRY(st->disp) || !GTK_IS_LABEL(st->elbl)) return G_SOURCE_REMOVE;
							const char* tx = gtk_entry_get_text(GTK_ENTRY(st->disp));
							double b = (st->base == 10) ? std::atof(tx) : static_cast<double>(std::strtoll(tx, nullptr, st->base));
							double r = st->acc; long long ia = static_cast<long long>(st->acc), ib = static_cast<long long>(b);
							if (st->op == '+') r += b; else if (st->op == '-') r -= b; else if (st->op == '*') r *= b;
							else if (st->op == '/' && b != 0) r /= b; else if (st->op == '%') r = st->acc * b / 100.0;
							else if (st->op == 'M' && ib != 0) r = static_cast<double>(ia % ib); else if (st->op == 'P') r = std::pow(st->acc, b);
							else if (st->op == '&') r = static_cast<double>(ia & ib); else if (st->op == '|') r = static_cast<double>(ia | ib);
							else if (st->op == '^') r = static_cast<double>(ia ^ ib); else if (st->op == '<') r = static_cast<double>(ia << ib);
							else if (st->op == '>') r = static_cast<double>(ia >> ib);
							const char* op_s = (st->op == 'M') ? "Mod" : (st->op == 'P' ? "^" : (st->op == '<' ? "Lsh" : (st->op == '>' ? "Rsh" : nullptr)));
							char pb[128];
							if (op_s) std::snprintf(pb, sizeof(pb), "%.8g %s %.8g  = %.10g", st->acc, op_s, b, r);
							else std::snprintf(pb, sizeof(pb), "%.8g %c %.8g  = %.10g", st->acc, st->op, b, r);
							gtk_label_set_text(GTK_LABEL(st->elbl), pb);
							return G_SOURCE_REMOVE;
						}, s);
					}
				} else if (k == "C" || k == "CE") { if (s->lazy_tid) { g_source_remove(s->lazy_tid); s->lazy_tid = 0; } s->acc = 0; s->op = 0; s->fresh = true; if (s->elbl) gtk_label_set_text(GTK_LABEL(s->elbl), ""); x->sync(s, 0); }
				else if (k == "←") { std::string t = gtk_entry_get_text(GTK_ENTRY(s->disp)); if (t.size() > 1) t.pop_back(); else t = "0"; gtk_entry_set_text(GTK_ENTRY(s->disp), t.c_str()); x->sync(s, x->pv(s)); }
				else if (k == "Deg") s->rad = false; else if (k == "Rad") s->rad = true;
				else if (k == "Qword" || k == "Dword" || k == "Word" || k == "Byte") { s->bits = (k == "Byte") ? 8 : (k == "Word" ? 16 : (k == "Dword" ? 32 : 64)); ThunarConfig::set_ini_int("/misc-calc-bits", s->bits); x->sync(s, cur); }
				else if (k == "±") x->sync(s, -cur); else if (k == "√") x->sync(s, cur >= 0 ? std::sqrt(cur) : 0);
				else if (k == "³√x") x->sync(s, std::cbrt(cur)); else if (k == "1/x") x->sync(s, cur != 0 ? 1.0 / cur : 0);
				else if (k == "x²") x->sync(s, cur * cur); else if (k == "x³") x->sync(s, cur * cur * cur);
				else if (k == "10^x") x->sync(s, std::pow(10.0, cur)); else if (k == "Int") x->sync(s, std::trunc(cur));
				else if (k == "n!") { int n = (std::isfinite(cur) && cur >= 0.0) ? std::min(170, static_cast<int>(cur)) : 0; double f = 1; for (int i = 2; i <= n; ++i) f *= i; x->sync(s, f); }
				else if (k == "π") { x->sync(s, M_PI); s->fresh = true; } else if (k == "e") { x->sync(s, M_E); s->fresh = true; }
				else if (k == "sin") x->sync(s, std::sin(ang)); else if (k == "cos") x->sync(s, std::cos(ang)); else if (k == "tan") x->sync(s, std::tan(ang));
				else if (k == "sinh") x->sync(s, std::sinh(cur)); else if (k == "cosh") x->sync(s, std::cosh(cur)); else if (k == "tanh") x->sync(s, std::tanh(cur));
				else if (k == "ln") x->sync(s, cur > 0 ? std::log(cur) : 0); else if (k == "log") x->sync(s, cur > 0 ? std::log10(cur) : 0);
				else if (k == "Not") x->sync(s, static_cast<double>(~static_cast<long long>(cur)));
				else if (k == "MC") s->mem = 0; else if (k == "MR") x->sync(s, s->mem); else if (k == "MS") s->mem = cur; else if (k == "M+") s->mem += cur; else if (k == "M-") s->mem -= cur;
				else if (k == "+" || k == "-" || k == "*" || k == "/" || k == "%" || k == "Mod" || k == "x^y" || k == "And" || k == "Or" || k == "Xor" || k == "Lsh" || k == "Rsh" || k == "=") {
					if (s->op && !s->fresh) {
						double prev_a = s->acc; long long ia = static_cast<long long>(s->acc), ib = static_cast<long long>(cur);
						if (s->op == '+') s->acc += cur; else if (s->op == '-') s->acc -= cur; else if (s->op == '*') s->acc *= cur;
						else if (s->op == '/' && cur != 0) s->acc /= cur; else if (s->op == '%') s->acc = s->acc * cur / 100.0;
						else if (s->op == 'M' && ib != 0) s->acc = static_cast<double>(ia % ib); else if (s->op == 'P') s->acc = std::pow(s->acc, cur);
						else if (s->op == '&') s->acc = static_cast<double>(ia & ib); else if (s->op == '|') s->acc = static_cast<double>(ia | ib);
						else if (s->op == '^') s->acc = static_cast<double>(ia ^ ib); else if (s->op == '<') s->acc = static_cast<double>(ia << ib);
						else if (s->op == '>') s->acc = static_cast<double>(ia >> ib);
						if (k == "=") { if (s->lazy_tid) { g_source_remove(s->lazy_tid); s->lazy_tid = 0; }
							char hb[128]; std::snprintf(hb, sizeof(hb), "%.8g %c %.8g =", prev_a, s->op, cur);
							if (s->elbl) gtk_label_set_text(GTK_LABEL(s->elbl), hb);
							if (s->hcb) { char fhb[160]; std::snprintf(fhb, sizeof(fhb), "%s %.10g", hb, s->acc); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(s->hcb), fhb); }
						}
					} else s->acc = cur;
					x->sync(s, s->acc);
					s->op = (k == "=") ? 0 : (k == "And" ? '&' : (k == "Or" ? '|' : (k == "Xor" ? '^' : (k == "Lsh" ? '<' : (k == "Rsh" ? '>' : (k == "Mod" ? 'M' : (k == "x^y" ? 'P' : k[0])))))));
					if (k != "=" && s->elbl) {
						char eb[96]; std::snprintf(eb, sizeof(eb), "%.10g %s", s->acc, k.c_str());
						gtk_label_set_text(GTK_LABEL(s->elbl), eb);
					}
					s->fresh = true;
				}
			})), new KeyCtx{cs, b.id, parse_val, sync_disp}, [](gpointer d, GClosure*){ delete static_cast<KeyCtx*>(d); }, static_cast<GConnectFlags>(0));
			gtk_grid_attach(GTK_GRID(gr), btn, b.c, b.r, b.cs, b.rs);
		}
		return gr;
	};
	gtk_stack_add_named(GTK_STACK(stack), make_win7_grid(0), "0");
	gtk_stack_add_named(GTK_STACK(stack), make_win7_grid(1), "1");
	cs->pgrid = make_win7_grid(2);
	gtk_stack_add_named(GTK_STACK(stack), cs->pgrid, "2");
	g_signal_emit_by_name(rb_dec, "toggled");

	// Unit Conversion Tab ("3") — Multi-Category From/To Converter
	GtkWidget* uvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget* ucat = gtk_combo_box_text_new();
	const char* ucats[15] = {"Length", "Weight / Mass", "Temperature", "Data Size", "Area", "Volume", "Speed", "Time", "Energy", "Pressure", "Angle", "Frequency", "Power", "Fuel Economy", "Data Transfer Rate"};
	for (const char* c : ucats) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ucat), c);
	GtkWidget* ufrom = gtk_combo_box_text_new();
	GtkWidget* uto = gtk_combo_box_text_new();
	GtkWidget* urow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* usw = gtk_button_new_with_label("⇄");
	gtk_box_pack_start(GTK_BOX(urow), ufrom, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(urow), usw, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(urow), uto, TRUE, TRUE, 0);
	GtkWidget* uin = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(uin), "1");
	GtkWidget* uout = gtk_label_new("");
	gtk_widget_set_halign(uout, GTK_ALIGN_START);

	struct UnitCtx { GtkWidget *cat, *fr, *to, *in, *out; void(*refill)(UnitCtx*) = nullptr; void(*calc)(UnitCtx*) = nullptr; };
	auto* uc = new UnitCtx{ucat, ufrom, uto, uin, uout, nullptr, nullptr};
	g_object_set_data_full(G_OBJECT(uvb), "uc", uc, [](gpointer d){ delete static_cast<UnitCtx*>(d); });

	uc->calc = +[](UnitCtx* c) {
		int cat = gtk_combo_box_get_active(GTK_COMBO_BOX(c->cat));
		int fi = gtk_combo_box_get_active(GTK_COMBO_BOX(c->fr));
		int ti = gtk_combo_box_get_active(GTK_COMBO_BOX(c->to));
		if (cat < 0 || fi < 0 || ti < 0) return;
		double v = std::atof(gtk_entry_get_text(GTK_ENTRY(c->in))), r = v;
		static const std::vector<std::vector<double>> f = {
			{0.001, 0.01, 1.0, 1000.0, 0.0254, 0.3048, 0.9144, 1609.344}, // Length -> m
			{0.001, 1.0, 1000.0, 0.0283495, 0.45359237},                   // Mass -> kg
			{0, 0, 0},                                                     // Temp (special)
			{1.0, 1024.0, 1048576.0, 1073741824.0, 1099511627776.0},       // Data -> B
			{1.0, 10000.0, 1e6, 0.092903, 4046.8564},                      // Area -> m²
			{0.001, 1.0, 0.0295735, 3.78541},                              // Volume -> L
			{1.0, 0.277778, 0.44704, 0.514444},                            // Speed -> m/s
			{1.0, 60.0, 3600.0, 86400.0, 604800.0},                        // Time -> s
			{1.0, 1000.0, 4.184, 4184.0, 3600000.0},                       // Energy -> J
			{1.0, 1000.0, 100000.0, 6894.757, 101325.0},                   // Pressure -> Pa
			{1.0, 57.295779513, 0.9},                                      // Angle -> deg
			{1.0, 1000.0, 1e6, 1e9},                                       // Freq -> Hz
			{1.0, 1000.0, 1e6, 745.69987, 0.29307107},                     // Power -> W
			{0, 0, 0, 0},                                                  // Fuel (special)
			{1.0, 1000.0, 1e6, 1e9, 8000000.0}                             // Bitrate -> bps
		};
		if (cat == 2) {
			double cel = (fi == 0) ? v : (fi == 1 ? (v - 32.0) * 5.0 / 9.0 : v - 273.15);
			r = (ti == 0) ? cel : (ti == 1 ? (cel * 9.0 / 5.0 + 32.0) : cel + 273.15);
		} else if (cat == 13) {
			double kml = (v <= 0) ? 0.0 : (fi == 0 ? v : (fi == 1 ? 100.0 / v : (fi == 2 ? v * 0.425144 : v * 0.354006)));
			r = (kml <= 0) ? 0.0 : (ti == 0 ? kml : (ti == 1 ? 100.0 / kml : (ti == 2 ? kml / 0.425144 : kml / 0.354006)));
		} else if (cat < (int)f.size() && fi < (int)f[cat].size() && ti < (int)f[cat].size()) {
			r = (v * f[cat][fi]) / f[cat][ti];
		}
		char b[96]; std::snprintf(b, sizeof(b), "<b>Result:</b> %.8g", r);
		gtk_label_set_markup(GTK_LABEL(c->out), b);
	};

	uc->refill = +[](UnitCtx* c) {
		static const std::vector<std::vector<const char*>> names = {
			{"Millimeter (mm)", "Centimeter (cm)", "Meter (m)", "Kilometer (km)", "Inch (in)", "Foot (ft)", "Yard (yd)", "Mile (mi)"},
			{"Gram (g)", "Kilogram (kg)", "Metric Ton (t)", "Ounce (oz)", "Pound (lb)"},
			{"Celsius (°C)", "Fahrenheit (°F)", "Kelvin (K)"},
			{"Byte (B)", "Kilobyte (KB)", "Megabyte (MB)", "Gigabyte (GB)", "Terabyte (TB)"},
			{"Square Meter (m²)", "Hectare (ha)", "Square km (km²)", "Square Foot (ft²)", "Acre"},
			{"Milliliter (mL)", "Liter (L)", "Fluid Ounce (fl oz)", "US Gallon (gal)"},
			{"Meters/sec (m/s)", "Kilometers/hr (km/h)", "Miles/hr (mph)", "Knots (kn)"},
			{"Second (s)", "Minute (min)", "Hour (hr)", "Day", "Week"},
			{"Joule (J)", "Kilojoule (kJ)", "Calorie (cal)", "Kilocalorie (kcal)", "Kilowatt-hour (kWh)"},
			{"Pascal (Pa)", "Kilopascal (kPa)", "Bar", "PSI (psi)", "Atmosphere (atm)"},
			{"Degree (°)", "Radian (rad)", "Gradian (grad)"},
			{"Hertz (Hz)", "Kilohertz (kHz)", "Megahertz (MHz)", "Gigahertz (GHz)"},
			{"Watt (W)", "Kilowatt (kW)", "Megawatt (MW)", "Horsepower (hp)", "BTU/hour"},
			{"Kilometers/Liter (km/L)", "Liters/100km (L/100km)", "Miles/Gallon US (mpg)", "Miles/Gallon UK (mpg)"},
			{"Bits/sec (bps)", "Kilobits/sec (Kbps)", "Megabits/sec (Mbps)", "Gigabits/sec (Gbps)", "Megabytes/sec (MB/s)"}
		};
		int cat = gtk_combo_box_get_active(GTK_COMBO_BOX(c->cat));
		gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->fr));
		gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->to));
		if (cat >= 0 && cat < (int)names.size()) {
			for (const char* nm : names[cat]) {
				gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->fr), nm);
				gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->to), nm);
			}
			gtk_combo_box_set_active(GTK_COMBO_BOX(c->fr), 0);
			gtk_combo_box_set_active(GTK_COMBO_BOX(c->to), names[cat].size() > 1 ? 1 : 0);
		}
		c->calc(c);
	};
	gtk_combo_box_set_active(GTK_COMBO_BOX(ucat), saved_ucat);
	uc->refill(uc);
	g_signal_connect(ucat, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d){ ThunarConfig::set_ini_int("/misc-calc-unit-cat", gtk_combo_box_get_active(cb)); auto* c = static_cast<UnitCtx*>(d); c->refill(c); })), uc);
	g_signal_connect(ufrom, "changed", G_CALLBACK((+[](GtkComboBox*, gpointer d){ auto* c = static_cast<UnitCtx*>(d); c->calc(c); })), uc);
	g_signal_connect(uto, "changed", G_CALLBACK((+[](GtkComboBox*, gpointer d){ auto* c = static_cast<UnitCtx*>(d); c->calc(c); })), uc);
	g_signal_connect(uin, "changed", G_CALLBACK((+[](GtkEditable*, gpointer d){ auto* c = static_cast<UnitCtx*>(d); c->calc(c); })), uc);
	g_signal_connect(usw, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d){
		auto* c = static_cast<UnitCtx*>(d);
		int a = gtk_combo_box_get_active(GTK_COMBO_BOX(c->fr)), b = gtk_combo_box_get_active(GTK_COMBO_BOX(c->to));
		gtk_combo_box_set_active(GTK_COMBO_BOX(c->fr), b); gtk_combo_box_set_active(GTK_COMBO_BOX(c->to), a);
	})), uc);
	gtk_box_pack_start(GTK_BOX(uvb), ucat, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(uvb), urow, FALSE, FALSE, 0);
	GtkWidget* res_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* cpy_b = gtk_button_new_with_label("Copy");
	g_signal_connect(cpy_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		const char* txt = gtk_label_get_text(GTK_LABEL(d));
		std::string s = txt ? txt : "";
		size_t col = s.find(':');
		if (col != std::string::npos) {
			s = s.substr(col + 1);
			while (!s.empty() && s[0] == ' ') s.erase(0, 1);
			gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), s.c_str(), -1);
			notify("Copied: " + s);
		}
	})), uout);
	gtk_box_pack_start(GTK_BOX(res_row), uout, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(res_row), cpy_b, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(uvb), uin, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(uvb), res_row, FALSE, FALSE, 4);
	g_signal_connect(uin, "activate", G_CALLBACK(+[](GtkEntry*, gpointer d) { gtk_button_clicked(GTK_BUTTON(d)); }), cpy_b);
	g_signal_connect(uin, "key-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventKey* ev, gpointer) -> gboolean {
		if (ev->keyval == GDK_KEY_Escape) { gtk_entry_set_text(GTK_ENTRY(w), "1"); gtk_editable_set_position(GTK_EDITABLE(w), -1); return TRUE; }
		return FALSE;
	}), nullptr);
	g_object_set_data(G_OBJECT(stack), "unit_in", uin);
	gtk_stack_add_named(GTK_STACK(stack), uvb, "3");

	// Birthday / Age Calculator Tab ("4")
	GtkWidget* bvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* bcal = gtk_calendar_new();
	GtkWidget* bres = gtk_label_new("Select your Date of Birth above");
	g_signal_connect(bcal, "day-selected", G_CALLBACK((+[](GtkCalendar* c, gpointer d) {
		guint y = 0, m = 0, day = 0; gtk_calendar_get_date(c, &y, &m, &day);
		time_t now = time(nullptr); struct tm nt{}; localtime_r(&now, &nt);
		int cy = nt.tm_year + 1900, cm = nt.tm_mon + 1, cd = nt.tm_mday;
		int ay = cy - int(y), am = cm - int(m + 1), ad = cd - int(day);
		if (ad < 0) { ad += 30; am--; }
		if (am < 0) { am += 12; ay--; }
		char buf[128]; std::snprintf(buf, sizeof(buf), "Age: %d Years, %d Months, %d Days", std::max(0, ay), std::max(0, am), std::max(0, ad));
		gtk_label_set_text(GTK_LABEL(d), buf);
	})), bres);
	gtk_box_pack_start(GTK_BOX(bvb), bcal, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(bvb), bres, FALSE, FALSE, 4);
	gtk_stack_add_named(GTK_STACK(stack), bvb, "4");

	g_object_set_data(G_OBJECT(stack), "base_row", base_row);
	g_object_set_data(G_OBJECT(stack), "disp_w", disp_box);
	g_object_set_data(G_OBJECT(stack), "hist_w", hist_cb);
	g_signal_connect(mode_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		int idx = gtk_combo_box_get_active(cb);
		ThunarConfig::set_ini_int("/misc-calc-mode", idx);
		char id[8]; std::snprintf(id, sizeof(id), "%d", idx);
		gtk_stack_set_visible_child_name(GTK_STACK(d), id);
		bool is_calc = (idx <= 2);
		if (GtkWidget* dw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "disp_w"))) gtk_widget_set_visible(dw, is_calc);
		if (GtkWidget* hw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "hist_w"))) gtk_widget_set_visible(hw, is_calc);
		if (GtkWidget* br = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "base_row"))) {
			gtk_widget_set_no_show_all(br, idx != 2);
			if (idx == 2) gtk_widget_show_all(br); else gtk_widget_hide(br);
		}
		if (GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(cb)); GTK_IS_WINDOW(top)) {
			int want_w = (idx == 1) ? 620 : (idx == 2 ? 560 : (idx == 3 ? 360 : 340));
			int want_h = (idx == 3) ? 230 : (idx == 4 ? 330 : 440);
			gtk_window_resize(GTK_WINDOW(top), want_w, want_h);
		}
		if (idx == 3) {
			if (GtkWidget* uw = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "unit_in"))) {
				gtk_widget_grab_focus(uw);
				gtk_editable_select_region(GTK_EDITABLE(uw), 0, -1);
			}
		}
	})), stack);
	gtk_box_pack_start(GTK_BOX(vb), mode_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), hist_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), disp_box, FALSE, FALSE, 0);
	g_signal_connect(win, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
		GtkEntry* e = GTK_ENTRY(d);
		GtkWidget* stk = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(e), "calc_stack"));
		const char* vname = stk ? gtk_stack_get_visible_child_name(GTK_STACK(stk)) : "0";
		if (vname && (vname[0] == '3' || vname[0] == '4')) return FALSE;
		std::string cur = gtk_entry_get_text(e);
		bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
		if (ctrl && (ev->keyval == GDK_KEY_c || ev->keyval == GDK_KEY_C)) {
			gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), cur.c_str(), -1);
			notify("Copied: " + cur); return TRUE;
		}
		if (ctrl && (ev->keyval == GDK_KEY_v || ev->keyval == GDK_KEY_V)) {
			if (auto* fn = reinterpret_cast<void(*)(GtkEntry*)>(g_object_get_data(G_OBJECT(e), "paste_fn"))) fn(e);
			return TRUE;
		}
		char ch = 0;
		if (ev->keyval >= GDK_KEY_0 && ev->keyval <= GDK_KEY_9) ch = char('0' + (ev->keyval - GDK_KEY_0));
		else if (ev->keyval >= GDK_KEY_KP_0 && ev->keyval <= GDK_KEY_KP_9) ch = char('0' + (ev->keyval - GDK_KEY_KP_0));
		else if (!ctrl && ev->keyval >= GDK_KEY_a && ev->keyval <= GDK_KEY_f) ch = char('A' + (ev->keyval - GDK_KEY_a));
		else if (!ctrl && ev->keyval >= GDK_KEY_A && ev->keyval <= GDK_KEY_F) ch = char('A' + (ev->keyval - GDK_KEY_A));
		if (ch != 0) {
			char lbl[2] = {ch, '\0'};
			if (GtkWidget* pg = stk ? gtk_stack_get_visible_child(GTK_STACK(stk)) : nullptr; pg && GTK_IS_CONTAINER(pg)) {
				GList* list = gtk_container_get_children(GTK_CONTAINER(pg));
				for (GList* l = list; l; l = l->next) if (GTK_IS_BUTTON(l->data) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(l->data)), lbl) == 0) { gtk_button_clicked(GTK_BUTTON(l->data)); break; }
				g_list_free(list);
			}
			return TRUE;
		}
		if (ev->keyval == GDK_KEY_BackSpace) {
			if (GtkWidget* pg = stk ? gtk_stack_get_visible_child(GTK_STACK(stk)) : nullptr; pg && GTK_IS_CONTAINER(pg)) {
				GList* list = gtk_container_get_children(GTK_CONTAINER(pg));
				for (GList* l = list; l; l = l->next) if (GTK_IS_BUTTON(l->data) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(l->data)), "←") == 0) { gtk_button_clicked(GTK_BUTTON(l->data)); break; }
				g_list_free(list);
			}
			return TRUE;
		}
		if (ev->keyval == GDK_KEY_Escape) { gtk_entry_set_text(e, "0"); if (auto* s = static_cast<CalcState*>(g_object_get_data(G_OBJECT(e), "calc_cs"))) { s->acc = 0; s->op = 0; s->fresh = true; if (s->elbl) gtk_label_set_text(GTK_LABEL(s->elbl), ""); } return TRUE; }
		const char* sym = (ev->keyval == GDK_KEY_plus || ev->keyval == GDK_KEY_KP_Add) ? "+"
		                : (ev->keyval == GDK_KEY_minus || ev->keyval == GDK_KEY_KP_Subtract) ? "-"
		                : (ev->keyval == GDK_KEY_asterisk || ev->keyval == GDK_KEY_KP_Multiply) ? "*"
		                : (ev->keyval == GDK_KEY_slash || ev->keyval == GDK_KEY_KP_Divide) ? "/"
		                : (ev->keyval == GDK_KEY_period || ev->keyval == GDK_KEY_KP_Decimal) ? "."
		                : (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter || ev->keyval == GDK_KEY_equal) ? "=" : nullptr;
		if (sym) {
			GtkWidget* stk = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(e), "calc_stack"));
			if (GtkWidget* pg = stk ? gtk_stack_get_visible_child(GTK_STACK(stk)) : nullptr; pg && GTK_IS_CONTAINER(pg)) {
				GList* ch = gtk_container_get_children(GTK_CONTAINER(pg));
				for (GList* l = ch; l; l = l->next) if (GTK_IS_BUTTON(l->data) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(l->data)), sym) == 0) { gtk_button_clicked(GTK_BUTTON(l->data)); break; }
				g_list_free(ch);
			}
			return TRUE;
		}
		return FALSE;
	})), disp);
	g_object_set_data(G_OBJECT(disp), "calc_stack", stack);
	g_object_set_data(G_OBJECT(disp), "calc_cs", cs);
	auto paste_into_calc = +[](GtkEntry* e) {
		gchar* clip = gtk_clipboard_wait_for_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
		if (!clip) return;
		std::string raw(clip); g_free(clip);
		auto* s = static_cast<CalcState*>(g_object_get_data(G_OBJECT(e), "calc_cs"));
		int base = s ? s->base : 10;
		std::string clean;
		for (size_t i = 0; i < raw.size(); ++i) {
			char c = static_cast<char>(g_ascii_toupper(raw[i]));
			if (c == ',' || c == ' ' || c == '_') continue;
			if (c == '-' && clean.empty() && base == 10) { clean += c; continue; }
			if (c == '.' && base == 10 && clean.find('.') == std::string::npos) { clean += c; continue; }
			int d = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'F') ? (10 + c - 'A') : -1);
			if (d >= 0 && d < base) clean += c;
		}
		if (!clean.empty() && clean != "-" && clean != ".") {
			gtk_entry_set_text(e, clean.c_str());
			if (s) {
				s->fresh = false;
				double v = (s->base == 10) ? std::atof(clean.c_str()) : static_cast<double>(std::strtoll(clean.c_str(), nullptr, s->base));
				uint64_t mask = (s->bits == 8) ? 0xFFULL : (s->bits == 16 ? 0xFFFFULL : (s->bits == 32 ? 0xFFFFFFFFULL : ~0ULL));
				long long iv = static_cast<long long>(static_cast<uint64_t>(static_cast<long long>(std::clamp(v, -9.0e18, 9.0e18))) & mask);
				char bb[128]; std::snprintf(bb, sizeof(bb), "HEX:%llX  DEC:%lld  OCT:%llo", iv, iv, iv);
				gtk_label_set_text(GTK_LABEL(s->blbl), bb);
			}
		}
	};
	g_object_set_data(G_OBJECT(disp), "paste_fn", reinterpret_cast<gpointer>(+paste_into_calc));
	g_signal_connect(disp, "populate-popup", G_CALLBACK((+[](GtkEntry* e, GtkMenu* menu, gpointer) {
		GtkWidget* pit = gtk_menu_item_new_with_label("Paste Number (Ctrl+V)");
		g_signal_connect(pit, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer d) {
			GtkEntry* ent = GTK_ENTRY(d);
			if (auto* fn = reinterpret_cast<void(*)(GtkEntry*)>(g_object_get_data(G_OBJECT(ent), "paste_fn"))) fn(ent);
		})), e);
		gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), pit);
		gtk_widget_show_all(GTK_WIDGET(menu));
	})), nullptr);
	gtk_box_pack_start(GTK_BOX(vb), base_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), stack, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(win), vb);
	gtk_widget_show_all(win);
	cs->bits = saved_bits;
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(saved_base == 16 ? rb_hex : (saved_base == 8 ? rb_oct : (saved_base == 2 ? rb_bin : rb_dec))), TRUE);
	g_signal_emit_by_name(mode_cb, "changed");
}

struct AlarmItem { int hh = 8, mm = 0; bool enabled = true; int last_fired_day = -1; std::string action = "notify"; };
inline std::vector<AlarmItem>& alarms() { static std::vector<AlarmItem> v; return v; }
inline int& countdown_sec() { static int s = 0; return s; }
inline bool& countdown_run() { static bool r = false; return r; }
inline int& tally_count() { static int c = 0; return c; }


inline std::string alarm_action_label(const std::string& act) {
	if (act == "lock") return "Lock Screen";
	if (act == "sleep") return "Sleep / Suspend";
	if (act == "reboot") return "Restart System";
	if (act == "poweroff") return "Shut Down System";
	if (act == "wake") return "Auto Power-On / Wake (RTC)";
	return "Notify Only";
}

inline void sync_rtc_wakealarm() {
	fs::path wa("/sys/class/rtc/rtc0/wakealarm");
	std::error_code ec;
	if (!fs::exists(wa, ec)) return;
	time_t now = time(nullptr), best = 0;
	if (cfg().enabled && cfg().alarm && cfg().alarm_actions) {
		for (const auto& a : alarms()) {
			if (!a.enabled || a.action != "wake") continue;
			struct tm tb{}; localtime_r(&now, &tb);
			tb.tm_hour = a.hh; tb.tm_min = a.mm; tb.tm_sec = 0;
			time_t cand = mktime(&tb);
			if (cand <= now) cand += 86400;
			if (best == 0 || cand < best) best = cand;
		}
	}
	long long rtc_now = static_cast<long long>(now);
	if (std::ifstream se{"/sys/class/rtc/rtc0/since_epoch"}; se) se >> rtc_now;
	long long rtc_tgt = (best > now) ? (rtc_now + (best - now)) : 0;
	if (has_program_in_path("rtcwake") && access("/dev/rtc0", R_OK | W_OK) == 0) {
		bool rtc_is_local = (std::llabs(rtc_now - static_cast<long long>(now)) > 900);
		std::string cmd = (best > now)
			? (std::string("rtcwake -m no ") + (rtc_is_local ? "--local " : "--utc ") + "-t " + std::to_string(best) + " >/dev/null 2>&1")
			: "rtcwake -m disable >/dev/null 2>&1";
		g_spawn_command_line_sync(cmd.c_str(), nullptr, nullptr, nullptr, nullptr);
	} else {
		{ std::ofstream f0{wa}; if (f0) f0 << "0\n"; }
		if (rtc_tgt > rtc_now) { std::ofstream f1{wa}; if (f1) { f1 << rtc_tgt << "\n"; f1.flush(); } }
	}
	if (rtc_tgt > rtc_now) {
		long long rb = 0;
		if (std::ifstream chk{wa}; chk) chk >> rb;
		bool irq_yes = false;
		if (std::ifstream rdrv{"/proc/driver/rtc"}; rdrv) {
			std::string ln;
			while (std::getline(rdrv, ln))
				if (ln.find("alarm_IRQ") != std::string::npos && ln.find("yes") != std::string::npos) { irq_yes = true; break; }
		}
		if (rb != rtc_tgt || !irq_yes) notify("RTC Wake: Enable 'Resume by RTC Alarm' in BIOS");
	}
}

inline bool& alarms_loaded_ref() { static bool b = false; return b; }

inline void save_alarms() {
	alarms_loaded_ref() = true;
	sync_rtc_wakealarm();
	if (ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	for (const auto& a : alarms())
		out << a.hh << ":" << a.mm << ":" << (a.enabled ? 1 : 0) << ":" << (a.action.empty() ? "notify" : a.action) << "\n";
	static DebouncedDiskFile af;
	af.queue(data_dir() / "alarms.ini", out.str());
	af.flush_now();
}

inline void load_alarms() {
	alarms_loaded_ref() = true;
	alarms().clear();
	std::ifstream in(data_dir() / "alarms.ini");
	std::string ln;
	while (std::getline(in, ln)) {
		while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
		int h = 0, m = 0, en = 1; char act[32] = "notify";
		if (std::sscanf(ln.c_str(), "%d:%d:%d:%31s", &h, &m, &en, act) >= 2)
			alarms().push_back({std::clamp(h, 0, 23), std::clamp(m, 0, 59), en != 0, -1, act});
	}
	sync_rtc_wakealarm();
}

inline GtkWidget*& alarm_badge_ref() { static GtkWidget* w = nullptr; return w; }
inline GtkWidget*& timer_badge_ref() { static GtkWidget* w = nullptr; return w; }

inline void sync_status_badges() {
	if (GtkWidget* ab = alarm_badge_ref(); ab && GTK_IS_LABEL(ab)) {
		std::string next_al;
		for (const auto& a : alarms()) if (a.enabled) {
			next_al = "⏰ " + format_alarm_time(a.hh, a.mm); break;
		}
		gtk_label_set_text(GTK_LABEL(ab), next_al.c_str());
		gtk_widget_set_visible(ab, !next_al.empty());
	}
	if (GtkWidget* tb = timer_badge_ref(); tb && GTK_IS_LABEL(tb)) {
		bool show_t = (countdown_run() || countdown_sec() > 0);
		if (show_t) {
			int s = countdown_sec();
			char b[32]; std::snprintf(b, sizeof(b), "⏳ %02d:%02d%s", s / 60, s % 60, countdown_run() ? "" : " (Paused)");
			gtk_label_set_text(GTK_LABEL(tb), b);
		}
		gtk_widget_set_visible(tb, show_t);
	}
}

inline void tick_1s() {
	if (!cfg().enabled) return;
	static bool init_loaded = false;
	if (!init_loaded) { init_loaded = true; if (!alarms_loaded_ref()) load_alarms(); }
	if (cfg().alarm && !alarms().empty()) {
		time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
		int day_key = tb.tm_year * 400 + tb.tm_yday;
		for (auto& a : alarms()) {
			if (a.enabled && a.hh == tb.tm_hour && a.mm == tb.tm_min && a.last_fired_day != day_key) {
				a.last_fired_day = day_key;
				std::string msg_s = "⏰ Alarm (" + format_alarm_time(a.hh, a.mm) + ")!"; const char* buf = msg_s.c_str();
				notify(buf);
				g_spawn_command_line_async("canberra-gtk-play -i alarm-clock-elapsed >/dev/null 2>&1 || paplay /usr/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga >/dev/null 2>&1 || printf '\\a'", nullptr);
				GtkWidget* md = gtk_message_dialog_new(nullptr, GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "%s", buf);
				gtk_window_set_type_hint(GTK_WINDOW(md), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
				gtk_window_set_keep_above(GTK_WINDOW(md), TRUE);
				g_signal_connect(md, "response", G_CALLBACK(gtk_widget_destroy), nullptr);
				GtkWidget** mref = new GtkWidget*(md);
				g_object_add_weak_pointer(G_OBJECT(md), reinterpret_cast<gpointer*>(mref));
				g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 15, +[](gpointer d) -> gboolean {
					GtkWidget** w = static_cast<GtkWidget**>(d);
					if (*w && GTK_IS_WIDGET(*w)) gtk_widget_destroy(*w);
					return G_SOURCE_REMOVE;
				}, mref, [](gpointer d) {
					GtkWidget** w = static_cast<GtkWidget**>(d);
					if (*w) g_object_remove_weak_pointer(G_OBJECT(*w), reinterpret_cast<gpointer*>(w));
					delete w;
				});
				gtk_widget_show_all(md);
				if (cfg().alarm_actions && !a.action.empty() && a.action != "notify" && a.action != "wake") {
					if (a.action == "lock") { if (action_cb()) action_cb()("lock"); }
					else {
						std::string act = a.action;
						GtkWidget* cd_dlg = gtk_message_dialog_new(nullptr, GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING, GTK_BUTTONS_CANCEL,
							"Scheduled Alarm Action: %s in 10 seconds...", alarm_action_label(act).c_str());
						gtk_window_set_keep_above(GTK_WINDOW(cd_dlg), TRUE);
						struct ActCd { GtkWidget* dlg; std::string act; int rem; };
						auto* ac = new ActCd{cd_dlg, act, 10};
						g_object_add_weak_pointer(G_OBJECT(cd_dlg), reinterpret_cast<gpointer*>(&ac->dlg));
						g_signal_connect(cd_dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
						g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 1, +[](gpointer d) -> gboolean {
							auto* c = static_cast<ActCd*>(d);
							if (!c->dlg || !GTK_IS_WIDGET(c->dlg)) return G_SOURCE_REMOVE;
							if (--c->rem <= 0) {
								std::string go = c->act;
								gtk_widget_destroy(c->dlg);
								if (action_cb()) action_cb()(go);
								return G_SOURCE_REMOVE;
							}
							gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(c->dlg), "Executing in %d second(s). Click Cancel to abort.", c->rem);
							return G_SOURCE_CONTINUE;
						}, ac, [](gpointer d) {
							auto* c = static_cast<ActCd*>(d);
							if (c->dlg) g_object_remove_weak_pointer(G_OBJECT(c->dlg), reinterpret_cast<gpointer*>(&c->dlg));
							delete c;
						});
						gtk_widget_show_all(cd_dlg);
					}
				}
			}
		}
	}
	if (cfg().timer && countdown_run() && countdown_sec() > 0) {
		if (--countdown_sec() == 0) {
			countdown_run() = false;
			notify("⏳ Countdown Finished!");
			g_spawn_command_line_async("canberra-gtk-play -i complete >/dev/null 2>&1 || paplay /usr/share/sounds/freedesktop/stereo/complete.oga >/dev/null 2>&1 || printf '\\a'", nullptr);
		}
	}
	sync_status_badges();
}


inline void show_alarm_timer_window(bool open_timer) {
	static GtkWidget* win = nullptr;
	if (win && GTK_IS_WINDOW(win)) { gtk_widget_destroy(win); win = nullptr; }
	win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), open_timer ? "Countdown & Counter" : "Alarms");
	gtk_window_set_default_size(GTK_WINDOW(win), 350, 290);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
	guint tid = 0;
	if (!open_timer) {
		if (!alarms_loaded_ref()) load_alarms();
		bool is24 = is_24h_ref();
		GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget* hsp = gtk_spin_button_new_with_range(is24 ? 0 : 1, is24 ? 23 : 12, 1);
		GtkWidget* msp = gtk_spin_button_new_with_range(0, 59, 1);
		GtkWidget* ap_cb = gtk_combo_box_text_new();
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ap_cb), "AM");
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ap_cb), "PM");
		time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
		gtk_spin_button_set_value(GTK_SPIN_BUTTON(hsp), is24 ? tb.tm_hour : ((tb.tm_hour % 12 == 0) ? 12 : (tb.tm_hour % 12)));
		gtk_spin_button_set_value(GTK_SPIN_BUTTON(msp), (tb.tm_min + 1) % 60);
		gtk_combo_box_set_active(GTK_COMBO_BOX(ap_cb), tb.tm_hour >= 12 ? 1 : 0);
		GtkWidget* act_cb = gtk_combo_box_text_new();
		const char* a_ids[6] = {"notify", "lock", "sleep", "reboot", "poweroff", "wake"};
		const char* a_lbls[6] = {"Notify Only", "Lock Screen", "Sleep / Suspend", "Restart", "Shut Down", "Auto Power-On (RTC)"};
		for (int k = 0; k < 6; ++k) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(act_cb), a_ids[k], a_lbls[k]);
		gtk_combo_box_set_active(GTK_COMBO_BOX(act_cb), 0);
		GtkWidget* addb = gtk_button_new_with_label("+ Add Alarm");
		GtkWidget* alist = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		struct AlUI { GtkWidget *h, *m, *ap, *act, *list; bool is24; void(*ref)(AlUI*) = nullptr; };
		auto* aui = new AlUI{hsp, msp, ap_cb, act_cb, alist, is24, nullptr};
		g_object_set_data_full(G_OBJECT(win), "aui", aui, [](gpointer d){ delete static_cast<AlUI*>(d); });
		aui->ref = +[](AlUI* u) {
			GList* ch = gtk_container_get_children(GTK_CONTAINER(u->list));
			for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
			g_list_free(ch);
			for (size_t i = 0; i < alarms().size(); ++i) {
				GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				std::string b_str = format_alarm_time(alarms()[i].hh, alarms()[i].mm);
				if (cfg().alarm_actions && !alarms()[i].action.empty() && alarms()[i].action != "notify")
					b_str += "  [" + alarm_action_label(alarms()[i].action) + "]";
				const char* b = b_str.c_str();
				GtkWidget* chk = gtk_check_button_new_with_label(b);
				gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), alarms()[i].enabled);
				g_signal_connect_data(chk, "toggled", G_CALLBACK((+[](GtkToggleButton* tb, gpointer p) {
					size_t idx = GPOINTER_TO_SIZE(p);
					if (idx < alarms().size()) { alarms()[idx].enabled = gtk_toggle_button_get_active(tb); alarms()[idx].last_fired_day = -1; save_alarms(); sync_status_badges(); }
				})), GSIZE_TO_POINTER(i), nullptr, static_cast<GConnectFlags>(0));
				GtkWidget* del = gtk_button_new_from_icon_name("user-trash-symbolic", GTK_ICON_SIZE_MENU);
				struct DelA { AlUI* u; size_t idx; };
				g_signal_connect_data(del, "clicked", G_CALLBACK((+[](GtkButton*, gpointer p) {
					auto* x = static_cast<DelA*>(p);
					if (x->idx < alarms().size()) { alarms().erase(alarms().begin() + x->idx); save_alarms(); sync_status_badges(); x->u->ref(x->u); }
				})), new DelA{u, i}, [](gpointer d, GClosure*){ delete static_cast<DelA*>(d); }, static_cast<GConnectFlags>(0));
				gtk_box_pack_start(GTK_BOX(r), chk, TRUE, TRUE, 0); gtk_box_pack_end(GTK_BOX(r), del, FALSE, FALSE, 0);
				gtk_box_pack_start(GTK_BOX(u->list), r, FALSE, FALSE, 0);
			}
			gtk_widget_show_all(u->list); sync_status_badges();
		};
		g_signal_connect(addb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			auto* u = static_cast<AlUI*>(d);
			int h = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(u->h));
			int m = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(u->m));
			if (!u->is24) {
				bool pm = (gtk_combo_box_get_active(GTK_COMBO_BOX(u->ap)) == 1);
				h = (h % 12) + (pm ? 12 : 0);
			}
			const char* aid = cfg().alarm_actions ? gtk_combo_box_get_active_id(GTK_COMBO_BOX(u->act)) : "notify";
			alarms().push_back({h, m, true, -1, aid ? aid : "notify"});
			save_alarms(); u->ref(u);
		})), aui);
		aui->ref(aui);
		gtk_box_pack_start(GTK_BOX(row), hsp, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(row), msp, FALSE, FALSE, 0); if (!is24) gtk_box_pack_start(GTK_BOX(row), ap_cb, FALSE, FALSE, 0); else gtk_widget_destroy(ap_cb);
		if (cfg().alarm_actions) gtk_box_pack_start(GTK_BOX(row), act_cb, FALSE, FALSE, 0); else gtk_widget_destroy(act_cb);
		gtk_box_pack_end(GTK_BOX(row), addb, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vb), row, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(vb), alist, TRUE, TRUE, 0);
	} else {
		GtkWidget* cd_lbl = gtk_label_new(nullptr);
		auto upd_cd = +[](gpointer d) -> gboolean {
			if (!GTK_IS_LABEL(d)) return G_SOURCE_REMOVE;
			int s = countdown_sec();
			char b[96]; std::snprintf(b, sizeof(b), "<span size='xx-large' weight='bold'>%02d:%02d</span>", s / 60, s % 60);
			gtk_label_set_markup(GTK_LABEL(d), b); return G_SOURCE_CONTINUE;
		};
		upd_cd(cd_lbl); tid = g_timeout_add(400, upd_cd, cd_lbl);
		GtkWidget* prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
		for (int pm : {1, 5, 10, 25}) {
			GtkWidget* pb = gtk_button_new_with_label((std::to_string(pm) + "m").c_str());
			g_signal_connect_data(pb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
				countdown_sec() = GPOINTER_TO_INT(d) * 60; countdown_run() = true; sync_status_badges();
			})), GINT_TO_POINTER(pm), nullptr, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(prow), pb, TRUE, TRUE, 0);
		}
		gtk_box_pack_start(GTK_BOX(vb), prow, FALSE, FALSE, 0);
		GtkWidget* msp = gtk_spin_button_new_with_range(1, 180, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(msp), 5);
		GtkWidget* brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget* stb = gtk_button_new_with_label("Start");
		GtkWidget* psb = gtk_button_new_with_label("Pause / Resume");
		GtkWidget* spb = gtk_button_new_with_label("Stop & Reset");
		g_signal_connect(stb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
			countdown_sec() = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d)) * 60; countdown_run() = true; sync_status_badges();
		})), msp);
		g_signal_connect(psb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
			if (countdown_sec() > 0) { countdown_run() = !countdown_run(); sync_status_badges(); }
		})), nullptr);
		g_signal_connect(spb, "clicked", G_CALLBACK((+[](GtkButton*, gpointer) {
			countdown_run() = false; countdown_sec() = 0; sync_status_badges();
		})), nullptr);
		gtk_box_pack_start(GTK_BOX(brow), stb, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(brow), psb, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(brow), spb, TRUE, TRUE, 0);
		GtkWidget* crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		GtkWidget* clbl = gtk_label_new(("Counter: " + std::to_string(tally_count())).c_str());
		GtkWidget* dec = gtk_button_new_with_label("-1"); GtkWidget* inc = gtk_button_new_with_label("+1"); GtkWidget* rst = gtk_button_new_with_label("Reset");
		g_signal_connect(dec, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { gtk_label_set_text(GTK_LABEL(d), ("Counter: " + std::to_string(--tally_count())).c_str()); })), clbl);
		g_signal_connect(inc, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { gtk_label_set_text(GTK_LABEL(d), ("Counter: " + std::to_string(++tally_count())).c_str()); })), clbl);
		g_signal_connect(rst, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) { tally_count() = 0; gtk_label_set_text(GTK_LABEL(d), "Counter: 0"); })), clbl);
		gtk_box_pack_start(GTK_BOX(crow), clbl, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(crow), dec, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(crow), inc, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(crow), rst, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vb), cd_lbl, FALSE, FALSE, 2); gtk_box_pack_start(GTK_BOX(vb), msp, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vb), brow, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(vb), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
		gtk_box_pack_start(GTK_BOX(vb), crow, FALSE, FALSE, 0);
	}
	g_signal_connect_data(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		guint id = GPOINTER_TO_UINT(d); if (id) g_source_remove(id); win = nullptr;
	})), GUINT_TO_POINTER(tid), nullptr, static_cast<GConnectFlags>(0));
	gtk_container_add(GTK_CONTAINER(win), vb); gtk_widget_show_all(win);
}


inline void show_world_clock_window() {
	static GtkWidget* win = nullptr;
	if (win && GTK_IS_WINDOW(win)) { gtk_window_present(GTK_WINDOW(win)); return; }
	if (world_cities().empty()) load_world_cities();
	win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "World / City Clock");
	gtk_window_set_icon_name(GTK_WINDOW(win), "preferences-system-time");
	gtk_window_set_default_size(GTK_WINDOW(win), 430, 380);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);

	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
	GtkWidget* add_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* city_cb = gtk_combo_box_text_new_with_entry();
	GtkWidget* cent = gtk_bin_get_child(GTK_BIN(city_cb));
	gtk_entry_set_placeholder_text(GTK_ENTRY(cent), "City / Timezone (e.g. Asia/Kolkata, Europe/Paris)...");
	const char* presets[12] = {"Asia/Kolkata", "Asia/Dubai", "Asia/Singapore", "Asia/Tokyo", "Europe/London", "Europe/Paris", "Europe/Berlin", "America/New_York", "America/Chicago", "America/Los_Angeles", "Australia/Sydney", "UTC"};
	for (const char* z : presets) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(city_cb), z);
	{
		GtkEntryCompletion* comp = gtk_entry_completion_new();
		GtkListStore* cst = gtk_list_store_new(1, G_TYPE_STRING);
		std::ifstream zin("/usr/share/zoneinfo/zone1970.tab"); std::string zln;
		while (std::getline(zin, zln)) {
			if (zln.empty() || zln[0] == '#') continue;
			size_t t1 = zln.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : zln.find('\t', t1 + 1);
			if (t2 == std::string::npos) continue;
			size_t t3 = zln.find('\t', t2 + 1);
			std::string z = zln.substr(t2 + 1, (t3 == std::string::npos) ? std::string::npos : (t3 - t2 - 1));
			if (!z.empty()) { GtkTreeIter it; gtk_list_store_insert_with_values(cst, &it, -1, 0, z.c_str(), -1); }
		}
		gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(cst));
		gtk_entry_completion_set_text_column(comp, 0);
		gtk_entry_set_completion(GTK_ENTRY(cent), comp);
		g_object_unref(cst); g_object_unref(comp);
	}
	GtkWidget* add_b = gtk_button_new_with_label("+ Add City");
	gtk_box_pack_start(GTK_BOX(add_row), city_cb, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(add_row), add_b, FALSE, FALSE, 0);

	GtkWidget* list_vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_container_add(GTK_CONTAINER(sc), list_vb);

	struct WcUI { GtkWidget *list, *ent; std::vector<std::pair<GtkWidget*, std::string>> rows; void(*rebuild)(WcUI*) = nullptr; };
	auto* ui = new WcUI{list_vb, cent, {}, nullptr};
	g_object_set_data_full(G_OBJECT(win), "wcui", ui, [](gpointer d){ delete static_cast<WcUI*>(d); });

	ui->rebuild = +[](WcUI* u) {
		u->rows.clear();
		GList* ch = gtk_container_get_children(GTK_CONTAINER(u->list));
		for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		for (size_t i = 0; i < world_cities().size(); ++i) {
			GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
			GtkWidget* nm = gtk_label_new(nullptr);
			gchar* esc = g_markup_escape_text(world_cities()[i].label.c_str(), -1);
			gchar* mk = g_strdup_printf("<b>%s</b>", esc); gtk_label_set_markup(GTK_LABEL(nm), mk);
			g_free(esc); g_free(mk); gtk_widget_set_halign(nm, GTK_ALIGN_START);
			GtkWidget* tm = gtk_label_new(format_city_time(world_cities()[i].tz).c_str());
			GtkWidget* del = gtk_button_new_from_icon_name("user-trash-symbolic", GTK_ICON_SIZE_MENU);
			gtk_button_set_relief(GTK_BUTTON(del), GTK_RELIEF_NONE);
			struct DelC { WcUI* u; size_t idx; };
			g_signal_connect_data(del, "clicked", G_CALLBACK((+[](GtkButton*, gpointer p) {
				auto* x = static_cast<DelC*>(p);
				if (x->idx < world_cities().size()) { world_cities().erase(world_cities().begin() + x->idx); save_world_cities(); x->u->rebuild(x->u); }
			})), new DelC{u, i}, [](gpointer d, GClosure*){ delete static_cast<DelC*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(r), nm, TRUE, TRUE, 0);
			gtk_box_pack_start(GTK_BOX(r), tm, FALSE, FALSE, 0);
			gtk_box_pack_end(GTK_BOX(r), del, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(u->list), r, FALSE, FALSE, 2);
			u->rows.emplace_back(tm, world_cities()[i].tz);
		}
		gtk_widget_show_all(u->list);
	};
	g_signal_connect(add_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* u = static_cast<WcUI*>(d);
		std::string z = gtk_entry_get_text(GTK_ENTRY(u->ent));
		if (!z.empty() && z.find("..") == std::string::npos && fs::exists(fs::path("/usr/share/zoneinfo") / z)) {
			std::string lbl = fs::path(z).filename().string();
			for (char& c : lbl) if (c == '_') c = ' ';
			world_cities().push_back({lbl, z}); save_world_cities(); u->rebuild(u);
		} else notify("Invalid timezone (use Area/City, e.g. Asia/Kolkata)");
	})), ui);
	ui->rebuild(ui);
	guint tid = g_timeout_add_seconds(1, +[](gpointer d) -> gboolean {
		auto* u = static_cast<WcUI*>(d);
		for (auto& pr : u->rows) if (GTK_IS_LABEL(pr.first)) gtk_label_set_text(GTK_LABEL(pr.first), format_city_time(pr.second).c_str());
		return G_SOURCE_CONTINUE;
	}, ui);
	g_signal_connect_data(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer d) {
		guint id = GPOINTER_TO_UINT(d); if (id) g_source_remove(id); win = nullptr;
	})), GUINT_TO_POINTER(tid), nullptr, static_cast<GConnectFlags>(0));
	gtk_box_pack_start(GTK_BOX(vb), add_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sc, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(win), vb); gtk_widget_show_all(win);
}


inline void show_translator_window() {
	static GtkWidget* win = nullptr;
	if (win && GTK_IS_WINDOW(win)) { gtk_window_present(GTK_WINDOW(win)); return; }
	win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "Quick Translator");
	gtk_window_set_icon_name(GTK_WINDOW(win), "accessories-dictionary");
	gtk_window_set_default_size(GTK_WINDOW(win), 440, 340);
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	g_signal_connect(win, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer) { win = nullptr; })), nullptr);

	GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
	GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget* src_cb = gtk_combo_box_text_new();
	GtkWidget* dst_cb = gtk_combo_box_text_new();
	const char* codes[11] = {"auto", "en", "hi", "gu", "es", "fr", "de", "ru", "ar", "ja", "zh-CN"};
	const char* names[11] = {"Auto-Detect", "English", "Hindi", "Gujarati", "Spanish", "French", "German", "Russian", "Arabic", "Japanese", "Chinese"};
	for (int i = 0; i < 11; ++i) {
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(src_cb), codes[i], names[i]);
		if (i > 0) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(dst_cb), codes[i], names[i]);
	}
	gtk_combo_box_set_active(GTK_COMBO_BOX(src_cb), 0);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(dst_cb), "en");
	GtkWidget* tr_btn = gtk_button_new_with_label("Translate");
	gtk_style_context_add_class(gtk_widget_get_style_context(tr_btn), "suggested-action");
	GtkWidget* sw_btn = gtk_button_new_with_label("⇄");
	gtk_widget_set_tooltip_text(sw_btn, "Swap Languages & Text");
	gtk_box_pack_start(GTK_BOX(top), src_cb, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(top), sw_btn, FALSE, FALSE, 2);
	gtk_box_pack_start(GTK_BOX(top), dst_cb, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(top), tr_btn, FALSE, FALSE, 0);

	GtkWidget* in_tv = gtk_text_view_new(); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(in_tv), GTK_WRAP_WORD_CHAR);
	GtkWidget* out_tv = gtk_text_view_new(); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(out_tv), GTK_WRAP_WORD_CHAR);
	gtk_text_view_set_editable(GTK_TEXT_VIEW(out_tv), FALSE);
	GtkWidget* sc1 = gtk_scrolled_window_new(nullptr, nullptr); gtk_container_add(GTK_CONTAINER(sc1), in_tv);
	GtkWidget* sc2 = gtk_scrolled_window_new(nullptr, nullptr); gtk_container_add(GTK_CONTAINER(sc2), out_tv);

	GtkWidget* cpy_b = gtk_button_new_with_label("Copy Translation");
	g_signal_connect(cpy_b, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		GtkTextBuffer* b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d));
		GtkTextIter s, e; gtk_text_buffer_get_bounds(b, &s, &e);
		gchar* t = gtk_text_buffer_get_text(b, &s, &e, FALSE);
		if (t && *t) { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t, -1); notify("Translation copied"); }
		g_free(t);
	})), out_tv);

	struct TrCtx { GtkWidget *scb, *dcb, *itv, *otv, *btn; };
	auto* tctx = new TrCtx{src_cb, dst_cb, in_tv, out_tv, tr_btn};
	g_signal_connect(sw_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = static_cast<TrCtx*>(d);
		const char* sid = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->scb));
		const char* did = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->dcb));
		if (sid && did && std::strcmp(sid, "auto") != 0) {
			std::string s_old(sid), d_old(did);
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(c->scb), d_old.c_str());
			gtk_combo_box_set_active_id(GTK_COMBO_BOX(c->dcb), s_old.c_str());
		}
		GtkTextBuffer* ob = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->otv));
		GtkTextIter s, e; gtk_text_buffer_get_bounds(ob, &s, &e);
		gchar* out_t = gtk_text_buffer_get_text(ob, &s, &e, FALSE);
		if (out_t && *out_t && out_t[0] != '(') {
			gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->itv)), out_t, -1);
			gtk_text_buffer_set_text(ob, "", -1);
		}
		g_free(out_t);
	})), tctx);
	g_signal_connect(in_tv, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
		if ((ev->state & GDK_CONTROL_MASK) && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
			gtk_button_clicked(GTK_BUTTON(d)); return TRUE;
		}
		return FALSE;
	})), tr_btn);
	g_object_set_data_full(G_OBJECT(win), "tctx", tctx, [](gpointer d){ delete static_cast<TrCtx*>(d); });
	g_signal_connect(tr_btn, "clicked", G_CALLBACK((+[](GtkButton*, gpointer d) {
		auto* c = static_cast<TrCtx*>(d);
		GtkTextBuffer* ib = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->itv));
		GtkTextIter s, e; gtk_text_buffer_get_bounds(ib, &s, &e);
		gchar* raw = gtk_text_buffer_get_text(ib, &s, &e, FALSE);
		std::string txt = raw ? raw : ""; g_free(raw);
		if (txt.empty()) return;
		const char* sl_p = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->scb));
		const char* tl_p = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->dcb));
		std::string sl = sl_p ? sl_p : "auto", tl = tl_p ? tl_p : "en";
		gtk_widget_set_sensitive(c->btn, FALSE);
		GtkWidget* oref = GTK_WIDGET(g_object_ref(c->otv));
		GtkWidget* bref = GTK_WIDGET(g_object_ref(c->btn));
		std::thread([txt, sl, tl, oref, bref]() {
			gchar* esc = g_uri_escape_string(txt.c_str(), nullptr, TRUE);
			std::string url = tpp_base64_decode("aHR0cHM6Ly90cmFuc2xhdGUuZ29vZ2xlYXBpcy5jb20vdHJhbnNsYXRlX2Evc2luZ2xlP2NsaWVudD1ndHgmc2w9") + sl + "&tl=" + tl + "&dt=t&q=" + (esc ? esc : "");
			g_free(esc);
			gchar* qu = g_shell_quote(url.c_str());
			std::string cmd = std::string("curl -fsSL --max-time 5 ") + (qu ? qu : url) + " 2>/dev/null || wget -qO- -T 5 " + (qu ? qu : url) + " 2>/dev/null";
			g_free(qu);
			gchar* out = nullptr; std::string res_txt;
			if (g_spawn_command_line_sync(("/bin/sh -c " + shell_quote_arg(cmd)).c_str(), &out, nullptr, nullptr, nullptr) && out) {
				std::string raw_j(out);
				size_t pos = raw_j.find("[[[\"");
				if (pos != std::string::npos) {
					pos += 4;
					while (pos < raw_j.size()) {
						size_t eq = pos;
						while (eq < raw_j.size() && !(raw_j[eq] == '"' && raw_j[eq - 1] != '\\')) ++eq;
						if (eq >= raw_j.size()) break;
						res_txt += raw_j.substr(pos, eq - pos);
						size_t nxt = raw_j.find("],[\"", eq);
						if (nxt == std::string::npos) break;
						pos = nxt + 4;
					}
				}
			}
			g_free(out);
			if (res_txt.empty()) res_txt = "(Translation unavailable — check internet connection)";
			struct DoneT { GtkWidget *otv, *btn; std::string text; };
			auto* dt = new DoneT{oref, bref, std::move(res_txt)};
			g_main_context_invoke(nullptr, +[](gpointer p) -> gboolean {
				std::unique_ptr<DoneT> h(static_cast<DoneT*>(p));
				if (GTK_IS_TEXT_VIEW(h->otv)) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(h->otv)), h->text.c_str(), -1);
				if (GTK_IS_WIDGET(h->btn)) gtk_widget_set_sensitive(h->btn, TRUE);
				g_object_unref(h->otv); g_object_unref(h->btn);
				return G_SOURCE_REMOVE;
			}, dt);
		}).detach();
	})), tctx);

	gtk_box_pack_start(GTK_BOX(vb), top, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sc1, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(vb), sc2, TRUE, TRUE, 0);
	gtk_box_pack_end(GTK_BOX(vb), cpy_b, FALSE, FALSE, 0);
	gtk_container_add(GTK_CONTAINER(win), vb); gtk_widget_show_all(win);
}

inline GtkWidget* build_utility_bar() {
	if (!cfg().notes && !cfg().calculator && !cfg().alarm && !cfg().timer && !cfg().world_clock && !cfg().translator) return nullptr;
	GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	auto add_u = [&](const char* lbl, const char* tip, GCallback cb, gpointer d) {
		GtkWidget* b = gtk_button_new_with_label(lbl); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
		gtk_widget_set_tooltip_text(b, tip);
		g_signal_connect(b, "clicked", cb, d); gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
	};
	if (cfg().notes) add_u("📝 Notes", "Color Sticky Notes (Max 10)", G_CALLBACK((+[](GtkButton*, gpointer){ show_notes_window(); })), nullptr);
	if (cfg().calculator) add_u("🧮 Calc", "Windows 7 Multi-Mode Calculator", G_CALLBACK((+[](GtkButton*, gpointer){ show_calculator_window(); })), nullptr);
	if (cfg().alarm) add_u("⏰ Alarm", "Alarms (12h/24h Clock Synced)", G_CALLBACK((+[](GtkButton*, gpointer){ show_alarm_timer_window(false); })), nullptr);
	if (cfg().timer) add_u("⏳ Timer", "Countdown Timer & Tally Counter", G_CALLBACK((+[](GtkButton*, gpointer){ show_alarm_timer_window(true); })), nullptr);
	if (cfg().world_clock) add_u("🌍 World", "World / City Clock", G_CALLBACK((+[](GtkButton*, gpointer){ show_world_clock_window(); })), nullptr);
	if (cfg().translator) add_u("🌐 Translate", "Quick Multi-Language Translator", G_CALLBACK((+[](GtkButton*, gpointer){ show_translator_window(); })), nullptr);
	GtkWidget* ab = gtk_label_new(""); gtk_widget_set_no_show_all(ab, TRUE);
	if (alarm_badge_ref() && G_IS_OBJECT(alarm_badge_ref())) g_object_remove_weak_pointer(G_OBJECT(alarm_badge_ref()), reinterpret_cast<gpointer*>(&alarm_badge_ref()));
	alarm_badge_ref() = ab; g_object_add_weak_pointer(G_OBJECT(ab), reinterpret_cast<gpointer*>(&alarm_badge_ref()));
	GtkWidget* tb = gtk_label_new(""); gtk_widget_set_no_show_all(tb, TRUE);
	if (timer_badge_ref() && G_IS_OBJECT(timer_badge_ref())) g_object_remove_weak_pointer(G_OBJECT(timer_badge_ref()), reinterpret_cast<gpointer*>(&timer_badge_ref()));
	timer_badge_ref() = tb; g_object_add_weak_pointer(G_OBJECT(tb), reinterpret_cast<gpointer*>(&timer_badge_ref()));
	gtk_box_pack_end(GTK_BOX(hb), tb, FALSE, FALSE, 4);
	gtk_box_pack_end(GTK_BOX(hb), ab, FALSE, FALSE, 4);
	sync_status_badges();
	return hb;
}

inline void on_config_changed() {
	bool on = cfg().enabled;
	if (!on || !cfg().notes) {
		save_notes();
		std::vector<StickyNote>().swap(notes_list());
	}
	if (!on || !cfg().alarm) {
		save_alarms();
		std::vector<AlarmItem>().swap(alarms());
	}
	if (!on || !cfg().alarm_actions) {
		sync_rtc_wakealarm();
	}
	if (!on || !cfg().world_clock) {
		save_world_cities();
		std::vector<WorldCity>().swap(world_cities());
	}
	if (!on) {
		save_priorities();
		app_priorities().clear();
		countdown_run() = false;
		countdown_sec() = 0;
		tally_count() = 0;
	}
	sync_status_badges();
	if (!on) malloc_trim(0);
}
} // namespace startmenu_service


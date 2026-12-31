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
#include "xfce_integration.hpp"

namespace startmenu_service {

struct Config {
	bool enabled = false;
	bool notes = false;
	bool calculator = false;
	bool alarm = false;
	bool timer = false;
	bool android_menu = false;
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
inline void notify(const std::string& m) { if (osd_cb()) osd_cb()(m); }

struct StickyNote { std::string color = "#fef08a"; std::string text; };
inline std::vector<StickyNote>& notes_list() { static std::vector<StickyNote> v; return v; }
inline std::unordered_map<std::string, int>& app_priorities() { static std::unordered_map<std::string, int> m; return m; }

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
		gtk_css_provider_load_from_data(ccss,
			"window.tpp-win7-calc entry { font-size: 18px; font-weight: bold; padding: 6px 8px; } "
			"window.tpp-win7-calc button.w7-num { font-weight: bold; } "
			"window.tpp-win7-calc button.w7-mem { font-size: 11px; opacity: 0.85; }",
			-1, nullptr);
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
			GtkCssProvider* cp = gtk_css_provider_new();
			std::string css = "box, textview, text { background-color: " + nl[i].color + "; color: #1e293b; border-radius: 6px; padding: 4px; }";
			gtk_css_provider_load_from_data(cp, css.c_str(), -1, nullptr);
			gtk_style_context_add_provider(gtk_widget_get_style_context(card), GTK_STYLE_PROVIDER(cp), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
			g_object_unref(cp);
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
	gtk_combo_box_set_active(GTK_COMBO_BOX(mode_cb), 0);

	GtkWidget* hist_cb = gtk_combo_box_text_new();
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(hist_cb), "History Tape (Select to recall)...");
	gtk_combo_box_set_active(GTK_COMBO_BOX(hist_cb), 0);
	GtkWidget* disp = gtk_entry_new();
	gtk_entry_set_alignment(GTK_ENTRY(disp), 1.0f);
	gtk_entry_set_text(GTK_ENTRY(disp), "0");
	gtk_editable_set_editable(GTK_EDITABLE(disp), FALSE);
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

	struct CalcState { double acc = 0, mem = 0; char op = 0; int base = 10; int bits = 64; bool rad = false; bool fresh = true; GtkWidget *disp, *blbl, *hcb; };
	auto* cs = new CalcState{0, 0, 0, 10, 64, false, true, disp, base_lbl, hist_cb};
	g_object_set_data_full(G_OBJECT(win), "cs", cs, [](gpointer d){ delete static_cast<CalcState*>(d); });

	auto parse_val = +[](CalcState* s) -> double {
		const char* txt = gtk_entry_get_text(GTK_ENTRY(s->disp));
		if (s->base == 10) return std::atof(txt);
		return static_cast<double>(std::strtoll(txt, nullptr, s->base));
	};
	auto sync_disp = +[](CalcState* s, double v) {
		uint64_t mask = (s->bits == 8) ? 0xFFULL : (s->bits == 16 ? 0xFFFFULL : (s->bits == 32 ? 0xFFFFFFFFULL : ~0ULL));
		long long iv = static_cast<long long>(static_cast<uint64_t>(static_cast<long long>(v)) & mask);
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
			double v = x->pv(x->s); x->s->base = x->b; x->sd(x->s, v);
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
				} else if (k == "C" || k == "CE") { s->acc = 0; s->op = 0; s->fresh = true; x->sync(s, 0); }
				else if (k == "←") { std::string t = gtk_entry_get_text(GTK_ENTRY(s->disp)); if (t.size() > 1) t.pop_back(); else t = "0"; gtk_entry_set_text(GTK_ENTRY(s->disp), t.c_str()); x->sync(s, x->pv(s)); }
				else if (k == "Deg") s->rad = false; else if (k == "Rad") s->rad = true;
				else if (k == "Qword" || k == "Dword" || k == "Word" || k == "Byte") { s->bits = (k == "Byte") ? 8 : (k == "Word" ? 16 : (k == "Dword" ? 32 : 64)); x->sync(s, cur); }
				else if (k == "±") x->sync(s, -cur); else if (k == "√") x->sync(s, cur >= 0 ? std::sqrt(cur) : 0);
				else if (k == "³√x") x->sync(s, std::cbrt(cur)); else if (k == "1/x") x->sync(s, cur != 0 ? 1.0 / cur : 0);
				else if (k == "x²") x->sync(s, cur * cur); else if (k == "x³") x->sync(s, cur * cur * cur);
				else if (k == "10^x") x->sync(s, std::pow(10.0, cur)); else if (k == "Int") x->sync(s, std::trunc(cur));
				else if (k == "n!") { double f = 1; for (int i = 2; i <= std::min(170, int(cur)); ++i) f *= i; x->sync(s, f); }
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
						if (k == "=" && s->hcb) { char hb[128]; std::snprintf(hb, sizeof(hb), "%.8g %c %.8g = %.10g", prev_a, s->op, cur, s->acc); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(s->hcb), hb); }
					} else s->acc = cur;
					x->sync(s, s->acc);
					s->op = (k == "=") ? 0 : (k == "And" ? '&' : (k == "Or" ? '|' : (k == "Xor" ? '^' : (k == "Lsh" ? '<' : (k == "Rsh" ? '>' : (k == "Mod" ? 'M' : (k == "x^y" ? 'P' : k[0])))))));
					s->fresh = true;
				}
			})), new KeyCtx{cs, b.id, parse_val, sync_disp}, [](gpointer d, GClosure*){ delete static_cast<KeyCtx*>(d); }, static_cast<GConnectFlags>(0));
			gtk_grid_attach(GTK_GRID(gr), btn, b.c, b.r, b.cs, b.rs);
		}
		return gr;
	};
	gtk_stack_add_named(GTK_STACK(stack), make_win7_grid(0), "0");
	gtk_stack_add_named(GTK_STACK(stack), make_win7_grid(1), "1");
	gtk_stack_add_named(GTK_STACK(stack), make_win7_grid(2), "2");

	// Unit Conversion Tab ("3") — Multi-Category From/To Converter
	GtkWidget* uvb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget* ucat = gtk_combo_box_text_new();
	const char* ucats[9] = {"Length", "Weight / Mass", "Temperature", "Data Size", "Area", "Volume", "Speed", "Time", "Energy"};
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
			{1.0, 1000.0, 4.184, 4184.0, 3600000.0}                        // Energy -> J
		};
		if (cat == 2) {
			double cel = (fi == 0) ? v : (fi == 1 ? (v - 32.0) * 5.0 / 9.0 : v - 273.15);
			r = (ti == 0) ? cel : (ti == 1 ? (cel * 9.0 / 5.0 + 32.0) : cel + 273.15);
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
			{"Joule (J)", "Kilojoule (kJ)", "Calorie (cal)", "Kilocalorie (kcal)", "Kilowatt-hour (kWh)"}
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
	gtk_combo_box_set_active(GTK_COMBO_BOX(ucat), 0);
	uc->refill(uc);
	g_signal_connect(ucat, "changed", G_CALLBACK((+[](GtkComboBox*, gpointer d){ auto* c = static_cast<UnitCtx*>(d); c->refill(c); })), uc);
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
	g_object_set_data(G_OBJECT(stack), "disp_w", disp);
	g_object_set_data(G_OBJECT(stack), "hist_w", hist_cb);
	g_signal_connect(mode_cb, "changed", G_CALLBACK((+[](GtkComboBox* cb, gpointer d) {
		int idx = gtk_combo_box_get_active(cb);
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
	gtk_box_pack_start(GTK_BOX(vb), disp, FALSE, FALSE, 0);
	g_signal_connect(win, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
		GtkEntry* e = GTK_ENTRY(d);
		GtkWidget* stk = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(e), "calc_stack"));
		const char* vname = stk ? gtk_stack_get_visible_child_name(GTK_STACK(stk)) : "0";
		if (vname && (vname[0] == '3' || vname[0] == '4')) return FALSE;
		std::string cur = gtk_entry_get_text(e);
		if (ev->keyval >= GDK_KEY_0 && ev->keyval <= GDK_KEY_9) {
			char ch = char('0' + (ev->keyval - GDK_KEY_0));
			gtk_entry_set_text(e, (cur == "0" ? std::string(1, ch) : cur + ch).c_str()); return TRUE;
		}
		if (ev->keyval == GDK_KEY_BackSpace) {
			gtk_entry_set_text(e, cur.size() > 1 ? cur.substr(0, cur.size() - 1).c_str() : "0"); return TRUE;
		}
		if (ev->keyval == GDK_KEY_Escape) { gtk_entry_set_text(e, "0"); return TRUE; }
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
	gtk_box_pack_start(GTK_BOX(vb), base_row, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(vb), stack, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(win), vb);
	gtk_widget_show_all(win);
}

struct AlarmItem { int hh = 8, mm = 0; bool enabled = true; int last_fired_day = -1; };
inline std::vector<AlarmItem>& alarms() { static std::vector<AlarmItem> v; return v; }
inline int& countdown_sec() { static int s = 0; return s; }
inline bool& countdown_run() { static bool r = false; return r; }
inline int& tally_count() { static int c = 0; return c; }


inline void save_alarms() {
	if (ThunarConfig::safe_mode_ref()) return;
	std::ostringstream out;
	for (const auto& a : alarms())
		out << a.hh << ":" << a.mm << ":" << (a.enabled ? 1 : 0) << "\n";
	static DebouncedDiskFile af;
	af.queue(data_dir() / "alarms.ini", out.str());
}

inline void load_alarms() {
	alarms().clear();
	std::ifstream in(data_dir() / "alarms.ini");
	std::string ln;
	while (std::getline(in, ln)) {
		int h = 0, m = 0, en = 1;
		if (std::sscanf(ln.c_str(), "%d:%d:%d", &h, &m, &en) >= 2)
			alarms().push_back({std::clamp(h, 0, 23), std::clamp(m, 0, 59), en != 0, -1});
	}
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
	if (!init_loaded) { init_loaded = true; if (alarms().empty()) load_alarms(); }
	if (cfg().alarm && !alarms().empty()) {
		time_t now = time(nullptr); struct tm tb{}; localtime_r(&now, &tb);
		int day_key = tb.tm_year * 400 + tb.tm_yday;
		for (auto& a : alarms()) {
			if (a.enabled && a.hh == tb.tm_hour && a.mm == tb.tm_min && a.last_fired_day != day_key) {
				a.last_fired_day = day_key;
				std::string msg_s = "⏰ Alarm (" + format_alarm_time(a.hh, a.mm) + ")!"; const char* buf = msg_s.c_str();
				notify(buf);
				g_spawn_command_line_async("canberra-gtk-play -i alarm-clock-elapsed >/dev/null 2>&1 || paplay /usr/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga >/dev/null 2>&1 || printf '\\a'", nullptr);
				GtkWidget* md = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "%s", buf);
				gtk_window_set_keep_above(GTK_WINDOW(md), TRUE);
				g_signal_connect(md, "response", G_CALLBACK(gtk_widget_destroy), nullptr);
				gtk_widget_show_all(md);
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
		if (alarms().empty()) load_alarms();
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
		GtkWidget* addb = gtk_button_new_with_label("+ Add Alarm");
		GtkWidget* alist = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		struct AlUI { GtkWidget *h, *m, *ap, *list; bool is24; void(*ref)(AlUI*) = nullptr; };
		auto* aui = new AlUI{hsp, msp, ap_cb, alist, is24, nullptr};
		g_object_set_data_full(G_OBJECT(win), "aui", aui, [](gpointer d){ delete static_cast<AlUI*>(d); });
		aui->ref = +[](AlUI* u) {
			GList* ch = gtk_container_get_children(GTK_CONTAINER(u->list));
			for (GList* l = ch; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
			g_list_free(ch);
			for (size_t i = 0; i < alarms().size(); ++i) {
				GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
				std::string b_str = format_alarm_time(alarms()[i].hh, alarms()[i].mm); const char* b = b_str.c_str();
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
			alarms().push_back({h, m, true, -1});
			save_alarms(); u->ref(u);
		})), aui);
		aui->ref(aui);
		gtk_box_pack_start(GTK_BOX(row), hsp, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(row), msp, FALSE, FALSE, 0); if (!is24) gtk_box_pack_start(GTK_BOX(row), ap_cb, FALSE, FALSE, 0); else gtk_widget_destroy(ap_cb);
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

inline GtkWidget* build_utility_bar() {
	if (!cfg().notes && !cfg().calculator && !cfg().alarm && !cfg().timer) return nullptr;
	GtkWidget* hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	auto add_u = [&](const char* lbl, GCallback cb, gpointer d) {
		GtkWidget* b = gtk_button_new_with_label(lbl); gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
		g_signal_connect(b, "clicked", cb, d); gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
	};
	if (cfg().notes) add_u("📝 Notes", G_CALLBACK((+[](GtkButton*, gpointer){ show_notes_window(); })), nullptr);
	if (cfg().calculator) add_u("🧮 Calc", G_CALLBACK((+[](GtkButton*, gpointer){ show_calculator_window(); })), nullptr);
	if (cfg().alarm) add_u("⏰ Alarm", G_CALLBACK((+[](GtkButton*, gpointer){ show_alarm_timer_window(false); })), nullptr);
	if (cfg().timer) add_u("⏳ Timer", G_CALLBACK((+[](GtkButton*, gpointer){ show_alarm_timer_window(true); })), nullptr);
	GtkWidget* ab = gtk_label_new(""); gtk_widget_set_no_show_all(ab, TRUE);
	if (alarm_badge_ref()) g_object_remove_weak_pointer(G_OBJECT(alarm_badge_ref()), reinterpret_cast<gpointer*>(&alarm_badge_ref()));
	alarm_badge_ref() = ab; g_object_add_weak_pointer(G_OBJECT(ab), reinterpret_cast<gpointer*>(&alarm_badge_ref()));
	GtkWidget* tb = gtk_label_new(""); gtk_widget_set_no_show_all(tb, TRUE);
	if (timer_badge_ref()) g_object_remove_weak_pointer(G_OBJECT(timer_badge_ref()), reinterpret_cast<gpointer*>(&timer_badge_ref()));
	timer_badge_ref() = tb; g_object_add_weak_pointer(G_OBJECT(tb), reinterpret_cast<gpointer*>(&timer_badge_ref()));
	gtk_box_pack_end(GTK_BOX(hb), tb, FALSE, FALSE, 4);
	gtk_box_pack_end(GTK_BOX(hb), ab, FALSE, FALSE, 4);
	sync_status_badges();
	return hb;
}
} // namespace startmenu_service


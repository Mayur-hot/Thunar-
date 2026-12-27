#pragma once
#include <gtk/gtk.h>
#include <string>
#include <vector>

struct ClassicThemeItem {
	const char* id;
	const char* label;
};

inline const std::vector<ClassicThemeItem>& get_classic_themes() {
	static const std::vector<ClassicThemeItem> list = {
		{"win7", "Windows 7 (Aero Light)"},
		{"win7_dark", "Windows 7 (Aero Dark)"},
		{"system", "System Default"}
	};
	return list;
}

struct Win7Palette {
	const char* tok[18];
};

inline std::string build_win7_css(const Win7Palette& p) {
	static constexpr const char* kCssTpl =
		"@define-color theme_bg_color @0;@define-color theme_fg_color @3;"
		"@define-color theme_base_color @2;@define-color theme_text_color @3;"
		"@define-color theme_selected_bg_color @A;@define-color theme_selected_fg_color @B;"
		"window.background, dialog.background, paned, scrolledwindow, viewport { background-color: @0; color: @3; }"
		"box, grid { background-color: transparent; color: inherit; }"
		"frame { background-color: transparent; border: none; }"
		"frame > border { background-color: @2; border: 1px solid @4; border-radius: 3px; }"
		"frame scrolledwindow, frame viewport { background-color: transparent; border-radius: 3px; }"
		"frame button { background-image: none; background-color: transparent; border: 1px solid transparent; border-radius: 3px; padding: 2px 6px; box-shadow: none; }"
		"frame button:hover { border-color: @8; background-image: @7; }"
		"frame button:checked, frame button:active, frame button.suggested-action { border-color: @C; background-image: @9; color: @B; }"
		"headerbar { background-color: @D; background-image: none; border-bottom: 1px solid @4; padding: 0 6px; min-height: 36px; }"
		"window.maximized headerbar { border-radius: 0; }"
		".chrome-tab { background-image: @E; color: @3; border: 1px solid @4; border-bottom: none; border-radius: 6px 6px 0 0; padding: 1px 6px; margin-top: 4px; }"
		".chrome-tab > button { background-image: none; background-color: transparent; border: none; box-shadow: none; padding: 1px 4px; color: @3; }"
		".chrome-tab > button:checked { background-image: none; background-color: transparent; border: none; color: @3; font-weight: bold; }"
		".chrome-tab:checked, .chrome-tab.active { background-image: @F; color: @3; font-weight: bold; }"".chrome-tab.tab-grp-blue { border-top: 3px solid #3584e4; }"".chrome-tab.tab-grp-green { border-top: 3px solid #2ec27e; }"".chrome-tab.tab-grp-orange { border-top: 3px solid #ff7800; }"".chrome-tab.tab-grp-purple { border-top: 3px solid #9141ac; }"".chrome-tab.tab-grp-red { border-top: 3px solid #e01b24; }"
		".chrome-tab-close { padding: 0; margin: 0; min-width: 16px; min-height: 16px; border-radius: 999px; border: none; background-image: none; background-color: transparent; }"
		".chrome-tab-close:hover { background-color: rgba(220, 60, 60, 0.25); }"
		".chrome-tab:drop(active) { border-color: @C; background-image: @9; }"
		".chrome-new-tab { padding: 0; margin: 4px 2px 0 2px; min-width: 24px; min-height: 24px; border-radius: 999px; border: 1px solid transparent; background-image: none; background-color: transparent; color: @3; }"
		".chrome-new-tab:hover { border-color: @8; background-image: @7; color: @3; }"
		"headerbar button.titlebutton { padding: 2px; min-width: 24px; min-height: 24px; border-radius: 999px; border: 1px solid transparent; background-image: none; background-color: transparent; color: @3; }"
		"headerbar button.titlebutton:hover { border-color: @8; background-image: @7; }"
		"headerbar button.titlebutton.close:hover { border-color: #c94a4a; background-image: none; background-color: rgba(220, 60, 60, 0.85); color: #ffffff; }"
		"notebook, notebook > stack { background-color: @2; color: @3; }"
		"notebook > header, notebook > header.top, notebook > header > tabs { background-color: @D; background-image: none; border-bottom: 1px solid @4; }"
		"notebook > header > tabs > tab { background-image: @E; color: @3; border: 1px solid @4; border-bottom: none; border-radius: 3px 3px 0 0; padding: 3px 9px; margin-right: 2px; }"
		"notebook > header > tabs > tab:checked { background-image: @F; color: @3; font-weight: bold; }"
		"notebook > header > tabs > tab label, label { color: @3; }"
		"label:disabled, checkbutton:disabled label, radiobutton:disabled label, button:disabled, button:disabled label, entry:disabled, spinbutton:disabled, spinbutton:disabled entry, spinbutton:disabled button { opacity: 0.45; }"
		"list { background-color: @1; color: @3; }"
		"list > row, row { background-color: transparent; background-image: none; color: @3; }"
		"list > row:hover, row:hover, .tpp-panel list > row.tpp-row-hover { background-image: @7; }"
		"list > row:selected, list > row:selected label, row:selected, row:selected label { background-image: @9; color: @B; }"
		"button { background-image: @5; color: @3; border: 1px solid @6; border-radius: 4px; padding: 3px 9px; }"
		"button label { color: inherit; }"
		"button:hover { border-color: @8; background-image: @7; color: @3; }"
		"button:checked, button:active, button.suggested-action { background-image: @9; color: @B; border-color: @C; }"
		"button.suggested-action label { color: inherit; }"
		"entry, spinbutton, combobox button { background-color: @2; color: @3; border: 1px solid @4; border-radius: 3px; }""entry selection, label selection, textview text selection { background-color: @A; color: @B; }""checkbutton check, radiobutton radio { background-color: @2; background-image: none; border: 1px solid @6; color: @3; min-width: 14px; min-height: 14px; }""checkbutton check { border-radius: 3px; } radiobutton radio { border-radius: 999px; }""checkbutton check:checked, radiobutton radio:checked { background-image: @9; border-color: @C; color: @B; }"
		"treeview.view, iconview.view { background-color: @2; color: @3; }"
		"treeview.view > header > button { background-image: @5; color: @3; border: 1px solid @4; }"
		"treeview.view:selected, iconview.view:selected { background-image: @9; color: @B; border: 1px solid @C; border-radius: 10px; }"
		"flowboxchild { border: 1px solid transparent; border-radius: 6px; padding: 2px; }"
		"flowboxchild:hover { background-image: @7; border-color: @8; }"
		"flowboxchild:selected { background-image: @9; border-color: @C; }"
		"progressbar.win7-drive-bar trough { min-height: 13px; border-radius: 3px; border: 1px solid @4; background-color: @2; }"
		"progressbar.win7-drive-bar progress { min-height: 11px; border-radius: 2px; background-image: linear-gradient(to bottom, #49a5e8, #2478c4); }"
		"progressbar.win7-drive-bar-full progress { min-height: 11px; border-radius: 2px; background-image: linear-gradient(to bottom, #e85454, #c42424); }"
		"window.popup, window.popup > decoration, menu, .menu, .context-menu, popover, popover.background { background-color: @2; background-image: none; color: @3; border: 1px solid @4; }"
		"menu > menuitem, .menu > menuitem, menuitem { background-color: transparent; color: @3; }"
		"menu > menuitem label, .menu > menuitem label, menuitem label { color: @3; }"
		"menu > menuitem:hover, .menu > menuitem:hover, menuitem:hover { background-image: @9; color: @B; }"
		"menu > menuitem:hover label, .menu > menuitem:hover label, menuitem:hover label { color: @B; }"
		"statusbar { background-image: @F; color: @3; border-top: 1px solid @4; padding: 2px 8px; min-height: 24px; }"
		"statusbar frame, statusbar frame > border { background-color: transparent; background-image: none; border: none; border-radius: 0; box-shadow: none; padding: 0; }"
		"statusbar label, statusbar * { color: @3; font-size: 10pt; }"
		"tooltip, tooltip.background, .tooltip, tooltip > decoration { background-image: @F; background-color: @2; color: @3; border: 1px solid @4; border-radius: 3px; box-shadow: 0 2px 6px rgba(0,0,0,0.28); }"
		"tooltip box, tooltip label, .tooltip label { background-color: transparent; color: @3; text-shadow: none; }"
		"scrollbar { background-color: @0; border: none; }"
		"scrollbar trough { background-image: @G; border: 1px solid @4; border-radius: 3px; }"
		"scrollbar slider { background-image: @H; border: 1px solid @6; border-radius: 3px; min-width: 12px; min-height: 12px; }"
		"scrollbar slider:hover { background-image: @7; border-color: @8; }"
		"scrollbar button { background-image: @5; color: @3; border: 1px solid @6; border-radius: 3px; min-width: 12px; min-height: 12px; padding: 0; }"".tpp-panel { background-image: @F; background-color: @D; color: @3; border-top: 1px solid @4; border-bottom: 1px solid @4; }"".tpp-panel button { background-image: none; background-color: transparent; border: 1px solid transparent; border-radius: 4px; padding: 0 6px; min-height: 0; color: @3; transition: background-color 90ms ease, border-color 90ms ease; }"".tpp-panel button:hover { background-image: @7; border-color: @8; }"".tpp-panel button.tpp-dnd-guide { border-left: 3px solid @C; background-image: @9; }"".tpp-panel button.tpp-ws-cell.tpp-ws-active, .tpp-panel.w11-panel button.tpp-ws-cell.tpp-ws-active { background-image: none; background-color: #1e78d6; color: #ffffff; border-color: #7cc4ff; border-bottom: 2px solid #ffffff; font-weight: bold; }"".tpp-panel button:checked, .tpp-task-active { background-image: @9; border-color: @C; color: @B; box-shadow: inset 0 -3px 0 @C, inset 0 1px 0 rgba(255,255,255,0.35); }"".tpp-panel button.tpp-show-desk, .tpp-panel.w11-panel button.tpp-show-desk { min-width: 4px; min-height: 4px; padding: 0; margin: 0; border: none; border-left: 1px solid @4; border-radius: 0; background-image: @5; }"".tpp-panel button.tpp-show-desk:hover { background-image: @7; border-color: @8; }.tpp-panel.w11-panel { border-radius: 0; padding: 2px 6px; }.tpp-panel.w11-panel button { border-radius: 6px; padding: 3px 8px; }.tpp-panel.w11-panel .tpp-task-btn { border-bottom: 2px solid rgba(120,170,230,0.45); border-radius: 6px; }.tpp-panel.w11-panel .tpp-task-active { border-bottom: 3px solid #4cc2ff; }.w11-start-pop frame { border-radius: 12px; }";

	std::string css;
	css.reserve(4096);
	for (const char* s = kCssTpl; *s; ++s) {
		if (*s == '@' && s[1]) {
			char c = *++s;
			int idx = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'H') ? (10 + c - 'A') : -1);
			if (idx >= 0) { css += p.tok[idx]; continue; }
			css += '@';
		}
		css += *s;
	}
	return css;
}

inline void apply_win7_or_system_theme(const std::string& theme_id, bool = false) {
	static GtkCssProvider* theme_provider = nullptr;
	static gchar* orig_theme_name = nullptr;
	static gboolean orig_dark_pref = FALSE;
	static bool captured_orig = false;

	GdkScreen* screen = gdk_screen_get_default();
	GtkSettings* settings = gtk_settings_get_default();
	if (!screen || !settings) return;

	if (!captured_orig) {
		g_object_get(settings,
			"gtk-theme-name", &orig_theme_name,
			"gtk-application-prefer-dark-theme", &orig_dark_pref,
			nullptr);
		captured_orig = true;
	}

	static bool tab_grp_css_added = false;
	if (!tab_grp_css_added) {
		tab_grp_css_added = true;
		GtkCssProvider* gprov = gtk_css_provider_new();
		gtk_css_provider_load_from_data(gprov,
			".chrome-tab.tab-grp-blue { border-top: 3px solid #3584e4; }"
			".chrome-tab.tab-grp-green { border-top: 3px solid #2ec27e; }"
			".chrome-tab.tab-grp-orange { border-top: 3px solid #ff7800; }"
			".chrome-tab.tab-grp-purple { border-top: 3px solid #9141ac; }"
			".chrome-tab.tab-grp-red { border-top: 3px solid #e01b24; }", -1, nullptr);
		gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(gprov), GTK_STYLE_PROVIDER_PRIORITY_USER + 20);
		g_object_unref(gprov);
	}

	if (theme_provider) {
		gtk_style_context_remove_provider_for_screen(screen, GTK_STYLE_PROVIDER(theme_provider));
		g_object_unref(theme_provider);
		theme_provider = nullptr;
	}

	static constexpr Win7Palette kLight = {{
		"#eef4fb", "#f3f7fc", "#ffffff", "#142233", "#9bb4ce",
		"linear-gradient(to bottom, #f7fbff 0%, #eaf3fc 49%, #d8e8f8 51%, #e8f2fc 100%)", "#708ba8",
		"linear-gradient(to bottom, #eaf6fd 0%, #d9f0fc 49%, #bee6fd 51%, #a7d9f5 100%)", "#3c7fb1",
		"linear-gradient(to bottom, #dcebfc, #c1defb)", "#7da2ce", "#0f253d", "#7da2ce",
		"#dce8f6", "linear-gradient(to bottom, #f4f8fd, #dce8f6)",
		"linear-gradient(to bottom, #ffffff, #eef5fd)",
		"linear-gradient(to right, #e4ecf5, #f4f8fc)",
		"linear-gradient(to right, #f7fbff 0%, #e4effb 49%, #cde1f7 51%, #e1eefb 100%)"
	}};
	static constexpr Win7Palette kDark = {{
		"#131c28", "#16202e", "#101722", "#e4eef9", "#2f4766",
		"linear-gradient(to bottom, #263952 0%, #1d2d42 49%, #162335 51%, #1c2c42 100%)", "#3b5980",
		"linear-gradient(to bottom, #2f4b70 0%, #243b59 49%, #1c2f47 51%, #263f5e 100%)", "#5ca4e6",
		"linear-gradient(to bottom, #2b5485, #1d3c63)", "#3b78b8", "#ffffff", "#5ca4e6",
		"#0d141d", "linear-gradient(to bottom, #1b283a, #121c29)",
		"linear-gradient(to bottom, #23354d, #172333)",
		"linear-gradient(to right, #101822, #182332)",
		"linear-gradient(to right, #2b415e 0%, #22344d 49%, #1a293d 51%, #23364f 100%)"
	}};

	std::string css;
	bool want_dark = false;
	if (theme_id == "win7") {
		css = build_win7_css(kLight) +
			".win7-desk-item label { color: #0f253d; background-color: rgba(240, 247, 255, 0.62); text-shadow: 0 1px 2px rgba(255, 255, 255, 1.0), 0 0 5px rgba(255, 255, 255, 0.95), 1px 1px 3px rgba(255, 255, 255, 0.9); }"
			".win7-desk-item.win7-desk-selected label { background-color: transparent; color: #ffffff; text-shadow: 0 1px 2px rgba(0, 0, 0, 0.95); }";
	} else if (theme_id == "win7_dark") {
		want_dark = true;
		css = build_win7_css(kDark) +
			"menu separator, .menu separator, menuitem separator { background-color: #4f6f99; min-height: 1px; margin: 4px 6px; }";
	}

	if (css.empty()) {
		gboolean cur_dark = orig_dark_pref;
		gchar* cur_thm = nullptr;
		g_object_get(settings, "gtk-theme-name", &cur_thm, "gtk-application-prefer-dark-theme", &cur_dark, nullptr);
		std::string thm_s = (cur_thm && *cur_thm) ? cur_thm : (orig_theme_name ? orig_theme_name : "Adwaita");
		g_object_set(settings,
			"gtk-theme-name", thm_s.c_str(),
			"gtk-application-prefer-dark-theme", cur_dark,
			nullptr);
		g_free(cur_thm);
		std::string low_t = thm_s;
		for (char& ch : low_t) if (ch >= 'A' && ch <= 'Z') ch += ('a' - 'A');
		bool is_dark_sys = (cur_dark != FALSE) || (low_t.find("dark") != std::string::npos) || (low_t.find("noir") != std::string::npos) || (low_t.find("black") != std::string::npos);
		std::string sb_css = "statusbar { padding: 2px 8px; min-height: 24px; } statusbar label, statusbar * { font-size: 10pt; } ";
		css = sb_css + (is_dark_sys
			? ".tpp-panel { background-image: none; background-color: #1b222c; color: #e6edf5; border-top: 1px solid rgba(255,255,255,0.14); border-bottom: 1px solid rgba(255,255,255,0.14); } .tpp-panel label, .tpp-panel button { color: #e6edf5; } .tpp-panel frame > border { background-color: #1e2631; border: 1px solid rgba(255,255,255,0.18); } .tpp-panel entry { background-color: #141920; color: #e6edf5; border: 1px solid rgba(255,255,255,0.20); } iconview.view:selected, treeview.view:selected { border-radius: 10px; } .tpp-panel list > row:hover, .tpp-panel list > row.tpp-row-hover { background-color: rgba(53, 132, 228, 0.30); border-radius: 4px; }"
			: ".tpp-panel { background-image: none; background-color: #e9eef5; color: #16202c; border-top: 1px solid rgba(0,0,0,0.16); border-bottom: 1px solid rgba(0,0,0,0.16); } .tpp-panel label, .tpp-panel button { color: #16202c; } .tpp-panel frame > border { background-color: #f4f7fb; border: 1px solid rgba(0,0,0,0.18); } .tpp-panel entry { background-color: #ffffff; color: #16202c; border: 1px solid rgba(0,0,0,0.22); } iconview.view:selected, treeview.view:selected { border-radius: 10px; } .tpp-panel list > row:hover, .tpp-panel list > row.tpp-row-hover { background-color: rgba(53, 132, 228, 0.22); border-radius: 4px; }");
		theme_provider = gtk_css_provider_new();
		gtk_css_provider_load_from_data(theme_provider, css.c_str(), -1, nullptr);
		gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(theme_provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
		return;
	}

	g_object_set(settings,
		"gtk-application-prefer-dark-theme", want_dark ? TRUE : FALSE,
		nullptr);

	theme_provider = gtk_css_provider_new();
	gtk_css_provider_load_from_data(theme_provider, css.c_str(), -1, nullptr);
	gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(theme_provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
}


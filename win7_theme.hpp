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

inline std::string build_win7_css(
	const char* win_bg,
	const char* sidebar_bg,
	const char* view_bg,
	const char* fg,
	const char* border_col,
	const char* btn_bg,
	const char* btn_border,
	const char* btn_hover_bg,
	const char* btn_hover_border,
	const char* sel_grad,
	const char* sel_solid,
	const char* sel_fg,
	const char* sel_border,
	const char* tab_bar_bg,
	const char* tab_bg,
	const char* tab_active_bg,
	const char* scroll_trough_bg,
	const char* scroll_thumb_bg
) {
	std::string css;
	css += "@define-color theme_bg_color " + std::string(win_bg) + ";";
	css += "@define-color theme_fg_color " + std::string(fg) + ";";
	css += "@define-color theme_base_color " + std::string(view_bg) + ";";
	css += "@define-color theme_text_color " + std::string(fg) + ";";
	css += "@define-color theme_selected_bg_color " + std::string(sel_solid) + ";";
	css += "@define-color theme_selected_fg_color " + std::string(sel_fg) + ";";

	css += "window.background, dialog.background, paned, scrolledwindow, viewport { background-color: " + std::string(win_bg) + "; color: " + std::string(fg) + "; }";
	css += "box, grid { background-color: transparent; color: inherit; }";

	// Single-bordered rounded address bar frame without square corner bleed
	css += "frame { background-color: transparent; border: none; }";
	css += "frame > border { background-color: " + std::string(view_bg) + "; border: 1px solid " + std::string(border_col) + "; border-radius: 3px; }";
	css += "frame scrolledwindow, frame viewport { background-color: transparent; border-radius: 3px; }";
	css += "frame button { background-image: none; background-color: transparent; border: 1px solid transparent; border-radius: 3px; padding: 2px 6px; box-shadow: none; }";
	css += "frame button:hover { border-color: " + std::string(btn_hover_border) + "; background-image: " + std::string(btn_hover_bg) + "; }";
	css += "frame button:checked, frame button:active, frame button.suggested-action { border-color: " + std::string(sel_border) + "; background-image: " + std::string(sel_grad) + "; color: " + std::string(sel_fg) + "; }";

	// Notebook tabs
	css += "notebook, notebook > stack { background-color: " + std::string(view_bg) + "; color: " + std::string(fg) + "; }";
	css += "notebook > header, notebook > header.top, notebook > header > tabs { background-color: " + std::string(tab_bar_bg) + "; background-image: none; border-bottom: 1px solid " + std::string(border_col) + "; }";
	css += "notebook > header > tabs > tab { background-image: " + std::string(tab_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(border_col) + "; border-bottom: none; border-radius: 3px 3px 0 0; padding: 3px 9px; margin-right: 2px; }";
	css += "notebook > header > tabs > tab:checked { background-image: " + std::string(tab_active_bg) + "; color: " + std::string(fg) + "; font-weight: bold; }";
	css += "notebook > header > tabs > tab label, label { color: " + std::string(fg) + "; }";

	// Sidebar list
	css += "list { background-color: " + std::string(sidebar_bg) + "; color: " + std::string(fg) + "; }";
	css += "list > row, row { background-color: transparent; background-image: none; color: " + std::string(fg) + "; }";
	css += "list > row:hover, row:hover { background-image: " + std::string(btn_hover_bg) + "; }";
	css += "list > row:selected, list > row:selected label, row:selected, row:selected label { background-image: " + std::string(sel_grad) + "; color: " + std::string(sel_fg) + "; }";

	// Buttons & inputs
	css += "button { background-image: " + std::string(btn_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(btn_border) + "; border-radius: 4px; padding: 3px 9px; }";
	css += "button label { color: inherit; }";
	css += "button:hover { border-color: " + std::string(btn_hover_border) + "; background-image: " + std::string(btn_hover_bg) + "; color: " + std::string(fg) + "; }";
	css += "button:checked, button:active, button.suggested-action { background-image: " + std::string(sel_grad) + "; color: " + std::string(sel_fg) + "; border-color: " + std::string(sel_border) + "; }";
	css += "button.suggested-action label { color: inherit; }";
	css += "entry, spinbutton, combobox button { background-color: " + std::string(view_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(border_col) + "; border-radius: 3px; }";

	// File views & headers
	css += "treeview.view, iconview.view { background-color: " + std::string(view_bg) + "; color: " + std::string(fg) + "; }";
	css += "treeview.view > header > button { background-image: " + std::string(btn_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(border_col) + "; }";
	css += "treeview.view:selected, iconview.view:selected { background-image: " + std::string(sel_grad) + "; color: " + std::string(sel_fg) + "; border: 1px solid " + std::string(sel_border) + "; border-radius: 3px; }";

	// Context menus & popovers
	css += "window.popup, window.popup > decoration, menu, .menu, .context-menu, popover, popover.background { background-color: " + std::string(view_bg) + "; background-image: none; color: " + std::string(fg) + "; border: 1px solid " + std::string(border_col) + "; }";
	css += "menu > menuitem, .menu > menuitem, menuitem { background-color: transparent; color: " + std::string(fg) + "; }";
	css += "menu > menuitem label, .menu > menuitem label, menuitem label { color: " + std::string(fg) + "; }";
	css += "menu > menuitem:hover, .menu > menuitem:hover, menuitem:hover { background-image: " + std::string(sel_grad) + "; color: " + std::string(sel_fg) + "; }";
	css += "menu > menuitem:hover label, .menu > menuitem:hover label, menuitem:hover label { color: " + std::string(sel_fg) + "; }";

	// Statusbar (flat bottom bar, no textbox frame)
	css += "statusbar { background-image: " + std::string(tab_active_bg) + "; color: " + std::string(fg) + "; border-top: 1px solid " + std::string(border_col) + "; padding: 1px 6px; }";
	css += "statusbar frame, statusbar frame > border { background-color: transparent; background-image: none; border: none; border-radius: 0; box-shadow: none; padding: 0; }";
	css += "statusbar label { color: " + std::string(fg) + "; }";

	// Tooltips
	css += "tooltip, tooltip.background, .tooltip, tooltip > decoration { background-image: " + std::string(tab_active_bg) + "; background-color: " + std::string(view_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(border_col) + "; border-radius: 3px; box-shadow: 0 2px 6px rgba(0,0,0,0.28); }";
	css += "tooltip box, tooltip label, .tooltip label { background-color: transparent; color: " + std::string(fg) + "; text-shadow: none; }";

	// Scrollbars
	css += "scrollbar { background-color: " + std::string(win_bg) + "; border: none; }";
	css += "scrollbar trough { background-image: " + std::string(scroll_trough_bg) + "; border: 1px solid " + std::string(border_col) + "; border-radius: 3px; }";
	css += "scrollbar slider { background-image: " + std::string(scroll_thumb_bg) + "; border: 1px solid " + std::string(btn_border) + "; border-radius: 3px; min-width: 12px; min-height: 12px; }";
	css += "scrollbar slider:hover { background-image: " + std::string(btn_hover_bg) + "; border-color: " + std::string(btn_hover_border) + "; }";
	css += "scrollbar button { background-image: " + std::string(btn_bg) + "; color: " + std::string(fg) + "; border: 1px solid " + std::string(btn_border) + "; border-radius: 3px; min-width: 12px; min-height: 12px; padding: 0; }";

	return css;
}

inline void apply_win7_or_system_theme(const std::string& theme_id, bool is_desktop_mode = false) {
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

	if (theme_provider) {
		gtk_style_context_remove_provider_for_screen(screen, GTK_STYLE_PROVIDER(theme_provider));
		g_object_unref(theme_provider);
		theme_provider = nullptr;
	}

	std::string css;
	bool want_dark = false;

	if (theme_id == "win7") {
		want_dark = false;
		css = build_win7_css(
			"#eef4fb", "#f3f7fc", "#ffffff", "#142233", "#9bb4ce",
			"linear-gradient(to bottom, #f7fbff 0%, #eaf3fc 49%, #d8e8f8 51%, #e8f2fc 100%)", "#708ba8",
			"linear-gradient(to bottom, #eaf6fd 0%, #d9f0fc 49%, #bee6fd 51%, #a7d9f5 100%)", "#3c7fb1",
			"linear-gradient(to bottom, #dcebfc, #c1defb)", "#7da2ce", "#0f253d", "#7da2ce",
			"#dce8f6", "linear-gradient(to bottom, #f4f8fd, #dce8f6)",
			"linear-gradient(to bottom, #ffffff, #eef5fd)",
			"linear-gradient(to right, #e4ecf5, #f4f8fc)",
			"linear-gradient(to right, #f7fbff 0%, #e4effb 49%, #cde1f7 51%, #e1eefb 100%)"
		);
	} else if (theme_id == "win7_dark") {
		want_dark = true;
		css = build_win7_css(
			"#131c28", "#16202e", "#101722", "#e4eef9", "#2f4766",
			"linear-gradient(to bottom, #263952 0%, #1d2d42 49%, #162335 51%, #1c2c42 100%)", "#3b5980",
			"linear-gradient(to bottom, #2f4b70 0%, #243b59 49%, #1c2f47 51%, #263f5e 100%)", "#5ca4e6",
			"linear-gradient(to bottom, #2b5485, #1d3c63)", "#3b78b8", "#ffffff", "#5ca4e6",
			"#0d141d", "linear-gradient(to bottom, #1b283a, #121c29)",
			"linear-gradient(to bottom, #23354d, #172333)",
			"linear-gradient(to right, #101822, #182332)",
			"linear-gradient(to right, #2b415e 0%, #22344d 49%, #1a293d 51%, #23364f 100%)"
		);
		css += "menu separator, .menu separator, menuitem separator { background-color: #4f6f99; min-height: 1px; margin: 4px 6px; }";
	}

	if (css.empty()) {
		g_object_set(settings,
			"gtk-theme-name", orig_theme_name ? orig_theme_name : "Adwaita",
			"gtk-application-prefer-dark-theme", orig_dark_pref,
			nullptr);
		return;
	}

	g_object_set(settings,
		"gtk-theme-name", "Adwaita",
		"gtk-application-prefer-dark-theme", want_dark ? TRUE : FALSE,
		nullptr);

	if (is_desktop_mode) {
		css += "scrolledwindow, viewport, stack { background-color: transparent; }"
		       "iconview.view, treeview.view { background-color: transparent; color: #ffffff; text-shadow: 0 1px 2px rgba(0,0,0,0.95); }";
	}

	theme_provider = gtk_css_provider_new();
	gtk_css_provider_load_from_data(theme_provider, css.c_str(), -1, nullptr);
	gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(theme_provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
}

with open("main.cpp", "r", encoding="utf-8") as f:
    src = f.read()

s = src.find("static const GtkTargetEntry title_tab_dnd_targets")
if s == -1:
    s = src.find("static void rebuild_titlebar_tabs(AppState* app) y")
e = src.find("static void set_tab_pinned(", s)
assert s != -1 and e != -1
code = '''static const GtkTargetEntry title_tab_dnd_targets[] = {
	{ const_cast<gchar*>("thunar-tab-pill"), GTK_TARGET_SAME_APP, 1 },
	{ const_cast<gchar*>("text/uri-list"), 0, 2 }
};

static void rebuild_titlebar_tabs(AppState* app) {
	if (!app || !app->title_tab_box || !app->notebook) return;
	bool split_on = (app->secondary_notebook && gtk_widget_get_visible(app->secondary_notebook));
	gtk_notebook_set_show_tabs(GTK_NOTEBOOK(app->notebook), split_on);
	GtkWidget* sc = gtk_widget_get_parent(app->title_tab_box);
	if (sc) gtk_widget_set_visible(gtk_widget_get_parent(sc) ? gtk_widget_get_parent(sc) : sc, !split_on);
	if (split_on) return;
	GList* ch = gtk_container_get_children(GTK_CONTAINER(app->title_tab_box));
	for (GList* l = ch; l != nullptr; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
	g_list_free(ch);
	GtkNotebook* nb = GTK_NOTEBOOK(app->notebook);
	int cur = gtk_notebook_get_current_page(nb);
	for (int i = 0, n = gtk_notebook_get_n_pages(nb); i < n; ++i) {
		GtkWidget* pg = gtk_notebook_get_nth_page(nb, i);
		auto* tc = static_cast<TabContext*>(g_object_get_data(G_OBJECT(pg), "tab_ctx"));
		std::string title = (tc && !tc->current_path.empty())
			? (tc->current_path == "trash:///" ? "Trash" : fs::path(tc->current_path).filename().string()) : "Tab";
		if (title.empty()) title = "/";
		/* P1 */
	}
	gtk_widget_show_all(app->title_tab_box);
}

'''
p1 = '''GtkWidget* pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
		gtk_style_context_add_class(gtk_widget_get_style_context(pill), "chrome-tab");
		GtkWidget* btn = gtk_toggle_button_new();
		gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(btn), i == cur);
		GtkWidget* lbl = gtk_label_new(title.c_str());
		gtk_label_set_max_width_chars(GTK_LABEL(lbl), 18);
		gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
		gtk_container_add(GTK_CONTAINER(btn), lbl);
		GtkWidget* cbtn = gtk_button_new();
		GtkWidget* cimg = gtk_image_new_from_icon_name((tc && tc->pinned) ? "view-pin-symbolic" : "window-close-symbolic", GTK_ICON_SIZE_MENU);
		gtk_image_set_pixel_size(GTK_IMAGE(cimg), 12);
		gtk_container_add(GTK_CONTAINER(cbtn), cimg);
		gtk_widget_set_valign(cbtn, GTK_ALIGN_CENTER);
		gtk_widget_set_size_request(cbtn, 16, 16);
		gtk_button_set_relief(GTK_BUTTON(cbtn), GTK_RELIEF_NONE);
		gtk_style_context_add_class(gtk_widget_get_style_context(cbtn), "chrome-tab-close");
		auto* td = new TabHeaderData{app, pg};
		g_object_set_data_full(G_OBJECT(pill), "td", td, [](gpointer d) { delete static_cast<TabHeaderData*>(d); });
		/* P2 */'''
code = code.replace("/* P1 */", p1)
p2 = '''g_signal_connect(btn, "button-press-event", G_CALLBACK(+[](GtkWidget* w, GdkEventButton* ev, gpointer d) -> gboolean {
			if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) { close_tab_widget(static_cast<TabHeaderData*>(d)->app, static_cast<TabHeaderData*>(d)->page_widget); return TRUE; }
			return on_tab_header_button_press(w, ev, d);
		}), td);
		g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			int idx = gtk_notebook_page_num(GTK_NOTEBOOK(data->app->notebook), data->page_widget);
			if (idx >= 0) gtk_notebook_set_current_page(GTK_NOTEBOOK(data->app->notebook), idx);
		}), td);
		g_signal_connect(cbtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			auto* t = static_cast<TabContext*>(g_object_get_data(G_OBJECT(data->page_widget), "tab_ctx"));
			if (t && t->pinned) set_tab_pinned(data->app, data->page_widget, false);
			else close_tab_widget(data->app, data->page_widget);
		}), td);
		gtk_drag_source_set(btn, GDK_BUTTON1_MASK, title_tab_dnd_targets, 1, GDK_ACTION_MOVE);
		g_signal_connect(btn, "drag-data-get", G_CALLBACK(+[](GtkWidget*, GdkDragContext*, GtkSelectionData* sel, guint, guint, gpointer d) {
			auto* data = static_cast<TabHeaderData*>(d);
			gtk_selection_data_set(sel, gdk_atom_intern_static_string("thunar-tab-pill"), 8, reinterpret_cast<const guchar*>(&data->page_widget), sizeof(GtkWidget*));
		}), td);
		gtk_drag_dest_set(pill, GTK_DEST_DEFAULT_ALL, title_tab_dnd_targets, 2, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
		/* P3 */'''
code = code.replace("/* P2 */", p2)
p3 = '''g_signal_connect(pill, "drag-motion", G_CALLBACK(+[](GtkWidget* w, GdkDragContext* ctx, gint, gint, guint, gpointer d) -> gboolean {
			if (gtk_drag_dest_find_target(w, ctx, nullptr) == gdk_atom_intern_static_string("text/uri-list") && !g_object_get_data(G_OBJECT(w), "hover_tid")) {
				auto* pair = new std::pair<GtkWidget*, TabHeaderData*>(w, static_cast<TabHeaderData*>(d));
				guint tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 450, +[](gpointer p) -> gboolean {
					auto* pr = static_cast<std::pair<GtkWidget*, TabHeaderData*>*>(p);
					g_object_steal_data(G_OBJECT(pr->first), "hover_tid");
					int idx = gtk_notebook_page_num(GTK_NOTEBOOK(pr->second->app->notebook), pr->second->page_widget);
					if (idx >= 0) gtk_notebook_set_current_page(GTK_NOTEBOOK(pr->second->app->notebook), idx);
					return G_SOURCE_REMOVE;
				}, pair, [](gpointer p) { delete static_cast<std::pair<GtkWidget*, TabHeaderData*>*>(p); });
				g_object_set_data_full(G_OBJECT(w), "hover_tid", GUINT_TO_POINTER(tid), [](gpointer p) { if (p) g_source_remove(GPOINTER_TO_UINT(p)); });
			}
			return FALSE;
		}), td);
		g_signal_connect(pill, "drag-leave", G_CALLBACK(+[](GtkWidget* w, GdkDragContext*, guint, gpointer) { g_object_set_data(G_OBJECT(w), "hover_tid", nullptr); }), nullptr);
		g_signal_connect(pill, "drag-data-received", G_CALLBACK(+[](GtkWidget*, GdkDragContext* ctx, gint, gint, GtkSelectionData* sel, guint info, guint time, gpointer d) {
			auto* dst = static_cast<TabHeaderData*>(d);
			if (info == 1 && gtk_selection_data_get_length(sel) == sizeof(GtkWidget*)) {
				GtkWidget* sp = *reinterpret_cast<GtkWidget* const*>(gtk_selection_data_get_data(sel));
				int di = gtk_notebook_page_num(GTK_NOTEBOOK(dst->app->notebook), dst->page_widget);
				if (sp && sp != dst->page_widget && di >= 0) { gtk_notebook_reorder_child(GTK_NOTEBOOK(dst->app->notebook), sp, di); rebuild_titlebar_tabs(dst->app); }
				gtk_drag_finish(ctx, TRUE, FALSE, time);
			} else if (info == 2) {
				gchar** uris = gtk_selection_data_get_uris(sel);
				auto* tt = static_cast<TabContext*>(g_object_get_data(G_OBJECT(dst->page_widget), "tab_ctx"));
				if (uris && tt && !tt->current_path.empty()) { transfer_uris_to_target(dst->app, uris, tt->current_path, gdk_drag_context_get_selected_action(ctx) == GDK_ACTION_COPY); gtk_drag_finish(ctx, TRUE, FALSE, time); }
				else gtk_drag_finish(ctx, FALSE, FALSE, time);
				if (uris) g_strfreev(uris);
			} else gtk_drag_finish(ctx, FALSE, FALSE, time);
		}), td);
		gtk_box_pack_start(GTK_BOX(pill), btn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(pill), cbtn, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(app->title_tab_box), pill, FALSE, FALSE, 0);'''
code = code.replace("/* P3 */", p3)
with open("main.cpp", "w", encoding="utf-8") as f:
    f.write(src[:s] + code + src[e:])
print("All titlebar tab features patched successfully!")

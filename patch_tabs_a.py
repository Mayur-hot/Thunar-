with open("main.cpp", "r", encoding="utf-8") as f:
    src = f.read()

s = src.find("static const GtkTargetEntry title_tab_dnd_targets")
if s == -1:
    s = src.find("static void rebuild_titlebar_tabs(AppState* app) {")
e = src.find("static void set_tab_pinned(", s)
assert s != -1 and e != -1

part_a = '''static const GtkTargetEntry title_tab_dnd_targets[] = {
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
		/* TAB_PILL_BODY */
	}
	gtk_widget_show_all(app->title_tab_box);
}

'''
with open("main.cpp", "w", encoding="utf-8") as f:
    f.write(src[:s] + part_a + src[e:])
print("Step 1 OK")

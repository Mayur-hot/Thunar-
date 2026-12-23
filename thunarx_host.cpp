#include "thunarx_host.hpp"

std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);

const ThunarxApi* get_thunarx_api() {
	static bool probed = false;
	static ThunarxApi api;
	static bool ok = false;
	if (probed) return ok ? &api : nullptr;
	probed = true;
	for (const char* lib : {"libthunarx-3.so.0", "libthunarx-3.so"}) {
		api.mod = g_module_open(lib, G_MODULE_BIND_LAZY);
		if (api.mod) break;
	}
	if (!api.mod) return nullptr;
	auto sym = [&](const char* name, auto& fn) -> bool {
		return g_module_symbol(api.mod, name, reinterpret_cast<gpointer*>(&fn)) && fn != nullptr;
	};
	ok = sym("thunarx_file_info_get_type", api.file_info_get_type) &&
	     sym("thunarx_provider_plugin_get_type", api.provider_plugin_get_type) &&
	     sym("thunarx_menu_provider_get_type", api.menu_provider_get_type) &&
	     sym("thunarx_property_page_provider_get_type", api.property_page_provider_get_type) &&
	     sym("thunarx_renamer_provider_get_type", api.renamer_provider_get_type) &&
	     sym("thunarx_menu_provider_get_file_menu_items", api.menu_provider_get_file_menu_items) &&
	     sym("thunarx_menu_provider_get_folder_menu_items", api.menu_provider_get_folder_menu_items) &&
	     sym("thunarx_property_page_provider_get_pages", api.property_page_provider_get_pages) &&
	     sym("thunarx_property_page_get_label_widget", api.property_page_get_label_widget) &&
	     sym("thunarx_property_page_get_label", api.property_page_get_label) &&
	     sym("thunarx_renamer_provider_get_renamers", api.renamer_provider_get_renamers) &&
	     sym("thunarx_renamer_get_name", api.renamer_get_name) &&
	     sym("thunarx_renamer_process", api.renamer_process) &&
	     sym("thunarx_menu_get_items", api.menu_get_items) &&
	     sym("thunarx_menu_item_list_free", api.menu_item_list_free) &&
	     sym("thunarx_menu_item_activate", api.menu_item_activate);
	return ok ? &api : nullptr;
}

struct CppThunarxFileInfo { GObject parent_instance; GFile* location; GFileInfo* file_info; };
struct CppThunarxFileInfoClass { GObjectClass parent_class; };

static gchar* cpp_fi_get_name(ThunarxFileInfo* fi) { auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi); return s->location ? g_file_get_basename(s->location) : nullptr; }
static gchar* cpp_fi_get_uri(ThunarxFileInfo* fi) { auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi); return s->location ? g_file_get_uri(s->location) : nullptr; }
static gchar* cpp_fi_get_parent_uri(ThunarxFileInfo* fi) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	GFile* p = s->location ? g_file_get_parent(s->location) : nullptr;
	if (!p) return nullptr;
	gchar* u = g_file_get_uri(p); g_object_unref(p); return u;
}
static gchar* cpp_fi_get_uri_scheme(ThunarxFileInfo* fi) { auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi); return s->location ? g_file_get_uri_scheme(s->location) : nullptr; }
static gboolean cpp_fi_is_directory(ThunarxFileInfo* fi) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (s->file_info) return g_file_info_get_file_type(s->file_info) == G_FILE_TYPE_DIRECTORY;
	return s->location && g_file_query_file_type(s->location, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY;
}
static gchar* cpp_fi_get_mime_type(ThunarxFileInfo* fi) {
	if (cpp_fi_is_directory(fi)) return g_strdup("inode/directory");
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (!s->location) return g_strdup("application/octet-stream");
	gchar *fp = g_file_get_path(s->location), *bn = g_file_get_basename(s->location);
	std::string ct = (fp && bn) ? detect_file_content_type(fp, bn, true) : (bn ? detect_file_content_type("", bn, false) : "application/octet-stream");
	g_free(fp); g_free(bn);
	gchar* m = g_content_type_get_mime_type(ct.c_str());
	return m ? m : g_strdup(ct.c_str());
}
static gboolean cpp_fi_has_mime_type(ThunarxFileInfo* fi, const gchar* mt) {
	if (!mt) return FALSE;
	gchar* act = cpp_fi_get_mime_type(fi);
	if (!act) return FALSE;
	if (g_strcmp0(act, mt) == 0) { g_free(act); return TRUE; }
	gchar *ca = g_content_type_from_mime_type(act), *ct = g_content_type_from_mime_type(mt);
	gboolean ok = (ca && ct) ? g_content_type_is_a(ca, ct) : g_content_type_is_a(act, mt);
	g_free(ca); g_free(ct); g_free(act); return ok;
}
static GFileInfo* cpp_fi_get_file_info(ThunarxFileInfo* fi) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (!s->file_info && s->location) s->file_info = g_file_query_info(s->location, "standard::*,unix::*,access::*", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
	return s->file_info ? G_FILE_INFO(g_object_ref(s->file_info)) : nullptr;
}
static GFileInfo* cpp_fi_get_filesystem_info(ThunarxFileInfo* fi) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return s->location ? g_file_query_filesystem_info(s->location, "filesystem::*", nullptr, nullptr) : nullptr;
}
static GFile* cpp_fi_get_location(ThunarxFileInfo* fi) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return s->location ? G_FILE(g_object_ref(s->location)) : nullptr;
}
static void cpp_fi_iface_init(gpointer g_iface, gpointer) {
	auto* iface = static_cast<ThunarxFileInfoIface*>(g_iface);
	iface->get_name = cpp_fi_get_name; iface->get_uri = cpp_fi_get_uri; iface->get_parent_uri = cpp_fi_get_parent_uri;
	iface->get_uri_scheme = cpp_fi_get_uri_scheme; iface->get_mime_type = cpp_fi_get_mime_type; iface->has_mime_type = cpp_fi_has_mime_type;
	iface->is_directory = cpp_fi_is_directory; iface->get_file_info = cpp_fi_get_file_info; iface->get_filesystem_info = cpp_fi_get_filesystem_info;
	iface->get_location = cpp_fi_get_location;
}
static void cpp_fi_finalize(GObject* o) {
	auto* s = reinterpret_cast<CppThunarxFileInfo*>(o);
	if (s->location) g_object_unref(s->location);
	if (s->file_info) g_object_unref(s->file_info);
	G_OBJECT_CLASS(g_type_class_peek_parent(G_OBJECT_GET_CLASS(o)))->finalize(o);
}
static void cpp_fi_class_init(gpointer k, gpointer) { G_OBJECT_CLASS(k)->finalize = cpp_fi_finalize; }
static GType cpp_thunarx_file_info_get_type() {
	static GType tid = 0;
	if (!tid) {
		const ThunarxApi* api = get_thunarx_api();
		if (!api) return G_TYPE_INVALID;
		GTypeInfo ti{}; ti.class_size = sizeof(CppThunarxFileInfoClass); ti.class_init = cpp_fi_class_init; ti.instance_size = sizeof(CppThunarxFileInfo);
		tid = g_type_register_static(G_TYPE_OBJECT, "CppThunarxFileInfo", &ti, static_cast<GTypeFlags>(0));
		GInterfaceInfo ii{cpp_fi_iface_init, nullptr, nullptr};
		g_type_add_interface_static(tid, api->file_info_get_type(), &ii);
	}
	return tid;
}
ThunarxFileInfo* cpp_thunarx_file_info_new(const std::string& path) {
	GType tid = cpp_thunarx_file_info_get_type();
	if (tid == G_TYPE_INVALID) return nullptr;
	auto* obj = static_cast<CppThunarxFileInfo*>(g_object_new(tid, nullptr));
	obj->location = g_file_new_for_path(path.c_str());
	return reinterpret_cast<ThunarxFileInfo*>(obj);
}

struct CppThunarxModuleClass { GTypeModuleClass parent_class; };
static gboolean cpp_mod_load(GTypeModule* gm) {
	auto* s = reinterpret_cast<CppThunarxModule*>(gm);
	s->library = g_module_open(s->path.c_str(), G_MODULE_BIND_LAZY);
	if (!s->library) return FALSE;
	if (!g_module_symbol(s->library, "thunar_extension_initialize", reinterpret_cast<gpointer*>(&s->initialize)) ||
	    !g_module_symbol(s->library, "thunar_extension_shutdown", reinterpret_cast<gpointer*>(&s->shutdown)) ||
	    !g_module_symbol(s->library, "thunar_extension_list_types", reinterpret_cast<gpointer*>(&s->list_types))) {
		g_module_close(s->library); s->library = nullptr; return FALSE;
	}
	s->initialize(reinterpret_cast<ThunarxProviderPlugin*>(s));
	return TRUE;
}
static void cpp_mod_unload(GTypeModule* gm) {
	auto* s = reinterpret_cast<CppThunarxModule*>(gm);
	if (s->shutdown) s->shutdown();
	if (s->library) { g_module_close(s->library); s->library = nullptr; }
}
static gboolean cpp_pp_get_res(const ThunarxProviderPlugin*) { return TRUE; }
static void cpp_pp_set_res(ThunarxProviderPlugin*, gboolean) {}
static GType cpp_pp_reg_type(ThunarxProviderPlugin* p, GType par, const gchar* n, const GTypeInfo* i, GTypeFlags f) { return g_type_module_register_type(G_TYPE_MODULE(p), par, n, i, f); }
static void cpp_pp_add_iface(ThunarxProviderPlugin* p, GType it, GType ift, const GInterfaceInfo* ii) { g_type_module_add_interface(G_TYPE_MODULE(p), it, ift, ii); }
static GType cpp_pp_reg_enum(ThunarxProviderPlugin* p, const gchar* n, const GEnumValue* v) { return g_type_module_register_enum(G_TYPE_MODULE(p), n, v); }
static GType cpp_pp_reg_flags(ThunarxProviderPlugin* p, const gchar* n, const GFlagsValue* v) { return g_type_module_register_flags(G_TYPE_MODULE(p), n, v); }
static void cpp_pp_iface_init(gpointer g_iface, gpointer) {
	auto* iface = static_cast<ThunarxProviderPluginIface*>(g_iface);
	iface->get_resident = cpp_pp_get_res; iface->set_resident = cpp_pp_set_res; iface->register_type = cpp_pp_reg_type;
	iface->add_interface = cpp_pp_add_iface; iface->register_enum = cpp_pp_reg_enum; iface->register_flags = cpp_pp_reg_flags;
}
static void cpp_mod_class_init(gpointer k, gpointer) {
	GObjectClass* oc = G_OBJECT_CLASS(k);
	oc->get_property = +[](GObject*, guint id, GValue* v, GParamSpec* ps) { if (id == 1) g_value_set_boolean(v, TRUE); else G_OBJECT_WARN_INVALID_PROPERTY_ID(nullptr, id, ps); };
	oc->set_property = +[](GObject*, guint id, const GValue*, GParamSpec* ps) { if (id != 1) G_OBJECT_WARN_INVALID_PROPERTY_ID(nullptr, id, ps); };
	g_object_class_override_property(oc, 1, "resident");
	GTypeModuleClass* mc = G_TYPE_MODULE_CLASS(k);
	mc->load = cpp_mod_load; mc->unload = cpp_mod_unload;
}
GType cpp_thunarx_module_get_type(void) {
	static GType tid = 0;
	if (!tid) {
		const ThunarxApi* api = get_thunarx_api();
		if (!api) return G_TYPE_INVALID;
		GTypeInfo ti{}; ti.class_size = sizeof(CppThunarxModuleClass); ti.class_init = cpp_mod_class_init; ti.instance_size = sizeof(CppThunarxModule);
		tid = g_type_register_static(G_TYPE_TYPE_MODULE, "CppThunarxModule", &ti, static_cast<GTypeFlags>(0));
		GInterfaceInfo ii{cpp_pp_iface_init, nullptr, nullptr};
		g_type_add_interface_static(tid, api->provider_plugin_get_type(), &ii);
	}
	return tid;
}

ThunarxHost::~ThunarxHost() {
	std::unordered_set<GObject*> freed;
	for (auto* p : menu_providers) if (p && freed.insert(G_OBJECT(p)).second) g_object_unref(p);
	for (auto* p : property_page_providers) if (p && freed.insert(G_OBJECT(p)).second) g_object_unref(p);
	for (auto* r : renamers) if (r && freed.insert(G_OBJECT(r)).second) { if (GTK_IS_WIDGET(r)) gtk_widget_destroy(GTK_WIDGET(r)); g_object_unref(r); }
}

void ThunarxHost::load_directory(const std::string& dir_path, const std::unordered_set<std::string>& disabled) {
	last_dir = dir_path; disabled_set = disabled;
	std::error_code ec;
	if (!fs::exists(dir_path, ec) || !fs::is_directory(dir_path, ec)) return;
	bool has_enabled_so = false;
	for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
		if (entry.path().extension() != ".so") continue;
		std::string fn = entry.path().filename().string();
		if (!disabled.count(fn) && fn != "thunar-uca.so") { has_enabled_so = true; break; }
	}
	if (!has_enabled_so) return;
	const ThunarxApi* api = get_thunarx_api();
	if (!api) return;
	static std::unordered_map<std::string, CppThunarxModule*> global_mods;
	for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
		if (entry.path().extension() != ".so") continue;
		std::string fname = entry.path().filename().string();
		if (disabled.count(fname) || fname == "thunar-uca.so" || loaded_so_files.count(fname)) continue;
		CppThunarxModule* mod = nullptr;
		if (auto git = global_mods.find(fname); git != global_mods.end()) mod = git->second;
		else {
			GType mt = cpp_thunarx_module_get_type();
			if (mt == G_TYPE_INVALID) return;
			mod = static_cast<CppThunarxModule*>(g_object_new(mt, nullptr));
			mod->path = entry.path().string();
			g_type_module_set_name(G_TYPE_MODULE(mod), fname.c_str());
			if (!g_type_module_use(G_TYPE_MODULE(mod))) { g_object_unref(mod); continue; }
			global_mods[fname] = mod;
		}
		loaded_modules.push_back(G_TYPE_MODULE(mod)); loaded_so_files.insert(fname);
		const GType* types = nullptr; gint n_types = 0;
		if (mod->list_types) mod->list_types(&types, &n_types);
		for (gint i = 0; types && i < n_types; ++i) {
			bool is_m = g_type_is_a(types[i], api->menu_provider_get_type());
			bool is_p = g_type_is_a(types[i], api->property_page_provider_get_type());
			bool is_r = g_type_is_a(types[i], api->renamer_provider_get_type());
			if (!is_m && !is_p && !is_r) continue;
			GObject* prov = G_OBJECT(g_object_new(types[i], nullptr));
			if (!prov) continue;
			if (is_m) { menu_providers.push_back(reinterpret_cast<ThunarxMenuProvider*>(prov)); menu_provider_files.push_back(fname); }
			if (is_p) { property_page_providers.push_back(reinterpret_cast<ThunarxPropertyPageProvider*>(prov)); property_provider_files.push_back(fname); }
			if (is_r) {
				GList* rl = api->renamer_provider_get_renamers(reinterpret_cast<ThunarxRenamerProvider*>(prov));
				for (GList* l = rl; l; l = l->next) { g_object_ref_sink(l->data); renamers.push_back(reinterpret_cast<ThunarxRenamer*>(l->data)); renamer_files.push_back(fname); }
				g_list_free(rl);
				if (!is_m && !is_p) g_object_unref(prov);
			}
		}
	}
}

GtkWidget* ThunarxHost::build_gtk_item_from_thunarx(ThunarxMenuItem* titem, bool show_icons) {
	const ThunarxApi* api = get_thunarx_api();
	gchar *label = nullptr, *icon_name = nullptr; ThunarxMenu* submenu = nullptr; gboolean sensitive = TRUE;
	g_object_get(titem, "label", &label, "icon", &icon_name, "menu", &submenu, "sensitive", &sensitive, nullptr);
	GtkWidget* gitem = gtk_menu_item_new();
	GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	if (icon_name && *icon_name && show_icons) gtk_box_pack_start(GTK_BOX(hbox), gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
	GtkWidget* lbl = gtk_label_new_with_mnemonic(label ? label : "");
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);
	gtk_container_add(GTK_CONTAINER(gitem), hbox);
	gtk_widget_set_sensitive(gitem, sensitive);
	if (submenu && api) {
		GtkWidget* sub_gtk = gtk_menu_new();
		GList* subs = api->menu_get_items(submenu);
		for (GList* l = subs; l; l = l->next) gtk_menu_shell_append(GTK_MENU_SHELL(sub_gtk), build_gtk_item_from_thunarx(reinterpret_cast<ThunarxMenuItem*>(l->data), show_icons));
		api->menu_item_list_free(subs); gtk_menu_item_set_submenu(GTK_MENU_ITEM(gitem), sub_gtk); g_object_unref(submenu);
	} else if (api) {
		g_object_ref(titem);
		g_signal_connect_data(gitem, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer d) { if (auto* a = get_thunarx_api()) a->menu_item_activate(reinterpret_cast<ThunarxMenuItem*>(d)); }), titem, [](gpointer d, GClosure*) { g_object_unref(d); }, static_cast<GConnectFlags>(0));
	}
	g_free(label); g_free(icon_name); return gitem;
}

void ThunarxHost::append_property_pages(GtkNotebook* notebook, const std::vector<std::string>& paths) {
	const ThunarxApi* api = get_thunarx_api();
	if (!api || property_page_providers.empty() || paths.empty()) return;
	GList* fi = nullptr;
	for (const auto& p : paths) if (auto* f = cpp_thunarx_file_info_new(p)) fi = g_list_prepend(fi, f);
	fi = g_list_reverse(fi);
	for (size_t i = 0; i < property_page_providers.size(); ++i) {
		if (i < property_provider_files.size() && !is_so_enabled(property_provider_files[i])) continue;
		GList* pages = api->property_page_provider_get_pages(property_page_providers[i], fi);
		for (GList* l = pages; l; l = l->next) {
			auto* pg = reinterpret_cast<ThunarxPropertyPage*>(l->data);
			if (GtkWidget* old_par = gtk_widget_get_parent(GTK_WIDGET(pg)))
				gtk_container_remove(GTK_CONTAINER(old_par), GTK_WIDGET(pg));
			GtkWidget* lbl = api->property_page_get_label_widget(pg);
			if (!lbl) { const gchar* t = api->property_page_get_label(pg); lbl = gtk_label_new(t ? t : "Plugin"); }
			gtk_notebook_append_page(notebook, GTK_WIDGET(pg), lbl);
		}
		g_list_free(pages);
	}
	g_list_free_full(fi, g_object_unref);
}

void ThunarxHost::append_menu_items(GtkWidget* gtk_menu, GtkWindow* window, const std::vector<std::string>& paths, bool is_background, bool show_icons) {
	const ThunarxApi* api = get_thunarx_api();
	if (!api || menu_providers.empty() || paths.empty()) return;
	GList* items = nullptr;
	if (is_background) {
		ThunarxFileInfo* fi = cpp_thunarx_file_info_new(paths[0]);
		if (fi) {
			for (size_t i = 0; i < menu_providers.size(); ++i)
				if (i >= menu_provider_files.size() || is_so_enabled(menu_provider_files[i]))
					items = g_list_concat(items, api->menu_provider_get_folder_menu_items(menu_providers[i], GTK_WIDGET(window), fi));
			g_object_unref(fi);
		}
	} else {
		GList* fi = nullptr;
		for (const auto& p : paths) if (auto* f = cpp_thunarx_file_info_new(p)) fi = g_list_prepend(fi, f);
		fi = g_list_reverse(fi);
		for (size_t i = 0; i < menu_providers.size(); ++i)
			if (i >= menu_provider_files.size() || is_so_enabled(menu_provider_files[i]))
				items = g_list_concat(items, api->menu_provider_get_file_menu_items(menu_providers[i], GTK_WIDGET(window), fi));
		g_list_free_full(fi, g_object_unref);
	}
	if (items) {
		gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), gtk_separator_menu_item_new());
		for (GList* l = items; l; l = l->next) gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), build_gtk_item_from_thunarx(reinterpret_cast<ThunarxMenuItem*>(l->data), show_icons));
		api->menu_item_list_free(items);
	}
}

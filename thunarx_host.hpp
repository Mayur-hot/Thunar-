#pragma once
extern "C" {
#include <thunarx/thunarx.h>
}
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <gmodule.h>
#include <filesystem>
#include <vector>
#include <string>
#include <unordered_set>

namespace fs = std::filesystem;

// ============================================================================
// 1. GObject implementing ThunarxFileInfo for real Thunar plugins
// ============================================================================
struct CppThunarxFileInfo {
	GObject parent_instance;
	GFile* location;
	GFileInfo* file_info;
};

struct CppThunarxFileInfoClass {
	GObjectClass parent_class;
};

static void cpp_file_info_iface_init(ThunarxFileInfoIface* iface);

G_DEFINE_TYPE_WITH_CODE(
	CppThunarxFileInfo,
	cpp_thunarx_file_info,
	G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(THUNARX_TYPE_FILE_INFO, cpp_file_info_iface_init)
)

static gchar* cpp_fi_get_name(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return g_file_get_basename(self->location);
}

static gchar* cpp_fi_get_uri(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return g_file_get_uri(self->location);
}

static gchar* cpp_fi_get_parent_uri(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	GFile* parent = g_file_get_parent(self->location);
	if (!parent) return nullptr;
	gchar* uri = g_file_get_uri(parent);
	g_object_unref(parent);
	return uri;
}

static gchar* cpp_fi_get_uri_scheme(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return g_file_get_uri_scheme(self->location);
}

static gboolean cpp_fi_is_directory(ThunarxFileInfo* fi);

static gchar* cpp_fi_get_mime_type(ThunarxFileInfo* fi) {
	if (cpp_fi_is_directory(fi)) return g_strdup("inode/directory");
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (self->file_info && g_file_info_has_attribute(self->file_info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE)) {
		const char* ct = g_file_info_get_content_type(self->file_info);
		if (ct && g_strcmp0(ct, "application/octet-stream") != 0) {
			gchar* mime = g_content_type_get_mime_type(ct);
			if (mime) return mime;
		}
	}
	gchar* base = g_file_get_basename(self->location);
	if (base) {
		gboolean uncertain = FALSE;
		gchar* guessed_ct = g_content_type_guess(base, nullptr, 0, &uncertain);
		g_free(base);
		if (guessed_ct) {
			gchar* mime = g_content_type_get_mime_type(guessed_ct);
			g_free(guessed_ct);
			if (mime) return mime;
		}
	}
	return g_strdup("application/octet-stream");
}

static gboolean cpp_fi_has_mime_type(ThunarxFileInfo* fi, const gchar* mime_type) {
	if (!mime_type) return FALSE;
	gchar* actual = cpp_fi_get_mime_type(fi);
	if (!actual) return FALSE;
	if (g_strcmp0(actual, mime_type) == 0) {
		g_free(actual);
		return TRUE;
	}
	gchar* ct_actual = g_content_type_from_mime_type(actual);
	gchar* ct_target = g_content_type_from_mime_type(mime_type);
	gboolean match = FALSE;
	if (ct_actual && ct_target) {
		match = g_content_type_is_a(ct_actual, ct_target);
	} else {
		match = g_content_type_is_a(actual, mime_type);
	}
	g_free(ct_actual);
	g_free(ct_target);
	g_free(actual);
	return match;
}

static gboolean cpp_fi_is_directory(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (self->file_info) {
		return g_file_info_get_file_type(self->file_info) == G_FILE_TYPE_DIRECTORY;
	}
	return g_file_query_file_type(self->location, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY;
}

static GFileInfo* cpp_fi_get_file_info(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return self->file_info ? G_FILE_INFO(g_object_ref(self->file_info)) : nullptr;
}

static GFileInfo* cpp_fi_get_filesystem_info(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return g_file_query_filesystem_info(self->location, THUNARX_FILESYSTEM_INFO_NAMESPACE, nullptr, nullptr);
}

static GFile* cpp_fi_get_location(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return G_FILE(g_object_ref(self->location));
}

static void cpp_file_info_iface_init(ThunarxFileInfoIface* iface) {
	iface->get_name = cpp_fi_get_name;
	iface->get_uri = cpp_fi_get_uri;
	iface->get_parent_uri = cpp_fi_get_parent_uri;
	iface->get_uri_scheme = cpp_fi_get_uri_scheme;
	iface->get_mime_type = cpp_fi_get_mime_type;
	iface->has_mime_type = cpp_fi_has_mime_type;
	iface->is_directory = cpp_fi_is_directory;
	iface->get_file_info = cpp_fi_get_file_info;
	iface->get_filesystem_info = cpp_fi_get_filesystem_info;
	iface->get_location = cpp_fi_get_location;
}

static void cpp_thunarx_file_info_finalize(GObject* obj) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(obj);
	if (self->location) g_object_unref(self->location);
	if (self->file_info) g_object_unref(self->file_info);
	G_OBJECT_CLASS(cpp_thunarx_file_info_parent_class)->finalize(obj);
}

static void cpp_thunarx_file_info_class_init(CppThunarxFileInfoClass* klass) {
	G_OBJECT_CLASS(klass)->finalize = cpp_thunarx_file_info_finalize;
}

static void cpp_thunarx_file_info_init(CppThunarxFileInfo* self) {
	self->location = nullptr;
	self->file_info = nullptr;
}

static ThunarxFileInfo* cpp_thunarx_file_info_new(const std::string& path) {
	auto* obj = static_cast<CppThunarxFileInfo*>(g_object_new(cpp_thunarx_file_info_get_type(), nullptr));
	obj->location = g_file_new_for_path(path.c_str());
	obj->file_info = g_file_query_info(obj->location, "standard::*,unix::*,access::*", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
	return THUNARX_FILE_INFO(obj);
}

// ============================================================================
// 2. GTypeModule + ThunarxProviderPlugin Host for loading .so extensions
// ============================================================================
struct CppThunarxModule {
	GTypeModule parent_instance;
	GModule* library;
	std::string path;
	void (*initialize)(ThunarxProviderPlugin*);
	void (*shutdown)(void);
	void (*list_types)(const GType**, gint*);
};

struct CppThunarxModuleClass {
	GTypeModuleClass parent_class;
};

static void cpp_provider_plugin_iface_init(ThunarxProviderPluginIface* iface);

G_DEFINE_TYPE_WITH_CODE(
	CppThunarxModule,
	cpp_thunarx_module,
	G_TYPE_TYPE_MODULE,
	G_IMPLEMENT_INTERFACE(THUNARX_TYPE_PROVIDER_PLUGIN, cpp_provider_plugin_iface_init)
)

static gboolean cpp_module_load(GTypeModule* gmodule) {
	auto* self = reinterpret_cast<CppThunarxModule*>(gmodule);
	self->library = g_module_open(self->path.c_str(), G_MODULE_BIND_LAZY);
	if (!self->library) return FALSE;

	if (!g_module_symbol(self->library, "thunar_extension_initialize", reinterpret_cast<gpointer*>(&self->initialize)) ||
	    !g_module_symbol(self->library, "thunar_extension_shutdown", reinterpret_cast<gpointer*>(&self->shutdown)) ||
	    !g_module_symbol(self->library, "thunar_extension_list_types", reinterpret_cast<gpointer*>(&self->list_types))) {
		g_module_close(self->library);
		self->library = nullptr;
		return FALSE;
	}

	self->initialize(THUNARX_PROVIDER_PLUGIN(self));
	return TRUE;
}

static void cpp_module_unload(GTypeModule* gmodule) {
	auto* self = reinterpret_cast<CppThunarxModule*>(gmodule);
	if (self->shutdown) self->shutdown();
	if (self->library) {
		g_module_close(self->library);
		self->library = nullptr;
	}
}

static void cpp_module_get_property(GObject* obj, guint prop_id, GValue* value, GParamSpec* pspec) {
	if (prop_id == 1) g_value_set_boolean(value, TRUE);
	else G_OBJECT_WARN_INVALID_PROPERTY_ID(obj, prop_id, pspec);
}

static void cpp_module_set_property(GObject* obj, guint prop_id, const GValue*, GParamSpec* pspec) {
	if (prop_id != 1) G_OBJECT_WARN_INVALID_PROPERTY_ID(obj, prop_id, pspec);
}

static void cpp_thunarx_module_class_init(CppThunarxModuleClass* klass) {
	GObjectClass* obj_class = G_OBJECT_CLASS(klass);
	obj_class->get_property = cpp_module_get_property;
	obj_class->set_property = cpp_module_set_property;
	g_object_class_override_property(obj_class, 1, "resident");

	GTypeModuleClass* mod_class = G_TYPE_MODULE_CLASS(klass);
	mod_class->load = cpp_module_load;
	mod_class->unload = cpp_module_unload;
}

static void cpp_thunarx_module_init(CppThunarxModule* self) {
	self->library = nullptr;
	self->initialize = nullptr;
	self->shutdown = nullptr;
	self->list_types = nullptr;
}

static gboolean cpp_pp_get_resident(const ThunarxProviderPlugin*) { return TRUE; }
static void cpp_pp_set_resident(ThunarxProviderPlugin*, gboolean) {}

static GType cpp_pp_register_type(ThunarxProviderPlugin* plugin, GType parent, const gchar* name, const GTypeInfo* info, GTypeFlags flags) {
	return g_type_module_register_type(G_TYPE_MODULE(plugin), parent, name, info, flags);
}

static void cpp_pp_add_interface(ThunarxProviderPlugin* plugin, GType instance_type, GType interface_type, const GInterfaceInfo* info) {
	g_type_module_add_interface(G_TYPE_MODULE(plugin), instance_type, interface_type, info);
}

static GType cpp_pp_register_enum(ThunarxProviderPlugin* plugin, const gchar* name, const GEnumValue* vals) {
	return g_type_module_register_enum(G_TYPE_MODULE(plugin), name, vals);
}

static GType cpp_pp_register_flags(ThunarxProviderPlugin* plugin, const gchar* name, const GFlagsValue* vals) {
	return g_type_module_register_flags(G_TYPE_MODULE(plugin), name, vals);
}

static void cpp_provider_plugin_iface_init(ThunarxProviderPluginIface* iface) {
	iface->get_resident = cpp_pp_get_resident;
	iface->set_resident = cpp_pp_set_resident;
	iface->register_type = cpp_pp_register_type;
	iface->add_interface = cpp_pp_add_interface;
	iface->register_enum = cpp_pp_register_enum;
	iface->register_flags = cpp_pp_register_flags;
}

class ThunarxHost {
public:
	std::vector<ThunarxMenuProvider*> menu_providers;
	std::vector<std::string> menu_provider_files;
	std::vector<ThunarxPropertyPageProvider*> property_page_providers;
	std::vector<std::string> property_provider_files;
	std::vector<ThunarxRenamer*> renamers;
	std::vector<std::string> renamer_files;
	std::unordered_set<std::string> loaded_so_files;
	std::unordered_set<std::string> disabled_set;
	std::string last_dir;

	bool is_so_enabled(const std::string& so_name) const {
		return disabled_set.count(so_name) == 0;
	}

	void load_directory(const std::string& dir_path, const std::unordered_set<std::string>& disabled = {}) {
		last_dir = dir_path;
		disabled_set = disabled;
		std::error_code ec;
		if (!fs::exists(dir_path, ec) || !fs::is_directory(dir_path, ec)) return;

		for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
			if (entry.path().extension() != ".so") continue;
			std::string fname = entry.path().filename().string();
			if (disabled.count(fname)) continue;
			if (fname == "thunar-uca.so") continue;
			if (loaded_so_files.count(fname)) continue;

			auto* mod = static_cast<CppThunarxModule*>(g_object_new(cpp_thunarx_module_get_type(), nullptr));
			mod->path = entry.path().string();
			g_type_module_set_name(G_TYPE_MODULE(mod), fname.c_str());

			if (!g_type_module_use(G_TYPE_MODULE(mod))) {
				g_object_unref(mod);
			} else {
				loaded_so_files.insert(fname);
				const GType* types = nullptr;
				gint n_types = 0;
				mod->list_types(&types, &n_types);
				if (!types || n_types <= 0) continue;
				for (gint i = 0; i < n_types; ++i) {
					bool is_menu = g_type_is_a(types[i], THUNARX_TYPE_MENU_PROVIDER);
					bool is_prop = g_type_is_a(types[i], THUNARX_TYPE_PROPERTY_PAGE_PROVIDER);
					bool is_ren = g_type_is_a(types[i], THUNARX_TYPE_RENAMER_PROVIDER);
					if (is_menu || is_prop || is_ren) {
						GObject* provider = G_OBJECT(g_object_new(types[i], nullptr));
						if (provider) {
							if (is_menu) {
								menu_providers.push_back(THUNARX_MENU_PROVIDER(provider));
								menu_provider_files.push_back(fname);
							}
							if (is_prop) {
								property_page_providers.push_back(THUNARX_PROPERTY_PAGE_PROVIDER(provider));
								property_provider_files.push_back(fname);
							}
							if (is_ren) {
								GList* rlist = thunarx_renamer_provider_get_renamers(THUNARX_RENAMER_PROVIDER(provider));
								for (GList* rl = rlist; rl != nullptr; rl = rl->next) {
									g_object_ref_sink(rl->data);
									renamers.push_back(THUNARX_RENAMER(rl->data));
									renamer_files.push_back(fname);
								}
								g_list_free(rlist);
								if (!is_menu && !is_prop) g_object_unref(provider);
							}
						}
					}
				}
			}
		}
	}

	GtkWidget* build_gtk_item_from_thunarx(ThunarxMenuItem* titem, bool show_icons) {
		gchar* label = nullptr;
		gchar* icon_name = nullptr;
		ThunarxMenu* submenu = nullptr;
		gboolean sensitive = TRUE;

		g_object_get(titem,
			"label", &label,
			"icon", &icon_name,
			"menu", &submenu,
			"sensitive", &sensitive,
			nullptr
		);

		GtkWidget* gitem = gtk_menu_item_new();
		GtkWidget* hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

		if (icon_name && *icon_name && show_icons) {
			GtkWidget* img = gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_MENU);
			gtk_box_pack_start(GTK_BOX(hbox), img, FALSE, FALSE, 0);
		}

		GtkWidget* lbl = gtk_label_new_with_mnemonic(label ? label : "");
		gtk_widget_set_halign(lbl, GTK_ALIGN_START);
		gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);
		gtk_container_add(GTK_CONTAINER(gitem), hbox);
		gtk_widget_set_sensitive(gitem, sensitive);

		if (submenu) {
			GtkWidget* sub_gtk = gtk_menu_new();
			GList* sub_items = thunarx_menu_get_items(submenu);
			for (GList* l = sub_items; l != nullptr; l = l->next) {
				GtkWidget* child = build_gtk_item_from_thunarx(THUNARX_MENU_ITEM(l->data), show_icons);
				gtk_menu_shell_append(GTK_MENU_SHELL(sub_gtk), child);
			}
			thunarx_menu_item_list_free(sub_items);
			gtk_menu_item_set_submenu(GTK_MENU_ITEM(gitem), sub_gtk);
			g_object_unref(submenu);
		} else {
			g_object_ref(titem);
			g_signal_connect_data(
				gitem,
				"activate",
				G_CALLBACK(+[](GtkMenuItem*, gpointer data) {
					thunarx_menu_item_activate(THUNARX_MENU_ITEM(data));
				}),
				titem,
				[](gpointer data, GClosure*) { g_object_unref(data); },
				static_cast<GConnectFlags>(0)
			);
		}

		g_free(label);
		g_free(icon_name);
		return gitem;
	}

	void append_property_pages(GtkNotebook* notebook, const std::vector<std::string>& paths) {
		if (property_page_providers.empty() || paths.empty()) return;

		GList* fi_list = nullptr;
		for (const auto& p : paths) {
			fi_list = g_list_prepend(fi_list, cpp_thunarx_file_info_new(p));
		}
		fi_list = g_list_reverse(fi_list);

		for (size_t idx = 0; idx < property_page_providers.size(); ++idx) {
			if (idx < property_provider_files.size() && !is_so_enabled(property_provider_files[idx])) continue;
			auto* provider = property_page_providers[idx];
			GList* pages = thunarx_property_page_provider_get_pages(provider, fi_list);
			for (GList* l = pages; l != nullptr; l = l->next) {
				ThunarxPropertyPage* page = THUNARX_PROPERTY_PAGE(l->data);
				GtkWidget* tab_lbl = thunarx_property_page_get_label_widget(page);
				if (!tab_lbl) {
					const gchar* txt = thunarx_property_page_get_label(page);
					tab_lbl = gtk_label_new(txt ? txt : "Plugin");
				}
				gtk_notebook_append_page(notebook, GTK_WIDGET(page), tab_lbl);
			}
			g_list_free(pages);
		}

		g_list_free_full(fi_list, g_object_unref);
	}

	void append_menu_items(GtkWidget* gtk_menu, GtkWindow* window, const std::vector<std::string>& paths, bool is_background, bool show_icons) {
		if (menu_providers.empty() || paths.empty()) return;

		GList* plugin_items = nullptr;
		if (is_background) {
			ThunarxFileInfo* folder_fi = cpp_thunarx_file_info_new(paths[0]);
			for (size_t idx = 0; idx < menu_providers.size(); ++idx) {
				if (idx < menu_provider_files.size() && !is_so_enabled(menu_provider_files[idx])) continue;
				auto* provider = menu_providers[idx];
				GList* items = thunarx_menu_provider_get_folder_menu_items(provider, GTK_WIDGET(window), folder_fi);
				plugin_items = g_list_concat(plugin_items, items);
			}
			g_object_unref(folder_fi);
		} else {
			GList* fi_list = nullptr;
			for (const auto& p : paths) {
				fi_list = g_list_prepend(fi_list, cpp_thunarx_file_info_new(p));
			}
			fi_list = g_list_reverse(fi_list);
			for (size_t idx = 0; idx < menu_providers.size(); ++idx) {
				if (idx < menu_provider_files.size() && !is_so_enabled(menu_provider_files[idx])) continue;
				auto* provider = menu_providers[idx];
				GList* items = thunarx_menu_provider_get_file_menu_items(provider, GTK_WIDGET(window), fi_list);
				plugin_items = g_list_concat(plugin_items, items);
			}
			g_list_free_full(fi_list, g_object_unref);
		}

		if (plugin_items) {
			gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), gtk_separator_menu_item_new());
			for (GList* l = plugin_items; l != nullptr; l = l->next) {
				GtkWidget* item = build_gtk_item_from_thunarx(THUNARX_MENU_ITEM(l->data), show_icons);
				gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), item);
			}
			thunarx_menu_item_list_free(plugin_items);
		}
	}
};

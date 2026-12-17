#include "thunarx_host.hpp"

std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);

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
	return self->location ? g_file_get_basename(self->location) : nullptr;
}

static gchar* cpp_fi_get_uri(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return self->location ? g_file_get_uri(self->location) : nullptr;
}

static gchar* cpp_fi_get_parent_uri(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	if (!self->location) return nullptr;
	GFile* parent = g_file_get_parent(self->location);
	if (!parent) return nullptr;
	gchar* uri = g_file_get_uri(parent);
	g_object_unref(parent);
	return uri;
}

static gchar* cpp_fi_get_uri_scheme(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return self->location ? g_file_get_uri_scheme(self->location) : nullptr;
}

static gboolean cpp_fi_is_directory(ThunarxFileInfo* fi);

static gchar* cpp_fi_get_mime_type(ThunarxFileInfo* fi) {
	if (cpp_fi_is_directory(fi)) return g_strdup("inode/directory");
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	gchar* full_p = g_file_get_path(self->location);
	gchar* base = g_file_get_basename(self->location);
	if (full_p && base) {
		std::string ctype = detect_file_content_type(full_p, base, true);
		g_free(full_p);
		g_free(base);
		gchar* mime = g_content_type_get_mime_type(ctype.c_str());
		return mime ? mime : g_strdup(ctype.c_str());
	}
	g_free(full_p);
	g_free(base);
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
	if (!self->location) return FALSE;
	return g_file_query_file_type(self->location, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY;
}

static GFileInfo* cpp_fi_ensure_info(CppThunarxFileInfo* self) {
	if (!self->file_info && self->location) {
		self->file_info = g_file_query_info(self->location, "standard::*,unix::*,access::*", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
	}
	return self->file_info;
}

static GFileInfo* cpp_fi_get_file_info(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	GFileInfo* info = cpp_fi_ensure_info(self);
	return info ? G_FILE_INFO(g_object_ref(info)) : nullptr;
}

static GFileInfo* cpp_fi_get_filesystem_info(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return g_file_query_filesystem_info(self->location, THUNARX_FILESYSTEM_INFO_NAMESPACE, nullptr, nullptr);
}

static GFile* cpp_fi_get_location(ThunarxFileInfo* fi) {
	auto* self = reinterpret_cast<CppThunarxFileInfo*>(fi);
	return self->location ? G_FILE(g_object_ref(self->location)) : nullptr;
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

ThunarxFileInfo* cpp_thunarx_file_info_new(const std::string& path) {
	auto* obj = static_cast<CppThunarxFileInfo*>(g_object_new(cpp_thunarx_file_info_get_type(), nullptr));
	obj->location = g_file_new_for_path(path.c_str());
	obj->file_info = nullptr;
	return THUNARX_FILE_INFO(obj);
}

// ============================================================================
// 2. GTypeModule + ThunarxProviderPlugin Host for loading .so extensions
// ============================================================================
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


#pragma once
#include <gtk/gtk.h>
#include <gmodule.h>
#include <filesystem>
#include <vector>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

typedef struct _ThunarxFileInfo ThunarxFileInfo;
typedef struct _ThunarxProviderPlugin ThunarxProviderPlugin;
typedef struct _ThunarxMenuProvider ThunarxMenuProvider;
typedef struct _ThunarxPropertyPageProvider ThunarxPropertyPageProvider;
typedef struct _ThunarxRenamerProvider ThunarxRenamerProvider;
typedef struct _ThunarxRenamer ThunarxRenamer;
typedef struct _ThunarxPropertyPage ThunarxPropertyPage;
typedef struct _ThunarxMenu ThunarxMenu;
typedef struct _ThunarxMenuItem ThunarxMenuItem;

struct ThunarxFileInfoIface {
	GTypeInterface __parent__;
	gchar* (*get_name)(ThunarxFileInfo*);
	gchar* (*get_uri)(ThunarxFileInfo*);
	gchar* (*get_parent_uri)(ThunarxFileInfo*);
	gchar* (*get_uri_scheme)(ThunarxFileInfo*);
	gchar* (*get_mime_type)(ThunarxFileInfo*);
	gboolean (*has_mime_type)(ThunarxFileInfo*, const gchar*);
	gboolean (*is_directory)(ThunarxFileInfo*);
	GFileInfo* (*get_file_info)(ThunarxFileInfo*);
	GFileInfo* (*get_filesystem_info)(ThunarxFileInfo*);
	GFile* (*get_location)(ThunarxFileInfo*);
	void (*changed)(ThunarxFileInfo*);
	void (*renamed)(ThunarxFileInfo*);
};

struct ThunarxProviderPluginIface {
	GTypeInterface __parent__;
	gboolean (*get_resident)(const ThunarxProviderPlugin*);
	void (*set_resident)(ThunarxProviderPlugin*, gboolean);
	GType (*register_type)(ThunarxProviderPlugin*, GType, const gchar*, const GTypeInfo*, GTypeFlags);
	void (*add_interface)(ThunarxProviderPlugin*, GType, GType, const GInterfaceInfo*);
	GType (*register_enum)(ThunarxProviderPlugin*, const gchar*, const GEnumValue*);
	GType (*register_flags)(ThunarxProviderPlugin*, const gchar*, const GFlagsValue*);
};

struct ThunarxApi {
	GModule* mod = nullptr;
	GType (*file_info_get_type)() = nullptr;
	GType (*provider_plugin_get_type)() = nullptr;
	GType (*menu_provider_get_type)() = nullptr;
	GType (*property_page_provider_get_type)() = nullptr;
	GType (*renamer_provider_get_type)() = nullptr;
	GList* (*menu_provider_get_file_menu_items)(ThunarxMenuProvider*, GtkWidget*, GList*) = nullptr;
	GList* (*menu_provider_get_folder_menu_items)(ThunarxMenuProvider*, GtkWidget*, ThunarxFileInfo*) = nullptr;
	GList* (*property_page_provider_get_pages)(ThunarxPropertyPageProvider*, GList*) = nullptr;
	GtkWidget* (*property_page_get_label_widget)(ThunarxPropertyPage*) = nullptr;
	const gchar* (*property_page_get_label)(ThunarxPropertyPage*) = nullptr;
	GList* (*renamer_provider_get_renamers)(ThunarxRenamerProvider*) = nullptr;
	const gchar* (*renamer_get_name)(ThunarxRenamer*) = nullptr;
	gchar* (*renamer_process)(ThunarxRenamer*, ThunarxFileInfo*, const gchar*, guint) = nullptr;
	GList* (*menu_get_items)(ThunarxMenu*) = nullptr;
	void (*menu_item_list_free)(GList*) = nullptr;
	void (*menu_item_activate)(ThunarxMenuItem*) = nullptr;
};

const ThunarxApi* get_thunarx_api();
ThunarxFileInfo* cpp_thunarx_file_info_new(const std::string& path);
GType cpp_thunarx_module_get_type(void);

struct CppThunarxModule {
	GTypeModule parent_instance;
	GModule* library;
	std::string path;
	void (*initialize)(ThunarxProviderPlugin*);
	void (*shutdown)(void);
	void (*list_types)(const GType**, gint*);
};

class ThunarxHost {
public:
	~ThunarxHost();
	std::vector<ThunarxMenuProvider*> menu_providers;
	std::vector<std::string> menu_provider_files;
	std::vector<ThunarxPropertyPageProvider*> property_page_providers;
	std::vector<std::string> property_provider_files;
	std::vector<ThunarxRenamer*> renamers;
	std::vector<std::string> renamer_files;
	std::vector<GTypeModule*> loaded_modules;
	std::unordered_set<std::string> loaded_so_files;
	std::unordered_set<std::string> disabled_set;
	std::string last_dir;

	bool is_available() const { return get_thunarx_api() != nullptr; }
	bool is_so_enabled(const std::string& so_name) const { return is_available() && disabled_set.count(so_name) == 0; }
	bool has_archive_plugin() const {
		if (!is_available()) return false;
		for (const auto& so : loaded_so_files)
			if (is_so_enabled(so) && so.find("archive") != std::string::npos) return true;
		return false;
	}
	void load_directory(const std::string& dir_path, const std::unordered_set<std::string>& disabled = {});
	GtkWidget* build_gtk_item_from_thunarx(ThunarxMenuItem* titem, bool show_icons);
	void append_property_pages(GtkNotebook* notebook, const std::vector<std::string>& paths);
	void append_menu_items(GtkWidget* gtk_menu, GtkWindow* window, const std::vector<std::string>& paths, bool is_background, bool show_icons);
};

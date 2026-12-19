#pragma once
#include <gtk/gtk.h>
extern "C" {
#include <thunarx/thunarx.h>
}
#include <gmodule.h>
#include <filesystem>
#include <vector>
#include <string>
#include <unordered_set>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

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
	~ThunarxHost() {
		std::unordered_set<GObject*> freed;
		for (auto* p : menu_providers) {
			if (p && freed.insert(G_OBJECT(p)).second) g_object_unref(p);
		}
		for (auto* p : property_page_providers) {
			if (p && freed.insert(G_OBJECT(p)).second) g_object_unref(p);
		}
		for (auto* r : renamers) {
			if (r && freed.insert(G_OBJECT(r)).second) {
				if (GTK_IS_WIDGET(r)) gtk_widget_destroy(GTK_WIDGET(r));
				g_object_unref(r);
			}
		}
		menu_providers.clear();
		property_page_providers.clear();
		renamers.clear();
		// Dynamic GTypeModules remain resident until process exit per GLib rules
		loaded_modules.clear();
	}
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

	bool is_so_enabled(const std::string& so_name) const {
		return disabled_set.count(so_name) == 0;
	}

	bool has_archive_plugin() const {
		for (const auto& so : loaded_so_files) {
			if (is_so_enabled(so) && so.find("archive") != std::string::npos) return true;
		}
		return false;
	}

	void load_directory(const std::string& dir_path, const std::unordered_set<std::string>& disabled = {}) {
		last_dir = dir_path;
		disabled_set = disabled;
		std::error_code ec;
		if (!fs::exists(dir_path, ec) || !fs::is_directory(dir_path, ec)) return;

		static std::unordered_map<std::string, CppThunarxModule*> global_mods;
		for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
			if (entry.path().extension() != ".so") continue;
			std::string fname = entry.path().filename().string();
			if (disabled.count(fname)) continue;
			if (fname == "thunar-uca.so") continue;
			if (loaded_so_files.count(fname)) continue;

			CppThunarxModule* mod = nullptr;
			auto git = global_mods.find(fname);
			if (git != global_mods.end()) {
				mod = git->second;
			} else {
				mod = static_cast<CppThunarxModule*>(g_object_new(cpp_thunarx_module_get_type(), nullptr));
				mod->path = entry.path().string();
				g_type_module_set_name(G_TYPE_MODULE(mod), fname.c_str());
				if (!g_type_module_use(G_TYPE_MODULE(mod))) {
					g_object_unref(mod);
					continue;
				}
				global_mods[fname] = mod;
			}
			if (mod) {
				loaded_modules.push_back(G_TYPE_MODULE(mod));
				loaded_so_files.insert(fname);
				const GType* types = nullptr;
				gint n_types = 0;
				if (!mod->list_types) continue;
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

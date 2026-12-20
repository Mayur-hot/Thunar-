#pragma once
#include <gio/gio.h>
#include <filesystem>
#include <string>
#include <vector>
#include <functional>
#include <unistd.h>
#include "xfce_integration.hpp"

namespace fs = std::filesystem;

namespace filemanager1_service {

inline guint& owner_id_ref() { static guint id = 0; return id; }
inline guint& reg_id_ref() { static guint id = 0; return id; }
inline GDBusConnection*& bus_ref() { static GDBusConnection* c = nullptr; return c; }
inline std::function<void(const std::string& dir, const std::string& select_file)>& open_cb_ref() {
	static std::function<void(const std::string&, const std::string&)> cb;
	return cb;
}

inline void stop() {
	if (reg_id_ref() && bus_ref()) { g_dbus_connection_unregister_object(bus_ref(), reg_id_ref()); reg_id_ref() = 0; }
	if (owner_id_ref()) { g_bus_unown_name(owner_id_ref()); owner_id_ref() = 0; }
	if (bus_ref()) { g_object_unref(bus_ref()); bus_ref() = nullptr; }
}

inline void set_enabled(bool en) {
	fs::path svc_file = fs::path(g_get_user_data_dir()) / "dbus-1/services/org.freedesktop.FileManager1.service";
	std::error_code ec;
	if (!en) {
		stop();
		fs::remove(svc_file, ec);
		return;
	}
	char exe[4096] = {0};
	ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	std::string bin = (len > 0) ? std::string(exe, len) : "thunarcpp";
	std::string qbin = (bin.find(' ') != std::string::npos) ? ("\"" + bin + "\"") : bin;
	atomic_write_file(svc_file, "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=" + qbin + " %U\n");
	if (owner_id_ref() != 0) return;
	owner_id_ref() = g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1",
		static_cast<GBusNameOwnerFlags>(G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE),
		+[](GDBusConnection* conn, const gchar*, gpointer) {
			static const gchar* xml =
				"<node><interface name='org.freedesktop.FileManager1'>"
				"<method name='ShowFolders'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"<method name='ShowItems'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"<method name='ShowItemProperties'><arg type='as' direction='in'/><arg type='s' direction='in'/></method>"
				"</interface></node>";
			GDBusNodeInfo* ni = g_dbus_node_info_new_for_xml(xml, nullptr);
			if (!ni) return;
			static const GDBusInterfaceVTable vt = {
				+[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* params, GDBusMethodInvocation* inv, gpointer) {
					GVariantIter* it = nullptr; const gchar* sid = nullptr;
					g_variant_get(params, "(as&s)", &it, &sid);
					std::vector<std::string> paths;
					const gchar* u = nullptr;
					while (it && g_variant_iter_loop(it, "&s", &u)) {
						if (g_str_has_prefix(u, "file://")) {
							if (gchar* lp = g_filename_from_uri(u, nullptr, nullptr)) { paths.emplace_back(lp); g_free(lp); }
						} else if (u && *u == '/') paths.emplace_back(u);
					}
					if (it) g_variant_iter_free(it);
					bool select_item = (g_strcmp0(method, "ShowItems") == 0);
					for (const auto& p : paths) {
						std::error_code lec;
						if (select_item && fs::exists(p, lec) && !fs::is_directory(p, lec)) {
							if (open_cb_ref()) open_cb_ref()(fs::path(p).parent_path().string(), p);
						} else {
							if (open_cb_ref()) open_cb_ref()(p, "");
						}
					}
					g_dbus_method_invocation_return_value(inv, nullptr);
				}, nullptr, nullptr, {nullptr}
			};
			if (bus_ref()) g_object_unref(bus_ref());
			bus_ref() = G_DBUS_CONNECTION(g_object_ref(conn));
			reg_id_ref() = g_dbus_connection_register_object(conn, "/org/freedesktop/FileManager1", ni->interfaces[0], &vt, nullptr, nullptr, nullptr);
			g_dbus_node_info_unref(ni);
		}, nullptr, nullptr, nullptr, nullptr);
}

} // namespace filemanager1_service

#include <gio/gio.h>
#include <string.h>

typedef struct { GObject parent; } UInspector;
typedef struct { GObjectClass parent; } UInspectorClass;
G_DEFINE_TYPE(UInspector, u_inspector, G_TYPE_OBJECT)
static void u_inspector_class_init(UInspectorClass* k) { (void)k; }
static void u_inspector_init(UInspector* i) { (void)i; }

static UInspector* default_inspector = NULL;
UInspector* unity_inspector_get_default(void) {
	if (!default_inspector) default_inspector = g_object_new(u_inspector_get_type(), NULL);
	return default_inspector;
}
gboolean unity_inspector_get_unity_running(UInspector* self) {
	(void)self;
	return TRUE;
}

typedef struct { GObject parent; gchar* uri; gdouble prog; gboolean pvis; gboolean urg; gint64 cnt; gboolean cvis; } UEntry;
typedef struct { GObjectClass parent; } UEntryClass;
G_DEFINE_TYPE(UEntry, u_entry, G_TYPE_OBJECT)

static void u_entry_finalize(GObject* o) {
	g_free(((UEntry*)o)->uri);
	G_OBJECT_CLASS(u_entry_parent_class)->finalize(o);
}
static void u_entry_class_init(UEntryClass* k) { G_OBJECT_CLASS(k)->finalize = u_entry_finalize; }
static void u_entry_init(UEntry* e) { e->uri = NULL; e->prog = 0.0; e->pvis = FALSE; e->urg = FALSE; e->cnt = 0; e->cvis = FALSE; }

static GHashTable* tab = NULL;
static GDBusConnection* cached_bus = NULL;
static void emit_upd(UEntry* e) {
	if (!e || !e->uri) return;
	if (!cached_bus || g_dbus_connection_is_closed(cached_bus)) {
		if (cached_bus) { g_object_unref(cached_bus); cached_bus = NULL; }
		cached_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	}
	if (!cached_bus) return;
	GVariantBuilder vb;
	g_variant_builder_init(&vb, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&vb, "{sv}", "progress", g_variant_new_double(e->prog));
	g_variant_builder_add(&vb, "{sv}", "progress-visible", g_variant_new_boolean(e->pvis));
	g_variant_builder_add(&vb, "{sv}", "urgent", g_variant_new_boolean(e->urg));
	g_variant_builder_add(&vb, "{sv}", "count", g_variant_new_int64(e->cnt));
	g_variant_builder_add(&vb, "{sv}", "count-visible", g_variant_new_boolean(e->cvis));
	g_dbus_connection_emit_signal(cached_bus, NULL, "/com/canonical/unity/launcherentry/1", "com.canonical.Unity.LauncherEntry", "Update", g_variant_new("(sa{sv})", e->uri, &vb), NULL);
}

UEntry* unity_launcher_entry_get_for_desktop_id(const gchar* id) {
	if (!tab) tab = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
	const gchar* k = id ? id : "app.desktop";
	UEntry* e = g_hash_table_lookup(tab, k);
	if (!e) {
		e = g_object_new(u_entry_get_type(), NULL);
		e->uri = g_strdup_printf("application://%s", k);
		g_hash_table_insert(tab, g_strdup(k), e);
	}
	return g_object_ref(e);
}

UEntry* unity_launcher_entry_get_for_desktop_file(const gchar* f) {
	const char* b = f ? strrchr(f, '/') : NULL;
	return unity_launcher_entry_get_for_desktop_id(b ? b + 1 : f);
}

void unity_launcher_entry_set_progress(UEntry* e, gdouble p) { if (e) { e->prog = p; emit_upd(e); } }
void unity_launcher_entry_set_progress_visible(UEntry* e, gboolean v) { if (e) { e->pvis = v; emit_upd(e); } }
void unity_launcher_entry_set_urgent(UEntry* e, gboolean u) { if (e) { e->urg = u; emit_upd(e); } }
void unity_launcher_entry_set_count(UEntry* e, gint64 c) { if (e) { e->cnt = c; emit_upd(e); } }
void unity_launcher_entry_set_count_visible(UEntry* e, gboolean v) { if (e) { e->cvis = v; emit_upd(e); } }

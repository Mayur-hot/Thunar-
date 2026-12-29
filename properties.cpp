#include "i18n.hpp"
#include <cerrno>
#include <atomic>
#include <memory>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <ctime>
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/statvfs.h>
#include <pwd.h>
#include <grp.h>
#include <dirent.h>
#include <unistd.h>
#include <unordered_set>
#include "metadata.hpp"
#include "drive_view.hpp"

namespace fs = std::filesystem;

struct AppState;
std::string detect_file_content_type(const std::string& full_path, const std::string& filename, bool check_magic = true);
GIcon* create_file_gicon(const std::string& full_path, const std::string& filename);
bool is_supported_image(const std::string& ext);
bool is_supported_audio(const std::string& ext);
void app_append_property_pages(AppState* app, GtkNotebook* notebook, const std::vector<std::string>& paths);
void app_refresh_active_dir(AppState* app);

static std::string format_bytes_human(uintmax_t bytes) {
	const char* units[] = {"B", "KB", "MB", "GB", "TB"};
	int u = 0;
	double val = static_cast<double>(bytes);
	while (val >= 1024.0 && u < 4) {
		val /= 1024.0;
		u++;
	}
	std::ostringstream oss;
	if (u == 0) oss << bytes << " B";
	else oss << std::fixed << std::setprecision(1) << val << " " << units[u] << " (" << bytes << " bytes)";
	return oss.str();
}

static std::string format_unix_time(time_t t) {
	if (t == 0) return "Unknown";
	char buf[64];
	struct tm tb{}; localtime_r(&t, &tb); std::strftime(buf, sizeof(buf), "%a %d %b %Y %I:%M:%S %p", &tb);
	return std::string(buf);
}

struct PermDialogCtx {
	std::string filepath;
	GtkWidget* owner_combo;
	GtkWidget* group_combo;
	GtkWidget* other_combo;
	GtkWidget* exec_check;
	GtkWidget* mode_label;
	bool updating = false;
	bool changed = false;
};

static void apply_permissions_from_ui(PermDialogCtx* ctx) {
	if (ctx->updating) return;
	struct stat st;
	if (lstat(ctx->filepath.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) return;

	int o_rw = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->owner_combo));
	int g_rw = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->group_combo));
	int t_rw = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->other_combo));
	bool exec = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ctx->exec_check));

	auto rw_to_bits = [](int idx, int r_bit, int w_bit) -> mode_t {
		if (idx == 1) return r_bit;
		if (idx == 2) return w_bit;
		if (idx == 3) return (r_bit | w_bit);
		return 0;
	};

	mode_t new_mode = (st.st_mode & (S_ISUID | S_ISGID | S_ISVTX));
	new_mode |= rw_to_bits(o_rw, S_IRUSR, S_IWUSR);
	new_mode |= rw_to_bits(g_rw, S_IRGRP, S_IWGRP);
	new_mode |= rw_to_bits(t_rw, S_IROTH, S_IWOTH);
	if (exec) new_mode |= (S_IXUSR | S_IXGRP | S_IXOTH);

	char mode_str[96];
	if (chmod(ctx->filepath.c_str(), new_mode) == 0) {
		ctx->changed = true;
		snprintf(mode_str, sizeof(mode_str), "Mode: 0%o", new_mode & 0777);
	} else {
		snprintf(mode_str, sizeof(mode_str), "Mode: 0%o (Permission denied)", st.st_mode & 0777);
	}
	gtk_label_set_text(GTK_LABEL(ctx->mode_label), mode_str);
}



static void fast_scan_dir_posix(const std::string& root, std::atomic<bool>& cancel,
                                std::atomic<uintmax_t>& bytes, std::atomic<uintmax_t>* items) {
	std::unordered_set<DevInoKey, DevInoKeyHash> seen;
	std::unordered_set<DevInoKey, DevInoKeyHash> seen_dirs;
	std::vector<std::string> stack{root};
	while (!stack.empty() && !cancel.load()) {
		std::string cur = std::move(stack.back());
		stack.pop_back();
		if (cur == "/proc" || cur == "/sys" || cur == "/dev" || cur == "/run" || cur.find("/gvfs") != std::string::npos) continue;
		int dfd = open(cur.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (dfd < 0) continue;
		DIR* dp = fdopendir(dfd);
		if (!dp) { close(dfd); continue; }
		struct dirent* de = nullptr;
		while ((de = readdir(dp)) != nullptr && !cancel.load()) {
			const char* nm = de->d_name;
			if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
			if (de->d_type == DT_LNK || de->d_type == DT_FIFO || de->d_type == DT_SOCK || de->d_type == DT_CHR || de->d_type == DT_BLK) {
				if (items) items->fetch_add(1);
				continue;
			}
			struct statx stx{};
			if (statx(dfd, nm, AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, STATX_TYPE | STATX_INO | STATX_NLINK | STATX_SIZE, &stx) != 0) continue;
			if (items) items->fetch_add(1);
			uint64_t dev_id = (static_cast<uint64_t>(stx.stx_dev_major) << 32) | static_cast<uint64_t>(stx.stx_dev_minor);
			if (S_ISDIR(stx.stx_mode)) {
				DevInoKey dkey{dev_id, static_cast<uint64_t>(stx.stx_ino)};
				if (seen_dirs.insert(dkey).second)
					stack.push_back(cur == "/" ? (std::string("/") + nm) : (cur + "/" + nm));
			} else if (S_ISREG(stx.stx_mode)) {
				DevInoKey key{dev_id, static_cast<uint64_t>(stx.stx_ino)};
				if (stx.stx_nlink <= 1 || seen.insert(key).second) bytes.fetch_add(static_cast<uintmax_t>(stx.stx_size));
			}
		}
		closedir(dp);
	}
}

void show_properties_dialog_win(GtkWindow* parent, AppState* app, const std::string& filepath) {
	fs::path p(filepath);
	std::error_code ec;
	if (!fs::exists(p, ec) && !fs::is_symlink(p, ec)) return;

	struct statx stx{};
	bool has_stx = (statx(AT_FDCWD, filepath.c_str(), AT_SYMLINK_NOFOLLOW, STATX_ALL, &stx) == 0);
	struct stat st{};
	if (lstat(filepath.c_str(), &st) != 0) return;

	bool is_sym = fs::is_symlink(p, ec);
	bool is_dir = fs::is_directory(p, ec);

	GtkWidget* dialog = gtk_dialog_new_with_buttons(
		(p.filename().string() + " - Properties").c_str(),
		parent,
		GTK_DIALOG_MODAL,
		"_Close", GTK_RESPONSE_CLOSE,
		nullptr
	);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 440, 460);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	GtkWidget* notebook = gtk_notebook_new();
	gtk_container_set_border_width(GTK_CONTAINER(notebook), 8);
	gtk_box_pack_start(GTK_BOX(content), notebook, TRUE, TRUE, 0);

	GtkWidget* gen_grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(gen_grid), 6);
	gtk_grid_set_column_spacing(GTK_GRID(gen_grid), 14);
	gtk_container_set_border_width(GTK_CONTAINER(gen_grid), 14);

	int row = 0;

	GIcon* gicon = nullptr;
	if (is_dir) {
		gicon = g_themed_icon_new("folder");
	} else {
		gicon = create_file_gicon(p.string(), p.filename().string());
	}

	GtkWidget* icon_widget = gtk_image_new_from_gicon(gicon, GTK_ICON_SIZE_DIALOG);
	g_object_unref(gicon);

	GtkWidget* name_lbl = gtk_label_new(nullptr);
	gchar* escaped_name = g_markup_escape_text(p.filename().c_str(), -1);
	gchar* markup = g_strdup_printf("<span size='large' weight='bold'>%s</span>", escaped_name);
	gtk_label_set_markup(GTK_LABEL(name_lbl), markup);
	gtk_widget_set_halign(name_lbl, GTK_ALIGN_START);
	gtk_label_set_line_wrap(GTK_LABEL(name_lbl), TRUE);
	gtk_label_set_selectable(GTK_LABEL(name_lbl), TRUE);
	g_free(escaped_name);
	g_free(markup);

	gtk_grid_attach(GTK_GRID(gen_grid), icon_widget, 0, row, 1, 1);
	gtk_grid_attach(GTK_GRID(gen_grid), name_lbl, 1, row, 1, 1);
	row++;

	auto add_prop_row = [&](const char* key, const std::string& val) -> GtkWidget* {
		GtkWidget* k_lbl = gtk_label_new(nullptr);
		gchar* km = g_strdup_printf("<b>%s</b>", key);
		gtk_label_set_markup(GTK_LABEL(k_lbl), km);
		g_free(km);
		gtk_widget_set_halign(k_lbl, GTK_ALIGN_END);
		gtk_widget_set_valign(k_lbl, GTK_ALIGN_START);

		GtkWidget* v_lbl = gtk_label_new(val.c_str());
		gtk_widget_set_halign(v_lbl, GTK_ALIGN_START);
		gtk_widget_set_hexpand(v_lbl, TRUE);
		gtk_label_set_xalign(GTK_LABEL(v_lbl), 0.0f);
		gtk_label_set_selectable(GTK_LABEL(v_lbl), TRUE);
		gtk_label_set_line_wrap(GTK_LABEL(v_lbl), TRUE);
		gtk_label_set_line_wrap_mode(GTK_LABEL(v_lbl), PANGO_WRAP_WORD_CHAR);

		gtk_grid_attach(GTK_GRID(gen_grid), k_lbl, 0, row, 1, 1);
		gtk_grid_attach(GTK_GRID(gen_grid), v_lbl, 1, row, 1, 1);
		row++;
		return v_lbl;
	};

	auto add_spacer = [&]() {
		GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
		gtk_widget_set_margin_top(sep, 6);
		gtk_widget_set_margin_bottom(sep, 6);
		gtk_grid_attach(GTK_GRID(gen_grid), sep, 0, row, 2, 1);
		row++;
	};

	add_spacer();

	std::string kind_str = is_dir ? "Folder (inode/directory)" : "File";
	if (!is_dir) {
		std::string ctype = detect_file_content_type(p.string(), p.filename().string());
		gchar* desc = g_content_type_get_description(ctype.c_str());
		gchar* mime = g_content_type_get_mime_type(ctype.c_str());
		kind_str = std::string(desc ? desc : "File") + " (" + std::string(mime ? mime : ctype) + ")";
		g_free(desc);
		g_free(mime);
	}
	if (is_sym) kind_str = "Symbolic Link -> " + kind_str;
	add_prop_row("Kind:", kind_str);

	if (is_sym) {
		fs::path target = fs::read_symlink(p, ec);
		add_prop_row("Link Target:", ec ? "Broken link" : target.string());
	}

	add_prop_row("Location:", p.parent_path().string());

	add_spacer();

	time_t t_created = (has_stx && (stx.stx_mask & STATX_BTIME)) ? stx.stx_btime.tv_sec : st.st_ctime;
	time_t t_modified = st.st_mtime;
	time_t t_accessed = st.st_atime;

	add_prop_row("Created:", format_unix_time(t_created));
	add_prop_row("Modified:", format_unix_time(t_modified));
	add_prop_row("Accessed:", format_unix_time(t_accessed));

	add_spacer();
	struct SingleDirScan {
		std::atomic<bool> cancel{false};
		std::atomic<bool> done{false};
		std::atomic<uintmax_t> bytes{0};
		std::atomic<uintmax_t> items{0};
		GtkWidget* size_lbl = nullptr;
		GtkWidget* contents_lbl = nullptr;
		guint poll_id = 0;
		~SingleDirScan() {
			if (size_lbl) g_object_remove_weak_pointer(G_OBJECT(size_lbl), reinterpret_cast<gpointer*>(&size_lbl));
			if (contents_lbl) g_object_remove_weak_pointer(G_OBJECT(contents_lbl), reinterpret_cast<gpointer*>(&contents_lbl));
		}
	};
	auto dir_scan = std::make_shared<SingleDirScan>();

	if (is_dir) {
		dir_scan->size_lbl = add_prop_row("Size:", "Calculating...");
		dir_scan->contents_lbl = add_prop_row("Contents:", "Scanning...");
		std::thread([dir_scan, filepath]() {
			fast_scan_dir_posix(filepath, dir_scan->cancel, dir_scan->bytes, &dir_scan->items);
			dir_scan->done.store(true);
		}).detach();
		g_object_add_weak_pointer(G_OBJECT(dir_scan->size_lbl), reinterpret_cast<gpointer*>(&dir_scan->size_lbl));
		g_object_add_weak_pointer(G_OBJECT(dir_scan->contents_lbl), reinterpret_cast<gpointer*>(&dir_scan->contents_lbl));
		auto* poll_holder = new std::shared_ptr<SingleDirScan>(dir_scan);
		dir_scan->poll_id = g_timeout_add_full(G_PRIORITY_DEFAULT, 100, +[](gpointer d) -> gboolean {
			auto& st = *static_cast<std::shared_ptr<SingleDirScan>*>(d);
			if (st->cancel.load() || !st->size_lbl || !st->contents_lbl) { st->poll_id = 0; return G_SOURCE_REMOVE; }
			bool fin = st->done.load();
			std::string sz_t = format_bytes_human(st->bytes.load()) + (fin ? "" : " (calculating...)");
			std::string ct_t = std::to_string(st->items.load()) + " item(s)" + (fin ? "" : "...");
			gtk_label_set_text(GTK_LABEL(st->size_lbl), sz_t.c_str());
			gtk_label_set_text(GTK_LABEL(st->contents_lbl), ct_t.c_str());
			if (fin) st->poll_id = 0;
			return fin ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
		}, poll_holder, [](gpointer d) {
			delete static_cast<std::shared_ptr<SingleDirScan>*>(d);
		});
	} else {
		uintmax_t fsz = 0;
		if (fs::is_regular_file(p, ec)) {
			fsz = fs::file_size(p, ec);
			if (ec) { fsz = 0; ec.clear(); }
		}
		std::string size_disp = format_bytes_human(fsz);
		std::string ext = p.extension().string();
		bool is_gvfs = (filepath.find("/gvfs/") != std::string::npos);
		if (!is_gvfs && is_supported_image(ext)) {
			std::string res = get_image_resolution(filepath);
			if (!res.empty()) size_disp += "  [" + res + "]";
		} else if (!is_gvfs && is_supported_audio(ext)) {
			std::string dur = get_audio_duration(filepath);
			if (!dur.empty()) size_disp += "  [" + dur + "]";
		}
		add_prop_row("Size:", size_disp);
		add_prop_row("Contents:", "1 file");
	}

	struct statvfs vfs{};
	if (query_real_statvfs(filepath, vfs)) {
		uintmax_t real_tot = static_cast<uintmax_t>(vfs.f_blocks) * vfs.f_frsize;
		uintmax_t free_cap = static_cast<uintmax_t>(vfs.f_bavail) * vfs.f_frsize;
		add_prop_row("Capacity:", format_bytes_human(free_cap) + " free of " + format_bytes_human(real_tot));
	}

	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), gen_grid, gtk_label_new(tr("General")));

	GtkWidget* perm_grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(perm_grid), 10);
	gtk_grid_set_column_spacing(GTK_GRID(perm_grid), 14);
	gtk_container_set_border_width(GTK_CONTAINER(perm_grid), 16);

	struct passwd* pw = getpwuid(st.st_uid);
	struct group* gr = getgrgid(st.st_gid);
	std::string owner_name = pw ? pw->pw_name : std::to_string(st.st_uid);
	std::string group_name = gr ? gr->gr_name : std::to_string(st.st_gid);

	auto make_rw_combo = [](bool r, bool w) -> GtkWidget* {
		GtkWidget* cb = gtk_combo_box_text_new();
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), "None");
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), "Read only");
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), "Write only");
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cb), "Read & Write");
		int idx = (r ? 1 : 0) + (w ? 2 : 0);
		gtk_combo_box_set_active(GTK_COMBO_BOX(cb), idx);
		return cb;
	};

	auto* pctx = new PermDialogCtx();
	pctx->filepath = filepath;
	pctx->updating = true;
	pctx->owner_combo = make_rw_combo(st.st_mode & S_IRUSR, st.st_mode & S_IWUSR);
	pctx->group_combo = make_rw_combo(st.st_mode & S_IRGRP, st.st_mode & S_IWGRP);
	pctx->other_combo = make_rw_combo(st.st_mode & S_IROTH, st.st_mode & S_IWOTH);
	pctx->exec_check = gtk_check_button_new_with_label("Allow this file to run as a program");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pctx->exec_check), (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);

	char init_mode[64];
	snprintf(init_mode, sizeof(init_mode), "Mode: 0%o", st.st_mode & 0777);
	pctx->mode_label = gtk_label_new(init_mode);
	gtk_widget_set_halign(pctx->mode_label, GTK_ALIGN_START);
	pctx->updating = false;

	int prow = 0;
	auto add_perm_row = [&](const std::string& label_txt, GtkWidget* widget) {
		GtkWidget* lbl = gtk_label_new(nullptr);
		gchar* m = g_strdup_printf("<b>%s</b>", label_txt.c_str());
		gtk_label_set_markup(GTK_LABEL(lbl), m);
		g_free(m);
		gtk_widget_set_halign(lbl, GTK_ALIGN_END);
		gtk_grid_attach(GTK_GRID(perm_grid), lbl, 0, prow, 1, 1);
		gtk_grid_attach(GTK_GRID(perm_grid), widget, 1, prow, 1, 1);
		prow++;
	};

	add_perm_row("Owner (" + owner_name + "):", pctx->owner_combo);
	add_perm_row("Group (" + group_name + "):", pctx->group_combo);
	add_perm_row("Others:", pctx->other_combo);

	GtkWidget* psep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_grid_attach(GTK_GRID(perm_grid), psep, 0, prow++, 2, 1);

	add_perm_row("Program:", pctx->exec_check);
	gtk_grid_attach(GTK_GRID(perm_grid), pctx->mode_label, 1, prow++, 1, 1);

	g_signal_connect(pctx->owner_combo, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer d) {
		apply_permissions_from_ui(static_cast<PermDialogCtx*>(d));
	}), pctx);
	g_signal_connect(pctx->group_combo, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer d) {
		apply_permissions_from_ui(static_cast<PermDialogCtx*>(d));
	}), pctx);
	g_signal_connect(pctx->other_combo, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer d) {
		apply_permissions_from_ui(static_cast<PermDialogCtx*>(d));
	}), pctx);
	g_signal_connect(pctx->exec_check, "toggled", G_CALLBACK(+[](GtkToggleButton*, gpointer d) {
		apply_permissions_from_ui(static_cast<PermDialogCtx*>(d));
	}), pctx);

	if (is_sym) gtk_widget_set_sensitive(perm_grid, FALSE);
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), perm_grid, gtk_label_new(tr("Permissions")));

	struct HashCalcState {
		std::string filepath;
		std::atomic<bool> cancel{false};
		std::atomic<bool> running{false};
		std::atomic<bool> done{false};
		std::mutex mtx;
		std::string md5, sha1, sha256;
		GtkWidget* md5_entry = nullptr;
		GtkWidget* sha1_entry = nullptr;
		GtkWidget* sha256_entry = nullptr;
		GtkWidget* calc_btn = nullptr;
		guint poll_id = 0;
		~HashCalcState() {
			if (md5_entry) g_object_remove_weak_pointer(G_OBJECT(md5_entry), reinterpret_cast<gpointer*>(&md5_entry));
			if (sha1_entry) g_object_remove_weak_pointer(G_OBJECT(sha1_entry), reinterpret_cast<gpointer*>(&sha1_entry));
			if (sha256_entry) g_object_remove_weak_pointer(G_OBJECT(sha256_entry), reinterpret_cast<gpointer*>(&sha256_entry));
			if (calc_btn) g_object_remove_weak_pointer(G_OBJECT(calc_btn), reinterpret_cast<gpointer*>(&calc_btn));
		}
	};
	auto hash_state = std::make_shared<HashCalcState>();
	hash_state->filepath = filepath;

	if (!is_dir && !is_sym) {
		GtkWidget* hgrid = gtk_grid_new();
		gtk_grid_set_row_spacing(GTK_GRID(hgrid), 10);
		gtk_grid_set_column_spacing(GTK_GRID(hgrid), 8);
		gtk_container_set_border_width(GTK_CONTAINER(hgrid), 16);

		auto add_hash_row = [&](int r_idx, const char* title) -> GtkWidget* {
			GtkWidget* lbl = gtk_label_new(nullptr);
			gchar* mk = g_strdup_printf("<b>%s</b>", title);
			gtk_label_set_markup(GTK_LABEL(lbl), mk);
			g_free(mk);
			gtk_widget_set_halign(lbl, GTK_ALIGN_END);
			GtkWidget* ent = gtk_entry_new();
			gtk_editable_set_editable(GTK_EDITABLE(ent), FALSE);
			gtk_widget_set_hexpand(ent, TRUE);
			gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "Click Calculate...");
			GtkWidget* cp_btn = gtk_button_new_from_icon_name("edit-copy-symbolic", GTK_ICON_SIZE_BUTTON);
			gtk_widget_set_tooltip_text(cp_btn, "Copy checksum");
			g_signal_connect(cp_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
				const char* txt = gtk_entry_get_text(GTK_ENTRY(d));
				if (txt && *txt) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), txt, -1);
			}), ent);
			gtk_grid_attach(GTK_GRID(hgrid), lbl, 0, r_idx, 1, 1);
			gtk_grid_attach(GTK_GRID(hgrid), ent, 1, r_idx, 1, 1);
			gtk_grid_attach(GTK_GRID(hgrid), cp_btn, 2, r_idx, 1, 1);
			return ent;
		};

		hash_state->md5_entry = add_hash_row(0, "MD5:");
		hash_state->sha1_entry = add_hash_row(1, "SHA-1:");
		hash_state->sha256_entry = add_hash_row(2, "SHA-256:");

		GtkWidget* cmp_lbl = gtk_label_new(nullptr);
		gtk_label_set_markup(GTK_LABEL(cmp_lbl), "<b>Compare:</b>");
		gtk_widget_set_halign(cmp_lbl, GTK_ALIGN_END);
		GtkWidget* cmp_ent = gtk_entry_new();
		gtk_entry_set_placeholder_text(GTK_ENTRY(cmp_ent), "Paste expected MD5 / SHA-1 / SHA-256 hash...");
		GtkWidget* cmp_res = gtk_label_new("");
		gtk_widget_set_halign(cmp_res, GTK_ALIGN_START);
		gtk_grid_attach(GTK_GRID(hgrid), cmp_lbl, 0, 3, 1, 1);
		gtk_grid_attach(GTK_GRID(hgrid), cmp_ent, 1, 3, 2, 1);
		gtk_grid_attach(GTK_GRID(hgrid), cmp_res, 1, 4, 2, 1);

		struct CmpCtx { GtkWidget *m, *s1, *s2, *ent, *res; };
		auto* cctx = new CmpCtx{hash_state->md5_entry, hash_state->sha1_entry, hash_state->sha256_entry, cmp_ent, cmp_res};
		g_object_set_data_full(G_OBJECT(hgrid), "cmp_ctx", cctx, [](gpointer d){ delete static_cast<CmpCtx*>(d); });
		auto verify_fn = +[](gpointer d) {
			auto* c = static_cast<CmpCtx*>(d);
			std::string q = gtk_entry_get_text(GTK_ENTRY(c->ent));
			std::string clean;
			for (char ch : q) if (!g_ascii_isspace(ch)) clean += static_cast<char>(g_ascii_tolower(ch));
			if (clean.empty()) { gtk_label_set_text(GTK_LABEL(c->res), ""); return; }
			const char* m = gtk_entry_get_text(GTK_ENTRY(c->m));
			const char* s1 = gtk_entry_get_text(GTK_ENTRY(c->s1));
			const char* s2 = gtk_entry_get_text(GTK_ENTRY(c->s2));
			if (m && clean == m) gtk_label_set_markup(GTK_LABEL(c->res), "<span foreground='#22c55e' weight='bold'>✓ Matches MD5</span>");
			else if (s1 && clean == s1) gtk_label_set_markup(GTK_LABEL(c->res), "<span foreground='#22c55e' weight='bold'>✓ Matches SHA-1</span>");
			else if (s2 && clean == s2) gtk_label_set_markup(GTK_LABEL(c->res), "<span foreground='#22c55e' weight='bold'>✓ Matches SHA-256</span>");
			else gtk_label_set_markup(GTK_LABEL(c->res), "<span foreground='#ef4444' weight='bold'>✗ Hash does not match</span>");
		};
		g_signal_connect_swapped(cmp_ent, "changed", G_CALLBACK(verify_fn), cctx);
		g_signal_connect_swapped(hash_state->sha256_entry, "changed", G_CALLBACK(verify_fn), cctx);

		hash_state->calc_btn = gtk_button_new_with_label("Calculate Checksums");
		g_object_add_weak_pointer(G_OBJECT(hash_state->md5_entry), reinterpret_cast<gpointer*>(&hash_state->md5_entry));
		g_object_add_weak_pointer(G_OBJECT(hash_state->sha1_entry), reinterpret_cast<gpointer*>(&hash_state->sha1_entry));
		g_object_add_weak_pointer(G_OBJECT(hash_state->sha256_entry), reinterpret_cast<gpointer*>(&hash_state->sha256_entry));
		g_object_add_weak_pointer(G_OBJECT(hash_state->calc_btn), reinterpret_cast<gpointer*>(&hash_state->calc_btn));
		gtk_grid_attach(GTK_GRID(hgrid), hash_state->calc_btn, 1, 5, 2, 1);

		auto* h_holder = new std::shared_ptr<HashCalcState>(hash_state);
		g_signal_connect_data(hash_state->calc_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto& hs = *static_cast<std::shared_ptr<HashCalcState>*>(d);
			if (hs->running.exchange(true)) return;
			gtk_widget_set_sensitive(hs->calc_btn, FALSE);
			gtk_button_set_label(GTK_BUTTON(hs->calc_btn), "Calculating...");
			auto worker_hs = hs;
			std::thread([worker_hs]() {
				int fd = open(worker_hs->filepath.c_str(), O_RDONLY | O_CLOEXEC);
				if (fd < 0) {
					if (!worker_hs->cancel.load()) {
						std::lock_guard<std::mutex> lk(worker_hs->mtx);
						worker_hs->md5 = worker_hs->sha1 = worker_hs->sha256 = "Error: Unreadable file";
					}
					worker_hs->done.store(true);
					return;
				}
				GChecksum* c_md5 = g_checksum_new(G_CHECKSUM_MD5);
				GChecksum* c_sha1 = g_checksum_new(G_CHECKSUM_SHA1);
				GChecksum* c_sha256 = g_checksum_new(G_CHECKSUM_SHA256);
				bool read_ok = true;
				{
					posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
					std::vector<guchar> buf(131072);
					while (!worker_hs->cancel.load()) {
						ssize_t n = read(fd, buf.data(), buf.size());
						if (n == 0) break;
						if (n < 0) {
							if (errno == EINTR) continue;
							read_ok = false;
							break;
						}
						g_checksum_update(c_md5, buf.data(), n);
						g_checksum_update(c_sha1, buf.data(), n);
						g_checksum_update(c_sha256, buf.data(), n);
					}
					close(fd);
				}
				if (!worker_hs->cancel.load()) {
					std::lock_guard<std::mutex> lk(worker_hs->mtx);
					if (read_ok) {
						worker_hs->md5 = g_checksum_get_string(c_md5);
						worker_hs->sha1 = g_checksum_get_string(c_sha1);
						worker_hs->sha256 = g_checksum_get_string(c_sha256);
					} else {
						worker_hs->md5 = worker_hs->sha1 = worker_hs->sha256 = "Error: Unreadable file";
					}
				}
				g_checksum_free(c_md5);
				g_checksum_free(c_sha1);
				g_checksum_free(c_sha256);
				worker_hs->done.store(true);
			}).detach();
			auto* poll_hs = new std::shared_ptr<HashCalcState>(hs);
			hs->poll_id = g_timeout_add_full(G_PRIORITY_DEFAULT, 80, +[](gpointer pd) -> gboolean {
				auto& st = *static_cast<std::shared_ptr<HashCalcState>*>(pd);
				if (st->cancel.load() || !st->md5_entry || !st->sha1_entry || !st->sha256_entry) { st->poll_id = 0; return G_SOURCE_REMOVE; }
				if (!st->done.load()) return G_SOURCE_CONTINUE;
				{
					std::lock_guard<std::mutex> lk(st->mtx);
					gtk_entry_set_text(GTK_ENTRY(st->md5_entry), st->md5.c_str());
					gtk_entry_set_text(GTK_ENTRY(st->sha1_entry), st->sha1.c_str());
					gtk_entry_set_text(GTK_ENTRY(st->sha256_entry), st->sha256.c_str());
				}
				if (st->calc_btn) gtk_button_set_label(GTK_BUTTON(st->calc_btn), "Done");
				st->poll_id = 0;
				return G_SOURCE_REMOVE;
			}, poll_hs, [](gpointer pd) { delete static_cast<std::shared_ptr<HashCalcState>*>(pd); });
		}), h_holder, [](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<HashCalcState>*>(d); }, static_cast<GConnectFlags>(0));

		gtk_notebook_append_page(GTK_NOTEBOOK(notebook), hgrid, gtk_label_new(tr("Checksums")));
	}

	app_append_property_pages(app, GTK_NOTEBOOK(notebook), {filepath});

	gtk_widget_show_all(dialog);
	gtk_dialog_run(GTK_DIALOG(dialog));
	dir_scan->cancel.store(true);
	if (dir_scan->poll_id != 0) { g_source_remove(dir_scan->poll_id); dir_scan->poll_id = 0; }
	hash_state->cancel.store(true);
	if (hash_state->poll_id != 0) { g_source_remove(hash_state->poll_id); hash_state->poll_id = 0; }
	bool perm_changed = pctx->changed;
	gtk_widget_destroy(dialog);
	delete pctx;
	if (perm_changed && app) app_refresh_active_dir(app);
}

void show_multi_properties_dialog_win(GtkWindow* parent, AppState* app, const std::vector<std::string>& paths) {
	if (paths.empty()) return;
	if (paths[0].rfind("trash://", 0) == 0 || paths[0].rfind("computer://", 0) == 0 || paths[0].rfind("archive://", 0) == 0 || paths[0].rfind("unmounted://", 0) == 0) return;
	if (paths.size() == 1) {
		show_properties_dialog_win(parent, app, paths[0]);
		return;
	}

	std::error_code ec;
	uintmax_t file_cnt = 0;
	uintmax_t dir_cnt = 0;
	uintmax_t init_bytes = 0;
	std::vector<std::string> dirs_to_scan;

	for (const auto& fp : paths) {
		ec.clear();
		fs::path p(fp);
		auto st = fs::symlink_status(p, ec);
		if (ec) continue;
		if (st.type() == fs::file_type::directory) {
			dir_cnt++;
			dirs_to_scan.push_back(fp);
		} else {
			file_cnt++;
			if (st.type() == fs::file_type::regular) {
				uintmax_t sz = fs::file_size(p, ec);
				if (!ec) init_bytes += sz;
			}
		}
	}

	GtkWidget* dialog = gtk_dialog_new_with_buttons(
		"Multiple Items - Properties",
		parent,
		GTK_DIALOG_MODAL,
		"_Close", GTK_RESPONSE_CLOSE,
		nullptr
	);
	gtk_window_set_default_size(GTK_WINDOW(dialog), 420, 300);
	GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));

	GtkWidget* grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
	gtk_container_set_border_width(GTK_CONTAINER(grid), 16);

	int row = 0;
	GtkWidget* icon_w = nullptr;
	if (dir_cnt > 0 && file_cnt == 0) {
		icon_w = gtk_image_new_from_icon_name("folder", GTK_ICON_SIZE_DIALOG);
	} else if (dir_cnt > 0 && file_cnt > 0) {
		if (GdkPixbuf* base = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "folder", 48, GTK_ICON_LOOKUP_USE_BUILTIN, nullptr)) {
			if (GdkPixbuf* mix = composite_icon_emblem(base, "text-x-generic", 0.66)) {
				icon_w = gtk_image_new_from_pixbuf(mix);
				g_object_unref(mix);
			}
			g_object_unref(base);
		}
	}
	if (!icon_w) {
		icon_w = gtk_image_new_from_icon_name("document-multiple-symbolic", GTK_ICON_SIZE_DIALOG);
	}
	GtkWidget* title_w = gtk_label_new(nullptr);
	gchar* mk = g_strdup_printf("<span size='large' weight='bold'>%zu Items Selected</span>", paths.size());
	gtk_label_set_markup(GTK_LABEL(title_w), mk);
	g_free(mk);
	gtk_widget_set_halign(title_w, GTK_ALIGN_START);
	gtk_grid_attach(GTK_GRID(grid), icon_w, 0, row, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), title_w, 1, row++, 1, 1);

	GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
	gtk_grid_attach(GTK_GRID(grid), sep, 0, row++, 2, 1);

	auto add_r = [&](const char* k, const std::string& v) -> GtkWidget* {
		GtkWidget* kl = gtk_label_new(nullptr);
		gchar* km = g_strdup_printf("<b>%s</b>", k);
		gtk_label_set_markup(GTK_LABEL(kl), km);
		g_free(km);
		gtk_widget_set_halign(kl, GTK_ALIGN_END);
		GtkWidget* vl = gtk_label_new(v.c_str());
		gtk_widget_set_halign(vl, GTK_ALIGN_START);
		gtk_widget_set_hexpand(vl, TRUE);
		gtk_label_set_xalign(GTK_LABEL(vl), 0.0f);
		gtk_label_set_selectable(GTK_LABEL(vl), TRUE);
		gtk_label_set_line_wrap(GTK_LABEL(vl), TRUE);
		gtk_label_set_line_wrap_mode(GTK_LABEL(vl), PANGO_WRAP_WORD_CHAR);
		gtk_grid_attach(GTK_GRID(grid), kl, 0, row, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), vl, 1, row++, 1, 1);
		return vl;
	};

	std::ostringstream contents_ss;
	contents_ss << file_cnt << " file(s), " << dir_cnt << " folder(s)";
	add_r("Contents:", contents_ss.str());
	add_r("Location:", fs::path(paths[0]).parent_path().string());
	std::string init_size_txt = format_bytes_human(init_bytes) + (dirs_to_scan.empty() ? "" : " (calculating...)");
	GtkWidget* size_lbl = add_r("Total Size:", init_size_txt);

	struct statvfs vfs{};
	if (query_real_statvfs(paths[0], vfs)) {
		uintmax_t total_cap = static_cast<uintmax_t>(vfs.f_blocks) * vfs.f_frsize;
		uintmax_t free_cap = static_cast<uintmax_t>(vfs.f_bavail) * vfs.f_frsize;
		add_r("Capacity:", format_bytes_human(free_cap) + " free of " + format_bytes_human(total_cap));
	}

	struct MultiPropState {
		std::atomic<bool> cancel{false};
		std::atomic<bool> done{false};
		std::atomic<uintmax_t> bytes{0};
		GtkWidget* size_lbl = nullptr;
		guint poll_id = 0;
		~MultiPropState() {
			if (size_lbl) g_object_remove_weak_pointer(G_OBJECT(size_lbl), reinterpret_cast<gpointer*>(&size_lbl));
		}
	};
	auto mp_state = std::make_shared<MultiPropState>();
	mp_state->bytes.store(init_bytes);
	mp_state->size_lbl = size_lbl;
	g_object_add_weak_pointer(G_OBJECT(mp_state->size_lbl), reinterpret_cast<gpointer*>(&mp_state->size_lbl));

	if (!dirs_to_scan.empty()) {
		std::thread([mp_state, dirs_to_scan]() {
			for (const auto& d : dirs_to_scan) {
				if (mp_state->cancel.load()) break;
				fast_scan_dir_posix(d, mp_state->cancel, mp_state->bytes, nullptr);
			}
			mp_state->done.store(true);
		}).detach();
		auto* mp_holder = new std::shared_ptr<MultiPropState>(mp_state);
		mp_state->poll_id = g_timeout_add_full(G_PRIORITY_DEFAULT, 100, +[](gpointer d) -> gboolean {
			auto& st = *static_cast<std::shared_ptr<MultiPropState>*>(d);
			if (st->cancel.load() || !GTK_IS_LABEL(st->size_lbl)) { st->poll_id = 0; return G_SOURCE_REMOVE; }
			bool finished = st->done.load();
			std::string txt = format_bytes_human(st->bytes.load()) + (finished ? "" : " (calculating...)");
			gtk_label_set_text(GTK_LABEL(st->size_lbl), txt.c_str());
			if (finished) st->poll_id = 0;
			return finished ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
		}, mp_holder, [](gpointer d) {
			delete static_cast<std::shared_ptr<MultiPropState>*>(d);
		});
	}

	GtkWidget* m_notebook = gtk_notebook_new();
	gtk_container_set_border_width(GTK_CONTAINER(m_notebook), 8);
	gtk_notebook_append_page(GTK_NOTEBOOK(m_notebook), grid, gtk_label_new(tr("General")));
	app_append_property_pages(app, GTK_NOTEBOOK(m_notebook), paths);
	gtk_box_pack_start(GTK_BOX(content), m_notebook, TRUE, TRUE, 0);
	gtk_widget_show_all(dialog);
	gtk_dialog_run(GTK_DIALOG(dialog));
	mp_state->cancel.store(true);
	if (mp_state->poll_id != 0) { g_source_remove(mp_state->poll_id); mp_state->poll_id = 0; }
	gtk_widget_destroy(dialog);
}

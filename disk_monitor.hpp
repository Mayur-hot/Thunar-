#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sys/fanotify.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <unordered_map>
#include <signal.h>
#include <deque>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <filesystem>
#include "xfce_integration.hpp"


inline void emit_diskmon_line(pid_t pid, const char* op, const std::string& fpath) {
	if (fpath.empty() || fpath.rfind("/proc/", 0) == 0 || fpath.rfind("/sys/", 0) == 0 ||
	    fpath.rfind("/dev/", 0) == 0 || fpath.find(" (deleted)") != std::string::npos) return;
	static std::unordered_map<pid_t, std::pair<time_t, std::string>> pid_cache;
	char tbuf[32];
	time_t now = time(nullptr);
	std::string proc;
	if (auto pit = pid_cache.find(pid); pit != pid_cache.end() && (now - pit->second.first) < 5) {
		proc = pit->second.second;
	} else {
		char comm_p[64], comm_buf[64];
		proc = "pid:" + std::to_string(pid);
		std::snprintf(comm_p, sizeof(comm_p), "/proc/%d/comm", pid);
		int cfd = open(comm_p, O_RDONLY | O_CLOEXEC);
		if (cfd >= 0) {
			ssize_t cr = read(cfd, comm_buf, sizeof(comm_buf) - 1);
			close(cfd);
			if (cr > 0) {
				while (cr > 0 && (comm_buf[cr - 1] == '\n' || comm_buf[cr - 1] == '\r')) --cr;
				comm_buf[cr] = '\0';
				proc = std::string(comm_buf) + " (" + std::to_string(pid) + ")";
			}
		}
		if (pid_cache.size() > 1024) pid_cache.clear();
		if (pid > 0) pid_cache[pid] = {now, proc};
	}
	struct tm tb{}; localtime_r(&now, &tb);
	std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tb);
	std::printf("%s\t%s\t%s\t%s\n", tbuf, proc.c_str(), op, fpath.c_str());
	std::fflush(stdout);
}

inline int run_diskmon_root_helper(const std::string& extra_watch_dir = "") {
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	signal(SIGPIPE, SIG_DFL);
	setvbuf(stdout, nullptr, _IOLBF, 0);
	int mnt_fd = fanotify_init(FAN_CLASS_NOTIF | FAN_CLOEXEC | FAN_NONBLOCK, O_RDONLY | O_LARGEFILE | O_CLOEXEC);
	if (mnt_fd < 0) return 1;
#ifdef FAN_REPORT_DFID_NAME
	int dfid_fd = fanotify_init(FAN_CLASS_NOTIF | FAN_REPORT_DFID_NAME | FAN_CLOEXEC | FAN_NONBLOCK, O_RDONLY | O_LARGEFILE | O_CLOEXEC);
#else
	int dfid_fd = -1;
#endif
	uint64_t mnt_mask = FAN_ACCESS | FAN_MODIFY | FAN_OPEN | FAN_CLOSE_WRITE | FAN_EVENT_ON_CHILD;
#ifdef FAN_CREATE
	uint64_t dfid_mask = FAN_CREATE | FAN_DELETE | FAN_MOVED_TO | FAN_MOVED_FROM | FAN_ONDIR | FAN_EVENT_ON_CHILD;
#else
	uint64_t dfid_mask = 0;
#endif
	auto unescape_mnt = [](const std::string& raw) {
		std::string out;
		for (size_t i = 0; i < raw.size(); ++i) {
			if (raw[i] == '\\' && i + 3 < raw.size() && raw[i+1] >= '0' && raw[i+1] <= '7') {
				out += static_cast<char>(((raw[i+1]-'0')<<6) | ((raw[i+2]-'0')<<3) | (raw[i+3]-'0'));
				i += 3;
			} else out += raw[i];
		}
		return out;
	};
	int ino_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	std::unordered_map<int, std::string> ino_watches;
	auto add_ino_tree = [&](const std::string& root_dir, int max_depth) {
		if (ino_fd < 0) return;
		int wd0 = inotify_add_watch(ino_fd, root_dir.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
		if (wd0 >= 0) ino_watches[wd0] = root_dir;
		std::error_code iec;
		auto it = fs::recursive_directory_iterator(root_dir, fs::directory_options::skip_permission_denied, iec);
		for (; !iec && it != fs::recursive_directory_iterator(); it.increment(iec)) {
			if (it.depth() >= max_depth) { it.disable_recursion_pending(); continue; }
			if (it->is_directory(iec)) {
				std::string dp = it->path().string();
				int wd = inotify_add_watch(ino_fd, dp.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
				if (wd >= 0) ino_watches[wd] = std::move(dp);
			}
			iec.clear();
		}
	};
	add_ino_tree("/tmp", 2);
	{
		std::error_code dec;
		std::vector<fs::path> watch_roots;
		if (!extra_watch_dir.empty()) watch_roots.emplace_back(extra_watch_dir);
		if (const char* hm = std::getenv("HOME")) watch_roots.push_back(fs::path(hm) / "Desktop");
		if (fs::is_directory("/home", dec))
			for (const auto& de : fs::directory_iterator("/home", fs::directory_options::skip_permission_denied, dec))
				watch_roots.push_back(de.path() / "Desktop");
		std::unordered_set<std::string> seen_roots;
		for (const auto& wr : watch_roots) {
			for (const auto& cand : {wr, fs::weakly_canonical(wr, dec)}) {
				dec.clear();
				if (!cand.empty() && fs::is_directory(cand, dec) && seen_roots.insert(cand.string()).second)
					add_ino_tree(cand.string(), 4);
			}
		}
	}
	std::unordered_set<std::string> marked;
	std::vector<int> mount_fds;
	std::ifstream pm("/proc/mounts");
	std::string dev, raw_mnt, fst;
	while (pm >> dev >> raw_mnt >> fst) {
		pm.ignore(4096, '\n');
		std::string mnt = unescape_mnt(raw_mnt);
		bool is_user_tmp = (mnt == "/tmp" || mnt == "/var/tmp");
		bool is_live_mem = (mnt == "/run/initramfs" || mnt.rfind("/run/initramfs/", 0) == 0);
		if (fst == "proc" || fst == "sysfs" || fst == "devtmpfs" || fst == "devpts" || (fst == "tmpfs" && !is_user_tmp && !is_live_mem) ||
		    fst == "cgroup" || fst == "cgroup2" || fst == "securityfs" || fst == "pstore" ||
		    fst == "debugfs" || fst == "tracefs" || fst == "fusectl" ||
		    mnt.rfind("/proc", 0) == 0 || mnt.rfind("/sys", 0) == 0 || mnt.rfind("/dev", 0) == 0 ||
		    (mnt.rfind("/run", 0) == 0 && !is_live_mem)) continue;
		if (!marked.insert(mnt).second) continue;
		int mfd = open(mnt.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (mfd >= 0) mount_fds.push_back(mfd);
		fanotify_mark(mnt_fd, FAN_MARK_ADD | FAN_MARK_MOUNT, mnt_mask, AT_FDCWD, mnt.c_str());
		if (dfid_fd >= 0) {
			int rc = -1;
#ifdef FAN_MARK_FILESYSTEM
			rc = fanotify_mark(dfid_fd, FAN_MARK_ADD | FAN_MARK_FILESYSTEM, dfid_mask, AT_FDCWD, mnt.c_str());
#endif
			if (rc < 0) fanotify_mark(dfid_fd, FAN_MARK_ADD, dfid_mask, AT_FDCWD, mnt.c_str());
		}
	}
	if (dfid_fd >= 0) {
		std::error_code ec;
		std::vector<fs::path> desk_cands{"/root/Desktop"};
		if (!extra_watch_dir.empty()) desk_cands.emplace_back(extra_watch_dir);
		if (const char* hm = std::getenv("HOME")) desk_cands.push_back(fs::path(hm) / "Desktop");
		if (fs::is_directory("/home", ec))
			for (const auto& de : fs::directory_iterator("/home", fs::directory_options::skip_permission_denied, ec))
				desk_cands.push_back(de.path() / "Desktop");
		for (const auto& dc : desk_cands) {
			fs::path canon = fs::weakly_canonical(dc, ec);
			if (!ec && fs::is_directory(canon, ec)) {
				fanotify_mark(dfid_fd, FAN_MARK_ADD, dfid_mask, AT_FDCWD, canon.c_str());
#ifdef FAN_MARK_FILESYSTEM
				fanotify_mark(dfid_fd, FAN_MARK_ADD | FAN_MARK_FILESYSTEM, dfid_mask, AT_FDCWD, canon.c_str());
#endif
			}
		}
	}
	pid_t self_pid = getpid();
	alignas(struct fanotify_event_metadata) char buf[8192];
	char link_p[64], path_buf[4096];
	struct pollfd pfds[3] = {{mnt_fd, POLLIN, 0}, {dfid_fd, POLLIN, 0}, {ino_fd, POLLIN, 0}};
	int nfds = 3;

	while (poll(pfds, nfds, -1) >= 0) {
		if (pfds[0].revents & POLLIN) {
			ssize_t len = read(mnt_fd, buf, sizeof(buf));
			const auto* meta = reinterpret_cast<const struct fanotify_event_metadata*>(buf);
			while (len > 0 && FAN_EVENT_OK(meta, len)) {
				if (meta->fd >= 0) {
					if (meta->pid != self_pid) {
						std::snprintf(link_p, sizeof(link_p), "/proc/self/fd/%d", meta->fd);
						ssize_t pl = readlink(link_p, path_buf, sizeof(path_buf) - 1);
						if (pl > 0) {
							path_buf[pl] = '\0';
							const char* op = (meta->mask & (FAN_MODIFY | FAN_CLOSE_WRITE)) ? "WRITE" : ((meta->mask & FAN_ACCESS) ? "READ" : "OPEN");
							emit_diskmon_line(meta->pid, op, std::string(path_buf, pl));
						}
					}
					close(meta->fd);
				}
				meta = FAN_EVENT_NEXT(meta, len);
			}
		}
#ifdef FAN_REPORT_DFID_NAME
		if (dfid_fd >= 0 && (pfds[1].revents & POLLIN)) {
			ssize_t len = read(dfid_fd, buf, sizeof(buf));
			const auto* meta = reinterpret_cast<const struct fanotify_event_metadata*>(buf);
			while (len > 0 && FAN_EVENT_OK(meta, len)) {
				if (meta->pid != self_pid && meta->event_len > sizeof(*meta)) {
					const auto* info = reinterpret_cast<const struct fanotify_event_info_fid*>(meta + 1);
					if (info->hdr.info_type == FAN_EVENT_INFO_TYPE_DFID_NAME) {
						const auto* fh = reinterpret_cast<const struct file_handle*>(info->handle);
						const char* fn = reinterpret_cast<const char*>(fh->f_handle + fh->handle_bytes);
						int dfd = open_by_handle_at(AT_FDCWD, const_cast<struct file_handle*>(fh), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
						for (size_t mi = 0; dfd < 0 && mi < mount_fds.size(); ++mi)
							dfd = open_by_handle_at(mount_fds[mi], const_cast<struct file_handle*>(fh), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
						if (dfd >= 0) {
							std::snprintf(link_p, sizeof(link_p), "/proc/self/fd/%d", dfd);
							ssize_t pl = readlink(link_p, path_buf, sizeof(path_buf) - 1);
							close(dfd);
							if (pl > 0) {
								path_buf[pl] = '\0';
								std::string dir_s(path_buf, pl);
								std::string full_s = (*fn && std::strcmp(fn, ".") != 0) ? (dir_s == "/" ? ("/" + std::string(fn)) : (dir_s + "/" + fn)) : dir_s;
								const char* op = (meta->mask & FAN_CREATE) ? "CREATE" : ((meta->mask & FAN_DELETE) ? "DELETE" : "RENAME");
								emit_diskmon_line(meta->pid, op, full_s);
							}
						}
					}
				}
				meta = FAN_EVENT_NEXT(meta, len);
			}
		}
#endif
		if (ino_fd >= 0 && (pfds[2].revents & POLLIN)) {
			ssize_t ilen = read(ino_fd, buf, sizeof(buf));
			for (ssize_t off = 0; off < ilen; ) {
				const auto* ie = reinterpret_cast<const struct inotify_event*>(buf + off);
				off += sizeof(struct inotify_event) + ie->len;
				if (ie->mask & IN_IGNORED) { ino_watches.erase(ie->wd); continue; }
				auto wit = ino_watches.find(ie->wd);
				if (wit == ino_watches.end() || ie->len == 0 || !ie->name[0]) continue;
				std::string full_s = (wit->second == "/") ? ("/" + std::string(ie->name)) : (wit->second + "/" + ie->name);
				if ((ie->mask & (IN_CREATE | IN_MOVED_TO)) && (ie->mask & IN_ISDIR)) {
					int nwd = inotify_add_watch(ino_fd, full_s.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
					if (nwd >= 0) ino_watches[nwd] = full_s;
				}
				const char* op = (ie->mask & IN_CREATE) ? "CREATE" : ((ie->mask & IN_DELETE) ? "DELETE" : "RENAME");
				emit_diskmon_line(0, op, full_s);
			}
		}
	}
	if (ino_fd >= 0) close(ino_fd);
	for (int mfd : mount_fds) close(mfd);
	close(mnt_fd);
	if (dfid_fd >= 0) close(dfid_fd);
	return 0;
}

bool prompt_root_auth_password(GtkWindow* parent, const std::string& command_desc, std::string& out_pass);
void open_new_window_select_file(const std::string& file_path);
void open_new_window_for_path(const std::string& target_dir);

inline GtkWidget*& disk_monitor_win_ref() { static GtkWidget* w = nullptr; return w; }
inline void destroy_disk_monitor_dialog() {
	if (disk_monitor_win_ref() && GTK_IS_WIDGET(disk_monitor_win_ref())) {
		gtk_widget_destroy(disk_monitor_win_ref());
		disk_monitor_win_ref() = nullptr;
	}
}

inline void show_disk_monitor_dialog(GtkWindow* parent) {
	GtkWidget*& active_dm = disk_monitor_win_ref();
	if (active_dm && GTK_IS_WINDOW(active_dm)) { gtk_window_present(GTK_WINDOW(active_dm)); return; }
	std::string pass;
	if (!prompt_root_auth_password(parent, "Disk Activity Monitor (fanotify)", pass)) return;

	std::string self_exe = get_self_exe_path();
	const char* xdg_desk = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
	std::string user_desk = (xdg_desk && *xdg_desk) ? xdg_desk : (std::string(g_get_home_dir()) + "/Desktop");
	const gchar* argv[] = {"sudo", "-u", "root", "-S", "-p", "", self_exe.c_str(), "--diskmon-helper", user_desk.c_str(), nullptr};
	GError* err = nullptr;
	GSubprocess* sp = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE), &err);
	if (!sp) {
		secure_wipe_string(pass);
		if (err) g_error_free(err);
		return;
	}
	if (GOutputStream* sin = g_subprocess_get_stdin_pipe(sp)) {
		std::string pw_line = pass + "\n";
		g_output_stream_write_all(sin, pw_line.data(), pw_line.size(), nullptr, nullptr, nullptr);
		g_output_stream_close(sin, nullptr, nullptr);
		secure_wipe_string(pw_line);
	}
	secure_wipe_string(pass);

	GtkWidget* dlg = gtk_dialog_new_with_buttons("Live Disk Activity Monitor (DiskMon)", parent,
		static_cast<GtkDialogFlags>(0), "_Close", GTK_RESPONSE_CLOSE, nullptr);
	active_dm = dlg;
	gtk_window_set_default_size(GTK_WINDOW(dlg), 820, 480);
	gtk_window_set_icon_name(GTK_WINDOW(dlg), "drive-harddisk");

	GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(top), 6);
	GtkWidget* flt = gtk_search_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(flt), "Filter path or process...");
	GtkWidget* chk_w = gtk_check_button_new_with_label("Write"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_w), TRUE);
	GtkWidget* chk_c = gtk_check_button_new_with_label("Create/Del/Rename"); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_c), TRUE);
	GtkWidget* chk_r = gtk_check_button_new_with_label("Read");  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_r), FALSE);
	GtkWidget* chk_o = gtk_check_button_new_with_label("Open");  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_o), FALSE);
	GtkWidget* chk_p = gtk_toggle_button_new_with_label("Pause");
	GtkWidget* chk_s = gtk_check_button_new_with_label("Sync Scroll");
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_s), TRUE);
	GtkWidget* lim_cb = gtk_combo_box_text_new();
	for (const char* opt : {"500", "1000", "2000", "5000", "10000"})
		gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lim_cb), opt, opt);
	gtk_combo_box_set_active_id(GTK_COMBO_BOX(lim_cb), "2000");
	gtk_widget_set_tooltip_text(lim_cb, "Max lines kept in table (max 10,000)");
	GtkWidget* clr_btn = gtk_button_new_with_label("Clear");
	GtkWidget* exp_btn = gtk_button_new_with_label("Export CSV...");
	gtk_box_pack_start(GTK_BOX(top), flt, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_w, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_c, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_r, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_o, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_p, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), chk_s, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), gtk_label_new("Max:"), FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), lim_cb, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), clr_btn, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(top), exp_btn, FALSE, FALSE, 0);

	GtkListStore* st = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
	GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
	g_object_unref(st);
	const char* cols[4] = {"Time", "Process (PID)", "Operation", "File Path"};
	int widths[4] = {80, 165, 80, 460};
	for (int i = 0; i < 4; ++i) {
		GtkCellRenderer* rend = gtk_cell_renderer_text_new();
		GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(cols[i], rend, "text", i, nullptr);
		if (i == 2) {
			g_object_set(rend, "weight", PANGO_WEIGHT_BOLD, nullptr);
			gtk_tree_view_column_set_cell_data_func(c, rend, +[](GtkTreeViewColumn*, GtkCellRenderer* r, GtkTreeModel* m, GtkTreeIter* it, gpointer) {
				gchar* op = nullptr;
				gtk_tree_model_get(m, it, 2, &op, -1);
				const char* fg = "#94a3b8";
				if (op) {
					if (std::strcmp(op, "WRITE") == 0) fg = "#f59e0b";
					else if (std::strcmp(op, "CREATE") == 0) fg = "#22c55e";
					else if (std::strcmp(op, "DELETE") == 0) fg = "#ef4444";
					else if (std::strcmp(op, "RENAME") == 0) fg = "#a855f7";
					else if (std::strcmp(op, "READ") == 0) fg = "#38bdf8";
				}
				g_object_set(r, "foreground", fg, nullptr);
				g_free(op);
			}, nullptr, nullptr);
		}
		gtk_tree_view_column_set_resizable(c, TRUE);
		gtk_tree_view_column_set_fixed_width(c, widths[i]);
		gtk_tree_view_append_column(GTK_TREE_VIEW(tv), c);
	}
	gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(tv), 3);
	g_signal_connect(tv, "row-activated", G_CALLBACK(+[](GtkTreeView* tree, GtkTreePath* tp, GtkTreeViewColumn*, gpointer) {
		GtkTreeModel* m = gtk_tree_view_get_model(tree);
		GtkTreeIter it;
		if (m && gtk_tree_model_get_iter(m, &it, tp)) {
			gchar* fp = nullptr;
			gtk_tree_model_get(m, &it, 3, &fp, -1);
			if (fp && *fp) {
				std::error_code ec;
				if (fs::exists(fp, ec)) open_new_window_select_file(fp);
				else if (fs::exists(fs::path(fp).parent_path(), ec)) open_new_window_for_path(fs::path(fp).parent_path().string());
			}
			g_free(fp);
		}
	}), nullptr);
	GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
	gtk_container_add(GTK_CONTAINER(sc), tv);
	GtkWidget* stat_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_container_set_border_width(GTK_CONTAINER(stat_bar), 4);
	GtkWidget* cnt_lbl = gtk_label_new("Events: 0 shown / 0 captured");
	gtk_widget_set_halign(cnt_lbl, GTK_ALIGN_START);
	GtkWidget* clr_excl_btn = gtk_button_new_with_label("Reset Exclusions (0)");
	gtk_widget_set_no_show_all(clr_excl_btn, TRUE);
	gtk_box_pack_start(GTK_BOX(stat_bar), cnt_lbl, TRUE, TRUE, 4);
	gtk_box_pack_end(GTK_BOX(stat_bar), clr_excl_btn, FALSE, FALSE, 4);
	GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
	gtk_box_pack_start(GTK_BOX(area), top, FALSE, FALSE, 0);
	gtk_box_pack_start(GTK_BOX(area), sc, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(area), stat_bar, FALSE, FALSE, 0);

	struct DmRow { std::string tm, pr, op, fp; };
	struct DmCtx {
		GSubprocess* sp; GtkListStore* st; GtkWidget *tv, *flt, *cw, *cc, *cr, *co, *cp, *cs, *cnt_lbl, *excl_btn;
		int max_lines = 2000; int row_count = 0; uint64_t total_seen = 0;
		bool alive = true; guint flush_tid = 0; std::deque<DmRow> pending; std::vector<std::string> excludes;
	};
	auto ctx = std::make_shared<DmCtx>(DmCtx{sp, st, tv, flt, chk_w, chk_c, chk_r, chk_o, chk_p, chk_s, cnt_lbl, clr_excl_btn, 2000, 0, 0, true, 0, {}, {}});
	auto* flush_holder = new std::shared_ptr<DmCtx>(ctx);
	ctx->flush_tid = g_timeout_add_full(G_PRIORITY_DEFAULT, 50, +[](gpointer p) -> gboolean {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		if (!c->alive) { c->flush_tid = 0; return G_SOURCE_REMOVE; }
		if (c->pending.empty()) {
			if (GTK_IS_LABEL(c->cnt_lbl)) {
				std::string msg = "Events: " + std::to_string(c->row_count) + " shown / " + std::to_string(c->total_seen) + " captured";
				gtk_label_set_text(GTK_LABEL(c->cnt_lbl), msg.c_str());
			}
			return G_SOURCE_CONTINUE;
		}
		g_object_freeze_notify(G_OBJECT(c->st));
		for (const auto& r : c->pending) {
			GtkTreeIter it; gtk_list_store_prepend(c->st, &it);
			gtk_list_store_set(c->st, &it, 0, r.tm.c_str(), 1, r.pr.c_str(), 2, r.op.c_str(), 3, r.fp.c_str(), -1);
			c->row_count++;
		}
		c->pending.clear();
		while (c->row_count > c->max_lines) {
			GtkTreeIter last;
			if (gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(c->st), &last, nullptr, c->row_count - 1)) {
				gtk_list_store_remove(c->st, &last); c->row_count--;
			} else { c->row_count = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(c->st), nullptr); break; }
		}
		g_object_thaw_notify(G_OBJECT(c->st));
		if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cs)) && GTK_IS_TREE_VIEW(c->tv)) {
			if (GtkTreePath* top_tp = gtk_tree_path_new_from_indices(0, -1)) {
				gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(c->tv), top_tp, nullptr, FALSE, 0.0f, 0.0f);
				gtk_tree_path_free(top_tp);
			}
		}
		return G_SOURCE_CONTINUE;
	}, flush_holder, [](gpointer p) { delete static_cast<std::shared_ptr<DmCtx>*>(p); });

	g_signal_connect_data(flt, "search-changed", G_CALLBACK((+[](GtkSearchEntry* se, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		std::string q = to_lower(gtk_entry_get_text(GTK_ENTRY(se)));
		if (q.empty()) return;
		GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
		gboolean valid = gtk_tree_model_get_iter_first(m, &it);
		while (valid) {
			gchar *pr = nullptr, *fp = nullptr;
			gtk_tree_model_get(m, &it, 1, &pr, 3, &fp, -1);
			bool keep = (pr && to_lower(pr).find(q) != std::string::npos) || (fp && to_lower(fp).find(q) != std::string::npos);
			g_free(pr); g_free(fp);
			if (!keep) { valid = gtk_list_store_remove(c->st, &it); c->row_count = std::max(0, c->row_count - 1); }
			else valid = gtk_tree_model_iter_next(m, &it);
		}
	})), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*){ delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	auto filter_op_rows = +[](GtkToggleButton*, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		bool sw = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cw));
		bool sc = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cc));
		bool sr = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cr));
		bool so = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->co));
		GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
		gboolean valid = gtk_tree_model_get_iter_first(m, &it);
		while (valid) {
			gchar* op = nullptr;
			gtk_tree_model_get(m, &it, 2, &op, -1);
			std::string op_s = op ? op : "";
			g_free(op);
			bool is_cdr = (op_s == "CREATE" || op_s == "DELETE" || op_s == "RENAME");
			bool keep = (op_s == "WRITE" && sw) || (is_cdr && sc) || (op_s == "READ" && sr) || (op_s == "OPEN" && so);
			if (!keep) { valid = gtk_list_store_remove(c->st, &it); c->row_count = std::max(0, c->row_count - 1); }
			else valid = gtk_tree_model_iter_next(m, &it);
		}
	};
	for (GtkWidget* op_cb : {chk_w, chk_c, chk_r, chk_o})
		g_signal_connect_data(op_cb, "toggled", G_CALLBACK(filter_op_rows), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*){ delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	g_signal_connect_data(clr_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		c->pending.clear(); gtk_list_store_clear(c->st); c->row_count = 0; c->total_seen = 0;
		if (GTK_IS_LABEL(c->cnt_lbl)) gtk_label_set_text(GTK_LABEL(c->cnt_lbl), "Events: 0 shown / 0 captured");
	}), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	g_signal_connect_data(lim_cb, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		const char* id = gtk_combo_box_get_active_id(cb);
		c->max_lines = id ? std::clamp(std::atoi(id), 100, 10000) : 2000;
		while (static_cast<int>(c->pending.size()) > c->max_lines) c->pending.pop_front();
		while (c->row_count > c->max_lines) {
			GtkTreeIter last;
			if (gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(c->st), &last, nullptr, c->row_count - 1)) {
				gtk_list_store_remove(c->st, &last); c->row_count--;
			} else break;
		}
	}), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	g_signal_connect_data(exp_btn, "clicked", G_CALLBACK((+[](GtkButton* b, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		GtkWidget* fc = gtk_file_chooser_dialog_new("Export Disk Activity CSV", GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(b))),
			GTK_FILE_CHOOSER_ACTION_SAVE, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
		gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(fc), TRUE);
		gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), "disk_activity.csv");
		if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
			if (gchar* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc))) {
				auto csv_esc = [](const gchar* s) { std::string o = "\""; for (const gchar* q = s ? s : ""; *q; ++q) { if (*q == '"') o += "\"\""; else o += *q; } return o + "\""; };
				std::ostringstream out; out << "Time,Process,Operation,File Path\n";
				GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
				for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
					gchar *c0 = nullptr, *c1 = nullptr, *c2 = nullptr, *c3 = nullptr;
					gtk_tree_model_get(m, &it, 0, &c0, 1, &c1, 2, &c2, 3, &c3, -1);
					out << csv_esc(c0) << "," << csv_esc(c1) << "," << csv_esc(c2) << "," << csv_esc(c3) << "\n";
					g_free(c0); g_free(c1); g_free(c2); g_free(c3);
				}
				atomic_write_file(fn, out.str()); g_free(fn);
			}
		}
		gtk_widget_destroy(fc);
	})), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));

	GDataInputStream* dis = g_data_input_stream_new(g_subprocess_get_stdout_pipe(sp));
	g_object_set_data_full(G_OBJECT(dis), "ctx", new std::shared_ptr<DmCtx>(ctx), [](gpointer p) { delete static_cast<std::shared_ptr<DmCtx>*>(p); });
	static GAsyncReadyCallback on_dm_line = nullptr;
	on_dm_line = +[](GObject* src, GAsyncResult* res, gpointer) {
		gsize len = 0; char* line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, &len, nullptr);
		auto* cp = static_cast<std::shared_ptr<DmCtx>*>(g_object_get_data(src, "ctx"));
		if (line && cp && (*cp)->alive) {
			auto& c = *cp;
			if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cp))) {
				std::string s(line, len);
				size_t t1 = s.find('\t'), t2 = (t1 == std::string::npos) ? std::string::npos : s.find('\t', t1 + 1);
				size_t t3 = (t2 == std::string::npos) ? std::string::npos : s.find('\t', t2 + 1);
				if (s.rfind("ERR\t", 0) == 0 && GTK_IS_LABEL(c->cnt_lbl)) {
					gtk_label_set_text(GTK_LABEL(c->cnt_lbl), ("Error: " + s.substr(4)).c_str());
				} else if (t3 != std::string::npos) {
					std::string tm_s = s.substr(0, t1), pr_s = s.substr(t1 + 1, t2 - t1 - 1);
					std::string op_s = s.substr(t2 + 1, t3 - t2 - 1), fp_s = s.substr(t3 + 1);
					bool is_cdr = (op_s == "CREATE" || op_s == "DELETE" || op_s == "RENAME");
					bool show = (op_s == "WRITE" && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cw))) ||
					            (is_cdr          && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cc))) ||
					            (op_s == "READ"  && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->cr))) ||
					            (op_s == "OPEN"  && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->co)));
					if (show) c->total_seen++;
					bool excl = false;
					for (const auto& ex : c->excludes) if (fp_s == ex || fp_s.rfind(ex + "/", 0) == 0) { excl = true; break; }
					std::string q = to_lower(gtk_entry_get_text(GTK_ENTRY(c->flt)));
					auto safe_utf8 = [](std::string& str) {
						if (!g_utf8_validate(str.data(), static_cast<gssize>(str.size()), nullptr)) {
							gchar* clean = g_utf8_make_valid(str.data(), static_cast<gssize>(str.size()));
							if (clean) { str = clean; g_free(clean); }
						}
					};
					safe_utf8(pr_s); safe_utf8(fp_s);
					if (show && !excl && (q.empty() || to_lower(fp_s).find(q) != std::string::npos || to_lower(pr_s).find(q) != std::string::npos)) {
						if (static_cast<int>(c->pending.size()) >= c->max_lines) c->pending.pop_front();
						c->pending.push_back({std::move(tm_s), std::move(pr_s), std::move(op_s), std::move(fp_s)});
					}
				}
			}
			g_free(line);
			g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(src), G_PRIORITY_DEFAULT, nullptr, on_dm_line, nullptr);
		} else {
			if (line) g_free(line);
			if (cp && (*cp)->sp) g_subprocess_wait_async((*cp)->sp, nullptr, nullptr, nullptr);
			g_object_unref(src);
		}
	};
	g_data_input_stream_read_line_async(dis, G_PRIORITY_DEFAULT, nullptr, on_dm_line, nullptr);

	g_signal_connect_data(clr_excl_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer p) {
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		c->excludes.clear(); gtk_widget_hide(GTK_WIDGET(b));
	}), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	gtk_widget_add_events(tv, GDK_BUTTON_PRESS_MASK);
	g_signal_connect_data(tv, "button-press-event", G_CALLBACK((+[](GtkWidget* w, GdkEventButton* ev, gpointer p) -> gboolean {
		if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		GtkTreePath* tp = nullptr;
		if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), static_cast<gint>(ev->x), static_cast<gint>(ev->y), &tp, nullptr, nullptr, nullptr)) return FALSE;
		gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)), tp);
		GtkTreeIter it; GtkTreeModel* m = GTK_TREE_MODEL(c->st);
		gchar *pr = nullptr, *fp = nullptr;
		if (gtk_tree_model_get_iter(m, &it, tp)) gtk_tree_model_get(m, &it, 1, &pr, 3, &fp, -1);
		gtk_tree_path_free(tp);
		std::string proc_s = pr ? pr : "", path_s = fp ? fp : "";
		g_free(pr); g_free(fp);
		if (path_s.empty()) return TRUE;
		std::string proc_name = proc_s.substr(0, proc_s.find(" ("));
		std::string dir_s = fs::path(path_s).parent_path().string();
		GtkWidget* menu = create_self_unreffing_menu();
		auto add_mi = [&](const std::string& lbl, std::function<void()> fn) {
			GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
			g_signal_connect_data(mi, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer d) { (*static_cast<std::function<void()>*>(d))(); }),
				new std::function<void()>(std::move(fn)), [](gpointer d, GClosure*) { delete static_cast<std::function<void()>*>(d); }, static_cast<GConnectFlags>(0));
			gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
		};
		add_mi("Reveal in Thunar++", [path_s, dir_s]() {
			std::error_code ec;
			if (fs::exists(path_s, ec)) open_new_window_select_file(path_s);
			else if (!dir_s.empty() && fs::exists(dir_s, ec)) open_new_window_for_path(dir_s);
		});
		add_mi("Copy File Path", [path_s]() { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), path_s.c_str(), -1); });
		gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
		if (!proc_name.empty() && proc_name != "pid:0") add_mi("Filter by Process: " + proc_name, [c, proc_name]() { gtk_entry_set_text(GTK_ENTRY(c->flt), proc_name.c_str()); });
		if (!dir_s.empty()) add_mi("Filter by Folder: " + fs::path(dir_s).filename().string(), [c, dir_s]() { gtk_entry_set_text(GTK_ENTRY(c->flt), dir_s.c_str()); });
		add_mi("Exclude Path: " + fs::path(path_s).filename().string(), [c, path_s]() {
			c->excludes.push_back(path_s);
			if (GTK_IS_BUTTON(c->excl_btn)) { gtk_button_set_label(GTK_BUTTON(c->excl_btn), ("Reset Exclusions (" + std::to_string(c->excludes.size()) + ")").c_str()); gtk_widget_show(c->excl_btn); }
		});
		if (!dir_s.empty() && dir_s != "/") add_mi("Exclude Folder: " + fs::path(dir_s).filename().string(), [c, dir_s]() {
			c->excludes.push_back(dir_s);
			if (GTK_IS_BUTTON(c->excl_btn)) { gtk_button_set_label(GTK_BUTTON(c->excl_btn), ("Reset Exclusions (" + std::to_string(c->excludes.size()) + ")").c_str()); gtk_widget_show(c->excl_btn); }
		});
		gtk_widget_show_all(menu);
		safe_popup_menu_at_pointer(menu, ev);
		return TRUE;
	})), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint, gpointer) { gtk_widget_destroy(GTK_WIDGET(d)); }), nullptr);
	g_signal_connect_data(dlg, "destroy", G_CALLBACK(+[](GtkWidget* w, gpointer p) {
		if (disk_monitor_win_ref() == w) disk_monitor_win_ref() = nullptr;
		auto& c = *static_cast<std::shared_ptr<DmCtx>*>(p);
		c->alive = false;
		if (c->flush_tid) { g_source_remove(c->flush_tid); c->flush_tid = 0; }
		if (c->sp) { g_subprocess_force_exit(c->sp); g_object_unref(c->sp); c->sp = nullptr; }
	}), new std::shared_ptr<DmCtx>(ctx), [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<DmCtx>*>(p); }, static_cast<GConnectFlags>(0));
	gtk_widget_show_all(dlg);
}

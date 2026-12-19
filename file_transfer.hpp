#pragma once
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <deque>
#include <string>
#include <unordered_set>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <memory>
#include <chrono>
#include <functional>
#include <sstream>
#include <iomanip>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

namespace fs = std::filesystem;

struct TransferItem {
	fs::path src;
	fs::path dst;
	uintmax_t size = 0;
	bool is_dir = false;
	bool prompt_checked = false;
};

struct TransferJob {
	uint64_t id = 0;
	std::vector<std::string> sources;
	std::string dest_dir;
	bool is_move = false;
};

enum class ConflictAction {
	ASK,
	OVERWRITE,
	RENAME,
	SKIP,
	CANCEL
};

struct ConflictPromptReq {
	fs::path src;
	fs::path dst;
	ConflictAction choice = ConflictAction::SKIP;
	bool apply_to_all = false;
	std::mutex done_mtx;
	std::condition_variable done_cv;
	bool finished = false;
};

static std::string format_conflict_meta(const fs::path& p) {
	std::error_code ec;
	auto st = fs::symlink_status(p, ec);
	if (ec || st.type() == fs::file_type::not_found) return "Unknown";

	std::ostringstream oss;
	if (st.type() == fs::file_type::directory) {
		oss << "Folder";
	} else {
		uintmax_t sz = fs::file_size(p, ec);
		if (ec) { sz = 0; ec.clear(); }
		if (sz >= 1024 * 1024) oss << std::fixed << std::setprecision(1) << (sz / (1024.0 * 1024.0)) << " MB";
		else if (sz >= 1024) oss << (sz / 1024) << " KB";
		else oss << sz << " B";
	}

	struct statx stx{};
	if (statx(AT_FDCWD, p.c_str(), AT_SYMLINK_NOFOLLOW, STATX_MTIME, &stx) == 0 && (stx.stx_mask & STATX_MTIME)) {
		std::time_t cftime = static_cast<std::time_t>(stx.stx_mtime.tv_sec);
		char buf[64];
		struct tm tm_buf{};
		localtime_r(&cftime, &tm_buf);
		std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm_buf);
		oss << "  •  Modified: " << buf;
	}
	return oss.str();
}

static fs::path make_unique_renamed_path(const fs::path& dst) {
	std::error_code ec;
	fs::path dir = dst.parent_path();
	auto dst_st = fs::symlink_status(dst, ec);
	bool is_dir = (!ec && dst_st.type() == fs::file_type::directory);
	std::string stem = is_dir ? dst.filename().string() : dst.stem().string();
	std::string ext = is_dir ? "" : dst.extension().string();

	int idx = 2;
	fs::path candidate = dst;
	while (idx < 100000) {
		ec.clear();
		auto st = fs::symlink_status(candidate, ec);
		if (st.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
			break;
		}
		if (ec && ec != std::errc::no_such_file_or_directory) break;
		candidate = dir / (stem + " (" + std::to_string(idx++) + ")" + ext);
	}
	return candidate;
}

class FileTransferManager {
public:
	std::function<void()> on_batch_finished;
	std::atomic<int> debug_throttle_kbps{0}; // 0 = disabled (full speed), 1..1024 = KB/s cap

	void enqueue(GtkWindow* parent, const std::vector<std::string>& sources, const std::string& dest_dir, bool is_move) {
		if (sources.empty() || dest_dir.empty()) return;

		std::vector<std::string> valid_sources;
		std::error_code ec;
		std::string dst_canon = fs::weakly_canonical(dest_dir, ec).string();
		for (const auto& s : sources) {
			fs::path sp(s);
			if (fs::symlink_status(sp, ec).type() == fs::file_type::not_found) continue;
			std::string src_canon = fs::weakly_canonical(sp, ec).string();
			if (src_canon == dst_canon || dst_canon.rfind(src_canon + "/", 0) == 0) continue;
			if (is_move && fs::weakly_canonical(sp.parent_path(), ec).string() == dst_canon) continue;
			valid_sources.push_back(s);
		}
		if (valid_sources.empty()) return;
		bool need_spawn = false;
		{
			std::lock_guard<std::mutex> lk(mtx_);
			queue_.push_back(TransferJob{next_job_id_++, std::move(valid_sources), dest_dir, is_move});
			snap_.active = true;
			sync_queue_snapshot_locked();
			if (!worker_running_.load()) {
				worker_running_ = true;
				need_spawn = true;
			}
		}
		schedule_dialog_show(parent);
		if (need_spawn) {
			if (worker_.joinable()) worker_.join();
			worker_ = std::thread(&FileTransferManager::worker_loop, this);
		}
		cv_.notify_all();
	}

	~FileTransferManager() {
		*alive_ = false;
		{
			std::lock_guard<std::mutex> lk(mtx_);
			shutdown_ = true;
			paused_ = false;
			cancelled_ = true;
			if (active_conflict_dlg_ && GTK_IS_DIALOG(active_conflict_dlg_)) {
				gtk_dialog_response(GTK_DIALOG(active_conflict_dlg_), GTK_RESPONSE_CANCEL);
			}
			if (active_req_) {
				std::lock_guard<std::mutex> rlk(active_req_->done_mtx);
				active_req_->choice = ConflictAction::CANCEL;
				active_req_->finished = true;
				active_req_->done_cv.notify_all();
			}
		}
		cv_.notify_all();
		if (pending_parent_) {
			g_object_remove_weak_pointer(G_OBJECT(pending_parent_), reinterpret_cast<gpointer*>(&pending_parent_));
			pending_parent_ = nullptr;
		}
		if (show_delay_timer_ != 0) { g_source_remove(show_delay_timer_); show_delay_timer_ = 0; }
		if (ui_timer_ != 0) { g_source_remove(ui_timer_); ui_timer_ = 0; }
		if (dialog_) { gtk_widget_destroy(dialog_); dialog_ = nullptr; }
		if (worker_.joinable()) worker_.join();
		{
			std::lock_guard<std::mutex> dlk(dbus_mtx_);
			if (dbus_conn_) { g_object_unref(dbus_conn_); dbus_conn_ = nullptr; }
		}
	}

private:
	std::mutex mtx_;
	std::condition_variable cv_;
	std::deque<TransferJob> queue_;
	uint64_t next_job_id_ = 1;
	uint64_t active_job_id_ = 0;
	uint64_t cancel_job_id_ = 0;
	std::thread worker_;
	std::atomic<bool> worker_running_{false};
	std::atomic<bool> paused_{false};
	std::atomic<bool> cancelled_{false};
	std::atomic<bool> shutdown_{false};
	std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
	ConflictPromptReq* active_req_ = nullptr;
	GtkWidget* active_conflict_dlg_ = nullptr;

	GtkWidget* dialog_ = nullptr;
	GtkWidget* title_lbl_ = nullptr;
	GtkWidget* file_lbl_ = nullptr;
	GtkWidget* progress_bar_ = nullptr;
	GtkWidget* stats_lbl_ = nullptr;
	GtkWidget* pause_btn_ = nullptr;
	GtkWidget* cancel_btn_ = nullptr;
	GtkWidget* cancel_all_btn_ = nullptr;
	GtkWidget* queue_box_ = nullptr;
	std::vector<std::pair<uint64_t, std::string>> rendered_queue_;
	guint ui_timer_ = 0;
	std::mutex dbus_mtx_;
	GDBusConnection* dbus_conn_ = nullptr;
	double last_dbus_prog_ = -1.0;
	bool last_dbus_paused_ = false;

	void emit_unity_progress(double frac, bool visible, bool is_paused = false) {
		std::lock_guard<std::mutex> dlk(dbus_mtx_);
		if (!visible && last_dbus_prog_ < 0.0) return;
		double cl = std::clamp(frac, 0.0, 1.0);
		if (visible && std::abs(cl - last_dbus_prog_) < 0.01 && is_paused == last_dbus_paused_) return;
		last_dbus_prog_ = visible ? cl : -1.0;
		last_dbus_paused_ = visible ? is_paused : false;
		if (!dbus_conn_) {
			static std::atomic<bool> bus_init{false};
			if (!bus_init.exchange(true)) {
				g_bus_get(G_BUS_TYPE_SESSION, nullptr, +[](GObject*, GAsyncResult* r, gpointer d) {
					auto* self = static_cast<FileTransferManager*>(d);
					if (!self->alive_->load()) return;
					GDBusConnection* c = g_bus_get_finish(r, nullptr);
					if (c) { std::lock_guard<std::mutex> lk(self->dbus_mtx_); self->dbus_conn_ = c; }
				}, this);
			}
			return;
		}
		GVariantBuilder b;
		g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
		g_variant_builder_add(&b, "{sv}", "progress", g_variant_new_double(cl));
		g_variant_builder_add(&b, "{sv}", "progress-visible", g_variant_new_boolean(visible ? TRUE : FALSE));
		g_variant_builder_add(&b, "{sv}", "urgent", g_variant_new_boolean((visible && is_paused) ? TRUE : FALSE));
		g_dbus_connection_emit_signal(dbus_conn_, nullptr, "/com/canonical/unity/launcherentry/thunarcpp",
			"com.canonical.Unity.LauncherEntry", "Update",
			g_variant_new("(sa{sv})", "application://thunar-cpp.desktop", &b), nullptr);
	}

	struct UiSnapshot {
		bool active = false;
		bool is_move = false;
		bool paused = false;
		std::string current_file;
		size_t total_files = 0;
		size_t done_files = 0;
		size_t queued_jobs = 0;
		std::vector<std::pair<uint64_t, std::string>> queued_items;
		uintmax_t total_bytes = 0;
		uintmax_t done_bytes = 0;
		double speed_bps = 0.0;
	} snap_;

	void sync_queue_snapshot_locked() {
		snap_.queued_jobs = queue_.size();
		snap_.queued_items.clear();
		for (const auto& qj : queue_) {
			std::string verb = qj.is_move ? "Move " : "Copy ";
			std::string dst = fs::path(qj.dest_dir).filename().string();
			if (dst.empty()) dst = qj.dest_dir;
			snap_.queued_items.emplace_back(qj.id, "Waiting: " + verb + std::to_string(qj.sources.size()) + " item(s) -> " + dst);
		}
	}

	void cancel_queued_job(uint64_t id) {
		std::lock_guard<std::mutex> lk(mtx_);
		for (auto it = queue_.begin(); it != queue_.end(); ++it) {
			if (it->id == id) { queue_.erase(it); sync_queue_snapshot_locked(); break; }
		}
	}

	void rebuild_queue_rows(const std::vector<std::pair<uint64_t, std::string>>& items) {
		if (!queue_box_ || items == rendered_queue_) return;
		rendered_queue_ = items;
		GList* ch = gtk_container_get_children(GTK_CONTAINER(queue_box_));
		for (GList* l = ch; l != nullptr; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
		g_list_free(ch);
		for (const auto& kv : items) {
			GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget* lbl = gtk_label_new(kv.second.c_str());
			gtk_widget_set_halign(lbl, GTK_ALIGN_START);
			gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
			GtkWidget* btn = gtk_button_new_with_label("Cancel");
			struct QCancel { FileTransferManager* self; uint64_t id; };
			auto* q = new QCancel{this, kv.first};
			g_signal_connect_data(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
				auto* c = static_cast<QCancel*>(d);
				c->self->cancel_queued_job(c->id);
			}), q, [](gpointer d, GClosure*) { delete static_cast<QCancel*>(d); }, static_cast<GConnectFlags>(0));
			gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);
			gtk_box_pack_end(GTK_BOX(row), btn, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(queue_box_), row, FALSE, FALSE, 0);
		}
		gtk_widget_show_all(queue_box_);
	}

	static std::string fmt_size(uintmax_t b) {
		const char* u[] = {"B", "KB", "MB", "GB", "TB"};
		int i = 0;
		double v = static_cast<double>(b);
		while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
		std::ostringstream oss;
		oss << std::fixed << std::setprecision(i == 0 ? 0 : 1) << v << " " << u[i];
		return oss.str();
	}

	static std::string fmt_eta(double secs) {
		if (secs <= 0.0 || secs > 86400.0 * 7) return "Calculating...";
		int s = static_cast<int>(secs);
		int h = s / 3600;
		int m = (s % 3600) / 60;
		int sec = s % 60;
		std::ostringstream oss;
		if (h > 0) oss << h << "h ";
		oss << std::setfill('0') << std::setw(2) << m << ":" << std::setw(2) << sec << " remaining";
		return oss.str();
	}

	GtkWindow* pending_parent_ = nullptr;
	guint show_delay_timer_ = 0;

	void set_pending_parent(GtkWindow* parent) {
		if (pending_parent_ == parent) return;
		if (pending_parent_) {
			g_object_remove_weak_pointer(G_OBJECT(pending_parent_), reinterpret_cast<gpointer*>(&pending_parent_));
		}
		pending_parent_ = parent;
		if (pending_parent_) {
			g_object_add_weak_pointer(G_OBJECT(pending_parent_), reinterpret_cast<gpointer*>(&pending_parent_));
		}
	}

	void schedule_dialog_show(GtkWindow* parent) {
		set_pending_parent(parent);
		if (dialog_) {
			ensure_dialog(parent);
			return;
		}
		if (show_delay_timer_ == 0) {
			show_delay_timer_ = g_timeout_add(220, +[](gpointer d) -> gboolean {
				auto* self = static_cast<FileTransferManager*>(d);
				self->show_delay_timer_ = 0;
				bool still_running = false;
				{
					std::lock_guard<std::mutex> lk(self->mtx_);
					still_running = self->snap_.active || self->worker_running_.load();
				}
				if (still_running) {
					self->ensure_dialog(self->pending_parent_);
				} else {
					self->emit_unity_progress(0.0, false);
					
					if (self->on_batch_finished) self->on_batch_finished();
				}
				return G_SOURCE_REMOVE;
			}, this);
		}
	}

	void ensure_dialog(GtkWindow* parent) {
		if (dialog_) {
			gtk_window_present(GTK_WINDOW(dialog_));
			if (ui_timer_ == 0) {
				ui_timer_ = g_timeout_add(100, +[](gpointer d) -> gboolean {
					return static_cast<FileTransferManager*>(d)->tick_ui();
				}, this);
			}
			return;
		}
		{
			std::lock_guard<std::mutex> lk(mtx_);
			paused_ = false;
			cancelled_ = false;
		}

		dialog_ = gtk_dialog_new();
		gtk_window_set_title(GTK_WINDOW(dialog_), "File Operations");
		if (parent) gtk_window_set_transient_for(GTK_WINDOW(dialog_), parent);
		gtk_window_set_default_size(GTK_WINDOW(dialog_), 460, 190);
		gtk_widget_set_size_request(dialog_, 460, -1);
		gtk_window_set_resizable(GTK_WINDOW(dialog_), FALSE);

		GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog_));
		GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
		gtk_container_set_border_width(GTK_CONTAINER(vbox), 14);

		title_lbl_ = gtk_label_new("Preparing transfer...");
		gtk_widget_set_halign(title_lbl_, GTK_ALIGN_START);

		file_lbl_ = gtk_label_new("");
		gtk_widget_set_halign(file_lbl_, GTK_ALIGN_START);
		gtk_label_set_ellipsize(GTK_LABEL(file_lbl_), PANGO_ELLIPSIZE_MIDDLE);
		gtk_label_set_width_chars(GTK_LABEL(file_lbl_), 54);
		gtk_label_set_max_width_chars(GTK_LABEL(file_lbl_), 54);
		gtk_label_set_ellipsize(GTK_LABEL(title_lbl_), PANGO_ELLIPSIZE_END);
		gtk_label_set_width_chars(GTK_LABEL(title_lbl_), 54);
		gtk_label_set_max_width_chars(GTK_LABEL(title_lbl_), 54);

		progress_bar_ = gtk_progress_bar_new();
		gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress_bar_), TRUE);

		stats_lbl_ = gtk_label_new("");
		gtk_widget_set_halign(stats_lbl_, GTK_ALIGN_START);
		gtk_label_set_ellipsize(GTK_LABEL(stats_lbl_), PANGO_ELLIPSIZE_END);
		gtk_label_set_width_chars(GTK_LABEL(stats_lbl_), 54);
		gtk_label_set_max_width_chars(GTK_LABEL(stats_lbl_), 54);

		GtkWidget* btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
		queue_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
		rendered_queue_.clear();

		pause_btn_ = gtk_button_new_with_label("Pause");
		cancel_btn_ = gtk_button_new_with_label("Cancel");
		cancel_all_btn_ = gtk_button_new_with_label("Cancel All");
		gtk_widget_set_no_show_all(cancel_all_btn_, TRUE);
		gtk_widget_hide(cancel_all_btn_);
		gtk_box_pack_end(GTK_BOX(btn_box), cancel_all_btn_, FALSE, FALSE, 0);
		gtk_box_pack_end(GTK_BOX(btn_box), cancel_btn_, FALSE, FALSE, 0);
		gtk_box_pack_end(GTK_BOX(btn_box), pause_btn_, FALSE, FALSE, 0);

		gtk_box_pack_start(GTK_BOX(vbox), title_lbl_, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), file_lbl_, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), progress_bar_, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), stats_lbl_, FALSE, FALSE, 0);
		gtk_box_pack_start(GTK_BOX(vbox), queue_box_, FALSE, FALSE, 2);
		gtk_box_pack_start(GTK_BOX(vbox), btn_box, FALSE, FALSE, 4);

		gtk_container_add(GTK_CONTAINER(content), vbox);

		g_signal_connect(pause_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* self = static_cast<FileTransferManager*>(d);
			bool next_p = false;
			{
				std::lock_guard<std::mutex> lk(self->mtx_);
				next_p = !self->paused_.load();
				self->paused_.store(next_p);
			}
			gtk_button_set_label(GTK_BUTTON(self->pause_btn_), next_p ? "Resume" : "Pause");
			{
				std::lock_guard<std::mutex> slk(self->mtx_);
				double cur_f = (self->snap_.total_bytes > 0) ? (static_cast<double>(self->snap_.done_bytes) / static_cast<double>(self->snap_.total_bytes)) : 0.05;
				self->emit_unity_progress(cur_f, self->snap_.active, next_p);
			}
			self->cv_.notify_all();
		}), this);

		g_signal_connect(cancel_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* self = static_cast<FileTransferManager*>(d);
			self->paused_ = false;
			{
				std::lock_guard<std::mutex> lk(self->mtx_);
				self->cancel_job_id_ = self->active_job_id_;
				self->cancelled_ = (self->active_job_id_ != 0);
				self->snap_.paused = false;
			}
			self->cv_.notify_all();
		}), this);

		g_signal_connect(cancel_all_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
			auto* self = static_cast<FileTransferManager*>(d);
			self->paused_ = false;
			{
				std::lock_guard<std::mutex> lk(self->mtx_);
				self->queue_.clear();
				self->sync_queue_snapshot_locked();
				self->cancel_job_id_ = self->active_job_id_;
				self->cancelled_ = true;
				self->snap_.paused = false;
			}
			self->cv_.notify_all();
		}), this);

		g_signal_connect(dialog_, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
			auto* self = static_cast<FileTransferManager*>(d);
			self->paused_ = false;
			{
				std::lock_guard<std::mutex> lk(self->mtx_);
				self->queue_.clear();
				self->sync_queue_snapshot_locked();
				self->cancel_job_id_ = self->active_job_id_;
				self->cancelled_ = true;
				self->snap_.paused = false;
			}
			self->cv_.notify_all();
			return TRUE;
		}), this);

		gtk_widget_show_all(dialog_);

		ui_timer_ = g_timeout_add(100, +[](gpointer d) -> gboolean {
			return static_cast<FileTransferManager*>(d)->tick_ui();
		}, this);
	}

	gboolean tick_ui() {
		UiSnapshot s;
		{
			std::lock_guard<std::mutex> lk(mtx_);
			s = snap_;
		}

		if (!s.active && !worker_running_.load()) {
			if (dialog_) {
				gtk_widget_destroy(dialog_);
				dialog_ = nullptr;
				queue_box_ = nullptr;
				cancel_btn_ = nullptr;
				cancel_all_btn_ = nullptr;
				rendered_queue_.clear();
			}
			ui_timer_ = 0;
			emit_unity_progress(0.0, false);
			
			if (on_batch_finished) on_batch_finished();
			return G_SOURCE_REMOVE;
		}

		size_t rem_files = (s.total_files >= s.done_files) ? (s.total_files - s.done_files) : 0;
		std::string head = std::string(s.is_move ? "Moving files" : "Copying files") +
			" — " + std::to_string(rem_files) + " of " + std::to_string(s.total_files) + " remaining";
		if (s.queued_jobs > 0) head += "  (Queued batches: " + std::to_string(s.queued_jobs) + ")";
		gtk_label_set_text(GTK_LABEL(title_lbl_), head.c_str());

		std::string cur_txt = s.current_file.empty() ? "Scanning files..." : ("Current: " + s.current_file);
		gtk_label_set_text(GTK_LABEL(file_lbl_), cur_txt.c_str());

		double frac = (s.total_bytes > 0)
			? std::min(1.0, static_cast<double>(s.done_bytes) / static_cast<double>(s.total_bytes))
			: (s.total_files > 0 ? static_cast<double>(s.done_files) / static_cast<double>(s.total_files) : 0.0);

		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress_bar_), frac);
		std::string bar_txt = std::to_string(static_cast<int>(frac * 100.0)) + "%  (" +
			fmt_size(s.done_bytes) + " / " + fmt_size(s.total_bytes) + ")";
		gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progress_bar_), bar_txt.c_str());

		std::string stat_line;
		if (s.paused) {
			stat_line = "Paused — Click Resume to continue";
		} else {
			double rem_bytes = (s.total_bytes > s.done_bytes) ? static_cast<double>(s.total_bytes - s.done_bytes) : 0.0;
			double eta = (s.speed_bps > 1024.0) ? (rem_bytes / s.speed_bps) : 0.0;
			stat_line = fmt_size(static_cast<uintmax_t>(s.speed_bps)) + "/s  •  " + fmt_eta(eta);
			int cap_kb = debug_throttle_kbps.load();
			if (cap_kb > 0) {
				stat_line += "  [Capped from Debug: " + std::to_string(cap_kb) + " KB/s]";
			}
		}
		gtk_label_set_text(GTK_LABEL(stats_lbl_), stat_line.c_str());
		rebuild_queue_rows(s.queued_items);
		bool has_q = (s.queued_jobs > 0);
		if (cancel_btn_) gtk_button_set_label(GTK_BUTTON(cancel_btn_), has_q ? "Cancel Current" : "Cancel");
		if (cancel_all_btn_) gtk_widget_set_visible(cancel_all_btn_, has_q);
		return G_SOURCE_CONTINUE;
	}

	ConflictAction ask_user_conflict(const fs::path& src, const fs::path& dst, ConflictAction& batch_policy) {
		if (batch_policy != ConflictAction::ASK) return batch_policy;

		auto* p1 = new std::pair<FileTransferManager*, std::shared_ptr<std::atomic<bool>>>(this, alive_);
		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			auto* p = static_cast<std::pair<FileTransferManager*, std::shared_ptr<std::atomic<bool>>>*>(d);
			if (p->second->load() && p->first->show_delay_timer_ != 0) {
				g_source_remove(p->first->show_delay_timer_);
				p->first->show_delay_timer_ = 0;
			}
			delete p;
			return G_SOURCE_REMOVE;
		}, p1);

		struct InvokeData {
			FileTransferManager* self;
			std::shared_ptr<std::atomic<bool>> alive;
			std::shared_ptr<ConflictPromptReq> req;
		};
		auto req = std::make_shared<ConflictPromptReq>();
		req->src = src;
		req->dst = dst;
		auto* inv = new InvokeData{this, alive_, req};

		g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
			std::unique_ptr<InvokeData> holder(static_cast<InvokeData*>(d));
			auto r = holder->req;
			GtkWindow* par = nullptr;
			if (holder->alive->load()) {
				par = holder->self->dialog_ ? GTK_WINDOW(holder->self->dialog_) : holder->self->pending_parent_;
			}
			std::error_code dec;
			bool is_dir = fs::is_directory(r->dst, dec);

			GtkWidget* dlg = gtk_dialog_new_with_buttons(
				is_dir ? "Folder Already Exists" : "File Already Exists",
				par,
				GTK_DIALOG_MODAL,
				"_Cancel", GTK_RESPONSE_CANCEL,
				"_Skip", 1,
				"_Rename", 2,
				is_dir ? "_Merge" : "_Overwrite", 3,
				nullptr
			);
			gtk_window_set_default_size(GTK_WINDOW(dlg), 480, 230);
			gtk_window_set_resizable(GTK_WINDOW(dlg), FALSE);

			GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
			GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
			gtk_container_set_border_width(GTK_CONTAINER(vbox), 14);

			std::string title_txt = std::string(is_dir ? "The folder \"" : "The file \"") +
				r->dst.filename().string() + "\" already exists in \"" + r->dst.parent_path().filename().string() + "\".";
			GtkWidget* header = gtk_label_new(nullptr);
			gchar* esc = g_markup_escape_text(title_txt.c_str(), -1);
			gchar* mk = g_strdup_printf("<b>%s</b>", esc);
			gtk_label_set_markup(GTK_LABEL(header), mk);
			gtk_label_set_line_wrap(GTK_LABEL(header), TRUE);
			gtk_widget_set_halign(header, GTK_ALIGN_START);
			g_free(esc);
			g_free(mk);

			GtkWidget* src_lbl = gtk_label_new(("Source:        " + format_conflict_meta(r->src)).c_str());
			gtk_widget_set_halign(src_lbl, GTK_ALIGN_START);

			GtkWidget* dst_lbl = gtk_label_new(("Destination: " + format_conflict_meta(r->dst)).c_str());
			gtk_widget_set_halign(dst_lbl, GTK_ALIGN_START);

			GtkWidget* apply_chk = gtk_check_button_new_with_label("Apply this action to all conflicts");

			gtk_box_pack_start(GTK_BOX(vbox), header, FALSE, FALSE, 0);
			gtk_box_pack_start(GTK_BOX(vbox), src_lbl, FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(vbox), dst_lbl, FALSE, FALSE, 2);
			gtk_box_pack_start(GTK_BOX(vbox), apply_chk, FALSE, FALSE, 6);
			gtk_container_add(GTK_CONTAINER(content), vbox);
			gtk_widget_show_all(dlg);
			if (holder->alive->load()) holder->self->active_conflict_dlg_ = dlg;

			auto alive_guard = holder->alive;
			gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
			bool is_alive = alive_guard->load();
			if (is_alive && holder->self->active_conflict_dlg_ == dlg) {
				holder->self->active_conflict_dlg_ = nullptr;
			}
			r->apply_to_all = is_alive ? gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(apply_chk)) : false;
			if (!is_alive || resp == GTK_RESPONSE_CANCEL || resp == GTK_RESPONSE_DELETE_EVENT) r->choice = ConflictAction::CANCEL;
			else if (resp == 3) r->choice = ConflictAction::OVERWRITE;
			else if (resp == 2) r->choice = ConflictAction::RENAME;
			else r->choice = ConflictAction::SKIP;

			if (GTK_IS_WIDGET(dlg)) gtk_widget_destroy(dlg);

			{
				std::lock_guard<std::mutex> lk(r->done_mtx);
				r->finished = true;
			}
			r->done_cv.notify_one();
			return G_SOURCE_REMOVE;
		}, inv);

		{
			std::lock_guard<std::mutex> lk(mtx_);
			active_req_ = req.get();
		}
		{
			std::unique_lock<std::mutex> ulk(req->done_mtx);
			req->done_cv.wait(ulk, [this, &req] { return req->finished || shutdown_.load(); });
		}
		{
			std::lock_guard<std::mutex> lk(mtx_);
			active_req_ = nullptr;
		}

		ConflictAction res = req->choice;
		if (req->apply_to_all && res != ConflictAction::CANCEL) {
			batch_policy = res;
		}
		if (res != ConflictAction::CANCEL && !dialog_) {
			auto* p2 = new std::pair<FileTransferManager*, std::shared_ptr<std::atomic<bool>>>(this, alive_);
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				auto* p = static_cast<std::pair<FileTransferManager*, std::shared_ptr<std::atomic<bool>>>*>(d);
				if (p->second->load()) p->first->schedule_dialog_show(p->first->pending_parent_);
				delete p;
				return G_SOURCE_REMOVE;
			}, p2);
		}
		return res;
	}

	void worker_loop() {
		std::vector<char> buffer(131072); // 128 KB chunks for responsive Pause/Cancel & smooth progress

		while (!shutdown_) {
			TransferJob job;
			size_t remaining_in_q = 0;
			{
				std::lock_guard<std::mutex> lk(mtx_);
				if (queue_.empty()) {
					snap_.active = false;
					worker_running_ = false;
					return;
				}
				job = std::move(queue_.front());
				queue_.pop_front();
				active_job_id_ = job.id;
				cancelled_ = (cancel_job_id_ == job.id);
				sync_queue_snapshot_locked();
				remaining_in_q = queue_.size();
			}
			ConflictAction batch_policy = ConflictAction::ASK;
			std::vector<TransferItem> items;
			uintmax_t total_b = 0;
			std::error_code ec;

			for (const auto& src_str : job.sources) {
				if (cancelled_ || shutdown_) break;
				fs::path src(src_str);
				auto st = fs::symlink_status(src, ec);
				if (ec || st.type() == fs::file_type::not_found) continue;
				std::string src_canon = fs::weakly_canonical(src, ec).string();
				std::string dst_canon = fs::weakly_canonical(job.dest_dir, ec).string();
				if (src_canon == dst_canon || dst_canon.rfind(src_canon + "/", 0) == 0) continue;
				if (job.is_move && src.parent_path() == fs::path(job.dest_dir)) continue;

				fs::path root_dst = fs::path(job.dest_dir) / src.filename();
				bool root_resolved = false;
				auto dst_st = fs::symlink_status(root_dst, ec);
				if (!ec && dst_st.type() != fs::file_type::not_found) {
					ConflictAction act = ask_user_conflict(src, root_dst, batch_policy);
					if (act == ConflictAction::CANCEL) {
						cancelled_ = true;
						break;
					} else if (act == ConflictAction::SKIP) {
						continue;
					} else if (act == ConflictAction::RENAME) {
						root_dst = make_unique_renamed_path(root_dst);
						dst_st = fs::file_status(fs::file_type::not_found);
						root_resolved = true;
					} else if (act == ConflictAction::OVERWRITE) {
						root_resolved = true;
					}
				}

				if (st.type() == fs::file_type::directory) {
					items.push_back({src, root_dst, 0, true, root_resolved});
					auto opts = fs::directory_options::skip_permission_denied;
					for (auto it = fs::recursive_directory_iterator(src, opts, ec);
					     it != fs::recursive_directory_iterator(); ++it) {
						if (cancelled_ || shutdown_) break;
						fs::path rel = fs::relative(it->path(), src, ec);
						if (ec || rel.empty() || rel == ".") { ec.clear(); continue; }
						fs::path dst_p = root_dst / rel;
						auto sub_st = it->symlink_status(ec);
						bool is_d = (!ec && sub_st.type() == fs::file_type::directory);
						bool is_reg = (!ec && sub_st.type() == fs::file_type::regular);
						uintmax_t fsz = is_reg ? it->file_size(ec) : 0;
						if (ec) { fsz = 0; ec.clear(); }
						items.push_back({it->path(), dst_p, fsz, is_d, false});
						total_b += fsz;
					}
				} else {
					uintmax_t fsz = (st.type() == fs::file_type::regular) ? fs::file_size(src, ec) : 0;
					if (ec) { fsz = 0; ec.clear(); }
					items.push_back({src, root_dst, fsz, false, root_resolved});
					total_b += fsz;
				}
			}

			if (items.empty()) continue;

			{
				std::lock_guard<std::mutex> lk(mtx_);
				snap_.active = true;
				snap_.is_move = job.is_move;
				snap_.paused = paused_.load();
				snap_.total_files = items.size();
				snap_.done_files = 0;
				snap_.queued_jobs = remaining_in_q;
				snap_.total_bytes = total_b;
				snap_.done_bytes = 0;
				snap_.speed_bps = 0.0;
			}

			auto start_tp = std::chrono::steady_clock::now();
			auto last_ui_tp = start_tp;
			uintmax_t transferred_in_job = 0;

			for (size_t i = 0; i < items.size(); ++i) {
				if (cancelled_ || shutdown_) break;
				const auto& item = items[i];

				{
					std::lock_guard<std::mutex> lk(mtx_);
					snap_.current_file = item.src.filename().string();
					snap_.done_files = i;
					sync_queue_snapshot_locked();
				}

				if (item.is_dir) {
					fs::create_directories(item.dst, ec);
					std::lock_guard<std::mutex> lk(mtx_);
					snap_.done_files = i + 1;
					continue;
				}

				fs::create_directories(item.dst.parent_path(), ec);

				fs::path active_dst = item.dst;
				if (!item.prompt_checked) {
					auto sub_dst_st = fs::symlink_status(active_dst, ec);
					if (!ec && sub_dst_st.type() != fs::file_type::not_found) {
						ConflictAction sub_act = ask_user_conflict(item.src, active_dst, batch_policy);
						if (sub_act == ConflictAction::CANCEL) {
							cancelled_ = true;
							break;
						} else if (sub_act == ConflictAction::SKIP) {
								continue;
						} else if (sub_act == ConflictAction::RENAME) {
							active_dst = make_unique_renamed_path(active_dst);
						} else if (sub_act == ConflictAction::OVERWRITE) {
							if (sub_dst_st.type() == fs::file_type::directory) {
								continue;
							}
							fs::remove(active_dst, ec);
						}
					}
				}

				// Fast atomic rename if moving on the same filesystem
				if (job.is_move) {
					fs::rename(item.src, active_dst, ec);
					if (!ec) {
						transferred_in_job += item.size;
						std::lock_guard<std::mutex> lk(mtx_);
						snap_.done_bytes = transferred_in_job;
						snap_.done_files = i + 1;
						continue;
					}
					ec.clear();
				}

				if (fs::is_symlink(item.src, ec)) {
					ec.clear();
					fs::remove(active_dst, ec);
					ec.clear();
					fs::copy_symlink(item.src, active_dst, ec);
					if (job.is_move && !ec) fs::remove(item.src, ec);
					std::lock_guard<std::mutex> lk(mtx_);
					snap_.done_files = i + 1;
					continue;
				}

				auto item_st = fs::symlink_status(item.src, ec);
				if (ec || item_st.type() != fs::file_type::regular) {
					std::lock_guard<std::mutex> lk(mtx_);
					snap_.done_files = i + 1;
					continue;
				}

				ec.clear();
				fs::path stage_dst;
				for (unsigned nonce = 0; nonce < 10000; ++nonce) {
					fs::path cand = active_dst.parent_path() / (".tpp_part_" + std::to_string(getpid()) + "_" + std::to_string(i) + "_" + std::to_string(nonce));
					ec.clear();
					auto cst = fs::symlink_status(cand, ec);
					if (cst.type() == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory)) {
						stage_dst = std::move(cand);
						break;
					}
				}
				if (stage_dst.empty()) continue;
				ec.clear();
				int in_fd = open(item.src.c_str(), O_RDONLY | O_CLOEXEC);
				int out_fd = (in_fd >= 0) ? open(stage_dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
				if (in_fd < 0 || out_fd < 0) {
					if (in_fd >= 0) close(in_fd);
					if (out_fd >= 0) close(out_fd);
					fs::remove(stage_dst, ec);
					continue;
				}
				posix_fadvise(in_fd, 0, 0, POSIX_FADV_SEQUENTIAL);

				bool file_aborted = false;
				bool read_err = false;
				bool use_cfr = (debug_throttle_kbps.load() <= 0);
				while (true) {
					{
						std::unique_lock<std::mutex> ulk(mtx_);
						if (paused_.load() && !cancelled_.load() && !shutdown_.load()) {
							auto pause_t0 = std::chrono::steady_clock::now();
							snap_.paused = true;
							cv_.wait(ulk, [this] { return !paused_.load() || cancelled_.load() || shutdown_.load(); });
							snap_.paused = false;
							start_tp += (std::chrono::steady_clock::now() - pause_t0);
						}
					}
					if (cancelled_ || shutdown_) {
						file_aborted = true;
						break;
					}

					int cap_kbps = debug_throttle_kbps.load();
					size_t max_read = buffer.size();
					if (cap_kbps > 0) {
						max_read = std::max<size_t>(1024, std::min<size_t>(max_read, static_cast<size_t>((cap_kbps * 1024) / 10)));
					}
					auto chunk_t0 = std::chrono::steady_clock::now();
					ssize_t got = 0;
					if (use_cfr && cap_kbps <= 0) {
						got = copy_file_range(in_fd, nullptr, out_fd, nullptr, 4194304, 0);
						if (got < 0) {
							if (errno == EINTR) continue;
							if (errno == EXDEV || errno == ENOSYS || errno == EOPNOTSUPP || errno == EINVAL) { use_cfr = false; continue; }
							read_err = true; break;
						}
						if (got == 0) break;
					} else {
						got = read(in_fd, buffer.data(), max_read);
						if (got < 0) { if (errno == EINTR) continue; read_err = true; break; }
						if (got == 0) break;
						ssize_t off = 0;
						while (off < got) {
							ssize_t w = write(out_fd, buffer.data() + off, static_cast<size_t>(got - off));
							if (w < 0) { if (errno == EINTR) continue; file_aborted = true; break; }
							if (w == 0) { file_aborted = true; break; }
							off += w;
						}
					}
					if (got > 0) {
						if (file_aborted) break;
						if (cap_kbps > 0) {
							double target_sec = static_cast<double>(got) / (static_cast<double>(cap_kbps) * 1024.0);
							auto wake_tp = chunk_t0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(target_sec));
							std::unique_lock<std::mutex> tlk(mtx_);
							cv_.wait_until(tlk, wake_tp, [this] { return cancelled_.load() || shutdown_.load(); });
						}
						transferred_in_job += static_cast<uintmax_t>(got);

						auto now = std::chrono::steady_clock::now();
						if (now - last_ui_tp >= std::chrono::milliseconds(40)) {
							last_ui_tp = now;
							double elapsed = std::chrono::duration<double>(now - start_tp).count();
							double spd = (elapsed > 0.05) ? (static_cast<double>(transferred_in_job) / elapsed) : 0.0;
							std::lock_guard<std::mutex> lk(mtx_);
							snap_.done_bytes = transferred_in_job;
							snap_.speed_bps = spd;
							if (snap_.total_bytes > 0)
								emit_unity_progress(static_cast<double>(transferred_in_job) / static_cast<double>(snap_.total_bytes), true);
						}
					}
				}

				bool write_ok = !read_err && !file_aborted && (close(out_fd) == 0);
				close(in_fd);

				if (file_aborted || !write_ok) {
					ec.clear();
					fs::remove(stage_dst, ec);
					if (cancelled_ || shutdown_) break;
					continue;
				}

				ec.clear();
				auto dst_type = fs::symlink_status(active_dst, ec).type();
				if (!ec && dst_type == fs::file_type::directory) {
					fs::remove(stage_dst, ec);
					continue;
				}
				ec.clear();
				fs::rename(stage_dst, active_dst, ec);
				if (ec) {
					ec.clear();
					fs::remove(active_dst, ec);
					ec.clear();
					fs::rename(stage_dst, active_dst, ec);
				}
				if (ec) {
					ec.clear();
					fs::remove(stage_dst, ec);
					continue;
				}

				auto src_perms = fs::symlink_status(item.src, ec).permissions();
				if (!ec) fs::permissions(active_dst, src_perms, fs::perm_options::replace, ec);
				ec.clear();
				auto src_mtime = fs::last_write_time(item.src, ec);
				if (!ec) fs::last_write_time(active_dst, src_mtime, ec);
				ec.clear();

				if (job.is_move) {
					fs::remove(item.src, ec);
				}

				{
					std::lock_guard<std::mutex> lk(mtx_);
					snap_.done_files = i + 1;
				}
			}

			if (!cancelled_ && !shutdown_) {
				for (auto it = items.rbegin(); it != items.rend(); ++it) {
					if (it->is_dir) {
						ec.clear();
						auto dp = fs::symlink_status(it->src, ec).permissions();
						if (!ec) fs::permissions(it->dst, dp, fs::perm_options::replace, ec);
						ec.clear();
						auto dmt = fs::last_write_time(it->src, ec);
						if (!ec) fs::last_write_time(it->dst, dmt, ec);
					}
				}
			}
			// Remove source directories bottom-up ONLY if empty (never deletes skipped files!)
			if (job.is_move && !cancelled_ && !shutdown_) {
				for (auto it = items.rbegin(); it != items.rend(); ++it) {
					if (it->is_dir) {
						ec.clear();
						fs::remove(it->src, ec); // succeeds only if directory is completely empty
					}
				}
			}
		}

		{
			std::lock_guard<std::mutex> lk(mtx_);
			snap_.active = false;
			worker_running_ = false;
			emit_unity_progress(0.0, false);
		}
	}
};

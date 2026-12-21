#pragma once
#include <gtk/gtk.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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

class FileTransferManager {
public:
	std::function<void()> on_batch_finished;
	std::function<void(uintptr_t xid, bool active, double frac, bool paused)> on_progress_changed;
	std::atomic<int> debug_throttle_kbps{0};

	void enqueue(GtkWindow* parent, const std::vector<std::string>& sources, const std::string& dest_dir, bool is_move);
	~FileTransferManager();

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
	uintptr_t last_dialog_xid_ = 0;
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

	GtkWindow* pending_parent_ = nullptr;
	guint show_delay_timer_ = 0;

	void sync_queue_snapshot_locked();
	void cancel_queued_job(uint64_t id);
	void rebuild_queue_rows(const std::vector<std::pair<uint64_t, std::string>>& items);
	static std::string fmt_size(uintmax_t b);
	static std::string fmt_eta(double secs);
	void set_pending_parent(GtkWindow* parent);
	void schedule_dialog_show(GtkWindow* parent);
	void ensure_dialog(GtkWindow* parent);
	gboolean tick_ui();
	ConflictAction ask_user_conflict(const fs::path& src, const fs::path& dst, ConflictAction& batch_policy);
	void worker_loop();
};

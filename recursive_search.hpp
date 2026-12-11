#pragma once
#include <gtk/gtk.h>
#include <fnmatch.h>
#include <filesystem>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <unordered_set>
#include <sys/stat.h>
#include <fcntl.h>
#include <ctime>

namespace fs = std::filesystem;

struct SearchResultItem {
	std::string name;
	std::string full_path;
	bool is_dir = false;
	uintmax_t size = 0;
	fs::file_time_type mtime;
	bool has_mtime = false;
};

struct DevIno {
	dev_t dev;
	ino_t ino;
	bool operator==(const DevIno& o) const { return dev == o.dev && ino == o.ino; }
};

struct DevInoHash {
	size_t operator()(const DevIno& k) const {
		return std::hash<uint64_t>{}(static_cast<uint64_t>(k.dev)) ^
		       (std::hash<uint64_t>{}(static_cast<uint64_t>(k.ino)) << 1);
	}
};

class RecursiveSearchEngine {
public:
	std::shared_ptr<std::atomic<uint64_t>> generation = std::make_shared<std::atomic<uint64_t>>(0);

	~RecursiveSearchEngine() {
		cancel();
	}

	void cancel() {
		generation->fetch_add(1);
	}

	void start_search(
		const std::string& root_dir,
		const std::string& query,
		bool show_hidden,
		bool include_files,
		bool include_dirs,
		std::function<void(uint64_t gen, std::vector<SearchResultItem> results)> on_done,
		int date_mode = 0,
		time_t day_start = 0,
		time_t day_end = 0,
		int date_cmp = 2
	) {
		auto gen_ptr = generation;
		uint64_t my_gen = gen_ptr->fetch_add(1) + 1;

		std::string q_low = query;
		std::transform(q_low.begin(), q_low.end(), q_low.begin(), [](unsigned char c) { return std::tolower(c); });

		std::thread([gen_ptr, my_gen, root_dir, q_low, show_hidden, include_files, include_dirs, date_mode, day_start, day_end, date_cmp, on_done = std::move(on_done)]() mutable {
			std::vector<SearchResultItem> found;
			found.reserve(256);

			std::error_code ec;
			if ((include_files || include_dirs) && fs::exists(root_dir, ec) && fs::is_directory(root_dir, ec)) {
				std::unordered_set<DevIno, DevInoHash> visited_dirs;
				struct stat root_st{};
				if (stat(root_dir.c_str(), &root_st) == 0) {
					visited_dirs.insert({root_st.st_dev, root_st.st_ino});
				}

				auto opts = fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink;
				auto it = fs::recursive_directory_iterator(root_dir, opts, ec);
				if (ec) it = fs::recursive_directory_iterator();
				int err_streak = 0;
				for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
					if (ec) {
						ec.clear();
						if (++err_streak > 64) break;
						continue;
					}
					err_streak = 0;
					if (gen_ptr->load() != my_gen) return;

					std::string full_s = it->path().string();
					if (full_s == "/proc" || full_s == "/sys" || full_s == "/dev" || full_s == "/run") {
						it.disable_recursion_pending();
						continue;
					}

					std::string fname = it->path().filename().string();
					if (!show_hidden && !fname.empty() && fname[0] == '.') {
						it.disable_recursion_pending();
						continue;
					}

					struct stat est{};
					if (stat(full_s.c_str(), &est) != 0) continue;
					bool is_d = S_ISDIR(est.st_mode);
					if (is_d && !visited_dirs.insert({est.st_dev, est.st_ino}).second) {
						it.disable_recursion_pending();
						continue;
					}

					if ((is_d && !include_dirs) || (!is_d && !include_files)) continue;

					std::string fname_low = fname;
					std::transform(fname_low.begin(), fname_low.end(), fname_low.begin(), [](unsigned char c) { return std::tolower(c); });

					bool matched = true;
					if (!q_low.empty()) {
						bool is_glob = (q_low.find_first_of("*?[") != std::string::npos);
						matched = is_glob
							? (fnmatch(q_low.c_str(), fname_low.c_str(), 0) == 0)
							: (fname_low.find(q_low) != std::string::npos);
					}
					if (matched && date_mode != 0) {
						time_t ts = static_cast<time_t>(est.st_mtim.tv_sec);
						if (date_mode == 2) {
							struct statx stx{};
							if (statx(AT_FDCWD, full_s.c_str(), 0, STATX_BTIME, &stx) == 0 && (stx.stx_mask & STATX_BTIME))
								ts = static_cast<time_t>(stx.stx_btime.tv_sec);
							else
								ts = 0;
						}
						if (ts <= 0) matched = false;
						else if (date_cmp == 0) matched = (ts >= day_start);
						else if (date_cmp == 1) matched = (ts < day_end);
						else matched = (ts >= day_start && ts < day_end);
					}

					if (matched) {
						uintmax_t sz = (!is_d && S_ISREG(est.st_mode)) ? static_cast<uintmax_t>(est.st_size) : 0;
						auto sys_tp = std::chrono::system_clock::from_time_t(est.st_mtim.tv_sec) +
						              std::chrono::duration_cast<std::chrono::system_clock::duration>(
						                  std::chrono::nanoseconds(est.st_mtim.tv_nsec));
						auto mt = fs::file_time_type::clock::now() +
						          std::chrono::duration_cast<fs::file_time_type::duration>(
						              sys_tp - std::chrono::system_clock::now());

						found.push_back({fname, full_s, is_d, sz, mt, true});
						if (found.size() >= 1500) break;
					}
				}
			}

			if (gen_ptr->load() != my_gen) return;

			struct MainPayload {
				std::shared_ptr<std::atomic<uint64_t>> gen_ptr;
				uint64_t gen;
				std::vector<SearchResultItem> results;
				std::function<void(uint64_t, std::vector<SearchResultItem>)> cb;
			};

			auto* payload = new MainPayload{gen_ptr, my_gen, std::move(found), std::move(on_done)};
			g_main_context_invoke(nullptr, +[](gpointer d) -> gboolean {
				auto* p = static_cast<MainPayload*>(d);
				if (p->gen_ptr->load() == p->gen && p->cb) {
					p->cb(p->gen, std::move(p->results));
				}
				delete p;
				return G_SOURCE_REMOVE;
			}, payload);
		}).detach();
	}
};

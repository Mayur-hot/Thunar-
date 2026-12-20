#pragma once
#include <glib.h>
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
#include <sys/sysmacros.h>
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

				auto opts = fs::directory_options::skip_permission_denied;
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
					if (full_s == "/proc" || full_s == "/sys" || full_s == "/dev" || full_s == "/run" || full_s.find("/gvfs") != std::string::npos) {
						it.disable_recursion_pending();
						continue;
					}

					std::string fname = it->path().filename().string();
					if (!show_hidden && !fname.empty() && fname[0] == '.') {
						it.disable_recursion_pending();
						continue;
					}

					auto st_type = it->symlink_status(ec).type();
					if (ec) { ec.clear(); continue; }
					bool is_d = (st_type == fs::file_type::directory);
					if ((is_d && !include_dirs) || (!is_d && !include_files)) {
						if (!is_d) continue;
					}
					struct statx stx{};
					bool has_stx = false;
					if (is_d || date_mode != 0) {
						unsigned int req_mask = (is_d ? (STATX_TYPE | STATX_INO) : 0) | (date_mode == 2 ? STATX_BTIME : (date_mode == 1 ? STATX_MTIME : 0));
						if (statx(AT_FDCWD, full_s.c_str(), AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, req_mask, &stx) != 0) continue;
						has_stx = true;
						if (is_d) {
							dev_t fdev = makedev(stx.stx_dev_major, stx.stx_dev_minor);
							if (!visited_dirs.insert({fdev, static_cast<ino_t>(stx.stx_ino)}).second) {
								it.disable_recursion_pending();
								continue;
							}
							if (!include_dirs) continue;
						}
					}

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
						time_t ts = (date_mode == 2)
							? ((stx.stx_mask & STATX_BTIME) ? static_cast<time_t>(stx.stx_btime.tv_sec) : 0)
							: static_cast<time_t>(stx.stx_mtime.tv_sec);
						if (ts <= 0) matched = false;
						else if (date_cmp == 0) matched = (ts >= day_start);
						else if (date_cmp == 1) matched = (ts < day_end);
						else matched = (ts >= day_start && ts < day_end);
					}

					if (matched) {
						if (!has_stx) statx(AT_FDCWD, full_s.c_str(), AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, STATX_BASIC_STATS, &stx);
						uintmax_t sz = (!is_d && S_ISREG(stx.stx_mode)) ? static_cast<uintmax_t>(stx.stx_size) : 0;
						auto sys_tp = std::chrono::system_clock::from_time_t(stx.stx_mtime.tv_sec) +
						              std::chrono::duration_cast<std::chrono::system_clock::duration>(
						                  std::chrono::nanoseconds(stx.stx_mtime.tv_nsec));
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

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

namespace fs = std::filesystem;

struct SearchResultItem {
	std::string name;
	std::string full_path;
	bool is_dir = false;
	uintmax_t size = 0;
	fs::file_time_type mtime;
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
		std::function<void(uint64_t gen, std::vector<SearchResultItem> results)> on_done
	) {
		auto gen_ptr = generation;
		uint64_t my_gen = gen_ptr->fetch_add(1) + 1;

		std::string q_low = query;
		std::transform(q_low.begin(), q_low.end(), q_low.begin(), [](unsigned char c) { return std::tolower(c); });

		std::thread([gen_ptr, my_gen, root_dir, q_low, show_hidden, on_done = std::move(on_done)]() mutable {
			std::vector<SearchResultItem> found;
			found.reserve(256);

			std::error_code ec;
			if (fs::exists(root_dir, ec) && fs::is_directory(root_dir, ec)) {
				auto it = fs::recursive_directory_iterator(
					root_dir,
					fs::directory_options::skip_permission_denied,
					ec
				);
				for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
					if (ec) { ec.clear(); continue; }
					if (gen_ptr->load() != my_gen) return;

					std::string full_s = it->path().string();
					if (full_s == "/proc" || full_s == "/sys" || full_s == "/dev" || full_s == "/run") {
						it.disable_recursion_pending();
						continue;
					}

					std::string fname = it->path().filename().string();
					if (!show_hidden && !fname.empty() && fname[0] == '.') {
						if (it->is_directory(ec)) it.disable_recursion_pending();
						continue;
					}

					std::string fname_low = fname;
					std::transform(fname_low.begin(), fname_low.end(), fname_low.begin(), [](unsigned char c) { return std::tolower(c); });

					bool is_glob = (q_low.find('*') != std::string::npos || q_low.find('?') != std::string::npos);
					bool matched = is_glob
						? (fnmatch(q_low.c_str(), fname_low.c_str(), 0) == 0)
						: (fname_low.find(q_low) != std::string::npos);

					if (matched) {
						auto st = it->symlink_status(ec);
						bool is_d = (!ec && st.type() == fs::file_type::directory);
						bool is_reg = (!ec && st.type() == fs::file_type::regular);
						uintmax_t sz = is_reg ? it->file_size(ec) : 0;
						if (ec) { sz = 0; ec.clear(); }
						auto mt = it->last_write_time(ec);
						if (ec) ec.clear();

						found.push_back({fname, it->path().string(), is_d, sz, mt});
						if (found.size() >= 1500) break; // Safety cap to keep UI instant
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

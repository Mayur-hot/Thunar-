#pragma once
#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct ArchiveEntry {
	std::string name;
	std::string inner_path;
	bool is_dir = false;
	uint64_t size = 0;
	uint64_t comp_size = 0;
	time_t mtime = 0;
	uint16_t method = 0;
	uint16_t gp_flag = 0;
	uint32_t lhoff = 0;
};

namespace archive_vfs {

enum class ArcConflictMode { RENAME, OVERWRITE, SKIP };

std::string get_archive_password(const std::string& arc);
void set_archive_password(const std::string& arc, const std::string& pw);
void clear_all_archive_passwords();
bool is_archive_uri(const std::string& p);
std::pair<std::string, std::string> split_archive_uri(const std::string& uri);
std::string sanitize_archive_relpath(const std::string& raw);
std::string make_archive_uri(const std::string& arc_file, const std::string& inner = "");
bool has_cli(const char* bin);
std::string detect_7z_cli();
bool is_browsable_archive(const std::string& path);
bool try_list_cached_folder(const std::string& arc_path, const std::string& inner_dir, std::vector<ArchiveEntry>& out);
std::vector<ArchiveEntry> list_folder_entries(const std::string& arc_path, const std::string& inner_dir);
bool extract_single_entry(const std::string& arc_path, const std::string& inner_target, std::vector<uint8_t>& out_bytes);
std::vector<ArchiveEntry> list_all_entries(const std::string& arc_path);
size_t extract_uris_to_dir(
	const std::vector<std::string>& uris,
	const std::string& dest_dir,
	std::function<bool(size_t done, size_t total, const std::string& cur_name)> on_progress = nullptr,
	ArcConflictMode conflict_mode = ArcConflictMode::RENAME
);
bool is_writable_archive(const std::string& arc_path);
void invalidate_archive_cache(const std::string& arc_path);
bool add_paths_to_archive(const std::string& arc_path, const std::string& inner_dir, const std::vector<std::string>& src_paths);
bool delete_from_archive(const std::string& arc_path, const std::vector<std::string>& inner_targets);

} // namespace archive_vfs

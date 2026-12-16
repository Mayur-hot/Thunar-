#pragma once
#include <glib.h>
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>

namespace fs = std::filesystem;

struct ArchiveEntry {
	std::string name;
	std::string inner_path; // e.g. "src/main.cpp"
	bool is_dir = false;
	uint64_t size = 0;
	uint64_t comp_size = 0;
	time_t mtime = 0;
	uint16_t method = 0;
	uint32_t lhoff = 0;
};

namespace archive_vfs {

inline bool is_archive_uri(const std::string& p) { return p.rfind("archive://", 0) == 0; }

inline std::pair<std::string, std::string> split_archive_uri(const std::string& uri) {
	std::string rest = uri.substr(10); // after "archive://"
	size_t hash = rest.find('#');
	if (hash == std::string::npos) return {rest, ""};
	std::string sub = rest.substr(hash + 1);
	while (!sub.empty() && sub.front() == '/') sub.erase(sub.begin());
	while (!sub.empty() && sub.back() == '/') sub.pop_back();
	return {rest.substr(0, hash), sub};
}

inline std::string make_archive_uri(const std::string& arc_file, const std::string& inner = "") {
	return inner.empty() ? ("archive://" + arc_file) : ("archive://" + arc_file + "#" + inner);
}

inline bool has_cli(const char* bin) {
	gchar* f = g_find_program_in_path(bin);
	if (!f) return false;
	g_free(f);
	return true;
}

inline std::string lower_fname(const std::string& path) {
	std::string low = fs::path(path).filename().string();
	for (char& c : low) if (c >= 'A' && c <= 'Z') c += ('a' - 'A');
	return low;
}

inline bool str_ends(const std::string& s, const char* e) {
	size_t n = std::strlen(e);
	return s.size() > n && s.compare(s.size() - n, n, e) == 0;
}

inline bool has_rar_support() { return has_cli("unrar") || has_cli("rar") || has_cli("7z"); }
inline bool has_squashfs_support() { return has_cli("unsquashfs") || has_cli("7z"); }

inline bool is_browsable_archive(const std::string& path) {
	std::string low = lower_fname(path);
	if (str_ends(low, ".zip") || str_ends(low, ".tar") || str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) return true;
	if (str_ends(low, ".rar")) return has_rar_support();
	if (str_ends(low, ".squashfs") || str_ends(low, ".sb")) return has_squashfs_support();
	return false;
}

inline uint16_t r16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t r32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

inline time_t dos_to_time(uint32_t dt) {
	struct tm t{};
	t.tm_year = ((dt >> 25) & 0x7F) + 80;
	t.tm_mon = ((dt >> 21) & 0x0F) - 1;
	t.tm_mday = (dt >> 16) & 0x1F;
	t.tm_hour = (dt >> 11) & 0x1F;
	t.tm_min = (dt >> 5) & 0x3F;
	t.tm_sec = (dt & 0x1F) * 2;
	t.tm_isdst = -1;
	return mktime(&t);
}

inline bool read_zip_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	std::ifstream in(arc_path, std::ios::binary | std::ios::ate);
	if (!in) return false;
	size_t fsz = static_cast<size_t>(in.tellg());
	if (fsz < 22) return false;
	size_t tail_sz = std::min<size_t>(fsz, 65557);
	std::vector<uint8_t> tail(tail_sz);
	in.seekg(fsz - tail_sz);
	in.read(reinterpret_cast<char*>(tail.data()), tail_sz);
	size_t eocd = std::string::npos;
	for (size_t i = tail_sz - 22; ; --i) {
		if (r32(&tail[i]) == 0x06054b50) { eocd = i; break; }
		if (i == 0) break;
	}
	if (eocd == std::string::npos) return false;
	uint16_t cnt = r16(&tail[eocd + 10]);
	uint32_t cd_sz = r32(&tail[eocd + 12]);
	uint32_t cd_off = r32(&tail[eocd + 16]);
	if (uint64_t(cd_off) + cd_sz > fsz) return false;
	std::vector<uint8_t> cd(cd_sz);
	in.seekg(cd_off);
	in.read(reinterpret_cast<char*>(cd.data()), cd_sz);
	size_t p = 0;
	for (uint16_t i = 0; i < cnt && p + 46 <= cd_sz; ++i) {
		if (r32(&cd[p]) != 0x02014b50) break;
		uint16_t method = r16(&cd[p + 10]);
		uint32_t dt = r32(&cd[p + 12]);
		uint32_t csz = r32(&cd[p + 20]);
		uint32_t usz = r32(&cd[p + 24]);
		uint16_t nlen = r16(&cd[p + 28]), elen = r16(&cd[p + 30]), clen = r16(&cd[p + 32]);
		uint32_t lhoff = r32(&cd[p + 42]);
		if (p + 46 + nlen > cd_sz) break;
		std::string raw(reinterpret_cast<const char*>(&cd[p + 46]), nlen);
		p += 46 + nlen + elen + clen;
		bool is_d = (!raw.empty() && raw.back() == '/');
		while (!raw.empty() && (raw.back() == '/' || raw.front() == '/')) {
			if (raw.back() == '/') raw.pop_back();
			else raw.erase(raw.begin());
		}
		if (raw.empty()) continue;
		out.push_back({fs::path(raw).filename().string(), raw, is_d, usz, csz, dos_to_time(dt), method, lhoff});
	}
	return true;
}

inline uint64_t parse_octal(const char* s, size_t n) {
	uint64_t v = 0;
	for (size_t i = 0; i < n && s[i]; ++i) {
		if (s[i] >= '0' && s[i] <= '7') v = (v << 3) + uint64_t(s[i] - '0');
	}
	return v;
}

inline bool read_tar_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	gzFile gz = gzopen(arc_path.c_str(), "rb");
	if (!gz) return false;
	char hdr[512];
	std::string pax_path;
	while (gzread(gz, hdr, 512) == 512) {
		bool zero = true;
		for (int i = 0; i < 512; ++i) if (hdr[i] != 0) { zero = false; break; }
		if (zero) break;
		uint64_t sz = parse_octal(hdr + 124, 12);
		time_t mt = static_cast<time_t>(parse_octal(hdr + 136, 12));
		char typeflag = hdr[156];
		uint64_t blocks = (sz + 511) / 512;
		if (typeflag == 'L' || typeflag == 'x' || typeflag == 'X') {
			std::string extra(blocks * 512, '\0');
			if (gzread(gz, extra.data(), extra.size()) != int(extra.size())) break;
			if (typeflag == 'L') pax_path = extra.substr(0, sz).c_str();
			continue;
		}
		std::string name;
		if (!pax_path.empty()) { name = std::move(pax_path); pax_path.clear(); }
		else {
			std::string pref(hdr + 345, strnlen(hdr + 345, 155));
			std::string base(hdr, strnlen(hdr, 100));
			name = pref.empty() ? base : (pref + "/" + base);
		}
		bool is_d = (typeflag == '5' || (!name.empty() && name.back() == '/'));
		while (!name.empty() && (name.back() == '/' || name.front() == '/')) {
			if (name.back() == '/') name.pop_back();
			else name.erase(name.begin());
		}
		while (!name.empty() && (name.front() == '/' || name.back() == '/')) name.erase(name.front() == '/' ? 0 : name.size() - 1, 1);
		if (name.rfind("./", 0) == 0) name.erase(0, 2);
		if (!name.empty() && name != ".") {
			out.push_back({fs::path(name).filename().string(), name, is_d, sz, sz, mt, 0, 0});
		}
		if (blocks > 0 && gzseek(gz, static_cast<z_off_t>(blocks * 512), SEEK_CUR) < 0) break;
	}
	gzclose(gz);
	return true;
}

inline bool spawn_argv_capture(const std::vector<std::string>& args, std::vector<uint8_t>& out) {
	std::vector<gchar*> argv;
	for (const auto& a : args) argv.push_back(const_cast<gchar*>(a.c_str()));
	argv.push_back(nullptr);
	gchar* so = nullptr; gsize len = 0; gint status = 0;
	gboolean ok = g_spawn_sync(nullptr, argv.data(), nullptr,
		static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
		nullptr, nullptr, &so, nullptr, &status, nullptr);
	if (ok && so) { out.assign(reinterpret_cast<uint8_t*>(so), reinterpret_cast<uint8_t*>(so) + len); g_free(so); return true; }
	g_free(so);
	return false;
}

inline void parse_7z_slt(const std::vector<uint8_t>& raw, std::vector<ArchiveEntry>& out) {
	std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
	size_t pos = 0;
	std::string path; uint64_t sz = 0; bool is_d = false, in_blk = false;
	while (pos <= txt.size()) {
		size_t nl = txt.find('\n', pos);
		std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line == "----------") { in_blk = true; path.clear(); sz = 0; is_d = false; }
		else if (in_blk && line.empty() && !path.empty()) {
			while (!path.empty() && (path.front() == '/' || path.back() == '/')) path.erase(path.front() == '/' ? 0 : path.size() - 1, 1);
			if (!path.empty() && path != ".") out.push_back({fs::path(path).filename().string(), path, is_d, sz, sz, 0, 0, 0});
			path.clear(); sz = 0; is_d = false;
		} else if (in_blk) {
			if (line.rfind("Path = ", 0) == 0) path = line.substr(7);
			else if (line.rfind("Size = ", 0) == 0) sz = std::strtoull(line.c_str() + 7, nullptr, 10);
			else if (line.rfind("Folder = ", 0) == 0) is_d = (line.size() > 9 && line[9] == '+');
			else if (line.rfind("Attributes = ", 0) == 0 && line.find('D') != std::string::npos) is_d = true;
		}
		if (nl == std::string::npos) break;
		pos = nl + 1;
	}
}

inline bool read_rar_or_sqfs_entries(const std::string& arc_path, bool is_sqfs, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (is_sqfs && has_cli("unsquashfs")) {
		if (!spawn_argv_capture({"unsquashfs", "-lln", arc_path}, raw)) return false;
		std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
		size_t pos = 0;
		while (pos <= txt.size()) {
			size_t nl = txt.find('\n', pos);
			std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
			size_t sq = line.find("squashfs-root");
			if (!line.empty() && sq != std::string::npos && (line[0] == 'd' || line[0] == '-' || line[0] == 'l')) {
				bool is_d = (line[0] == 'd');
				std::string sub = line.substr(sq + 13);
				while (!sub.empty() && sub.front() == '/') sub.erase(sub.begin());
				if (size_t lnk = sub.find(" -> "); lnk != std::string::npos) sub.resize(lnk);
				if (!sub.empty()) {
					uint64_t sz = 0;
					size_t sp = line.find_first_of(" \t");
					for (int col = 0; col < 2 && sp != std::string::npos; ++col) {
						sp = line.find_first_not_of(" \t", sp);
						if (col == 1 && sp != std::string::npos) sz = std::strtoull(line.c_str() + sp, nullptr, 10);
						if (sp != std::string::npos) sp = line.find_first_of(" \t", sp);
					}
					out.push_back({fs::path(sub).filename().string(), sub, is_d, sz, sz, 0, 0, 0});
				}
			}
			if (nl == std::string::npos) break;
			pos = nl + 1;
		}
		return true;
	}
	if (has_cli("7z") && spawn_argv_capture({"7z", "l", "-slt", arc_path}, raw)) {
		parse_7z_slt(raw, out);
		return true;
	}
	if (!is_sqfs && (has_cli("unrar") || has_cli("rar"))) {
		const char* bin = has_cli("unrar") ? "unrar" : "rar";
		if (!spawn_argv_capture({bin, "lb", arc_path}, raw)) return false;
		std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
		size_t pos = 0;
		while (pos <= txt.size()) {
			size_t nl = txt.find('\n', pos);
			std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			bool is_d = (!line.empty() && line.back() == '/');
			while (!line.empty() && (line.back() == '/' || line.front() == '/')) line.erase(line.front() == '/' ? 0 : line.size() - 1, 1);
			if (!line.empty()) out.push_back({fs::path(line).filename().string(), line, is_d, 0, 0, 0, 0, 0});
			if (nl == std::string::npos) break;
			pos = nl + 1;
		}
		return true;
	}
	return false;
}

inline std::vector<ArchiveEntry> list_folder_entries(const std::string& arc_path, const std::string& inner_dir) {
	static std::string cached_path;
	static fs::file_time_type cached_mt{};
	static std::unordered_map<std::string, std::vector<ArchiveEntry>> dir_index;
	std::error_code ec;
	auto mt = fs::last_write_time(arc_path, ec);
	if (ec || arc_path != cached_path || mt != cached_mt) {
		dir_index.clear();
		std::vector<ArchiveEntry> all;
		std::string low = lower_fname(arc_path);
		bool ok = str_ends(low, ".zip") ? read_zip_entries(arc_path, all)
			: str_ends(low, ".rar") ? read_rar_or_sqfs_entries(arc_path, false, all)
			: (str_ends(low, ".squashfs") || str_ends(low, ".sb")) ? read_rar_or_sqfs_entries(arc_path, true, all)
			: read_tar_entries(arc_path, all);
		if (!ok) { cached_path.clear(); return {}; }
		cached_path = arc_path; cached_mt = mt;
		std::unordered_map<std::string, std::unordered_set<std::string>> seen_per_dir;
		for (auto& e : all) {
			std::string cur = e.inner_path;
			while (!cur.empty()) {
				size_t sl = cur.rfind('/');
				std::string par = (sl == std::string::npos) ? "" : cur.substr(0, sl);
				std::string bn = (sl == std::string::npos) ? cur : cur.substr(sl + 1);
				if (!bn.empty() && seen_per_dir[par].insert(bn).second) {
					if (cur == e.inner_path) dir_index[par].push_back(e);
					else dir_index[par].push_back({bn, cur, true, 0, 0, e.mtime, 0, 0});
				}
				cur = par;
			}
		}
	}
	auto it = dir_index.find(inner_dir);
	return (it != dir_index.end()) ? it->second : std::vector<ArchiveEntry>{};
}

inline bool extract_single_entry(const std::string& arc_path, const std::string& inner_target, std::vector<uint8_t>& out_bytes) {
	std::string low = lower_fname(arc_path);
	if (str_ends(low, ".squashfs") || str_ends(low, ".sb")) {
		if (has_cli("unsquashfs") && spawn_argv_capture({"unsquashfs", "-cat", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("7z") && spawn_argv_capture({"7z", "x", "-so", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (str_ends(low, ".rar")) {
		if (has_cli("unrar") && spawn_argv_capture({"unrar", "p", "-inul", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("rar") && spawn_argv_capture({"rar", "p", "-inul", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("7z") && spawn_argv_capture({"7z", "x", "-so", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (str_ends(low, ".zip")) {
		std::vector<ArchiveEntry> all;
		if (!read_zip_entries(arc_path, all)) return false;
		for (const auto& e : all) {
			if (e.inner_path != inner_target || e.is_dir) continue;
			std::ifstream in(arc_path, std::ios::binary);
			in.seekg(e.lhoff);
			uint8_t lh[30];
			if (!in.read(reinterpret_cast<char*>(lh), 30) || r32(lh) != 0x04034b50) return false;
			in.seekg(e.lhoff + 30 + r16(lh + 26) + r16(lh + 28));
			std::vector<uint8_t> comp(e.comp_size);
			if (!comp.empty() && !in.read(reinterpret_cast<char*>(comp.data()), comp.size())) return false;
			out_bytes.resize(e.size);
			if (e.method == 0) { out_bytes = std::move(comp); return true; }
			if (e.method == 8) {
				z_stream zs{};
				if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
				zs.next_in = comp.data(); zs.avail_in = comp.size();
				zs.next_out = out_bytes.data(); zs.avail_out = out_bytes.size();
				int r = inflate(&zs, Z_FINISH);
				inflateEnd(&zs);
				return (r == Z_STREAM_END && zs.total_out == e.size);
			}
			return false;
		}
		return false;
	}
	gzFile gz = gzopen(arc_path.c_str(), "rb");
	if (!gz) return false;
	char hdr[512];
	std::string pax_path;
	bool found = false;
	while (gzread(gz, hdr, 512) == 512) {
		bool zero = true;
		for (int i = 0; i < 512; ++i) if (hdr[i] != 0) { zero = false; break; }
		if (zero) break;
		uint64_t sz = parse_octal(hdr + 124, 12);
		char tf = hdr[156];
		uint64_t blocks = (sz + 511) / 512;
		if (tf == 'L' || tf == 'x' || tf == 'X') {
			std::string extra(blocks * 512, '\0');
			if (gzread(gz, extra.data(), extra.size()) != int(extra.size())) break;
			if (tf == 'L') pax_path = extra.substr(0, sz).c_str();
			continue;
		}
		std::string name = !pax_path.empty() ? std::move(pax_path) : std::string(hdr, strnlen(hdr, 100));
		pax_path.clear();
		if (name.rfind("./", 0) == 0) name.erase(0, 2);
		if (name == inner_target && tf != '5') {
			out_bytes.resize(sz);
			if (sz > 0 && gzread(gz, out_bytes.data(), sz) != int(sz)) break;
			found = true;
			break;
		}
		if (blocks > 0 && gzseek(gz, static_cast<z_off_t>(blocks * 512), SEEK_CUR) < 0) break;
	}
	gzclose(gz);
	return found;
}

} // namespace archive_vfs

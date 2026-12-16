#pragma once
#include <gio/gio.h>
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <mutex>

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
inline bool has_7z_support() { return has_cli("7z"); }
inline bool is_deb_archive(const std::string& low) { return str_ends(low, ".deb"); }
inline bool is_ext_tar_archive(const std::string& low) {
	return str_ends(low, ".tar.xz") || str_ends(low, ".txz") || str_ends(low, ".tar.bz2") || str_ends(low, ".tbz2") || str_ends(low, ".tar.zst") || str_ends(low, ".tzst");
}
inline bool is_7z_cli_archive(const std::string& low) {
	return str_ends(low, ".7z") || str_ends(low, ".iso");
}

inline bool is_browsable_archive(const std::string& path) {
	std::string low = lower_fname(path);
	if (str_ends(low, ".zip") || str_ends(low, ".tar") || str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) return true;
	if (is_deb_archive(low)) return has_cli("dpkg-deb") || (has_cli("ar") && has_cli("tar"));
	if (is_ext_tar_archive(low)) return has_cli("tar");
	if (is_7z_cli_archive(low)) return has_7z_support();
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
	std::vector<const gchar*> argv;
	for (const auto& a : args) argv.push_back(a.c_str());
	argv.push_back(nullptr);
	GSubprocess* sp = g_subprocess_newv(argv.data(),
		static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr);
	if (!sp) return false;
	GBytes* bytes = nullptr;
	gboolean ok = g_subprocess_communicate(sp, nullptr, nullptr, &bytes, nullptr, nullptr);
	bool success = (ok && g_subprocess_get_successful(sp) && bytes != nullptr);
	if (success) {
		gsize sz = 0;
		const auto* ptr = static_cast<const uint8_t*>(g_bytes_get_data(bytes, &sz));
		out.assign(ptr, ptr + sz);
	}
	if (bytes) g_bytes_unref(bytes);
	g_object_unref(sp);
	return success;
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

inline void parse_tar_tv_lines(const std::string& txt, const std::string& prefix, std::vector<ArchiveEntry>& out) {
	size_t pos = 0;
	while (pos <= txt.size()) {
		size_t nl = txt.find('\n', pos);
		std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
		if (!line.empty() && (line[0] == 'd' || line[0] == '-' || line[0] == 'l' || line[0] == 'h')) {
			bool is_d = (line[0] == 'd');
			size_t p = 0; uint64_t sz = 0;
			for (int col = 0; col < 5 && p != std::string::npos; ++col) {
				p = line.find_first_not_of(" \t", p);
				if (col == 2 && p != std::string::npos) sz = std::strtoull(line.c_str() + p, nullptr, 10);
				if (p != std::string::npos) p = line.find_first_of(" \t", p);
			}
			p = (p == std::string::npos) ? std::string::npos : line.find_first_not_of(" \t", p);
			if (p != std::string::npos) {
				std::string name = line.substr(p);
				if (size_t lnk = name.find(" -> "); lnk != std::string::npos) name.resize(lnk);
				while (!name.empty() && (name.back() == '/' || name.front() == '/')) name.erase(name.front() == '/' ? 0 : name.size() - 1, 1);
				if (name.rfind("./", 0) == 0) name.erase(0, 2);
				if (!name.empty() && name != ".") {
					std::string full = prefix.empty() ? name : (prefix + "/" + name);
					out.push_back({fs::path(full).filename().string(), full, is_d, sz, sz, 0, 0, 0});
				}
			}
		}
		if (nl == std::string::npos) break;
		pos = nl + 1;
	}
}

inline bool read_deb_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (has_cli("dpkg-deb")) {
		gchar* qa = g_shell_quote(arc_path.c_str());
		std::string c_cmd = std::string("dpkg-deb --ctrl-tarfile ") + qa + " | tar -tv";
		g_free(qa);
		if (spawn_argv_capture({"/bin/sh", "-c", c_cmd}, raw)) {
			parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()), "DEBIAN", out);
		}
		if (spawn_argv_capture({"dpkg-deb", "-c", arc_path}, raw)) {
			parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()), "", out);
		}
		return !out.empty();
	}
	std::vector<uint8_t> mraw;
	if (!spawn_argv_capture({"ar", "t", arc_path}, mraw)) return false;
	std::string mtxt(reinterpret_cast<const char*>(mraw.data()), mraw.size());
	size_t p = 0;
	while (p <= mtxt.size()) {
		size_t nl = mtxt.find('\n', p);
		std::string m = (nl == std::string::npos) ? mtxt.substr(p) : mtxt.substr(p, nl - p);
		while (!m.empty() && (m.back() == '\r' || m.back() == '\n' || m.back() == ' ')) m.pop_back();
		if (m.rfind("control.tar", 0) == 0 || m.rfind("data.tar", 0) == 0) {
			gchar* qa = g_shell_quote(arc_path.c_str()); gchar* qm = g_shell_quote(m.c_str());
			std::string cmd = std::string("ar p ") + qa + " " + qm + " | tar -tv";
			g_free(qa); g_free(qm);
			if (spawn_argv_capture({"/bin/sh", "-c", cmd}, raw)) {
				parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()),
				                   m.rfind("control.tar", 0) == 0 ? "DEBIAN" : "", out);
			}
		}
		if (nl == std::string::npos) break;
		p = nl + 1;
	}
	return !out.empty();
}

inline bool read_ext_tar_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (!spawn_argv_capture({"tar", "-tvf", arc_path}, raw)) return false;
	std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
	size_t pos = 0;
	while (pos <= txt.size()) {
		size_t nl = txt.find('\n', pos);
		std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
		if (!line.empty() && (line[0] == 'd' || line[0] == '-' || line[0] == 'l' || line[0] == 'h')) {
			bool is_d = (line[0] == 'd');
			size_t p = 0; uint64_t sz = 0;
			for (int col = 0; col < 5 && p != std::string::npos; ++col) {
				p = line.find_first_not_of(" \t", p);
				if (col == 2 && p != std::string::npos) sz = std::strtoull(line.c_str() + p, nullptr, 10);
				if (p != std::string::npos) p = line.find_first_of(" \t", p);
			}
			p = (p == std::string::npos) ? std::string::npos : line.find_first_not_of(" \t", p);
			if (p != std::string::npos) {
				std::string name = line.substr(p);
				if (size_t lnk = name.find(" -> "); lnk != std::string::npos) name.resize(lnk);
				while (!name.empty() && (name.back() == '/' || name.front() == '/')) name.erase(name.front() == '/' ? 0 : name.size() - 1, 1);
				if (name.rfind("./", 0) == 0) name.erase(0, 2);
				if (!name.empty() && name != ".") out.push_back({fs::path(name).filename().string(), name, is_d, sz, sz, 0, 0, 0});
			}
		}
		if (nl == std::string::npos) break;
		pos = nl + 1;
	}
	return true;
}

struct CachedArchive {
	std::string path;
	fs::file_time_type mtime{};
	std::unordered_map<std::string, std::vector<ArchiveEntry>> dir_index;
	std::unordered_map<std::string, ArchiveEntry> by_path;
};

inline std::unordered_map<std::string, fs::file_time_type>& archive_known_mtimes() {
	static std::unordered_map<std::string, fs::file_time_type> m;
	return m;
}

inline CachedArchive* get_cached_archive_locked(const std::string& arc_path) {
	static std::list<CachedArchive> lru;
	std::error_code ec;
	auto mt = fs::last_write_time(arc_path, ec);
	if (ec) return nullptr;
	for (auto it = lru.begin(); it != lru.end(); ++it) {
		if (it->path == arc_path && it->mtime == mt) {
			if (it != lru.begin()) lru.splice(lru.begin(), lru, it);
			return &lru.front();
		}
	}
	std::vector<ArchiveEntry> all;
	std::string low = lower_fname(arc_path);
	bool ok = str_ends(low, ".zip") ? read_zip_entries(arc_path, all)
		: is_deb_archive(low) ? read_deb_entries(arc_path, all)
		: is_ext_tar_archive(low) ? read_ext_tar_entries(arc_path, all)
		: (str_ends(low, ".rar") || is_7z_cli_archive(low)) ? read_rar_or_sqfs_entries(arc_path, false, all)
		: (str_ends(low, ".squashfs") || str_ends(low, ".sb")) ? read_rar_or_sqfs_entries(arc_path, true, all)
		: read_tar_entries(arc_path, all);
	if (!ok) return nullptr;
	CachedArchive ca{arc_path, mt, {}, {}};
	ca.by_path.reserve(all.size());
	std::unordered_map<std::string, std::unordered_set<std::string>> seen_per_dir;
	for (auto& e : all) {
		ca.by_path.emplace(e.inner_path, e);
		std::string cur = e.inner_path;
		while (!cur.empty()) {
			size_t sl = cur.rfind('/');
			std::string par = (sl == std::string::npos) ? "" : cur.substr(0, sl);
			std::string bn = (sl == std::string::npos) ? cur : cur.substr(sl + 1);
			if (!bn.empty() && seen_per_dir[par].insert(bn).second) {
				if (cur == e.inner_path) ca.dir_index[par].push_back(e);
				else ca.dir_index[par].push_back({bn, cur, true, 0, 0, e.mtime, 0, 0});
			}
			cur = par;
		}
	}
	archive_known_mtimes()[arc_path] = mt;
	lru.push_front(std::move(ca));
	while (lru.size() > 4) { archive_known_mtimes().erase(lru.back().path); lru.pop_back(); }
	return &lru.front();
}

inline std::mutex& archive_cache_mutex() {
	static std::mutex m;
	return m;
}

inline bool try_list_cached_folder(const std::string& arc_path, const std::string& inner_dir, std::vector<ArchiveEntry>& out) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	std::error_code ec;
	auto mt = fs::last_write_time(arc_path, ec);
	if (ec) return false;
	auto& km = archive_known_mtimes();
	auto kit = km.find(arc_path);
	if (kit == km.end() || kit->second != mt) return false;
	CachedArchive* ca = get_cached_archive_locked(arc_path);
	if (!ca) return false;
	auto it = ca->dir_index.find(inner_dir);
	out = (it != ca->dir_index.end()) ? it->second : std::vector<ArchiveEntry>{};
	return true;
}

inline std::vector<ArchiveEntry> list_folder_entries(const std::string& arc_path, const std::string& inner_dir) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	CachedArchive* ca = get_cached_archive_locked(arc_path);
	if (!ca) return {};
	auto it = ca->dir_index.find(inner_dir);
	return (it != ca->dir_index.end()) ? it->second : std::vector<ArchiveEntry>{};
}

inline bool extract_single_entry(const std::string& arc_path, const std::string& inner_target, std::vector<uint8_t>& out_bytes) {
	if (inner_target.empty()) return false;
	{
		std::lock_guard<std::mutex> lk(archive_cache_mutex());
		if (CachedArchive* ca = get_cached_archive_locked(arc_path)) {
			if (ca->dir_index.count(inner_target) > 0) return false;
			auto eit = ca->by_path.find(inner_target);
			if (eit != ca->by_path.end() && eit->second.is_dir) return false;
		}
	}
	std::string low = lower_fname(arc_path);
	if (str_ends(low, ".squashfs") || str_ends(low, ".sb")) {
		if (has_cli("unsquashfs") && spawn_argv_capture({"unsquashfs", "-cat", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("7z") && spawn_argv_capture({"7z", "x", "-so", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (is_deb_archive(low)) {
		bool is_ctrl = (inner_target.rfind("DEBIAN/", 0) == 0);
		std::string sub = is_ctrl ? inner_target.substr(7) : inner_target;
		gchar* qa = g_shell_quote(arc_path.c_str());
		gchar* qs1 = g_shell_quote(sub.c_str()); gchar* qs2 = g_shell_quote(("./" + sub).c_str());
		if (has_cli("dpkg-deb")) {
			std::string flag = is_ctrl ? "--ctrl-tarfile " : "--fsys-tarfile ";
			std::string cmd = std::string("dpkg-deb ") + flag + qa + " | tar -x -O " + qs1 + " 2>/dev/null || dpkg-deb " + flag + qa + " | tar -x -O " + qs2;
			g_free(qa); g_free(qs1); g_free(qs2);
			return spawn_argv_capture({"/bin/sh", "-c", cmd}, out_bytes);
		}
		std::vector<uint8_t> mraw;
		if (!spawn_argv_capture({"ar", "t", arc_path}, mraw)) { g_free(qa); g_free(qs1); g_free(qs2); return false; }
		std::string mtxt(reinterpret_cast<const char*>(mraw.data()), mraw.size()), member;
		size_t p = 0;
		while (p <= mtxt.size()) {
			size_t nl = mtxt.find('\n', p);
			std::string m = (nl == std::string::npos) ? mtxt.substr(p) : mtxt.substr(p, nl - p);
			while (!m.empty() && (m.back() == '\r' || m.back() == '\n' || m.back() == ' ')) m.pop_back();
			if (m.rfind(is_ctrl ? "control.tar" : "data.tar", 0) == 0) { member = m; break; }
			if (nl == std::string::npos) break;
			p = nl + 1;
		}
		if (member.empty()) { g_free(qa); g_free(qs1); g_free(qs2); return false; }
		gchar* qm = g_shell_quote(member.c_str());
		std::string cmd = std::string("ar p ") + qa + " " + qm + " | tar -x -O " + qs1 + " 2>/dev/null || ar p " + qa + " " + qm + " | tar -x -O " + qs2;
		g_free(qa); g_free(qm); g_free(qs1); g_free(qs2);
		return spawn_argv_capture({"/bin/sh", "-c", cmd}, out_bytes);
	}
	if (is_ext_tar_archive(low)) {
		return has_cli("tar") && (spawn_argv_capture({"tar", "-xf", arc_path, "-O", inner_target}, out_bytes) ||
		                          spawn_argv_capture({"tar", "-xf", arc_path, "-O", "./" + inner_target}, out_bytes));
	}
	if (is_7z_cli_archive(low)) {
		return has_cli("7z") && spawn_argv_capture({"7z", "x", "-so", arc_path, inner_target}, out_bytes);
	}
	if (str_ends(low, ".rar")) {
		if (has_cli("unrar") && spawn_argv_capture({"unrar", "p", "-inul", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("rar") && spawn_argv_capture({"rar", "p", "-inul", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("7z") && spawn_argv_capture({"7z", "x", "-so", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (str_ends(low, ".zip")) {
		ArchiveEntry e;
		{
			std::lock_guard<std::mutex> lk(archive_cache_mutex());
			CachedArchive* ca = get_cached_archive_locked(arc_path);
			if (!ca) return false;
			auto eit = ca->by_path.find(inner_target);
			if (eit == ca->by_path.end() || eit->second.is_dir) return false;
			e = eit->second;
		}
		{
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
		std::string name;
		if (!pax_path.empty()) { name = std::move(pax_path); pax_path.clear(); }
		else {
			std::string pref(hdr + 345, strnlen(hdr + 345, 155));
			std::string base(hdr, strnlen(hdr, 100));
			name = pref.empty() ? base : (pref + "/" + base);
		}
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

inline std::vector<ArchiveEntry> list_all_entries(const std::string& arc_path) {
	std::vector<ArchiveEntry> all;
	std::string low = lower_fname(arc_path);
	bool ok = str_ends(low, ".zip") ? read_zip_entries(arc_path, all)
		: is_deb_archive(low) ? read_deb_entries(arc_path, all)
		: is_ext_tar_archive(low) ? read_ext_tar_entries(arc_path, all)
		: (str_ends(low, ".rar") || is_7z_cli_archive(low)) ? read_rar_or_sqfs_entries(arc_path, false, all)
		: (str_ends(low, ".squashfs") || str_ends(low, ".sb")) ? read_rar_or_sqfs_entries(arc_path, true, all)
		: read_tar_entries(arc_path, all);
	return ok ? all : std::vector<ArchiveEntry>{};
}

enum class ArcConflictMode { RENAME, OVERWRITE, SKIP };

inline size_t extract_uris_to_dir(
	const std::vector<std::string>& uris,
	const std::string& dest_dir,
	std::function<bool(size_t done, size_t total, const std::string& cur_name)> on_progress = nullptr,
	ArcConflictMode conflict_mode = ArcConflictMode::RENAME
) {
	size_t extracted = 0;
	std::error_code ec;
	fs::path dst_root(dest_dir);
	if (!fs::exists(dst_root, ec) || !fs::is_directory(dst_root, ec)) return 0;

	std::unordered_map<std::string, std::vector<ArchiveEntry>> arc_cache;
	size_t total_items = 0;
	for (const auto& uri : uris) {
		if (!is_archive_uri(uri)) continue;
		auto [af, in_p] = split_archive_uri(uri);
		auto& entries = arc_cache.try_emplace(af, list_all_entries(af)).first->second;
		std::string pref = in_p.empty() ? "" : (in_p + "/");
		for (const auto& e : entries) {
			if (in_p.empty() || e.inner_path == in_p || e.inner_path.rfind(pref, 0) == 0) ++total_items;
		}
	}
	size_t processed = 0;
	for (const auto& uri : uris) {
		if (!is_archive_uri(uri)) continue;
		auto [arc_f, inner] = split_archive_uri(uri);
		const auto& all = arc_cache[arc_f];
		std::string base_name = inner.empty() ? fs::path(arc_f).stem().string() : fs::path(inner).filename().string();
		fs::path top_dst = dst_root / base_name;
		if (fs::symlink_status(top_dst, ec).type() != fs::file_type::not_found) {
			if (conflict_mode == ArcConflictMode::SKIP) continue;
			if (conflict_mode == ArcConflictMode::OVERWRITE && !inner.empty()) {
				fs::remove_all(top_dst, ec);
			} else if (conflict_mode == ArcConflictMode::RENAME) {
				int n = 2;
				fs::path cand;
				do { cand = dst_root / (top_dst.stem().string() + " (" + std::to_string(n++) + ")" + top_dst.extension().string()); }
				while (fs::symlink_status(cand, ec).type() != fs::file_type::not_found && n < 10000);
				top_dst = cand;
			}
		}

		std::string prefix = inner.empty() ? "" : (inner + "/");
		for (const auto& e : all) {
			if (!inner.empty() && e.inner_path != inner && e.inner_path.rfind(prefix, 0) != 0) continue;
			fs::path out_p = inner.empty() ? (top_dst / e.inner_path)
				: (e.inner_path == inner ? top_dst : (top_dst / e.inner_path.substr(prefix.size())));
			if (e.is_dir) {
				fs::create_directories(out_p, ec);
			} else {
				std::vector<uint8_t> bytes;
				if (extract_single_entry(arc_f, e.inner_path, bytes)) {
					fs::create_directories(out_p.parent_path(), ec);
					bool skip_file = false;
					if (fs::symlink_status(out_p, ec).type() != fs::file_type::not_found) {
						if (conflict_mode == ArcConflictMode::SKIP) skip_file = true;
						else if (conflict_mode == ArcConflictMode::OVERWRITE) { fs::remove_all(out_p, ec); }
						else if (conflict_mode == ArcConflictMode::RENAME) {
							int n = 2; fs::path cand;
							do { cand = out_p.parent_path() / (out_p.stem().string() + " (" + std::to_string(n++) + ")" + out_p.extension().string()); }
							while (fs::symlink_status(cand, ec).type() != fs::file_type::not_found && n < 10000);
							out_p = cand;
						}
					}
					if (!skip_file) {
						std::ofstream out(out_p, std::ios::binary | std::ios::trunc);
						if (out) {
							if (!bytes.empty()) out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
							out.close();
							++extracted;
						}
					}
				}
			}
			++processed;
			if (on_progress && !on_progress(processed, std::max<size_t>(1, total_items), e.name)) return extracted;
		}
	}
	return extracted;
}

} // namespace archive_vfs

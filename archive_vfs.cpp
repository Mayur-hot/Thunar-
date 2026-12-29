#include "archive_ui.hpp"
#include "xfce_integration.hpp"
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
#include <functional>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>

namespace fs = std::filesystem;


namespace archive_vfs {

std::mutex& archive_pw_mutex() {
	static std::mutex m;
	return m;
}
std::unordered_map<std::string, std::string>& archive_passwords() {
	static std::unordered_map<std::string, std::string> pw_map;
	return pw_map;
}
std::string get_archive_password(const std::string& arc) {
	std::lock_guard<std::mutex> lk(archive_pw_mutex());
	auto& m = archive_passwords();
	auto it = m.find(arc);
	return it != m.end() ? it->second : "";
}
void set_archive_password(const std::string& arc, const std::string& pw) {
	std::lock_guard<std::mutex> lk(archive_pw_mutex());
	if (pw.empty()) {
		if (auto it = archive_passwords().find(arc); it != archive_passwords().end()) {
			secure_wipe_string(it->second);
			archive_passwords().erase(it);
		}
	} else archive_passwords()[arc] = pw;
}
void clear_all_archive_passwords() {
	std::lock_guard<std::mutex> lk(archive_pw_mutex());
	for (auto& kv : archive_passwords()) secure_wipe_string(kv.second);
	archive_passwords().clear();
}

bool is_archive_uri(const std::string& p) { return p.rfind("archive://", 0) == 0; }

std::pair<std::string, std::string> split_archive_uri(const std::string& uri) {
	std::string rest = uri.substr(10); // after "archive://"
	size_t hash = rest.find('#');
	if (hash == std::string::npos) return {rest, ""};
	std::string sub = rest.substr(hash + 1);
	while (!sub.empty() && sub.front() == '/') sub.erase(sub.begin());
	while (!sub.empty() && sub.back() == '/') sub.pop_back();
	return {rest.substr(0, hash), sub};
}

std::string sanitize_archive_relpath(const std::string& raw) {
	std::string out;
	size_t i = 0;
	while (i <= raw.size()) {
		size_t sl = raw.find('/', i);
		std::string seg = (sl == std::string::npos) ? raw.substr(i) : raw.substr(i, sl - i);
		if (!seg.empty() && seg != "." && seg != "..") {
			if (!out.empty()) out += '/';
			out += seg;
		}
		if (sl == std::string::npos) break;
		i = sl + 1;
	}
	return out;
}

std::string make_archive_uri(const std::string& arc_file, const std::string& inner) {
	return inner.empty() ? ("archive://" + arc_file) : ("archive://" + arc_file + "#" + inner);
}

bool has_cli(const char* bin) { return has_program_in_path(bin); }
std::string detect_7z_cli() {
	for (const char* b : {"7z", "7zz", "7za"}) if (has_cli(b)) return b;
	return "";
}

std::string lower_fname(const std::string& path) {
	return to_lower(fs::path(path).filename().string());
}

bool str_ends(const std::string& s, const char* e) { return str_ends_with(s, e); }

bool is_deb_archive(const std::string& low) { return str_ends(low, ".deb"); }
bool is_ext_tar_archive(const std::string& low) {
	return str_ends(low, ".tar.xz") || str_ends(low, ".txz") || str_ends(low, ".tar.bz2") || str_ends(low, ".tbz2") || str_ends(low, ".tar.zst") || str_ends(low, ".tzst");
}
bool is_7z_cli_archive(const std::string& low) {
	return str_ends(low, ".7z") || str_ends(low, ".iso");
}

bool is_browsable_archive(const std::string& path) {
	std::string low = lower_fname(path);
	if (str_ends(low, ".zip") || str_ends(low, ".tar") || str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) return true;
	if (is_deb_archive(low)) return has_cli("dpkg-deb") || (has_cli("ar") && has_cli("tar"));
	if (is_ext_tar_archive(low)) return has_cli("tar");
	if (is_7z_cli_archive(low)) return !detect_7z_cli().empty();
	if (str_ends(low, ".rar")) return has_cli("unrar") || has_cli("rar") || !detect_7z_cli().empty();
	if (str_ends(low, ".squashfs") || str_ends(low, ".sb")) return has_cli("unsquashfs") || !detect_7z_cli().empty();
	return false;
}

uint16_t r16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t r32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

time_t dos_to_time(uint32_t dt) {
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

bool read_zip_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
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
	if (cd_sz > (64U << 20) || uint64_t(cd_off) + cd_sz > fsz) return false;
	std::vector<uint8_t> cd(cd_sz);
	in.seekg(cd_off);
	in.read(reinterpret_cast<char*>(cd.data()), cd_sz);
	size_t p = 0;
	for (uint16_t i = 0; i < cnt && p + 46 <= cd_sz; ++i) {
		if (r32(&cd[p]) != 0x02014b50) break;
		uint16_t gp_flag = r16(&cd[p + 8]);
		uint16_t method = r16(&cd[p + 10]);
		uint32_t dt = r32(&cd[p + 12]);
		uint32_t csz = r32(&cd[p + 20]);
		uint32_t usz = r32(&cd[p + 24]);
		uint16_t nlen = r16(&cd[p + 28]), elen = r16(&cd[p + 30]), clen = r16(&cd[p + 32]);
		uint32_t lhoff = r32(&cd[p + 42]);
		size_t rec_len = 46 + size_t(nlen) + size_t(elen) + size_t(clen);
		if (rec_len > cd_sz - p) break;
		std::string raw(reinterpret_cast<const char*>(&cd[p + 46]), nlen);
		p += 46 + nlen + elen + clen;
		bool is_d = (!raw.empty() && raw.back() == '/');
		raw = sanitize_archive_relpath(raw);
		if (raw.empty()) continue;
		out.push_back({fs::path(raw).filename().string(), raw, is_d, usz, csz, dos_to_time(dt), method, gp_flag, lhoff});
	}
	return true;
}

uint64_t parse_octal(const char* s, size_t n) {
	uint64_t v = 0;
	for (size_t i = 0; i < n && s[i]; ++i) {
		if (s[i] >= '0' && s[i] <= '7') v = (v << 3) + uint64_t(s[i] - '0');
	}
	return v;
}

bool read_tar_pax_path(gzFile gz, char typeflag, uint64_t sz, uint64_t blocks, std::string& pax_path) {
	if (blocks > 1024) return false;
	std::string extra(blocks * 512, '\0');
	if (gzread(gz, extra.data(), extra.size()) != int(extra.size())) return false;
	if (typeflag == 'L') {
		pax_path = extra.substr(0, std::min<size_t>(sz, extra.size())).c_str();
	} else if (typeflag == 'x') {
		size_t kp = extra.find(" path=");
		if (kp != std::string::npos) {
			size_t nl = extra.find('\n', kp + 6);
			if (nl != std::string::npos) pax_path = extra.substr(kp + 6, nl - (kp + 6));
		}
	}
	return true;
}

bool read_tar_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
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
			if (!read_tar_pax_path(gz, typeflag, sz, blocks, pax_path)) break;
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
		name = sanitize_archive_relpath(name);
		if (!name.empty()) {
			out.push_back({fs::path(name).filename().string(), name, is_d, sz, sz, mt, 0, 0});
		}
		if (blocks > 0) {
			z_off_t cur_pos = gztell(gz);
			z_off_t next_pos = gzseek(gz, static_cast<z_off_t>(blocks * 512), SEEK_CUR);
			if (next_pos < 0 || next_pos <= cur_pos) break;
		}
	}
	gzclose(gz);
	return true;
}

bool spawn_argv_to_fd(const std::vector<std::string>& args, int out_fd) {
	if (args.empty() || out_fd < 0) return false;
	pid_t pid = fork();
	if (pid < 0) return false;
	if (pid == 0) {
		dup2(out_fd, STDOUT_FILENO);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) { dup2(devnull, STDIN_FILENO); dup2(devnull, STDERR_FILENO); if (devnull > 2) close(devnull); }
		std::vector<char*> argv;
		argv.reserve(args.size() + 1);
		for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
		argv.push_back(nullptr);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool spawn_argv_capture(const std::vector<std::string>& args, std::vector<uint8_t>& out) {
	out.clear();
	if (args.empty()) return false;
	int pfd[2];
	if (pipe2(pfd, O_CLOEXEC) != 0) return false;
	pid_t pid = fork();
	if (pid < 0) { close(pfd[0]); close(pfd[1]); return false; }
	if (pid == 0) {
		dup2(pfd[1], STDOUT_FILENO);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) { dup2(devnull, STDIN_FILENO); dup2(devnull, STDERR_FILENO); if (devnull > 2) close(devnull); }
		close(pfd[0]); close(pfd[1]);
		std::vector<char*> argv;
		argv.reserve(args.size() + 1);
		for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
		argv.push_back(nullptr);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(pfd[1]);
	uint8_t buf[65536];
	for (;;) {
		ssize_t n = read(pfd[0], buf, sizeof(buf));
		if (n > 0) out.insert(out.end(), buf, buf + n);
		else if (n == 0 || errno != EINTR) break;
	}
	close(pfd[0]);
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void parse_7z_slt(const std::vector<uint8_t>& raw, std::vector<ArchiveEntry>& out) {
	std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
	size_t pos = 0;
	std::string path; uint64_t sz = 0; bool is_d = false, in_blk = false;
	while (pos <= txt.size()) {
		size_t nl = txt.find('\n', pos);
		std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line == "----------") { in_blk = true; path.clear(); sz = 0; is_d = false; }
		else if (in_blk && line.empty() && !path.empty()) {
			path = sanitize_archive_relpath(path);
			if (!path.empty()) out.push_back({fs::path(path).filename().string(), path, is_d, sz, sz, 0, 0, 0});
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

bool read_rar_or_sqfs_entries(const std::string& arc_path, bool is_sqfs, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (is_sqfs && has_cli("unsquashfs")) {
		if (!spawn_argv_capture({"unsquashfs", "-lln", "--", arc_path}, raw)) return false;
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
				sub = sanitize_archive_relpath(sub);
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
	std::string pw = get_archive_password(arc_path); std::string pflag = "-p" + (pw.empty() ? "-" : pw);
	if (std::string zbin = detect_7z_cli(); !zbin.empty() && spawn_argv_capture({zbin, "l", "-slt", pflag, "--", arc_path}, raw)) {
		parse_7z_slt(raw, out);
		return true;
	}
	if (!is_sqfs && (has_cli("unrar") || has_cli("rar"))) {
		const char* bin = has_cli("unrar") ? "unrar" : "rar";
		if (!spawn_argv_capture({bin, "lb", "--", arc_path}, raw)) return false;
		std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
		size_t pos = 0;
		while (pos <= txt.size()) {
			size_t nl = txt.find('\n', pos);
			std::string line = (nl == std::string::npos) ? txt.substr(pos) : txt.substr(pos, nl - pos);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			bool is_d = (!line.empty() && line.back() == '/');
			line = sanitize_archive_relpath(line);
			if (!line.empty()) out.push_back({fs::path(line).filename().string(), line, is_d, 0, 0, 0, 0, 0});
			if (nl == std::string::npos) break;
			pos = nl + 1;
		}
		return true;
	}
	return false;
}

void parse_tar_tv_lines(const std::string& txt, const std::string& prefix, std::vector<ArchiveEntry>& out) {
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
				name = sanitize_archive_relpath(name);
				if (!name.empty()) {
					std::string full = prefix.empty() ? name : (prefix + "/" + name);
					out.push_back({fs::path(full).filename().string(), full, is_d, sz, sz, 0, 0, 0});
				}
			}
		}
		if (nl == std::string::npos) break;
		pos = nl + 1;
	}
}

bool read_deb_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (has_cli("dpkg-deb")) {
		gchar* qa = g_shell_quote(arc_path.c_str());
		std::string c_cmd = std::string("dpkg-deb --ctrl-tarfile ") + qa + " | tar -tv";
		g_free(qa);
		if (spawn_argv_capture({"/bin/sh", "-c", c_cmd}, raw)) {
			parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()), "DEBIAN", out);
		}
		if (spawn_argv_capture({"dpkg-deb", "-c", "--", arc_path}, raw)) {
			parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()), "", out);
		}
		return !out.empty();
	}
	std::vector<uint8_t> mraw;
	if (!spawn_argv_capture({"ar", "t", "--", arc_path}, mraw)) return false;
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

bool read_ext_tar_entries(const std::string& arc_path, std::vector<ArchiveEntry>& out) {
	std::vector<uint8_t> raw;
	if (!spawn_argv_capture({"tar", "-tv", "--file=" + arc_path}, raw)) return false;
	parse_tar_tv_lines(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()), "", out);
	return true;
}

struct CachedArchive {
	std::string path;
	fs::file_time_type mtime{};
	std::vector<ArchiveEntry> all_entries;
	std::vector<ArchiveEntry> synth_dirs;
	std::unordered_map<std::string, std::vector<std::pair<bool, size_t>>> dir_index;
	std::unordered_map<std::string, size_t> by_path;
};

std::unordered_map<std::string, fs::file_time_type>& archive_known_mtimes() {
	static std::unordered_map<std::string, fs::file_time_type> m;
	return m;
}

std::list<CachedArchive>& archive_lru_list() {
	static std::list<CachedArchive> lru;
	return lru;
}

CachedArchive* get_cached_archive_locked(const std::string& arc_path) {
	auto& lru = archive_lru_list();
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
	CachedArchive ca{arc_path, mt, std::move(all), {}, {}, {}};
	ca.by_path.reserve(ca.all_entries.size());
	std::unordered_map<std::string, std::unordered_set<std::string>> seen_per_dir;
	for (size_t idx = 0; idx < ca.all_entries.size(); ++idx) {
		const auto& e = ca.all_entries[idx];
		ca.by_path.emplace(e.inner_path, idx);
		std::string cur = e.inner_path;
		while (!cur.empty()) {
			size_t sl = cur.rfind('/');
			std::string par = (sl == std::string::npos) ? "" : cur.substr(0, sl);
			std::string bn = (sl == std::string::npos) ? cur : cur.substr(sl + 1);
			if (!bn.empty() && seen_per_dir[par].insert(bn).second) {
				if (cur == e.inner_path) ca.dir_index[par].emplace_back(false, idx);
				else {
					size_t sidx = ca.synth_dirs.size();
					ca.synth_dirs.push_back({bn, cur, true, 0, 0, e.mtime, 0, 0});
					ca.dir_index[par].emplace_back(true, sidx);
				}
			}
			cur = par;
		}
	}
	archive_known_mtimes()[arc_path] = mt;
	lru.push_front(std::move(ca));
	while (lru.size() > 2) { archive_known_mtimes().erase(lru.back().path); lru.pop_back(); }
	return &lru.front();
}

std::mutex& archive_cache_mutex() {
	static std::mutex m;
	return m;
}

std::vector<ArchiveEntry> materialize_dir_entries(const CachedArchive* ca, const std::string& inner_dir) {
	auto it = ca->dir_index.find(inner_dir);
	if (it == ca->dir_index.end()) return {};
	std::vector<ArchiveEntry> res;
	res.reserve(it->second.size());
	for (const auto& ref : it->second)
		res.push_back(ref.first ? ca->synth_dirs[ref.second] : ca->all_entries[ref.second]);
	return res;
}

bool try_list_cached_folder(const std::string& arc_path, const std::string& inner_dir, std::vector<ArchiveEntry>& out) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	std::error_code ec;
	auto mt = fs::last_write_time(arc_path, ec);
	if (ec) return false;
	auto& km = archive_known_mtimes();
	auto kit = km.find(arc_path);
	if (kit == km.end() || kit->second != mt) return false;
	CachedArchive* ca = get_cached_archive_locked(arc_path);
	if (!ca) return false;
	out = materialize_dir_entries(ca, inner_dir);
	return true;
}

std::vector<ArchiveEntry> list_folder_entries(const std::string& arc_path, const std::string& inner_dir) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	CachedArchive* ca = get_cached_archive_locked(arc_path);
	if (!ca) return {};
	return materialize_dir_entries(ca, inner_dir);
}

bool extract_single_entry(const std::string& arc_path, const std::string& inner_target, std::vector<uint8_t>& out_bytes) {
	if (inner_target.empty()) return false;
	{
		std::lock_guard<std::mutex> lk(archive_cache_mutex());
		if (CachedArchive* ca = get_cached_archive_locked(arc_path)) {
			if (ca->dir_index.count(inner_target) > 0) return false;
			auto eit = ca->by_path.find(inner_target);
			if (eit != ca->by_path.end() && ca->all_entries[eit->second].is_dir) return false;
		}
	}
	std::string low = lower_fname(arc_path);
	if (str_ends(low, ".squashfs") || str_ends(low, ".sb")) {
		if (has_cli("unsquashfs") && spawn_argv_capture({"unsquashfs", "-cat", "--", arc_path, inner_target}, out_bytes)) return true;
		if (std::string zbin = detect_7z_cli(); !zbin.empty() && spawn_argv_capture({zbin, "x", "-so", "-p-", "--", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (is_deb_archive(low)) {
		bool is_ctrl = (inner_target.rfind("DEBIAN/", 0) == 0);
		std::string sub = is_ctrl ? inner_target.substr(7) : inner_target;
		gchar* qa = g_shell_quote(arc_path.c_str());
		gchar* qs1 = g_shell_quote(sub.c_str()); gchar* qs2 = g_shell_quote(("./" + sub).c_str());
		if (has_cli("dpkg-deb")) {
			std::string flag = is_ctrl ? "--ctrl-tarfile " : "--fsys-tarfile ";
			std::string cmd = std::string("dpkg-deb ") + flag + qa + " | tar -x -O -- " + qs1 + " 2>/dev/null || dpkg-deb " + flag + qa + " | tar -x -O -- " + qs2;
			g_free(qa); g_free(qs1); g_free(qs2);
			return spawn_argv_capture({"/bin/sh", "-c", cmd}, out_bytes);
		}
		std::vector<uint8_t> mraw;
		if (!spawn_argv_capture({"ar", "t", "--", arc_path}, mraw)) { g_free(qa); g_free(qs1); g_free(qs2); return false; }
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
		std::string cmd = std::string("ar p ") + qa + " " + qm + " | tar -x -O -- " + qs1 + " 2>/dev/null || ar p " + qa + " " + qm + " | tar -x -O -- " + qs2;
		g_free(qa); g_free(qm); g_free(qs1); g_free(qs2);
		return spawn_argv_capture({"/bin/sh", "-c", cmd}, out_bytes);
	}
	if (is_ext_tar_archive(low)) {
		return has_cli("tar") && (spawn_argv_capture({"tar", "--no-wildcards", "-xf", arc_path, "-O", "--", inner_target}, out_bytes) ||
		                          spawn_argv_capture({"tar", "--no-wildcards", "-xf", arc_path, "-O", "--", "./" + inner_target}, out_bytes));
	}
	if (is_7z_cli_archive(low)) {
		std::string pw = get_archive_password(arc_path); std::string pflag = "-p" + (pw.empty() ? "-" : pw);
		std::string zbin = detect_7z_cli(); return !zbin.empty() && spawn_argv_capture({zbin, "x", "-so", pflag, "--", arc_path, inner_target}, out_bytes);
	}
	if (str_ends(low, ".rar")) {
		std::string pw = get_archive_password(arc_path); std::string pflag = "-p" + (pw.empty() ? "-" : pw);
		if (has_cli("unrar") && spawn_argv_capture({"unrar", "p", "-inul", pflag, "--", arc_path, inner_target}, out_bytes)) return true;
		if (has_cli("rar") && spawn_argv_capture({"rar", "p", "-inul", pflag, "--", arc_path, inner_target}, out_bytes)) return true;
		if (std::string zbin = detect_7z_cli(); !zbin.empty() && spawn_argv_capture({zbin, "x", "-so", pflag, "--", arc_path, inner_target}, out_bytes)) return true;
		return false;
	}
	if (str_ends(low, ".zip")) {
		ArchiveEntry e;
		{
			std::lock_guard<std::mutex> lk(archive_cache_mutex());
			CachedArchive* ca = get_cached_archive_locked(arc_path);
			if (!ca) return false;
			auto eit = ca->by_path.find(inner_target);
			if (eit == ca->by_path.end() || ca->all_entries[eit->second].is_dir) return false;
			e = ca->all_entries[eit->second];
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
			if ((e.gp_flag & 1) == 0 && e.method == 0) { out_bytes = std::move(comp); return true; }
			if ((e.gp_flag & 1) == 0 && e.method == 8) {
				z_stream zs{};
				if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
				zs.next_in = comp.data(); zs.avail_in = comp.size();
				zs.next_out = out_bytes.data(); zs.avail_out = out_bytes.size();
				int r = inflate(&zs, Z_FINISH);
				inflateEnd(&zs);
				return (r == Z_STREAM_END && zs.total_out == e.size);
			}
			std::string pw = get_archive_password(arc_path);
			std::string pflag = "-p" + (pw.empty() ? "-" : pw);
			std::string zbin = detect_7z_cli(); return !zbin.empty() && spawn_argv_capture({zbin, "x", "-so", pflag, arc_path, inner_target}, out_bytes);
		}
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
			if (!read_tar_pax_path(gz, tf, sz, blocks, pax_path)) break;
			continue;
		}
		std::string name;
		if (!pax_path.empty()) { name = std::move(pax_path); pax_path.clear(); }
		else {
			std::string pref(hdr + 345, strnlen(hdr + 345, 155));
			std::string base(hdr, strnlen(hdr, 100));
			name = pref.empty() ? base : (pref + "/" + base);
		}
		while (!name.empty() && name.front() == '/') name.erase(name.begin());
		if (name.rfind("./", 0) == 0) name.erase(0, 2);
		if (name == inner_target && tf != '5') {
			out_bytes.resize(sz);
			if (sz > 0 && gzread(gz, out_bytes.data(), sz) != int(sz)) break;
			found = true;
			break;
		}
		if (blocks > 0) {
			z_off_t cur_pos = gztell(gz);
			z_off_t next_pos = gzseek(gz, static_cast<z_off_t>(blocks * 512), SEEK_CUR);
			if (next_pos < 0 || next_pos <= cur_pos) break;
		}
	}
	gzclose(gz);
	return found;
}

std::vector<ArchiveEntry> list_all_entries(const std::string& arc_path) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	if (CachedArchive* ca = get_cached_archive_locked(arc_path)) {
		return ca->all_entries;
	}
	return {};
}

size_t extract_uris_to_dir(
	const std::vector<std::string>& uris,
	const std::string& dest_dir,
	std::function<bool(size_t done, size_t total, const std::string& cur_name)> on_progress,
	ArcConflictMode conflict_mode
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
		if (all.empty()) continue;
		std::string prefix = inner.empty() ? "" : (inner + "/");
		bool has_match = false;
		for (const auto& e : all) {
			if (inner.empty() || e.inner_path == inner || e.inner_path.rfind(prefix, 0) == 0) { has_match = true; break; }
		}
		if (!has_match) continue;
		std::string base_name = inner.empty() ? fs::path(arc_f).stem().string() : fs::path(inner).filename().string();
		if (inner.empty() && str_ends(to_lower(base_name), ".tar") && base_name.size() > 4) base_name.resize(base_name.size() - 4);
		fs::path top_dst = dst_root / base_name;
		if (fs::symlink_status(top_dst, ec).type() != fs::file_type::not_found) {
			if (conflict_mode == ArcConflictMode::SKIP) continue;
			if (conflict_mode == ArcConflictMode::OVERWRITE) {
				fs::remove_all(top_dst, ec);
			} else if (conflict_mode == ArcConflictMode::RENAME) {
				top_dst = make_unique_renamed_path(top_dst);
			}
		}

		bool is_zip_arc = str_ends(lower_fname(arc_f), ".zip");
		std::ifstream zin;
		if (is_zip_arc) zin.open(arc_f, std::ios::binary);
		std::vector<uint8_t> inb(is_zip_arc ? 131072 : 0), outb(is_zip_arc ? 131072 : 0);
		for (const auto& e : all) {
			if (!inner.empty() && e.inner_path != inner && e.inner_path.rfind(prefix, 0) != 0) continue;
			std::string safe_rel = sanitize_archive_relpath(inner.empty() ? e.inner_path
				: (e.inner_path == inner ? "" : e.inner_path.substr(prefix.size())));
			fs::path out_p = safe_rel.empty() ? top_dst : (top_dst / safe_rel);
			if (e.is_dir) {
				fs::create_directories(out_p, ec);
			} else {
				std::vector<uint8_t> bytes;
				bool is_zip = is_zip_arc && ((e.gp_flag & 1) == 0) && (e.method == 0 || e.method == 8);
				std::string low_a = lower_fname(arc_f);
				bool can_stream_cli = !is_zip && (is_7z_cli_archive(low_a) || is_ext_tar_archive(low_a));
				bool has_data = (is_zip && zin.is_open()) || can_stream_cli || extract_single_entry(arc_f, e.inner_path, bytes);
				if (has_data) {
					fs::create_directories(out_p.parent_path(), ec);
					bool skip_file = false;
					if (fs::symlink_status(out_p, ec).type() != fs::file_type::not_found) {
						if (conflict_mode == ArcConflictMode::SKIP) skip_file = true;
						else if (conflict_mode == ArcConflictMode::OVERWRITE) { fs::remove_all(out_p, ec); }
						else if (conflict_mode == ArcConflictMode::RENAME) {
							out_p = make_unique_renamed_path(out_p);
						}
					}
					if (!skip_file) {
						std::ofstream out(out_p, std::ios::binary | std::ios::trunc);
						if (out) {
							bool ok_w = true;
							if (is_zip) {
								zin.clear();
								zin.seekg(e.lhoff);
								uint8_t lh[30];
								if (!zin.read(reinterpret_cast<char*>(lh), 30) || r32(lh) != 0x04034b50) ok_w = false;
								else {
									zin.seekg(e.lhoff + 30 + r16(lh + 26) + r16(lh + 28));
									uint64_t rem = e.comp_size;
									if (e.method == 0) {
										while (rem > 0 && ok_w) {
											size_t n = static_cast<size_t>(std::min<uint64_t>(rem, inb.size()));
											if (!zin.read(reinterpret_cast<char*>(inb.data()), n)) { ok_w = false; break; }
											out.write(reinterpret_cast<const char*>(inb.data()), n);
											rem -= n;
										}
									} else {
										z_stream zs{};
										bool z_init = (inflateInit2(&zs, -MAX_WBITS) == Z_OK);
										if (!z_init) ok_w = false;
										while (ok_w && rem > 0) {
											size_t n = static_cast<size_t>(std::min<uint64_t>(rem, inb.size()));
											if (!zin.read(reinterpret_cast<char*>(inb.data()), n)) { ok_w = false; break; }
											rem -= n; zs.next_in = inb.data(); zs.avail_in = n;
											do {
												uInt prev_in = zs.avail_in;
												zs.next_out = outb.data(); zs.avail_out = outb.size();
												int r = inflate(&zs, rem == 0 ? Z_FINISH : Z_NO_FLUSH);
												if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) { ok_w = false; break; }
												size_t produced = outb.size() - zs.avail_out;
												if (produced > 0) out.write(reinterpret_cast<const char*>(outb.data()), produced);
												if (r == Z_STREAM_END) break;
												if (produced == 0 && zs.avail_in == prev_in) { if (r != Z_BUF_ERROR) ok_w = false; break; }
											} while (zs.avail_out == 0 && ok_w);
										}
										if (zs.total_out != e.size) ok_w = false;
										if (z_init) inflateEnd(&zs);
									}
								}
							} else if (can_stream_cli) {
								out.close();
								int wfd = open(out_p.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
								if (wfd < 0) ok_w = false;
								else {
									if (is_7z_cli_archive(low_a)) {
										std::string pw = get_archive_password(arc_f);
										ok_w = spawn_argv_to_fd({detect_7z_cli(), "x", "-so", "-p" + (pw.empty() ? "-" : pw), "--", arc_f, e.inner_path}, wfd);
									} else {
										ok_w = spawn_argv_to_fd({"tar", "--no-wildcards", "-xf", arc_f, "-O", "--", e.inner_path}, wfd) ||
										       spawn_argv_to_fd({"tar", "--no-wildcards", "-xf", arc_f, "-O", "--", "./" + e.inner_path}, wfd);
									}
									close(wfd);
								}
							} else if (!bytes.empty()) {
								out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
							}
							out.close();
							if (ok_w) ++extracted;
							else fs::remove(out_p, ec);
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

bool is_writable_archive(const std::string& arc_path) {
	std::string low = lower_fname(arc_path);
	if (str_ends(low, ".zip")) return has_cli("zip") && get_archive_password(arc_path).empty();
	if (str_ends(low, ".tar")) return has_cli("tar");
	if (str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) return has_cli("tar") && (has_cli("gzip") || has_cli("gunzip"));
	return false;
}

void invalidate_archive_cache(const std::string& arc_path) {
	std::lock_guard<std::mutex> lk(archive_cache_mutex());
	archive_known_mtimes().erase(arc_path);
	auto& lru = archive_lru_list();
	for (auto it = lru.begin(); it != lru.end(); ) {
		if (it->path == arc_path) it = lru.erase(it);
		else ++it;
	}
}

bool run_argv_in_dir(const std::vector<std::string>& args, const std::string& workdir) {
	if (args.empty()) return false;
	pid_t pid = fork();
	if (pid < 0) return false;
	if (pid == 0) {
		if (!workdir.empty() && chdir(workdir.c_str()) != 0) _exit(127);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO); dup2(devnull, STDOUT_FILENO); dup2(devnull, STDERR_FILENO);
			if (devnull > 2) close(devnull);
		}
		std::vector<char*> argv;
		argv.reserve(args.size() + 1);
		for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
		argv.push_back(nullptr);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool update_tgz_with_tar(const std::string& abs_arc, const fs::path& tmp_tar, const std::function<bool(const std::string&)>& mutator) {
	std::error_code ec;
	gchar* qa = g_shell_quote(abs_arc.c_str());
	gchar* qt = g_shell_quote(tmp_tar.c_str());
	bool ok = false;
	if (run_argv_in_dir({"/bin/sh", "-c", std::string("gzip -dc ") + qa + " > " + qt}, "") && mutator(tmp_tar.string())) {
		fs::path tmp_gz = tmp_tar.string() + ".tgz";
		gchar* qg = g_shell_quote(tmp_gz.c_str());
		if (run_argv_in_dir({"/bin/sh", "-c", std::string("gzip -c ") + qt + " > " + qg}, "")) {
			fs::rename(tmp_gz, abs_arc, ec);
			ok = !ec;
		}
		fs::remove(tmp_gz, ec);
		g_free(qg);
	}
	g_free(qa); g_free(qt);
	fs::remove(tmp_tar, ec);
	return ok;
}

bool add_paths_to_archive(const std::string& arc_path, const std::string& inner_dir, const std::vector<std::string>& src_paths) {
	if (!is_writable_archive(arc_path) || src_paths.empty()) return false;
	std::error_code ec;
	std::string abs_arc = fs::weakly_canonical(arc_path, ec).string();
	if (abs_arc.empty()) abs_arc = arc_path;
	std::string safe_inner = sanitize_archive_relpath(inner_dir);
	fs::path stage = fs::temp_directory_path(ec) / ("tpp_arc_add_" + std::to_string(getpid()) + "_" + std::to_string(g_get_monotonic_time()));
	fs::path target_sub = safe_inner.empty() ? stage : (stage / safe_inner);
	fs::create_directories(target_sub, ec);
	std::vector<std::string> top_names;
	for (const auto& sp : src_paths) {
		fs::path p(sp);
		ec.clear();
		if (fs::symlink_status(p, ec).type() == fs::file_type::not_found) continue;
		auto st = fs::symlink_status(p, ec);
		if (ec || st.type() == fs::file_type::not_found || st.type() == fs::file_type::fifo || st.type() == fs::file_type::socket) continue;
		fs::path dst = target_sub / p.filename();
		if (st.type() == fs::file_type::directory) {
			fs::create_directories(dst, ec);
			for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
			     it != fs::recursive_directory_iterator(); it.increment(ec)) {
				if (ec) { ec.clear(); continue; }
				auto cst = it->symlink_status(ec);
				if (ec || cst.type() == fs::file_type::fifo || cst.type() == fs::file_type::socket) { ec.clear(); continue; }
				fs::path rel = fs::relative(it->path(), p, ec);
				if (cst.type() == fs::file_type::directory) fs::create_directories(dst / rel, ec);
				else fs::copy_file(it->path(), dst / rel, fs::copy_options::overwrite_existing, ec);
			}
			ec.clear();
		} else {
			fs::copy(p, dst, fs::copy_options::copy_symlinks | fs::copy_options::overwrite_existing, ec);
		}
		if (!ec) top_names.push_back(safe_inner.empty() ? p.filename().string() : (safe_inner + "/" + p.filename().string()));
	}
	bool ok = false;
	std::string low = lower_fname(abs_arc);
	if (!top_names.empty()) {
		if (str_ends(low, ".zip")) {
			std::vector<std::string> cmd = {"zip", "-r", abs_arc, "--"};
			cmd.insert(cmd.end(), top_names.begin(), top_names.end());
			ok = run_argv_in_dir(cmd, stage.string());
		} else if (str_ends(low, ".tar")) {
			std::vector<std::string> del_cmd = {"tar", "--delete", "-f", abs_arc, "--"};
			for (const auto& tn : top_names) { del_cmd.push_back(tn); del_cmd.push_back("./" + tn); }
			run_argv_in_dir(del_cmd, "");
			std::vector<std::string> cmd = {"tar", "-rf", abs_arc, "--"};
			cmd.insert(cmd.end(), top_names.begin(), top_names.end());
			ok = run_argv_in_dir(cmd, stage.string());
		} else if (str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) {
			ok = update_tgz_with_tar(abs_arc, stage.string() + ".tar", [&](const std::string& tpath) {
				std::vector<std::string> del_cmd = {"tar", "--delete", "-f", tpath, "--"};
				for (const auto& tn : top_names) { del_cmd.push_back(tn); del_cmd.push_back("./" + tn); }
				run_argv_in_dir(del_cmd, "");
				std::vector<std::string> cmd = {"tar", "-rf", tpath, "--"};
				cmd.insert(cmd.end(), top_names.begin(), top_names.end());
				return run_argv_in_dir(cmd, stage.string());
			});
		}
	}
	fs::remove_all(stage, ec);
	if (ok) invalidate_archive_cache(arc_path);
	return ok;
}

bool delete_from_archive(const std::string& arc_path, const std::vector<std::string>& inner_targets) {
	if (!is_writable_archive(arc_path) || inner_targets.empty()) return false;
	std::error_code ec;
	std::string abs_arc = fs::weakly_canonical(arc_path, ec).string();
	if (abs_arc.empty()) abs_arc = arc_path;
	std::string low = lower_fname(abs_arc);
	bool ok = false;
	if (str_ends(low, ".zip")) {
		std::vector<std::string> cmd = {"zip", "-d", abs_arc, "--"};
		for (const auto& t : inner_targets) { cmd.push_back(t); cmd.push_back(t + "/"); cmd.push_back(t + "/*"); }
		ok = run_argv_in_dir(cmd, "");
	} else if (str_ends(low, ".tar")) {
		std::vector<std::string> cmd = {"tar", "--delete", "-f", abs_arc, "--"};
		for (const auto& t : inner_targets) { cmd.push_back(t); cmd.push_back("./" + t); }
		ok = run_argv_in_dir(cmd, "");
	} else if (str_ends(low, ".tar.gz") || str_ends(low, ".tgz")) {
		fs::path tmp_tar = fs::temp_directory_path(ec) / ("tpp_arc_del_" + std::to_string(getpid()) + "_" + std::to_string(g_get_monotonic_time()) + ".tar");
		ok = update_tgz_with_tar(abs_arc, tmp_tar, [&](const std::string& tpath) {
			std::vector<std::string> cmd = {"tar", "--delete", "-f", tpath, "--"};
			for (const auto& t : inner_targets) { cmd.push_back(t); cmd.push_back("./" + t); }
			return run_argv_in_dir(cmd, "");
		});
	}
	if (ok) invalidate_archive_cache(arc_path);
	return ok;
}

} // namespace archive_vfs

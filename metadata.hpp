#pragma once
#include <string>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>
#include <climits>
#include <cctype>

inline std::string extract_svg_dim(const std::string& head, const std::string& attr) {
	size_t pos = 0;
	while ((pos = head.find(attr, pos)) != std::string::npos) {
		if (pos > 0) {
			unsigned char prev = static_cast<unsigned char>(head[pos - 1]);
			if (!std::isspace(prev) && prev != '<') {
				pos += attr.size();
				continue;
			}
		}
		size_t i = pos + attr.size();
		while (i < head.size() && std::isspace(static_cast<unsigned char>(head[i]))) ++i;
		if (i >= head.size() || head[i] != '=') { pos += attr.size(); continue; }
		++i;
		while (i < head.size() && std::isspace(static_cast<unsigned char>(head[i]))) ++i;
		if (i >= head.size() || (head[i] != '"' && head[i] != '\'')) { pos += attr.size(); continue; }
		++i;
		size_t start = i;
		while (i < head.size() && (std::isdigit(static_cast<unsigned char>(head[i])) || head[i] == '.')) ++i;
		if (i > start) return head.substr(start, i - start);
		pos = i;
	}
	return "";
}

inline std::string get_image_resolution(const std::string& path) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return "";

	if (path.size() >= 4 && (std::tolower((unsigned char)path[path.size()-3]) == 's' && std::tolower((unsigned char)path[path.size()-2]) == 'v' && std::tolower((unsigned char)path[path.size()-1]) == 'g' && path[path.size()-4] == '.')) {
		char xml_buf[1024] = {0};
		f.read(xml_buf, sizeof(xml_buf) - 1);
		std::string head(xml_buf);
		std::string w = extract_svg_dim(head, "width");
		std::string h = extract_svg_dim(head, "height");
		if (!w.empty() && !h.empty()) return w + "x" + h;
		return "";
	}

	unsigned char buf[26];
	f.read(reinterpret_cast<char*>(buf), 26);
	if (f.gcount() < 26) return "";

	if (buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
		uint32_t w = (static_cast<uint32_t>(buf[16]) << 24) | (static_cast<uint32_t>(buf[17]) << 16) | (static_cast<uint32_t>(buf[18]) << 8) | buf[19];
		uint32_t h = (static_cast<uint32_t>(buf[20]) << 24) | (static_cast<uint32_t>(buf[21]) << 16) | (static_cast<uint32_t>(buf[22]) << 8) | buf[23];
		return std::to_string(w) + "x" + std::to_string(h);
	}

	if (buf[0] == 'B' && buf[1] == 'M') {
		uint32_t uw = static_cast<uint32_t>(buf[18]) | (static_cast<uint32_t>(buf[19]) << 8) | (static_cast<uint32_t>(buf[20]) << 16) | (static_cast<uint32_t>(buf[21]) << 24);
		uint32_t uh = static_cast<uint32_t>(buf[22]) | (static_cast<uint32_t>(buf[23]) << 8) | (static_cast<uint32_t>(buf[24]) << 16) | (static_cast<uint32_t>(buf[25]) << 24);
		int32_t w = static_cast<int32_t>(uw);
		int32_t h = static_cast<int32_t>(uh);
		if (w <= 0 || h == 0 || h == INT32_MIN) return "";
		return std::to_string(w) + "x" + std::to_string(std::abs(h));
	}

	if (buf[0] == 0xFF && buf[1] == 0xD8) {
		f.seekg(2);
		for (int markers = 0; f && markers < 256; ++markers) {
			unsigned char b = 0;
			do {
				f.read(reinterpret_cast<char*>(&b), 1);
			} while (f && b != 0xFF);
			do {
				f.read(reinterpret_cast<char*>(&b), 1);
			} while (f && b == 0xFF);
			if (!f || b == 0xD9 || b == 0xDA) break;
			if (b == 0x01 || (b >= 0xD0 && b <= 0xD7)) continue;
			unsigned char len_b[2];
			f.read(reinterpret_cast<char*>(len_b), 2);
			if (f.gcount() < 2) break;
			uint16_t len = (static_cast<uint16_t>(len_b[0]) << 8) | len_b[1];
			if (len <= 2) break;
			if (b == 0xC0 || b == 0xC1 || b == 0xC2 || b == 0xC3) {
				unsigned char dim[5];
				f.read(reinterpret_cast<char*>(dim), 5);
				if (f.gcount() < 5) break;
				uint16_t h = (static_cast<uint16_t>(dim[1]) << 8) | dim[2];
				uint16_t w = (static_cast<uint16_t>(dim[3]) << 8) | dim[4];
				return std::to_string(w) + "x" + std::to_string(h);
			}
			f.seekg(len - 2, std::ios::cur);
		}
	}
	return "";
}

inline std::string get_audio_duration(const std::string& path) {
	std::ifstream f(path, std::ios::binary | std::ios::ate);
	if (!f) return "";
	std::streamsize file_size = f.tellg();
	f.seekg(0, std::ios::beg);

	char header[44];
	f.read(header, 44);
	if (f.gcount() < 44) return "";

	if (std::strncmp(header, "RIFF", 4) == 0 && std::strncmp(header + 8, "WAVE", 4) == 0) {
		uint32_t byte_rate = 0;
		uint32_t data_size = 0;
		f.seekg(12, std::ios::beg);
		unsigned char ch[8];
		while (f.read(reinterpret_cast<char*>(ch), 8) && f.gcount() == 8) {
			uint64_t csz = static_cast<uint64_t>(ch[4]) | (static_cast<uint64_t>(ch[5]) << 8) | (static_cast<uint64_t>(ch[6]) << 16) | (static_cast<uint64_t>(ch[7]) << 24);
			if (csz > static_cast<uint64_t>(file_size)) break;
			uint64_t padded = csz + (csz & 1ULL);
			if (padded > static_cast<uint64_t>(file_size)) break;
			if (std::strncmp(reinterpret_cast<char*>(ch), "fmt ", 4) == 0 && csz >= 16) {
				unsigned char fmt_b[12];
				f.read(reinterpret_cast<char*>(fmt_b), 12);
				if (f.gcount() != 12) break;
				byte_rate = static_cast<uint32_t>(fmt_b[8]) | (static_cast<uint32_t>(fmt_b[9]) << 8) | (static_cast<uint32_t>(fmt_b[10]) << 16) | (static_cast<uint32_t>(fmt_b[11]) << 24);
				f.seekg(static_cast<std::streamoff>(padded - 12), std::ios::cur);
			} else if (std::strncmp(reinterpret_cast<char*>(ch), "data", 4) == 0) {
				data_size = static_cast<uint32_t>(csz);
				f.seekg(static_cast<std::streamoff>(padded), std::ios::cur);
			} else {
				f.seekg(static_cast<std::streamoff>(padded), std::ios::cur);
			}
			if (byte_rate > 0 && data_size > 0) break;
		}
		if (byte_rate > 0 && data_size > 0) {
			uint32_t sec = data_size / byte_rate;
			std::ostringstream oss;
			oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
			return oss.str();
		}
	}

	if (std::memcmp(header + 4, "ftyp", 4) == 0 && path.find("/gvfs/") == std::string::npos) {
		auto be32 = [](const unsigned char* q) { return (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) | q[3]; };
		uint64_t fsz_u = static_cast<uint64_t>(file_size), pos = 0;
		for (int bn = 0; bn < 64 && pos + 8 <= fsz_u; ++bn) {
			f.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
			unsigned char bh[8]; if (!f.read(reinterpret_cast<char*>(bh), 8)) break;
			uint64_t bsz = be32(bh);
			if (bsz == 1 && pos + 16 <= fsz_u) { unsigned char e8[8]; f.read(reinterpret_cast<char*>(e8), 8); bsz = (uint64_t(be32(e8)) << 32) | be32(e8 + 4); }
			if (bsz < 8 || pos + bsz > fsz_u) break;
			if (std::memcmp(bh + 4, "moov", 4) == 0 && bsz <= (4ULL << 20)) {
				std::vector<unsigned char> mv(static_cast<size_t>(bsz - 8));
				f.seekg(static_cast<std::streamoff>(pos + 8), std::ios::beg);
				f.read(reinterpret_cast<char*>(mv.data()), mv.size());
				for (size_t i = 0; i + 8 <= mv.size(); ) {
					uint32_t csz = be32(&mv[i]); if (csz < 8 || i + csz > mv.size()) break;
					if (std::memcmp(&mv[i + 4], "mvhd", 4) == 0 && csz >= 28) {
						uint8_t v = mv[i + 8];
						uint32_t ts = (v == 1 && csz >= 40) ? be32(&mv[i + 28]) : be32(&mv[i + 20]);
						uint64_t du = (v == 1 && csz >= 40) ? ((uint64_t(be32(&mv[i + 32])) << 32) | be32(&mv[i + 36])) : be32(&mv[i + 24]);
						if (ts > 0 && du > 0) {
							uint64_t sec = du / ts;
							std::ostringstream oss;
							if (sec >= 3600) oss << (sec / 3600) << ":" << std::setw(2) << std::setfill('0') << ((sec % 3600) / 60) << ":" << std::setw(2) << (sec % 60);
							else oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
							return oss.str();
						}
					}
					i += csz;
				}
				break;
			}
			pos += bsz;
		}
		return "";
	}

	if (std::strncmp(header, "OggS", 4) == 0) {
		uint32_t sr = 0;
		f.seekg(0, std::ios::beg);
		unsigned char obuf[512];
		f.read(reinterpret_cast<char*>(obuf), sizeof(obuf));
		std::streamsize on = f.gcount();
		for (std::streamsize i = 28; i + 16 <= on; ++i) {
			if (std::memcmp(obuf + i, "OpusHead", 8) == 0) { sr = 48000; break; }
			if (std::memcmp(obuf + i, "\x01vorbis", 7) == 0) {
				sr = static_cast<uint32_t>(obuf[i+12]) | (static_cast<uint32_t>(obuf[i+13]) << 8) |
				     (static_cast<uint32_t>(obuf[i+14]) << 16) | (static_cast<uint32_t>(obuf[i+15]) << 24);
				break;
			}
		}
		if (sr > 0) {
			std::streamoff tail_sz = std::min<std::streamoff>(file_size, 65536);
			f.clear();
			f.seekg(file_size - tail_sz, std::ios::beg);
			std::vector<unsigned char> tbuf(static_cast<size_t>(tail_sz));
			f.read(reinterpret_cast<char*>(tbuf.data()), tail_sz);
			std::streamsize tn = f.gcount();
			for (std::streamsize i = tn - 14; i >= 0; --i) {
				if (tbuf[i] == 'O' && tbuf[i+1] == 'g' && tbuf[i+2] == 'g' && tbuf[i+3] == 'S' && tbuf[i+4] == 0) {
					uint64_t gran = 0;
					for (int b = 0; b < 8; ++b) gran |= (static_cast<uint64_t>(tbuf[i + 6 + b]) << (b * 8));
					if (gran > 0 && gran != ~0ULL) {
						uint64_t sec = gran / sr;
						std::ostringstream oss;
						if (sec >= 3600) oss << (sec / 3600) << ":" << std::setw(2) << std::setfill('0') << ((sec % 3600) / 60) << ":" << std::setw(2) << (sec % 60);
						else oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
						return oss.str();
					}
				}
			}
		}
		return "";
	}

	std::streamoff mp3_offset = 0;
	const auto* uh0 = reinterpret_cast<const unsigned char*>(header);
	if (std::strncmp(header, "ID3", 3) == 0) {
		uint32_t tag_sz = ((static_cast<uint32_t>(uh0[6]) & 0x7F) << 21) |
		                  ((static_cast<uint32_t>(uh0[7]) & 0x7F) << 14) |
		                  ((static_cast<uint32_t>(uh0[8]) & 0x7F) << 7) |
		                  (static_cast<uint32_t>(uh0[9]) & 0x7F);
		mp3_offset = static_cast<std::streamoff>(10 + tag_sz + ((uh0[5] & 0x10) ? 10 : 0));
	}
	if (mp3_offset >= file_size) return "";
	f.seekg(mp3_offset, std::ios::beg);
	std::vector<unsigned char> buf(32768);
	f.read(reinterpret_cast<char*>(buf.data()), buf.size());
	std::streamsize read_bytes = f.gcount();
	std::streamoff audio_bytes = file_size - mp3_offset;

	const int br_v1_l3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
	const int br_v2_l3[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
	const int sr_tbl[4][4] = {{11025, 12000, 8000, 0}, {0, 0, 0, 0}, {22050, 24000, 16000, 0}, {44100, 48000, 32000, 0}};
	for (std::streamsize i = 0; i + 4 < read_bytes; ++i) {
		if (buf[i] == 0xFF && (buf[i + 1] & 0xE0) == 0xE0) {
			int ver = (buf[i + 1] >> 3) & 0x03;
			int layer = (buf[i + 1] >> 1) & 0x03;
			int br_idx = (buf[i + 2] >> 4) & 0x0F;
			int sr_idx = (buf[i + 2] >> 2) & 0x03;
			int sr = sr_tbl[ver][sr_idx];
			if (ver != 1 && layer == 1 && br_idx > 0 && br_idx < 15 && sr > 0) {
				int spf = (ver == 3) ? 1152 : 576;
				int chan_mode = (buf[i + 3] >> 6) & 0x03;
				std::streamsize xing_off = i + 4 + ((ver == 3) ? (chan_mode == 3 ? 17 : 32) : (chan_mode == 3 ? 9 : 17));
				int sec = -1;
				if (xing_off + 12 <= read_bytes &&
				    (std::memcmp(&buf[xing_off], "Xing", 4) == 0 || std::memcmp(&buf[xing_off], "Info", 4) == 0) &&
				    (buf[xing_off + 7] & 0x01)) {
					uint32_t frames = (uint32_t(buf[xing_off + 8]) << 24) | (uint32_t(buf[xing_off + 9]) << 16) |
					                  (uint32_t(buf[xing_off + 10]) << 8) | buf[xing_off + 11];
					if (frames > 0) sec = static_cast<int>((uint64_t(frames) * spf) / sr);
				} else if (i + 36 + 18 <= read_bytes && std::memcmp(&buf[i + 36], "VBRI", 4) == 0) {
					uint32_t frames = (uint32_t(buf[i + 50]) << 24) | (uint32_t(buf[i + 51]) << 16) |
					                  (uint32_t(buf[i + 52]) << 8) | buf[i + 53];
					if (frames > 0) sec = static_cast<int>((uint64_t(frames) * spf) / sr);
				}
				if (sec < 0) {
					int kbps = (ver == 3) ? br_v1_l3[br_idx] : br_v2_l3[br_idx];
					sec = static_cast<int>((audio_bytes * 8) / (kbps * 1000));
				}
				std::ostringstream oss;
				if (sec >= 3600) oss << (sec / 3600) << ":" << std::setw(2) << std::setfill('0') << ((sec % 3600) / 60) << ":" << std::setw(2) << (sec % 60);
				else oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
				return oss.str();
			}
		}
	}
	return "";
}
inline std::string fmt_mmss(uint64_t sec) {
	std::ostringstream oss;
	if (sec >= 3600) oss << (sec / 3600) << ":" << std::setw(2) << std::setfill('0') << ((sec % 3600) / 60) << ":" << std::setw(2) << (sec % 60);
	else oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
	return oss.str();
}

inline std::string get_audio_tags_and_info(const std::string& path) {
	std::ifstream f(path, std::ios::binary | std::ios::ate);
	if (!f) return "";
	std::streamsize fsz = f.tellg();
	if (fsz < 16) return "";
	f.seekg(0);
	unsigned char h[16] = {0};
	f.read(reinterpret_cast<char*>(h), 16);
	std::string title, artist, album, dur = get_audio_duration(path);
	auto trim_z = [](std::string s) {
		while (!s.empty() && (s.back() == '\0' || s.back() == ' ')) s.pop_back();
		return s;
	};
	if (std::memcmp(h, "fLaC", 4) == 0) {
		f.seekg(4);
		bool last = false;
		while (f && !last) {
			unsigned char bh[4];
			if (!f.read(reinterpret_cast<char*>(bh), 4)) break;
			last = (bh[0] & 0x80) != 0;
			uint8_t btype = bh[0] & 0x7F;
			uint32_t blen = (uint32_t(bh[1]) << 16) | (uint32_t(bh[2]) << 8) | bh[3];
			if (blen > 1048576) break;
			if (btype == 0 && blen >= 18) {
				unsigned char si[18]; f.read(reinterpret_cast<char*>(si), 18);
				uint32_t sr = (uint32_t(si[10]) << 12) | (uint32_t(si[11]) << 4) | (si[12] >> 4);
				uint64_t ts = (uint64_t(si[13] & 0x0F) << 32) | (uint64_t(si[14]) << 24) | (uint64_t(si[15]) << 16) | (uint64_t(si[16]) << 8) | si[17];
				if (sr > 0 && ts > 0) dur = fmt_mmss(ts / sr);
				f.seekg(blen - 18, std::ios::cur);
			} else if (btype == 4 && blen >= 8) {
				std::vector<char> vc(blen); f.read(vc.data(), blen);
				auto r32l = [&](size_t o) { return uint32_t(uint8_t(vc[o])) | (uint32_t(uint8_t(vc[o+1]))<<8) | (uint32_t(uint8_t(vc[o+2]))<<16) | (uint32_t(uint8_t(vc[o+3]))<<24); };
				size_t p = 4 + r32l(0);
				if (p + 4 <= blen) {
					uint32_t cnt = r32l(p); p += 4;
					for (uint32_t i = 0; i < cnt && p + 4 <= blen; ++i) {
						uint32_t cl = r32l(p); p += 4;
						if (p + cl > blen) break;
						std::string kv(vc.data() + p, cl); p += cl;
						if (kv.rfind("TITLE=", 0) == 0 || kv.rfind("title=", 0) == 0) title = trim_z(kv.substr(6));
						else if (kv.rfind("ARTIST=", 0) == 0 || kv.rfind("artist=", 0) == 0) artist = trim_z(kv.substr(7));
						else if (kv.rfind("ALBUM=", 0) == 0 || kv.rfind("album=", 0) == 0) album = trim_z(kv.substr(6));
					}
				}
			} else f.seekg(blen, std::ios::cur);
		}
	} else if (std::memcmp(h, "ID3", 3) == 0 && (h[3] == 3 || h[3] == 4)) {
		uint32_t tsz = ((h[6]&0x7F)<<21)|((h[7]&0x7F)<<14)|((h[8]&0x7F)<<7)|(h[9]&0x7F);
		size_t lim = std::min<size_t>(tsz, 65536);
		std::vector<unsigned char> tb(lim); f.seekg(10); f.read(reinterpret_cast<char*>(tb.data()), lim);
		for (size_t p = 0; p + 10 <= lim; ) {
			if (tb[p] == 0) break;
			std::string fid(reinterpret_cast<char*>(&tb[p]), 4);
			uint32_t fsz2 = (h[3] == 4) ? (((tb[p+4]&0x7F)<<21)|((tb[p+5]&0x7F)<<14)|((tb[p+6]&0x7F)<<7)|(tb[p+7]&0x7F))
			                            : ((uint32_t(tb[p+4])<<24)|(uint32_t(tb[p+5])<<16)|(uint32_t(tb[p+6])<<8)|tb[p+7]);
			p += 10;
			if (fsz2 == 0 || p + fsz2 > lim) break;
			if ((fid == "TIT2" || fid == "TPE1" || fid == "TALB") && fsz2 > 1 && (tb[p] == 0 || tb[p] == 3)) {
				std::string v = trim_z(std::string(reinterpret_cast<char*>(&tb[p+1]), fsz2 - 1));
				if (fid == "TIT2") title = v; else if (fid == "TPE1") artist = v; else album = v;
			}
			p += fsz2;
		}
	}
	std::ostringstream out;
	if (!dur.empty()) out << "Length: " << dur;
	if (!title.empty()) out << (out.tellp() > 0 ? "\n" : "") << "Title: " << title;
	if (!artist.empty()) out << (out.tellp() > 0 ? "\n" : "") << "Artist: " << artist;
	if (!album.empty()) out << (out.tellp() > 0 ? "\n" : "") << "Album: " << album;
	return out.str();
}

inline std::string get_video_info(const std::string& path) {
	std::ifstream f(path, std::ios::binary | std::ios::ate);
	if (!f) return "";
	uint64_t fsz = static_cast<uint64_t>(f.tellg());
	if (fsz < 32) return "";
	f.seekg(0);
	unsigned char h[12]{};
	f.read(reinterpret_cast<char*>(h), 12);
	if (f.gcount() < 12) return "";
	auto be32 = [](const unsigned char* p) { return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3]; };
	auto le32 = [](const unsigned char* p) { return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24); };
	uint32_t vw = 0, vh = 0;
	std::string dur;
	if (std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "AVI ", 4) == 0) {
		unsigned char b[64]; f.seekg(12); f.read(reinterpret_cast<char*>(b), 64);
		if (f.gcount() >= 56 && std::memcmp(b + 12, "avih", 4) == 0) {
			uint32_t us_pf = le32(b + 20), frames = le32(b + 36);
			vw = le32(b + 52); vh = le32(b + 56);
			if (us_pf > 0 && frames > 0) dur = fmt_mmss((uint64_t(us_pf) * frames) / 1000000ULL);
		}
	} else if (std::memcmp(h + 4, "ftyp", 4) == 0 && path.find("/gvfs/") == std::string::npos) {
		uint64_t pos = 0;
		for (int box_n = 0; box_n < 64 && pos + 8 <= fsz; ++box_n) {
			f.seekg(pos); unsigned char bh[8]; if (!f.read(reinterpret_cast<char*>(bh), 8)) break;
			uint64_t bsz = be32(bh);
			if (bsz == 1 && pos + 16 <= fsz) { unsigned char ext8[8]; f.read(reinterpret_cast<char*>(ext8), 8); bsz = (uint64_t(be32(ext8))<<32)|be32(ext8+4); }
			if (bsz < 8 || pos + bsz > fsz) break;
			if (std::memcmp(bh + 4, "moov", 4) == 0 && bsz <= (2ULL << 20)) {
				std::vector<unsigned char> mv(bsz - 8); f.seekg(pos + 8); f.read(reinterpret_cast<char*>(mv.data()), mv.size());
				for (size_t i = 0; i + 8 <= mv.size(); ) {
					uint32_t csz = be32(&mv[i]); if (csz < 8 || i + csz > mv.size()) break;
					if (std::memcmp(&mv[i+4], "mvhd", 4) == 0 && csz >= 28) {
						uint8_t v = mv[i+8];
						uint32_t ts = (v == 1 && csz >= 40) ? be32(&mv[i+28]) : be32(&mv[i+20]);
						uint64_t du = (v == 1 && csz >= 40) ? ((uint64_t(be32(&mv[i+32]))<<32)|be32(&mv[i+36])) : be32(&mv[i+24]);
						if (ts > 0 && du > 0) dur = fmt_mmss(du / ts);
					} else if (std::memcmp(&mv[i+4], "trak", 4) == 0) {
						for (size_t j = i + 8; j + 8 <= i + csz; ) {
							uint32_t tsz = be32(&mv[j]); if (tsz < 8 || j + tsz > i + csz) break;
							if (std::memcmp(&mv[j+4], "tkhd", 4) == 0 && tsz >= 84) {
								uint8_t v = mv[j+8]; size_t wo = (v == 1) ? (j + 92) : (j + 80);
								if (wo + 8 <= j + tsz) {
									uint32_t w = be32(&mv[wo]) >> 16, ht = be32(&mv[wo+4]) >> 16;
									if (w > 0 && ht > 0) { vw = w; vh = ht; }
								}
							}
							j += tsz;
						}
					}
					i += csz;
				}
				break;
			}
			pos += bsz;
		}
	}
	std::ostringstream out;
	if (vw > 0 && vh > 0) out << "Resolution: " << vw << "x" << vh;
	if (!dur.empty()) out << (out.tellp() > 0 ? "\n" : "") << "Length: " << dur;
	return out.str();
}

inline std::string get_jpeg_exif_info(const std::string& path) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return "";
	unsigned char soi[2];
	if (!f.read(reinterpret_cast<char*>(soi), 2) || soi[0] != 0xFF || soi[1] != 0xD8) return "";
	for (int m = 0; f && m < 64; ++m) {
		unsigned char b = 0;
		do { f.read(reinterpret_cast<char*>(&b), 1); } while (f && b != 0xFF);
		do { f.read(reinterpret_cast<char*>(&b), 1); } while (f && b == 0xFF);
		if (!f || b == 0xD9 || b == 0xDA) break;
		unsigned char lb[2]; if (!f.read(reinterpret_cast<char*>(lb), 2)) break;
		uint16_t len = (uint16_t(lb[0]) << 8) | lb[1];
		if (len <= 2) break;
		if (b == 0xE1 && len > 16) {
			std::vector<unsigned char> ex(len - 2);
			if (!f.read(reinterpret_cast<char*>(ex.data()), ex.size())) break;
			if (ex.size() < 14 || std::memcmp(ex.data(), "Exif\0\0", 6) != 0) continue;
			const unsigned char* tiff = ex.data() + 6;
			size_t tlen = ex.size() - 6;
			bool le = (tiff[0] == 'I' && tiff[1] == 'I');
			if (!le && !(tiff[0] == 'M' && tiff[1] == 'M')) return "";
			auto r16 = [&](size_t o) -> uint16_t { return le ? (uint16_t(tiff[o])|(uint16_t(tiff[o+1])<<8)) : ((uint16_t(tiff[o])<<8)|tiff[o+1]); };
			auto r32 = [&](size_t o) -> uint32_t { return le ? (uint32_t(tiff[o])|(uint32_t(tiff[o+1])<<8)|(uint32_t(tiff[o+2])<<16)|(uint32_t(tiff[o+3])<<24))
			                                                 : ((uint32_t(tiff[o])<<24)|(uint32_t(tiff[o+1])<<16)|(uint32_t(tiff[o+2])<<8)|tiff[o+3]); };
			std::string make, model, date_taken;
			uint32_t iso = 0, exif_off = 0;
			auto read_str = [&](uint32_t cnt, uint32_t voff) -> std::string {
				size_t off = (cnt <= 4) ? voff : r32(voff);
				if (off >= tlen) return "";
				size_t n = std::min<size_t>(cnt, tlen - off);
				std::string s(reinterpret_cast<const char*>(tiff + off), n);
				while (!s.empty() && (s.back() == '\0' || s.back() == ' ')) s.pop_back();
				return s;
			};
			auto parse_ifd = [&](uint32_t off) {
				if (off + 2 > tlen) return;
				uint16_t n = r16(off);
				for (uint16_t i = 0; i < n; ++i) {
					size_t eo = off + 2 + size_t(i) * 12;
					if (eo + 12 > tlen) break;
					uint16_t tag = r16(eo), typ = r16(eo + 2);
					uint32_t cnt = r32(eo + 4);
					if (tag == 0x010F && typ == 2) make = read_str(cnt, eo + 8);
					else if (tag == 0x0110 && typ == 2) model = read_str(cnt, eo + 8);
					else if (tag == 0x9003 && typ == 2) date_taken = read_str(cnt, eo + 8);
					else if (tag == 0x8827 && typ == 3) iso = r16(eo + 8);
					else if (tag == 0x8769 && typ == 4) exif_off = r32(eo + 8);
				}
			};
			parse_ifd(r32(4));
			if (exif_off > 0) parse_ifd(exif_off);
			std::ostringstream out;
			if (!model.empty()) {
				std::string cam = (!make.empty() && model.find(make) == std::string::npos) ? (make + " " + model) : model;
				out << "Camera: " << cam;
			}
			if (!date_taken.empty()) out << (out.tellp() > 0 ? "\n" : "") << "Taken: " << date_taken;
			if (iso > 0) out << (out.tellp() > 0 ? "\n" : "") << "ISO: " << iso;
			return out.str();
		}
		f.seekg(len - 2, std::ios::cur);
	}
	return "";
}

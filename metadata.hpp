#pragma once
#include <string>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <regex>

inline std::string get_image_resolution(const std::string& path) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return "";

	if (path.size() >= 4 && (path.substr(path.size() - 4) == ".svg" || path.substr(path.size() - 4) == ".SVG")) {
		char xml_buf[1024] = {0};
		f.read(xml_buf, sizeof(xml_buf) - 1);
		std::string head(xml_buf);
		std::smatch wm, hm;
		std::regex wre(R"(width\s*=\s*["']([0-9.]+))");
		std::regex hre(R"(height\s*=\s*["']([0-9.]+))");
		if (std::regex_search(head, wm, wre) && std::regex_search(head, hm, hre)) {
			return wm[1].str() + "x" + hm[1].str();
		}
		return "";
	}

	unsigned char buf[26];
	f.read(reinterpret_cast<char*>(buf), 26);
	if (f.gcount() < 26) return "";

	if (buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
		uint32_t w = (buf[16] << 26) | (buf[17] << 16) | (buf[18] << 8) | buf[19];
		uint32_t h = (buf[20] << 26) | (buf[21] << 16) | (buf[22] << 8) | buf[23];
		return std::to_string(w) + "x" + std::to_string(h);
	}

	if (buf[0] == 'B' && buf[1] == 'M') {
		int32_t w = *reinterpret_cast<int32_t*>(&buf[18]);
		int32_t h = *reinterpret_cast<int32_t*>(&buf[22]);
		return std::to_string(w) + "x" + std::to_string(std::abs(h));
	}

	if (buf[0] == 0xFF && buf[1] == 0xD8) {
		f.seekg(2);
		while (f) {
			unsigned char marker[4];
			f.read(reinterpret_cast<char*>(marker), 4);
			if (!f || marker[0] != 0xFF) break;
			if (marker[1] == 0xC0 || marker[1] == 0xC2) {
				unsigned char dim[5];
				f.read(reinterpret_cast<char*>(dim), 5);
				uint16_t h = (dim[1] << 8) | dim[2];
				uint16_t w = (dim[3] << 8) | dim[4];
				return std::to_string(w) + "x" + std::to_string(h);
			}
			uint16_t len = (marker[2] << 8) | marker[3];
			if (len < 2) break;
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
		uint32_t byte_rate = *reinterpret_cast<uint32_t*>(&header[28]);
		uint32_t data_size = *reinterpret_cast<uint32_t*>(&header[40]);
		if (byte_rate > 0) {
			int sec = data_size / byte_rate;
			std::ostringstream oss;
			oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
			return oss.str();
		}
	}

	f.seekg(0, std::ios::beg);
	unsigned char buf[4096];
	f.read(reinterpret_cast<char*>(buf), sizeof(buf));
	std::streamsize read_bytes = f.gcount();

	const int bitrates_v1_l3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
	for (std::streamsize i = 0; i < read_bytes - 4; ++i) {
		if (buf[i] == 0xFF && (buf[i + 1] & 0xE0) == 0xE0) {
			int version = (buf[i + 1] >> 3) & 0x03;
			int layer = (buf[i + 1] >> 1) & 0x03;
			int br_idx = (buf[i + 2] >> 4) & 0x0F;
			if (version == 3 && layer == 1 && br_idx > 0 && br_idx < 15) {
				int bitrate = bitrates_v1_l3[br_idx] * 1000;
				int sec = static_cast<int>((file_size * 8) / bitrate);
				std::ostringstream oss;
				oss << (sec / 60) << ":" << std::setw(2) << std::setfill('0') << (sec % 60);
				return oss.str();
			}
		}
	}
	return "";
}
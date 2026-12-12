#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>
#include "metadata.hpp"
#include "file_transfer.hpp"
#include <cstdlib>
#include "uca_and_plugins_ui.hpp"
#include "xfce_integration.hpp"

int main() {
	assert(UcaManager::match_patterns("photo.JPG", "*.png;*.jpg"));
	assert(!UcaManager::match_patterns("notes.txt", "*.png;*.jpg"));

	namespace fs = std::filesystem;
	fs::path tmp = fs::temp_directory_path() / "thunar_cpp_unit_test";
	std::error_code ec;
	fs::remove_all(tmp, ec);
	fs::create_directories(tmp, ec);

	{ std::ofstream(tmp / "report.txt") << "a"; }
	fs::path renamed = make_unique_renamed_path(tmp / "report.txt");
	assert(renamed.filename() == "report (2).txt");

	fs::path png = tmp / "one.png";
	{
		std::ofstream f(png, std::ios::binary);
		const unsigned char bytes[] = {
			0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
			0, 0, 0, 13, 'I', 'H', 'D', 'R',
			0, 0, 0x02, 0x80,
			0, 0, 0x01, 0xE0,
			8, 2
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(png.string()) == "640x480");

	// JPEG with APP0 segment + repeated 0xFF fill bytes before SOF0 (1280x720)
	fs::path jpg = tmp / "padded.jpg";
	{
		std::ofstream f(jpg, std::ios::binary);
		const unsigned char bytes[] = {
			0xFF, 0xD8,
			0xFF, 0xE0, 0x00, 0x04, 0x00, 0x00,
			0xFF, 0xFF, 0xFF, 0xC0,
			0x00, 0x0B,
			0x08,
			0x02, 0xD0, // height = 720
			0x05, 0x00, // width = 1280
			0x01, 0x01, 0x11, 0x00,
			0x00, 0x00, 0x00
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(jpg.string()) == "1280x720");

	// Progressive JPEG (SOF2 = 0xC2) after standalone RST0 marker (0xD0, no length)
	fs::path jpg_prog = tmp / "prog.jpg";
	{
		std::ofstream f(jpg_prog, std::ios::binary);
		const unsigned char bytes[] = {
			0xFF, 0xD8,
			0xFF, 0xD0,
			0xFF, 0xC2,
			0x00, 0x0B,
			0x08,
			0x01, 0xE0, // height = 480
			0x03, 0x20, // width = 800
			0x01, 0x01, 0x11, 0x00,
			0, 0, 0, 0, 0, 0, 0, 0, 0
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(jpg_prog.string()) == "800x480");

	// Top-down BMP with negative height (-240 = 0xFFFFFF10) -> 320x240
	fs::path bmp = tmp / "topdown.bmp";
	{
		std::ofstream f(bmp, std::ios::binary);
		const unsigned char bytes[] = {
			'B', 'M',
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			40, 0, 0, 0,
			0x40, 0x01, 0x00, 0x00, // width = 320
			0x10, 0xFF, 0xFF, 0xFF  // height = -240
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(bmp.string()) == "320x240");

	// WAV with odd-sized JUNK chunk (3 bytes + 1 pad byte), byte_rate = 1000, data = 75000 -> 1:15
	fs::path wav = tmp / "aligned.wav";
	{
		std::ofstream f(wav, std::ios::binary);
		const unsigned char bytes[] = {
			'R', 'I', 'F', 'F',
			48, 0, 0, 0,
			'W', 'A', 'V', 'E',
			'J', 'U', 'N', 'K',
			3, 0, 0, 0,
			'x', 'y', 'z', 0, // 3-byte chunk + 1 alignment pad byte
			'f', 'm', 't', ' ',
			16, 0, 0, 0,
			1, 0,             // PCM
			1, 0,             // channels
			0xE8, 0x03, 0, 0, // sample_rate = 1000
			0xE8, 0x03, 0, 0, // byte_rate = 1000
			1, 0,             // block_align
			8, 0,             // bits_per_sample
			'd', 'a', 't', 'a',
			0xF8, 0x24, 0x01, 0x00 // data_size = 75000 -> 75s = 1:15
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_audio_duration(wav.string()) == "1:15");

	// MP3 with 256-byte synchsafe ID3v2 tag (0x00 0x00 0x02 0x00) + MPEG1 Layer3 + Xing (65s)
	fs::path mp3 = tmp / "tagged.mp3";
	{
		std::vector<unsigned char> buf(10 + 256 + 64, 0);
		buf[0] = 'I'; buf[1] = 'D'; buf[2] = '3';
		buf[3] = 0x03; buf[4] = 0x00;
		buf[6] = 0x00; buf[7] = 0x00; buf[8] = 0x02; buf[9] = 0x00;

		size_t off = 10 + 256;
		buf[off + 0] = 0xFF;
		buf[off + 1] = 0xFB;
		buf[off + 2] = 0x90;
		buf[off + 3] = 0x00;

		size_t xing = off + 4 + 32;
		buf[xing + 0] = 'X'; buf[xing + 1] = 'i'; buf[xing + 2] = 'n'; buf[xing + 3] = 'g';
		buf[xing + 7] = 0x01;
		buf[xing + 8] = 0x00;
		buf[xing + 9] = 0x00;
		buf[xing + 10] = 0x09;
		buf[xing + 11] = 0xB9;

		std::ofstream f(mp3, std::ios::binary);
		f.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
	}
	assert(get_audio_duration(mp3.string()) == "1:05");

	// Edge case: BMP with height = INT32_MIN (0x80000000) must return empty string
	fs::path bmp_min = tmp / "int32min.bmp";
	{
		std::ofstream f(bmp_min, std::ios::binary);
		const unsigned char bytes[] = {
			'B', 'M',
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			40, 0, 0, 0,
			0x40, 0x01, 0x00, 0x00, // width = 320
			0x00, 0x00, 0x00, 0x80  // height = INT32_MIN
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(bmp_min.string()).empty());

	// Edge case: truncated JPEG SOF0 payload must return empty string
	fs::path jpg_trunc = tmp / "trunc.jpg";
	{
		std::ofstream f(jpg_trunc, std::ios::binary);
		const unsigned char bytes[] = {
			0xFF, 0xD8,
			0xFF, 0xE0, 0x00, 0x16,
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			0xFF, 0xC0, 0x00, 0x05, 0x08, 0x01
		};
		f.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}
	assert(get_image_resolution(jpg_trunc.string()).empty());

	// Edge case: SVG ignores stroke-width and reads root width/height
	fs::path svg = tmp / "icon.svg";
	{
		std::ofstream f(svg);
		f << "<svg stroke-width=\"99\" width=\"256\" height=\"128\"></svg>";
	}
	assert(get_image_resolution(svg.string()) == "256x128");

	// settings.ini round-trip under isolated XDG_CONFIG_HOME
	fs::path cfg_home = tmp / "xdg_cfg";
	setenv("XDG_CONFIG_HOME", cfg_home.c_str(), 1);
	ThunarConfig::write_ini_value("/last-show-hidden", "true");
	ThunarConfig::write_ini_value("/misc-dir-cache-max", "17");
	ThunarConfig::write_ini_value("/last-view", "ThunarDetailsView");
	auto ini_map = ThunarConfig::read_ini_map();
	assert(ini_map["/last-show-hidden"] == "true");
	assert(ini_map["/misc-dir-cache-max"] == "17");
	assert(ini_map["/last-view"] == "ThunarDetailsView");
	unsetenv("XDG_CONFIG_HOME");

	fs::remove_all(tmp, ec);
	std::puts("unit tests passed");
	return 0;
}

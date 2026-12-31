#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <filesystem>
#include "xfce_integration.hpp"


namespace i18n {

inline constexpr const char* kLangVersion = THUNAR_CPP_VERSION;

inline std::unordered_map<std::string, std::string>& map_ref() {
	static std::unordered_map<std::string, std::string> m;
	return m;
}
inline std::string& pending_osd_ref() { static std::string s; return s; }
inline std::string& layout_mode_ref() { static std::string s = "ltr"; return s; }
inline bool& is_rtl_ref() { static bool r = false; return r; }
inline bool& safe_mode_ref() { static bool sm = false; return sm; }

inline bool has_rtl_script(const std::string& s) {
	for (size_t i = 0; i + 1 < s.size(); ++i) {
		unsigned char c0 = static_cast<unsigned char>(s[i]);
		unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
		if (c0 >= 0xD6 && c0 <= 0xDF) return true; // Hebrew & Arabic UTF-8 blocks (U+0590..U+07FF)
		if (c0 == 0xE0 && c1 >= 0xA0 && c1 <= 0xA3) return true; // Arabic Extended (U+0800..U+08FF)
		if (c0 == 0xEF && c1 >= 0xAC && c1 <= 0xBF) return true; // Arabic/Hebrew Presentation Forms
	}
	return false;
}

inline std::string escape_val(const std::string& s) {
	std::string out; out.reserve(s.size());
	for (char c : s) {
		if (c == '\n') out += "\\n";
		else if (c == '=') out += "\\=";
		else if (c == '\r') continue;
		else out += c;
	}
	return out;
}

inline std::string unescape_val(const std::string& s) {
	std::string out; out.reserve(s.size());
	for (size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '\\' && i + 1 < s.size()) {
			if (s[i + 1] == 'n') { out += '\n'; ++i; continue; }
			if (s[i + 1] == '=') { out += '='; ++i; continue; }
		}
		out += s[i];
	}
	return out;
}

inline size_t find_unescaped_eq(const std::string& s) {
	for (size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '\\') { ++i; continue; }
		if (s[i] == '=') return i;
	}
	return std::string::npos;
}

inline const std::vector<std::string>& default_keys();

inline fs::path lang_ini_path() {
	return ThunarConfig::get_ini_path().parent_path() / "lang.ini";
}

inline void init() {
	auto& dict = map_ref();
	dict.clear();
	const auto& defs = default_keys();
	if (safe_mode_ref()) {
		for (const auto& k : defs) dict[k] = k;
		return;
	}
	fs::path p = lang_ini_path();
	std::error_code ec;

	fs::create_directories(p.parent_path(), ec);
	if (!fs::is_regular_file(p, ec)) {
		std::ostringstream out;
		out << "# version=" << kLangVersion << " keys=" << defs.size() << " layout=ltr\n";
		for (const auto& k : defs) {
			std::string ek = escape_val(k);
			out << ek << "=" << ek << "\n";
			dict[k] = k;
		}
		atomic_write_file(p, out.str());
		return;
	}

	std::ifstream in(p);
	std::string first_line, line, file_ver;
	size_t file_keys_hdr = 0;
	std::vector<std::string> raw_lines;
	std::unordered_set<std::string> seen_keys;

	if (std::getline(in, first_line)) {
		while (!first_line.empty() && (first_line.back() == '\r' || first_line.back() == '\n')) first_line.pop_back();
		if (first_line.rfind("# version=", 0) == 0) {
			size_t sp = first_line.find(' ', 10);
			file_ver = (sp == std::string::npos) ? first_line.substr(10) : first_line.substr(10, sp - 10);
			if (size_t kp = first_line.find("keys="); kp != std::string::npos)
				file_keys_hdr = static_cast<size_t>(std::strtoull(first_line.c_str() + kp + 5, nullptr, 10));
			if (size_t lp = first_line.find("layout="); lp != std::string::npos) {
				std::string lm = first_line.substr(lp + 7);
				if (size_t sp2 = lm.find(' '); sp2 != std::string::npos) lm.resize(sp2);
				if (lm == "ltr" || lm == "rtl" || lm == "auto") layout_mode_ref() = lm;
			}
		} else {
			raw_lines.push_back(first_line);
		}
	}
	while (std::getline(in, line)) {
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
		raw_lines.push_back(line);
	}
	std::vector<std::string> clean_lines;
	clean_lines.reserve(raw_lines.size());
	for (const auto& ln : raw_lines) {
		if (ln.empty() || ln[0] == '#' || ln[0] == ';') {
			clean_lines.push_back(ln);
			continue;
		}
		size_t eq = find_unescaped_eq(ln);
		if (eq == std::string::npos || eq == 0) continue;
		std::string k = unescape_val(ln.substr(0, eq));
		std::string v = unescape_val(ln.substr(eq + 1));
		if (k == "Single-click to open files and folders (unchecked ") continue;
		if (!seen_keys.insert(k).second) continue;
		dict[k] = v.empty() ? k : v;
		clean_lines.push_back(escape_val(k) + "=" + escape_val(dict[k]));
	}

	std::vector<std::string> missing;
	for (const auto& k : defs) if (!seen_keys.count(k)) missing.push_back(k);

	if (file_ver != kLangVersion || file_keys_hdr != defs.size() || !missing.empty() || clean_lines.size() != raw_lines.size()) {
		std::string bak_tag = file_ver.empty() ? "old" : file_ver;
		fs::copy_file(p, p.string() + ".bak." + bak_tag, fs::copy_options::overwrite_existing, ec);
		std::ostringstream out;
		out << "# version=" << kLangVersion << " keys=" << defs.size() << " layout=" << layout_mode_ref() << "\n";
		for (const auto& ln : clean_lines) out << ln << "\n";
		if (!missing.empty()) {
			out << "\n# Added in v" << kLangVersion << "\n";
			for (const auto& mk : missing) {
				std::string em = escape_val(mk);
				out << em << "=" << em << "\n";
				dict[mk] = mk;
			}
			pending_osd_ref() = "Language file upgraded to v" + std::string(kLangVersion) + " (+" + std::to_string(missing.size()) + " new keys)";
		} else {
			pending_osd_ref() = "Language file upgraded to v" + std::string(kLangVersion);
		}
		atomic_write_file(p, out.str());
	}
	if (layout_mode_ref() == "rtl") is_rtl_ref() = true;
	else if (layout_mode_ref() == "auto") {
		bool found_rtl = false;
		for (const auto& kv : dict) if (has_rtl_script(kv.second)) { found_rtl = true; break; }
		is_rtl_ref() = found_rtl;
	} else is_rtl_ref() = false;
}

} // namespace i18n

inline const char* tr(const char* key) {
	if (!key || !*key) return "";
	auto& m = i18n::map_ref();
	auto it = m.find(key);
	return (it != m.end()) ? it->second.c_str() : key;
}

inline std::string tr_str(const std::string& key) {
	auto& m = i18n::map_ref();
	auto it = m.find(key);
	return (it != m.end()) ? it->second : key;
}

inline const std::vector<std::string>& i18n::default_keys() {
	static const std::vector<std::string> keys = {
		// File & Desktop Context Menus
		"Open", "Open in New Tab", "Open in New Window", "Open With", "Open With Other Application...",
		"Execute Program", "Extract Here", "Extract To...", "Compress...",
		"Create Folder...", "Create Empty File", "Create Document", "Create Link",
		"Cut", "Copy", "Copy Path", "Paste", "Send To",
		"Rename...", "Bulk Rename...", "Move to Trash", "Delete Permanently",
		"Restore", "Empty Trash", "Mount Volume", "Unmount Volume", "Eject Volume",
		"Folder Color", "Properties", "Select All", "Select by Pattern...", "Filter by Pattern...", "Clear Filter",
		// Desktop Menu & Desktop Properties
		"Arrange Desktop Icons", "Arrange by Name", "Arrange by Size", "Arrange by Date", "Arrange by Type",
		"Icon Alignment", "Align Left", "Align Top", "Align Right",
		"Refresh Desktop", "Desktop Properties...", "Open Terminal Here",
		"Desktop Properties", "Wallpaper & Icons", "Appearance & Themes", "Services",
		"Desktop Icons", "Computer", "User's Home", "Trash", "Mounted Volumes", "Unmounted Volumes",
		// Start Menu & Taskbar Panel
		"All Applications", "Places", "Settings", "Run...", "Lock Screen", "Log Out...",
		"Search applications...", "Home", "Desktop", "Downloads", "Documents", "Pictures", "Music", "Videos", "File System",
		"Power Saver", "Balanced (Normal)", "Game Mode (Performance)", "Night Light", "Brightness",
		"Show Battery Percentage", "Sleep", "Restart", "Shut Down", "Log Out",
		"Panel Preferences...", "Task Manager", "Show Desktop", "Close Window", "Close All Windows",
		"Minimize", "Maximize", "Restore Window", "Move to Workspace", "Always on Top",
		// File Manager Toolbar, Search, Tabs & Dialogs
		"Back", "Forward", "Up", "New Window", "Toggle Split View (F4)", "View Options", "Arrange Items",
		"Show Hidden Files (Ctrl+H)", "Search Files (Ctrl+F)", "Side & Preview Panes",
		"Icon View", "Details View", "Compact List View", "Zoom In", "Zoom Out", "Normal Size",
		"This Folder is Empty", "Trash is Empty", "No Matching Items", "No file selected",
		"Pin Tab", "Unpin Tab", "Close", "Close All", "Close All Except This",
		"General", "Permissions", "Checksums", "Cancel", "Save", "Apply", "Reset to Defaults",
		"Automount", "Disable Automount", "Hide Drive", "Show hidden drives", "Hide Hidden Drives",
		"Capture Selected Area (Region)",
		"Audio Mixer...", "Audio Mixer", "Playback", "Output Devices", "Input Devices",
		"Show CPU", "Show RAM", "Show Disk Activity", "Show Network Activity", "Show GPU", "Disk Activity Monitor...", "Network Activity Monitor...",
		// Bluetooth, Audio Mixer & Network
		"Audio Mixer (PulseAudio / PipeWire)", "Bluetooth Radio", "Enabling Bluetooth...", "Disabling Bluetooth...",
		"Live Network Activity Monitor (NetMon)", "Connect to Server...", "Network",
		// Equalizer & DSP Service
		"Equalizer & DSP", "Enable 10-Band Equalizer", "Preset:", "Reset (0 dB)", "Reset to JamesDSP",
		"DDC (.vdc):", "Convolver (.irs):", "Select file...", "Select DSP File",
		"STFT Denoiser (Background Noise Reduction)", "Mono Downmix (L+R)",
		"Enable Equalizer & DSP Service (10-Band EQ, DDC, Convolver, STFT Denoiser)",
		// Taskbar Hide Title, Spotlight Wallpaper Service & Solid/None Backgrounds (v1.0.48)
		"Hide window title (icon only)",
		"Solid Color", "None", "Spotlight (Change on Login)", "Next Wallpaper",
		"Enable Spotlight Wallpaper Service (Change Wallpaper on Login)",
		"Wallpaper Source:", "Local Backgrounds", "Bing Daily Wallpaper (Online)", "Bing + Local Mix",
		"Next Spotlight Wallpaper", "Previous Spotlight Wallpaper",
		"Enable Thunarx-3 Plugins Service (Load .so Extensions & Settings Tab)",
		"Double-click empty area to go to parent folder",
		"Single-click to open files and folders (unchecked for Double-click)",
		"Hide percentage when full",
		"Peek at desktop on hover",
		"Show Desktop (Right-click for Peek option)",
		"Peek at Desktop on mouse hover (Show Desktop edge strip)",
		"Logout...",
		"Remove Invalid Recent",
		"Clear Recent Apps"
	};
	return keys;
}

#pragma once
#include <string>
#include <vector>
#include "xfce_integration.hpp"

namespace task_manager_service {

inline std::string& mode_ref() { static std::string m = "auto"; return m; }
inline std::string& custom_cmd_ref() { static std::string c; return c; }

inline std::string auto_detect_command() {
	for (const char* bin : {"lxtask", "xfce4-taskmanager", "mate-system-monitor", "gnome-system-monitor", "plasma-systemmonitor", "ksysguard"}) {
		if (has_program_in_path(bin)) return bin;
	}
	return "(command -v xfce4-terminal >/dev/null 2>&1 && xfce4-terminal -T htop -e 'sh -c \"command -v htop >/dev/null 2>&1 && exec htop || exec top\"') || x-terminal-emulator -e top";
}

inline bool is_mode_installed(const std::string& m) {
	if (m == "auto" || m == "custom" || m == "htop") return true;
	if (m == "ksysmonitor") return has_program_in_path("plasma-systemmonitor") || has_program_in_path("ksysguard");
	return has_program_in_path(m.c_str());
}

inline std::string resolve_command(std::string* out_warning = nullptr) {
	const std::string& m = mode_ref();
	if (m == "custom") {
		std::string cmd = custom_cmd_ref();
		size_t a = cmd.find_first_not_of(" \t");
		if (a != std::string::npos) {
			cmd = cmd.substr(a);
			std::string bin = cmd.substr(0, cmd.find(' '));
			if (has_program_in_path(bin.c_str())) return cmd;
			if (out_warning) *out_warning = "Custom task manager '" + bin + "' not found — using fallback";
		} else if (out_warning) {
			*out_warning = "Custom task manager command is empty — using fallback";
		}
		return auto_detect_command();
	}
	if (m == "htop") {
		return "(command -v xfce4-terminal >/dev/null 2>&1 && xfce4-terminal -T htop -e 'sh -c \"command -v htop >/dev/null 2>&1 && exec htop || exec top\"') || x-terminal-emulator -e top";
	}
	if (m == "ksysmonitor") {
		if (has_program_in_path("plasma-systemmonitor")) return "plasma-systemmonitor";
		if (has_program_in_path("ksysguard")) return "ksysguard";
		if (out_warning) *out_warning = "ksysmonitor not installed — using fallback";
		return auto_detect_command();
	}
	if (m != "auto") {
		if (has_program_in_path(m.c_str())) return m;
		if (out_warning) *out_warning = m + " not installed — using fallback";
	}
	return auto_detect_command();
}

inline std::string menu_label() {
	const std::string& m = mode_ref();
	if (m == "custom" && !custom_cmd_ref().empty()) return "Task Manager (" + custom_cmd_ref() + ")";
	if (m != "auto" && m != "custom" && is_mode_installed(m)) return "Task Manager (" + m + ")";
	return "Task Manager";
}

} // namespace task_manager_service

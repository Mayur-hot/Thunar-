cmake_minimum_required(VERSION 3.16)
project(thunarcpp VERSION 1.0.69 LANGUAGES C CXX)
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "/usr" CACHE PATH "Install prefix" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

find_program(MOLD_LINKER mold)
find_program(LLD_LINKER lld)
if(MOLD_LINKER)
    add_link_options("-fuse-ld=mold")
elseif(LLD_LINKER)
    add_link_options("-fuse-ld=lld")
endif()

find_package(ZLIB REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET gtk+-3.0 gio-2.0 gmodule-2.0 x11)

set(SOURCES
    archive_vfs.cpp context_menu.cpp desktop_panel.cpp
    drive_view.cpp file_transfer.cpp main.cpp properties.cpp thunarx_host.cpp
)
set(TARGET_NAME "thunarcpp")
add_executable(${TARGET_NAME} ${SOURCES})
set(CMAKE_PCH_INSTANTIATE_TEMPLATES ON)
target_precompile_headers(${TARGET_NAME} PRIVATE
    <gtk/gtk.h> <gio/gio.h> <gdk/gdkx.h>
    <X11/Xlib.h> <X11/Xatom.h> <X11/Xutil.h>
    <filesystem> <fstream> <sstream> <string> <vector>
    <unordered_map> <unordered_set> <algorithm> <functional>
    <memory> <thread> <mutex> <atomic> <chrono>
)

target_compile_options(${TARGET_NAME} PRIVATE
    -Wall -Wextra -pipe -pthread -fno-exceptions -fno-rtti -fno-semantic-interposition -fmerge-all-constants
    -ffunction-sections -fdata-sections -fno-omit-frame-pointer
    $<$<CONFIG:RelWithDebInfo>:-O1 -g0>
    $<$<CONFIG:Release>:-O2 -g1 -flto=auto>
    $<$<CONFIG:MinSizeRel>:-Os -flto=auto>
    $<$<CONFIG:Debug>:-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all>
)
target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::DEPS ZLIB::ZLIB pthread)
target_link_options(${TARGET_NAME} PRIVATE
    -pthread -rdynamic -Wl,--gc-sections,--as-needed,-O1
    $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-flto=auto>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded --keep-section=.debug_line --keep-section=.debug_line_str --keep-section=.debug_info --keep-section=.debug_abbrev --keep-section=.debug_str $<TARGET_FILE:${TARGET_NAME}>)
endif()

add_library(unity_shim SHARED unity_shim.c)
set_target_properties(unity_shim PROPERTIES OUTPUT_NAME "unity" SOVERSION 9 PREFIX "lib")
target_compile_options(unity_shim PRIVATE -Wall -Wextra -Os -ffunction-sections -fdata-sections)
target_link_options(unity_shim PRIVATE -Wl,--gc-sections,--as-needed,-O1)
target_link_libraries(unity_shim PRIVATE PkgConfig::DEPS)
if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET unity_shim POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:unity_shim>)
endif()

include(GNUInstallDirs)
target_compile_definitions(${TARGET_NAME} PRIVATE THUNARCPP_UNITY_SHIM_DIR="${CMAKE_INSTALL_FULL_LIBDIR}/thunarcpp-unity")
target_compile_definitions(${TARGET_NAME} PRIVATE THUNARCPP_LADSPA_DIR="${CMAKE_INSTALL_FULL_LIBDIR}/ladspa")
add_library(tpp_eq SHARED tpp_eq_ladspa.cpp)
set_target_properties(tpp_eq PROPERTIES OUTPUT_NAME "tpp_eq" PREFIX "lib")
target_compile_options(tpp_eq PRIVATE -Wall -Wextra -O2 -ffunction-sections -fdata-sections)
target_link_options(tpp_eq PRIVATE -Wl,--gc-sections,--as-needed,-O1)
target_link_libraries(tpp_eq PRIVATE m)
if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET tpp_eq POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:tpp_eq>)
endif()
install(TARGETS tpp_eq LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/ladspa)
install(TARGETS unity_shim LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/thunarcpp-unity)
install(TARGETS ${TARGET_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})



install(CODE "file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink ${TARGET_NAME} \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/thunar-cpp\")")

configure_file(thunar-cpp.desktop.in ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications)

configure_file(thunarcpp-xsession.in ${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-xsession COPYONLY)
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-xsession" DESTINATION ${CMAKE_INSTALL_BINDIR})

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-session.desktop" "[Desktop Entry]
Name=Thunar++ Multi-WM Desktop
Comment=Live switchable Openbox / IceWM / Fluxbox session for Thunar++
Exec=thunarcpp-xsession
Type=Application
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-session.desktop" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/xsessions)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-safemode.desktop" "[Desktop Entry]
Name=Thunar++ Multi-WM Desktop (Safe Mode)
Comment=Boot Thunar++ Desktop with clean default settings
Exec=thunarcpp-xsession --safemode
Type=Application
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-safemode.desktop" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/xsessions)


file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" [=[ACTION=="add|change", SUBSYSTEM=="cpu", RUN+="/bin/sh -c 'chmod 0666 /sys/devices/system/cpu/cpufreq/policy*/scaling_governor /sys/devices/system/cpu/cpufreq/policy*/energy_performance_preference 2>/dev/null || true'"
ACTION=="add|change", SUBSYSTEM=="acpi", KERNEL=="platform_profile", RUN+="/bin/sh -c 'chmod 0666 /sys/firmware/acpi/platform_profile 2>/dev/null || true'"
ACTION=="add|change", SUBSYSTEM=="rtc", KERNEL=="rtc0", MODE="0666", RUN+="/bin/sh -c 'chmod 0666 /dev/rtc0 /sys/class/rtc/rtc0/wakealarm 2>/dev/null || true'"
]=])
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" DESTINATION lib/udev/rules.d)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-power.conf"
"z /dev/rtc0 0666 root root - -\n"
"z /sys/class/rtc/rtc0/wakealarm 0666 root root - -\n"
"Z /sys/devices/system/cpu/cpufreq - - - - -\n"
"z /sys/firmware/acpi/platform_profile 0666 root root - -\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-power.conf" DESTINATION lib/tmpfiles.d)
install(CODE "execute_process(COMMAND /bin/sh -c \"systemd-tmpfiles --create thunarcpp-power.conf 2>/dev/null || true; chmod 0666 /dev/rtc0 /sys/class/rtc/rtc0/wakealarm /sys/firmware/acpi/platform_profile /sys/devices/system/cpu/cpufreq/policy*/scaling_governor /sys/devices/system/cpu/cpufreq/policy*/energy_performance_preference 2>/dev/null || true\")")

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-keyboard.hwdb" "# Laptop brightness keys (override vendor unknown mappings without setkeycodes)
evdev:atkbd:dmi:*
evdev:atkbd:dmi:bvn*:bvr*:bd*:svn*:pn*:*
evdev:input:b0011v*p*e*
evdev:input:b0019v*p*e*
 KEYBOARD_KEY_92=brightnessdown
 KEYBOARD_KEY_97=brightnessup
 KEYBOARD_KEY_ab=brightnessdown
 KEYBOARD_KEY_b2=brightnessup
 KEYBOARD_KEY_e012=brightnessdown
 KEYBOARD_KEY_e017=brightnessup
 KEYBOARD_KEY_e02b=brightnessdown
 KEYBOARD_KEY_e02c=brightnessup
 KEYBOARD_KEY_e04c=brightnessdown
 KEYBOARD_KEY_e054=brightnessup
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-keyboard.hwdb" DESTINATION lib/udev/hwdb.d)

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_PACKAGE_NAME "thunarcpp")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Fast C++17 / GTK3 File Manager & Desktop Icon Manager for Openbox | IceWM | Fluxbox")
set(CPACK_PACKAGE_CONTACT "Mayur-hot <https://github.com/Mayur-hot/Thunar->")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "openbox | icewm | fluxbox, procps, dbus-x11 | dbus-user-session")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gvfs, gvfs-backends, x11-xserver-utils, xfce4-terminal | x-terminal-emulator, 7zip | p7zip-full, unzip, lxtask, picom | xcompmgr, mpv")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/postinst" [=[#!/bin/sh
set -e
case "$1" in
    configure|1|2)
        if [ -d /etc/xdg/openbox ]; then
            AUTOSTART=/etc/xdg/openbox/autostart
            touch "$AUTOSTART"
            if ! grep -Eq 'thunar-?cpp -d' "$AUTOSTART"; then
                printf '\n# Start Thunar++ Desktop & Panel in Openbox\n(command -v thunar-cpp >/dev/null 2>&1 && thunarcpp -d) &\n' >> "$AUTOSTART"
            fi
        fi
        if command -v udevadm >/dev/null 2>&1; then
            command -v systemd-hwdb >/dev/null 2>&1 && systemd-hwdb update >/dev/null 2>&1 || true
            udevadm control --reload-rules >/dev/null 2>&1 || true
            udevadm trigger --subsystem-match=cpu --subsystem-match=acpi --subsystem-match=rtc --subsystem-match=input >/dev/null 2>&1 || true
        fi
        command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q /usr/share/applications >/dev/null 2>&1 || true
      
        printf '\n========================================================================\n'
        printf ' Thunar++ installed/updated successfully.\n'
        printf ' Please log out and log back in to load the new version\n'
        printf ' for all desktop & session changes to take effect.\n'
        printf '========================================================================\n\n'
        if command -v pgrep >/dev/null 2>&1; then
            seen_u="|"
            PIDS=$(pgrep -x thunarcpp 2>/dev/null || pgrep -x thunar-cpp 2>/dev/null || true)
            for pid in $PIDS; do
                uid=$(stat -c '%u' "/proc/$pid" 2>/dev/null) || continue
                [ "$uid" = "0" ] && continue
                case "$seen_u" in *"|${uid}|"*) continue ;; esac
                seen_u="${seen_u}${uid}|"
                uname=$(id -nu "$uid" 2>/dev/null) || continue
                disp=$(tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null | awk -F= '/^DISPLAY=/{print $2; exit}')
                xauth=$(tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null | awk -F= '/^XAUTHORITY=/{print $2; exit}')
                dbus=$(tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null | awk -F= '/^DBUS_SESSION_BUS_ADDRESS=/{sub(/^DBUS_SESSION_BUS_ADDRESS=/,""); print; exit}')
                [ -z "$disp" ] && continue
                uhome=$(getent passwd "$uname" 2>/dev/null | cut -d: -f6)
                [ -z "$xauth" ] && [ -n "$uhome" ] && [ -f "$uhome/.Xauthority" ] && xauth="$uhome/.Xauthority"
                su -s /bin/sh "$uname" -c '
                    export DISPLAY="$1" XAUTHORITY="$2" DBUS_SESSION_BUS_ADDRESS="$3"
                    nohup /usr/bin/thunarcpp --notify-relogin >/dev/null 2>&1 &
                ' _ "$disp" "$xauth" "$dbus" >/dev/null 2>&1 || true
            done
        fi
        ;;
esac
exit 0
]=])
file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/postinst" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/prerm" [=[#!/bin/sh
set -e
case "$1" in
    remove|0)
        if [ -f /etc/xdg/openbox/autostart ]; then
            sed -i '/# Start Thunar++ Desktop & Panel in Openbox/d;/thunarcpp -d/d' /etc/xdg/openbox/autostart
        fi
        ;;
esac
exit 0
]=])
file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/prerm" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_BINARY_DIR}/postinst;${CMAKE_CURRENT_BINARY_DIR}/prerm")

set(CPACK_RPM_PACKAGE_NAME "thunarcpp")
set(CPACK_RPM_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_RPM_PACKAGE_SUMMARY "${CPACK_PACKAGE_DESCRIPTION_SUMMARY}")
set(CPACK_RPM_PACKAGE_LICENSE "GPL-2.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "System Environment/Shells")
set(CPACK_RPM_PACKAGE_REQUIRES "/bin/sh, xdg-utils")
set(CPACK_RPM_PACKAGE_PROVIDES "libunity.so.9()(64bit)")
set(CPACK_RPM_PACKAGE_SUGGESTS "openbox, icewm, fluxbox, gvfs, xsetroot, xfce4-terminal, 7zip, p7zip-plugins, unzip, picom, xcompmgr")
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "${CMAKE_CURRENT_BINARY_DIR}/postinst")
set(CPACK_RPM_PRE_UNINSTALL_SCRIPT_FILE "${CMAKE_CURRENT_BINARY_DIR}/prerm")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    "/usr" "/usr/bin" "/usr/lib" "/usr/lib64" "/usr/lib/udev" "/usr/lib/udev/rules.d" "/usr/lib/udev/hwdb.d" "/usr/share" "/usr/share/applications" "/usr/share/xsessions"
)
target_compile_definitions(thunarcpp PRIVATE THUNAR_CPP_VERSION="${PROJECT_VERSION}")

set(CPACK_DEBIAN_PACKAGE_REPLACES "thunar-cpp")
set(CPACK_DEBIAN_PACKAGE_CONFLICTS "thunar-cpp")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)
include(CPack)


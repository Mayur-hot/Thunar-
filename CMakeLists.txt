cmake_minimum_required(VERSION 3.16)
project(thunarcpp VERSION 1.0.37 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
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

file(GLOB SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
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
    -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
    $<$<CONFIG:RelWithDebInfo>:-O1 -g0>
    $<$<CONFIG:Release>:-O2 -flto=auto>
    $<$<CONFIG:MinSizeRel>:-Os -flto=auto>
    $<$<CONFIG:Debug>:-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all>
)
target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::DEPS ZLIB::ZLIB pthread)
target_link_options(${TARGET_NAME} PRIVATE
    -pthread -Wl,--gc-sections,--as-needed,-O1
    $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-flto=auto>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:${TARGET_NAME}>)
endif()

add_library(unity_shim SHARED unity_shim.c)
set_target_properties(unity_shim PROPERTIES OUTPUT_NAME "unity" SOVERSION 9 PREFIX "lib")
target_link_libraries(unity_shim PRIVATE PkgConfig::DEPS)

include(GNUInstallDirs)
target_compile_definitions(${TARGET_NAME} PRIVATE THUNARCPP_UNITY_SHIM_DIR="${CMAKE_INSTALL_FULL_LIBDIR}/thunarcpp-unity")
install(TARGETS unity_shim LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/thunarcpp-unity)
install(TARGETS ${TARGET_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(CODE "file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink ${TARGET_NAME} \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/thunar-cpp\")")

configure_file(thunar-cpp.desktop.in ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-xsession" "#!/bin/sh
export XDG_CONFIG_HOME=\${XDG_CONFIG_HOME:-$HOME/.config}
export XDG_DATA_DIRS=\${XDG_DATA_DIRS:-/usr/local/share:/usr/share}
export XDG_CURRENT_DESKTOP=\${XDG_CURRENT_DESKTOP:-XFCE}
export XDG_SESSION_DESKTOP=\${XDG_SESSION_DESKTOP:-thunarcpp}
if [ -z \"\$DBUS_SESSION_BUS_ADDRESS\" ]; then
    if command -v dbus-run-session >/dev/null 2>&1 && [ -z \"\$TPP_IN_DBUS_RUN\" ]; then
        export TPP_IN_DBUS_RUN=1
        exec dbus-run-session -- \"\$0\" \"\$@\"
    elif command -v dbus-launch >/dev/null 2>&1; then
        eval \"\$(dbus-launch --sh-syntax --exit-with-session)\"
    fi
fi
if command -v dbus-update-activation-environment >/dev/null 2>&1; then
    dbus-update-activation-environment --systemd DISPLAY XAUTHORITY XDG_CONFIG_HOME XDG_DATA_DIRS XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP >/dev/null 2>&1 || true
fi
UID_VAL=\${UID:-\$(id -u)}
cleanup_wm_backups() {
    trap - EXIT INT TERM HUP
    command -v xsetroot >/dev/null 2>&1 && xsetroot -solid '#000000' >/dev/null 2>&1 || true
    pkill -TERM -x 'thunarcpp|thunar-cpp' >/dev/null 2>&1 || true
    pkill -TERM -x 'openbox|openbox-session|icewm|icewm-session|fluxbox|startfluxbox|picom|xcompmgr' >/dev/null 2>&1 || true
    rm -f \"\${XDG_RUNTIME_DIR:-/tmp}/thunarcpp-active-wm-\$UID_VAL\" \"\${XDG_RUNTIME_DIR:-/tmp}/thunarcpp-active-wm-\$UID_VAL.switching\" >/dev/null 2>&1 || true
    for f in \"$HOME/.icewm/preferences\" \"$HOME/.icewm/keys\" \"$HOME/.fluxbox/init\" \"$HOME/.fluxbox/keys\"; do
        [ -f \"$f.thunarcpp\" ] && mv -f \"$f.thunarcpp\" \"$f\"
    done
    exit 0
}
trap cleanup_wm_backups EXIT INT TERM HUP
WM_STATE_FILE=\"\${XDG_RUNTIME_DIR:-/tmp}/thunarcpp-active-wm-\$UID_VAL\"
INI_FILE=\"\${XDG_CONFIG_HOME:-$HOME/.config}/thunar-cpp/desktop.ini\"
if [ -f \"$INI_FILE\" ]; then
    CFG_WM=$(awk -F= '/^service_window_manager=/{print $2; exit}' \"$INI_FILE\")
    case \"$CFG_WM\" in openbox|icewm|fluxbox) printf '%s' \"$CFG_WM\" > \"$WM_STATE_FILE\" ;; esac
fi
launch_icewm() {
    if command -v icewm-session >/dev/null 2>&1; then icewm-session & else icewm & fi
}
launch_fluxbox() {
    if command -v startfluxbox >/dev/null 2>&1; then startfluxbox & else fluxbox & fi
}
start_default_wm() {
    WANT_WM=\"\"
    [ -f \"$WM_STATE_FILE\" ] && WANT_WM=$(cat \"$WM_STATE_FILE\" 2>/dev/null)
    if [ \"$WANT_WM\" = \"icewm\" ] && command -v icewm >/dev/null 2>&1; then
        launch_icewm
    elif [ \"$WANT_WM\" = \"fluxbox\" ] && command -v fluxbox >/dev/null 2>&1; then
        launch_fluxbox
    elif command -v openbox >/dev/null 2>&1; then
        for ob_as in /usr/lib/*/openbox-autostart /usr/libexec/openbox-autostart /usr/lib/openbox/openbox-autostart; do
            [ -x \"$ob_as\" ] && \"$ob_as\" OPENBOX &
        done
        openbox &
    elif command -v icewm >/dev/null 2>&1; then
        launch_icewm
    elif command -v fluxbox >/dev/null 2>&1; then
        launch_fluxbox
    fi
}
start_default_wm
sleep 0.2
(command -v thunarcpp >/dev/null 2>&1 && thunarcpp -d || (command -v thunar-cpp >/dev/null 2>&1 && thunar-cpp -d)) &
while true; do
    sleep 1
    [ -f \"\${WM_STATE_FILE}.switching\" ] && continue
    pgrep -x 'openbox|icewm|icewm-session|fluxbox|startfluxbox' >/dev/null || start_default_wm
done
")
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-xsession" DESTINATION ${CMAKE_INSTALL_BINDIR})

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-session.desktop" "[Desktop Entry]
Name=Thunar++ Multi-WM Desktop
Comment=Live switchable Openbox / IceWM / Fluxbox session for Thunar++
Exec=thunarcpp-xsession
Type=Application
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-session.desktop" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/xsessions)


file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" "ACTION==\"add|change\", SUBSYSTEM==\"cpu\", ATTR{cpufreq/scaling_governor}==\"*\", TAG+=\"uaccess\", MODE=\"0664\"
ACTION==\"add|change\", SUBSYSTEM==\"cpu\", ATTR{cpufreq/energy_performance_preference}==\"*\", TAG+=\"uaccess\", MODE=\"0664\"
ACTION==\"add|change\", SUBSYSTEM==\"acpi\", KERNEL==\"platform_profile\", TAG+=\"uaccess\", MODE=\"0664\"
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" DESTINATION lib/udev/rules.d)

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_PACKAGE_NAME "thunarcpp")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Fast C++17 / GTK3 File Manager & Desktop Icon Manager for XFCE4")
set(CPACK_PACKAGE_CONTACT "Mayur-hot <https://github.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "openbox | icewm | fluxbox")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gvfs, x11-xserver-utils, 7zip | p7zip-full, unzip, lxtask, picom | xcompmgr")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/postinst" "#!/bin/sh
set -e
if [ \"$1\" = \"configure\" ] && [ -d /etc/xdg/openbox ]; then
    AUTOSTART=/etc/xdg/openbox/autostart
    touch \"$AUTOSTART\"
    if ! grep -qF \"thunarcpp -d\" \"$AUTOSTART\"; then
        printf '\n# Start Thunar++ Desktop & Panel in Openbox\n(command -v thunar-cpp >/dev/null 2>&1 && thunarcpp -d) &\n' >> \"$AUTOSTART\"
    fi
fi
if [ \"$1\" = \"configure\" ] && command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules >/dev/null 2>&1 || true
    udevadm trigger --subsystem-match=cpu --subsystem-match=acpi >/dev/null 2>&1 || true
fi
exit 0
")
file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/postinst" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/prerm" "#!/bin/sh
set -e
if [ \"$1\" = \"remove\" ] && [ -f /etc/xdg/openbox/autostart ]; then
    sed -i '/# Start Thunar++ Desktop & Panel in Openbox/d;/thunarcpp -d/d' /etc/xdg/openbox/autostart
fi
exit 0
")
file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/prerm" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_BINARY_DIR}/postinst;${CMAKE_CURRENT_BINARY_DIR}/prerm")

set(CPACK_RPM_PACKAGE_NAME "thunarcpp")
set(CPACK_RPM_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_RPM_PACKAGE_SUMMARY "${CPACK_PACKAGE_DESCRIPTION_SUMMARY}")
set(CPACK_RPM_PACKAGE_LICENSE "GPL-2.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "System Environment/Shells")
set(CPACK_RPM_PACKAGE_REQUIRES "/bin/sh, xdg-utils")
set(CPACK_RPM_PACKAGE_SUGGESTS "openbox, icewm, fluxbox, gvfs, xsetroot, 7zip, p7zip-plugins, unzip, picom, xcompmgr")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    "/usr" "/usr/bin" "/usr/lib" "/usr/lib64" "/usr/lib/udev" "/usr/lib/udev/rules.d" "/usr/share" "/usr/share/applications" "/usr/share/xsessions"
)
include(CPack)

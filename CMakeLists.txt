cmake_minimum_required(VERSION 3.16)
project(thunarcpp VERSION 1.0.44 LANGUAGES C CXX)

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

if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:${TARGET_NAME}>)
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

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/thunarcpp-xsession" [=[#!/bin/sh
export PATH="$HOME/.local/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:$PATH"
export HOME=${HOME:-$(getent passwd "$(id -un)" 2>/dev/null | cut -d: -f6)}
export XDG_CONFIG_HOME=${XDG_CONFIG_HOME:-$HOME/.config}
export XDG_DATA_DIRS=${XDG_DATA_DIRS:-/usr/local/share:/usr/share}
export XDG_CURRENT_DESKTOP=${XDG_CURRENT_DESKTOP:-XFCE}
export XDG_SESSION_DESKTOP=${XDG_SESSION_DESKTOP:-thunarcpp}
export TPP_XSESSION=1
UID_VAL=${UID:-$(id -u)}
if [ -z "$XDG_RUNTIME_DIR" ] || [ ! -d "$XDG_RUNTIME_DIR" ]; then
    export XDG_RUNTIME_DIR="/tmp/runtime-$UID_VAL"
    mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR" 2>/dev/null || true
fi
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ]; then
    if command -v dbus-run-session >/dev/null 2>&1 && [ -z "$TPP_IN_DBUS_RUN" ]; then
        export TPP_IN_DBUS_RUN=1
        exec dbus-run-session -- "$0" "$@"
    elif command -v dbus-launch >/dev/null 2>&1; then
        eval "$(dbus-launch --sh-syntax --exit-with-session)"
    fi
fi
if command -v dbus-update-activation-environment >/dev/null 2>&1; then
    dbus-update-activation-environment DISPLAY XAUTHORITY XDG_CONFIG_HOME XDG_DATA_DIRS XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP >/dev/null 2>&1 || true
    [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd DISPLAY XAUTHORITY XDG_CONFIG_HOME XDG_DATA_DIRS XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP >/dev/null 2>&1 || true
fi
apply_session_cursor() {
    CUR_THM=""
    if [ "$TPP_SAFE" = "0" ] && [ -f "$INI_FILE" ]; then
        CUR_THM=$(awk -F= '/^cursor_theme=/{print $2; exit}' "$INI_FILE")
    fi
    if [ -z "$CUR_THM" ] || [ "$CUR_THM" = "Default" ]; then
        for cand in Adwaita DMZ-White breeze_cursors Bibata-Modern-Classic Oxygen_White; do
            [ -d "/usr/share/icons/$cand/cursors" ] && CUR_THM="$cand" && break
        done
    fi
    export XCURSOR_SIZE="${XCURSOR_SIZE:-24}"
    if [ -n "$CUR_THM" ] && [ "$CUR_THM" != "Default" ]; then
        export XCURSOR_THEME="$CUR_THM"
        mkdir -p "$HOME/.icons/default"
        printf '[Icon Theme]\nInherits=%s\n' "$CUR_THM" > "$HOME/.icons/default/index.theme"
        command -v xrdb >/dev/null 2>&1 && printf 'Xcursor.theme: %s\nXcursor.size: %s\n' "$CUR_THM" "$XCURSOR_SIZE" | xrdb -merge >/dev/null 2>&1 || true
    fi
    if command -v dbus-update-activation-environment >/dev/null 2>&1; then
        dbus-update-activation-environment XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1 || true
        [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd XCURSOR_THEME XCURSOR_SIZE >/dev/null 2>&1 || true
    fi
    command -v xsetroot >/dev/null 2>&1 && xsetroot -solid '#000000' -cursor_name left_ptr >/dev/null 2>&1 || true
}
cleanup_wm_backups() {
    trap - EXIT INT TERM HUP
    apply_session_cursor
    for proc in openbox-session icewm-session startfluxbox; do
        pkill -TERM -u "$UID_VAL" -f "(^|/)$proc($|[[:space:]])" >/dev/null 2>&1 || true
    done
    for proc in thunarcpp thunar-cpp openbox icewm icewmtray icewmbg fluxbox picom xcompmgr; do
        pkill -TERM -u "$UID_VAL" -x "$proc" >/dev/null 2>&1 || true
    done
    i=0
    while [ $i -lt 20 ]; do
        pgrep -u "$UID_VAL" -x thunarcpp >/dev/null 2>&1 || pgrep -u "$UID_VAL" -x thunar-cpp >/dev/null 2>&1 || break
        sleep 0.05; i=$((i+1))
    done
    [ -n "$DBUS_SESSION_BUS_PID" ] && kill -TERM "$DBUS_SESSION_BUS_PID" >/dev/null 2>&1 || true
    rm -f "$RUNTIME_BASE/thunarcpp-active-wm-$UID_VAL" "$RUNTIME_BASE/thunarcpp-active-wm-$UID_VAL.switching" >/dev/null 2>&1 || true
    for f in "$HOME/.config/openbox/rc.xml" "$HOME/.icewm/preferences" "$HOME/.icewm/keys" "$HOME/.fluxbox/init" "$HOME/.fluxbox/keys"; do
        [ -f "$f.thunarcpp" ] && mv -f "$f.thunarcpp" "$f"
    done
    exit 0
}
RUNTIME_BASE="${XDG_RUNTIME_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}}"
mkdir -p "$RUNTIME_BASE" >/dev/null 2>&1 || RUNTIME_BASE="/tmp"
trap cleanup_wm_backups EXIT INT TERM HUP
WM_STATE_FILE="$RUNTIME_BASE/thunarcpp-active-wm-$UID_VAL"
rm -f "${WM_STATE_FILE}.switching" >/dev/null 2>&1 || true
INI_FILE="${XDG_CONFIG_HOME:-$HOME/.config}/thunar-cpp/desktop.ini"
TPP_SAFE=0; [ "$1" = "--safemode" ] && TPP_SAFE=1
if [ "$TPP_SAFE" = "0" ] && [ -f "$INI_FILE" ]; then
    CFG_WM=$(awk -F= '/^service_window_manager=/{print $2; exit}' "$INI_FILE")
    case "$CFG_WM" in openbox|icewm|fluxbox) printf '%s' "$CFG_WM" > "$WM_STATE_FILE" ;; esac
fi
launch_icewm() {
    mkdir -p "$HOME/.icewm"
    if [ ! -f "$HOME/.icewm/preferences" ]; then
        for sp in /etc/X11/icewm/preferences /usr/share/icewm/preferences /usr/local/share/icewm/preferences; do
            [ -f "$sp" ] && cp -f "$sp" "$HOME/.icewm/preferences" && break
        done
    fi
    [ -f "$HOME/.icewm/preferences" ] && [ ! -f "$HOME/.icewm/preferences.thunarcpp" ] && cp -f "$HOME/.icewm/preferences" "$HOME/.icewm/preferences.thunarcpp"
    touch "$HOME/.icewm/preferences"
    grep -vE '^(ShowTaskBar|TaskBarShowWindows|EdgeSwitch|Win95Keys|KeySysWinMenu|DesktopBackgroundImage|DesktopBackgroundColor|UseThemeCursors)=' "$HOME/.icewm/preferences" > "$HOME/.icewm/preferences.tmp" || true
    printf 'ShowTaskBar=0\nTaskBarShowWindows=0\nEdgeSwitch=0\nWin95Keys=0\nKeySysWinMenu=""\nDesktopBackgroundImage=""\nDesktopBackgroundColor="rgb:00/00/00"\nUseThemeCursors=0\n' >> "$HOME/.icewm/preferences.tmp"
    mv -f "$HOME/.icewm/preferences.tmp" "$HOME/.icewm/preferences"
    if [ ! -f "$HOME/.icewm/keys" ]; then
        for sk in /etc/X11/icewm/keys /usr/share/icewm/keys /usr/local/share/icewm/keys /etc/xdg/icewm/keys; do
            [ -f "$sk" ] && cp -f "$sk" "$HOME/.icewm/keys" && break
        done
    fi
    if [ -f "$HOME/.icewm/keys" ]; then
        [ ! -f "$HOME/.icewm/keys.thunarcpp" ] && cp -f "$HOME/.icewm/keys" "$HOME/.icewm/keys.thunarcpp"
        sed -E '/[Ss][Uu][Pp][Ee][Rr]\+[EeRrDd]|[Cc][Tt][Rr][Ll]\+[Aa][Ll][Tt]\+[Dd]|[Pp][Rr][Ii][Nn][Tt]/s/^/# /' "$HOME/.icewm/keys" > "$HOME/.icewm/keys.tmp" && mv -f "$HOME/.icewm/keys.tmp" "$HOME/.icewm/keys"
    fi
    if command -v icewm-session >/dev/null 2>&1; then icewm-session -n & else icewm & fi
}
launch_fluxbox() {
    mkdir -p "$HOME/.fluxbox"
    if [ ! -f "$HOME/.fluxbox/init" ]; then
        for si in /usr/share/fluxbox/init /usr/local/share/fluxbox/init /etc/X11/fluxbox/init; do
            [ -f "$si" ] && cp -f "$si" "$HOME/.fluxbox/init" && break
        done
    fi
    [ -f "$HOME/.fluxbox/init" ] && [ ! -f "$HOME/.fluxbox/init.thunarcpp" ] && cp -f "$HOME/.fluxbox/init" "$HOME/.fluxbox/init.thunarcpp"
    touch "$HOME/.fluxbox/init"
    grep -vE '^session\.screen0\.(toolbar\.visible|edgeSnapThreshold|workspacewarping|rootCommand):' "$HOME/.fluxbox/init" > "$HOME/.fluxbox/init.tmp" || true
    printf 'session.screen0.toolbar.visible:\tfalse\nsession.screen0.edgeSnapThreshold:\t0\nsession.screen0.workspacewarping:\tfalse\nsession.screen0.rootCommand:\txsetroot -solid '#000000'\n' >> "$HOME/.fluxbox/init.tmp"
    grep -q '^session\.keyFile:' "$HOME/.fluxbox/init.tmp" || printf 'session.keyFile:\t%s/.fluxbox/keys\n' "$HOME" >> "$HOME/.fluxbox/init.tmp"
    mv -f "$HOME/.fluxbox/init.tmp" "$HOME/.fluxbox/init"
    if [ ! -f "$HOME/.fluxbox/keys" ]; then
        for sk in /usr/share/fluxbox/keys /usr/local/share/fluxbox/keys /etc/X11/fluxbox/keys /etc/xdg/fluxbox/keys; do
            [ -f "$sk" ] && cp -f "$sk" "$HOME/.fluxbox/keys" && break
        done
    fi
    if [ -f "$HOME/.fluxbox/keys" ]; then
        [ ! -f "$HOME/.fluxbox/keys.thunarcpp" ] && cp -f "$HOME/.fluxbox/keys" "$HOME/.fluxbox/keys.thunarcpp"
        sed -E '/[Mm][Oo][Dd]4 [EeRrDd]|[Cc][Oo][Nn][Tt][Rr][Oo][Ll] [Mm][Oo][Dd]1 [Dd]|[Pp][Rr][Ii][Nn][Tt]/s/^/! /' "$HOME/.fluxbox/keys" > "$HOME/.fluxbox/keys.tmp" && mv -f "$HOME/.fluxbox/keys.tmp" "$HOME/.fluxbox/keys"
    fi
    if command -v startfluxbox >/dev/null 2>&1; then startfluxbox & else fluxbox & fi
}
run_xdg_autostart() {
    [ -n "$TPP_AUTOSTART_DONE" ] && return 0
    export TPP_AUTOSTART_DONE=1
    USER_AS="${XDG_CONFIG_HOME:-$HOME/.config}/autostart"
    SEEN_AS="|"
    for dir in "$USER_AS" /etc/xdg/autostart; do
        [ "$dir" = "$USER_AS" ] && [ "$TPP_SAFE" = "1" ] && continue
        [ -d "$dir" ] || continue
        for f in "$dir"/*.desktop; do
            [ -f "$f" ] || continue
            bn=$(basename "$f")
            case "$SEEN_AS" in *"|${bn}|"*) continue ;; esac
            SEEN_AS="${SEEN_AS}${bn}|"
            case "$bn" in
                xfdesktop*|xfce4-panel*|xfce4-power-manager*|xfsettingsd*|light-locker*|xscreensaver*|gnome-screensaver*|mate-screensaver*|thunar-cpp-desktop*) continue ;;
            esac
            grep -Eq '^(Hidden|NoDisplay)=true' "$f" && continue
            only=$(awk -F= '/^OnlyShowIn=/{print $2; exit}' "$f")
            if [ -n "$only" ]; then
                case ";$only;" in *";XFCE;"*|*";LXDE;"*|*";OPENBOX;"*) ;; *) continue ;; esac
            fi
            not_in=$(awk -F= '/^NotShowIn=/{print $2; exit}' "$f")
            case ";$not_in;" in *";XFCE;"*|*";OPENBOX;"*) continue ;; esac
            if command -v gio >/dev/null 2>&1; then
                gio launch "$f" >/dev/null 2>&1 &
            fi
        done
    done
}
start_default_wm() {
    run_xdg_autostart
    WANT_WM=""
    [ -f "$WM_STATE_FILE" ] && WANT_WM=$(cat "$WM_STATE_FILE" 2>/dev/null)
    if [ "$WANT_WM" = "icewm" ] && command -v icewm >/dev/null 2>&1; then
        launch_icewm
    elif [ "$WANT_WM" = "fluxbox" ] && command -v fluxbox >/dev/null 2>&1; then
        launch_fluxbox
    elif command -v openbox >/dev/null 2>&1; then
        openbox &
    elif command -v icewm >/dev/null 2>&1; then
        launch_icewm
    elif command -v fluxbox >/dev/null 2>&1; then
        launch_fluxbox
    fi
}
INI_FILE="${XDG_CONFIG_HOME:-$HOME/.config}/thunar-cpp/desktop.ini"
TPP_SAFE=0; [ "$1" = "--safemode" ] && TPP_SAFE=1
if [ "$TPP_SAFE" = "0" ] && [ -f "$INI_FILE" ]; then
    CFG_GTK=$(awk -F= '/^gtk_theme=/{print $2; exit}' "$INI_FILE")
    CFG_DK=$(awk -F= '/^prefer_dark=/{print $2; exit}' "$INI_FILE")
    if [ -n "$CFG_GTK" ]; then
        if [ "$CFG_DK" = "true" ] && ! printf '%s' "$CFG_GTK" | grep -qiE '(:dark|-dark)$'; then
            export GTK_THEME="${CFG_GTK}:dark"
        else
            export GTK_THEME="$CFG_GTK"
        fi
    elif [ "$CFG_DK" = "true" ]; then
        export GTK_THEME="Adwaita:dark"
    fi
    if command -v dbus-update-activation-environment >/dev/null 2>&1 && [ -n "$GTK_THEME" ]; then
        dbus-update-activation-environment GTK_THEME >/dev/null 2>&1 || true
        [ -d /run/systemd/system ] && dbus-update-activation-environment --systemd GTK_THEME >/dev/null 2>&1 || true
    fi
fi
apply_session_cursor
(command -v thunarcpp >/dev/null 2>&1 && exec thunarcpp -d "$@" || exec thunar-cpp -d "$@") &
TPP_PID=$!
start_default_wm
wm_is_running() {
    for w in openbox icewm fluxbox; do
        pgrep -x "$w" >/dev/null 2>&1 && return 0
    done
    for w in openbox-session icewm-session startfluxbox; do
        pgrep -f "(^|/)$w($|[[:space:]])" >/dev/null 2>&1 && return 0
    done
    return 1
}
tpp_is_running() {
    kill -0 "$TPP_PID" >/dev/null 2>&1 && return 0
    NEW_PID=$(pgrep -u "$UID_VAL" -f '(^|/)(thunarcpp|thunar-cpp)([[:space:]]|$).*(-d|--desktop)' | head -n 1)
    if [ -n "$NEW_PID" ]; then
        TPP_PID="$NEW_PID"
        return 0
    fi
    return 1
}
while tpp_is_running; do
    sleep 1
    [ -f "${WM_STATE_FILE}.switching" ] && continue
    wm_is_running || start_default_wm
done
exit 0
]=])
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


file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" [=[ACTION=="add|change", SUBSYSTEM=="cpu", ATTR{cpufreq/scaling_governor}=="*", TAG+="uaccess", MODE="0664"
ACTION=="add|change", SUBSYSTEM=="cpu", ATTR{cpufreq/energy_performance_preference}=="*", TAG+="uaccess", MODE="0664"
ACTION=="add|change", SUBSYSTEM=="acpi", KERNEL=="platform_profile", TAG+="uaccess", MODE="0664"
]=])
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/90-thunarcpp-power.rules" DESTINATION lib/udev/rules.d)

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
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Fast C++17 / GTK3 File Manager & Desktop Icon Manager for XFCE4")
set(CPACK_PACKAGE_CONTACT "Mayur-hot <https://github.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "openbox | icewm | fluxbox, procps, dbus-x11 | dbus-user-session")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gvfs, x11-xserver-utils, xfce4-terminal | x-terminal-emulator, 7zip | p7zip-full, unzip, lxtask, picom | xcompmgr")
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
            udevadm trigger --subsystem-match=cpu --subsystem-match=acpi --subsystem-match=input >/dev/null 2>&1 || true
        fi
        command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q /usr/share/applications >/dev/null 2>&1 || true
      
        printf '\n========================================================================\n'
        printf ' Thunar++ installed/updated successfully.\n'
        printf ' Please log out and log back in (or run: thunarcpp --reload)\n'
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
include(CPack)

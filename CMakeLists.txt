cmake_minimum_required(VERSION 3.16)
project(thunar_cpp VERSION 1.0.19 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "Build type" FORCE)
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
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET thunarx-3 gtk+-3.0 gio-2.0 gmodule-2.0 x11)
pkg_get_variable(THUNARX_EXTDIR thunarx-3 extensionsdir)

file(GLOB SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
set(TARGET_NAME "thunar_cpp_${PROJECT_VERSION}")
add_executable(${TARGET_NAME} ${SOURCES})

target_compile_options(${TARGET_NAME} PRIVATE
    -Wall -Wextra -pipe -pthread -fno-exceptions -fno-rtti
    -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
    $<$<CONFIG:Release>:-O2>
    $<$<CONFIG:MinSizeRel>:-Os -flto=auto>
    $<$<CONFIG:Debug>:-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all>
)
if(THUNARX_EXTDIR)
    target_compile_definitions(${TARGET_NAME} PRIVATE THUNARX_EXTENSIONS_DIR="${THUNARX_EXTDIR}")
endif()

target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::DEPS ZLIB::ZLIB pthread)
target_link_options(${TARGET_NAME} PRIVATE
    -pthread -Wl,--gc-sections,--as-needed,-O1
    $<$<CONFIG:MinSizeRel>:-flto=auto>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:${TARGET_NAME}>)
endif()

include(GNUInstallDirs)
install(TARGETS ${TARGET_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(CODE "execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink ${TARGET_NAME} \$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/thunar-cpp)")

configure_file(thunar-cpp.desktop.in ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/thunar-cpp.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications)

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGE_NAME "thunar-cpp")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Fast C++17 / GTK3 File Manager & Desktop Icon Manager for XFCE4")
set(CPACK_PACKAGE_CONTACT "Mayur-hot <https://github.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "gvfs, x11-xserver-utils, p7zip-full, unzip")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)

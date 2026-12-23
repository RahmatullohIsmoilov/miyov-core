# Builds the MiyovUI checkout this port lies in: use it as an overlay port,
#   vcpkg install miyov-core --overlay-ports=<checkout>/ports
# See "Use from vcpkg" in README.md.
get_filename_component(SOURCE_PATH "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# AccessKit (screen readers), prebuilt with MiyovUI's patches; the same file
# as in cmake/MiyovA11y.cmake. A local copy of it can stand in for the
# download: set MIYOV_ACCESSKIT_ARCHIVE, on Windows also
# VCPKG_KEEP_ENV_VARS=MIYOV_ACCESSKIT_ARCHIVE.
set(accesskit_version "0.24.0-miyov.3")
set(accesskit_sha512 f593cc641a0a31d8c8ee7937d50de7727d11b77567169c4faf15ddd14f4c7bac7b7a4b6e85581e74d9a66158a04e184a1f6b5cfff79653afbfa38f0e2e0affea)
if(DEFINED ENV{MIYOV_ACCESSKIT_ARCHIVE})
    set(accesskit_archive "$ENV{MIYOV_ACCESSKIT_ARCHIVE}")
    file(SHA512 "${accesskit_archive}" sha512)
    if(NOT sha512 STREQUAL accesskit_sha512)
        message(FATAL_ERROR "${accesskit_archive} is not accesskit-c ${accesskit_version}")
    endif()
else()
    vcpkg_download_distfile(accesskit_archive
        URLS "https://github.com/RahmatullohIsmoilov/miyov-core/releases/download/accesskit-c-${accesskit_version}/accesskit-c-${accesskit_version}.zip"
        FILENAME "accesskit-c-${accesskit_version}.zip"
        SHA512 ${accesskit_sha512})
endif()
vcpkg_extract_source_archive(accesskit_dir ARCHIVE "${accesskit_archive}")

if(VCPKG_TARGET_IS_LINUX)
    message(NOTICE "miyov-core needs these packages of the system (Ubuntu names): "
        "libx11-dev libwayland-dev wayland-protocols libxkbcommon-dev libvulkan-dev libfontconfig-dev")
endif()

string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "dynamic" MIYOV_SHARED)
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DMIYOV_SINGLE_LIBRARY=${MIYOV_SHARED}
        -DMIYOV_SYSTEM_DEPS=ON
        -DMIYOV_INSTALL=ON
        -DMIYOV_BUILD_EXAMPLES=OFF
        -DMIYOV_BUILD_TESTS=OFF
        -DMIYOV_REQUIRE_LINUX_BACKENDS=${VCPKG_TARGET_IS_LINUX}
        "-DFETCHCONTENT_SOURCE_DIR_MIYOV_ACCESSKIT=${accesskit_dir}"
)
vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup(PACKAGE_NAME MiyovCore CONFIG_PATH lib/cmake/MiyovCore)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST
    "${SOURCE_PATH}/LICENSE"
    "${SOURCE_PATH}/NOTICE"
    "${CURRENT_PACKAGES_DIR}/share/miyov-core/THIRD_PARTY_LICENSES.txt")
file(REMOVE
    "${CURRENT_PACKAGES_DIR}/share/miyov-core/LICENSE"
    "${CURRENT_PACKAGES_DIR}/share/miyov-core/NOTICE"
    "${CURRENT_PACKAGES_DIR}/share/miyov-core/THIRD_PARTY_LICENSES.txt")

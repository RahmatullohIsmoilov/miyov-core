# Blend2D at the commit cmake/MiyovPlatform.cmake pins. The version in the
# vcpkg registry (March 2025) is older than the API that MiyovUI uses.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO blend2d/blend2d
    REF 58ca9460b4138af6e793184682e9324e0a8053b2
    SHA512 c2a968544e574316546a5afb554b03d3a227abde30f5b9a7b471ad1669f0128697e211948dc369b434c11e82cc84ef0ed6d95b123350ee3697cbcf02de66cef2
)

string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "static" BLEND2D_STATIC)
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DBLEND2D_STATIC=${BLEND2D_STATIC}
        -DBLEND2D_NO_JIT=ON
)
vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/blend2d)
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.md")

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MartinDew/flight
    REF "v${VERSION}"
    SHA512 a4df25849a66a23de575b38a5952efdb6917d2acde3211a0e26b979aca9fdfce7149bf0f3759a7f986120e1a0c5a9245732700d2bdc42cb2562f0343aa6c65c5
    HEAD_REF main
)

vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    GENERATOR Ninja
    OPTIONS
        -DBUILD_TESTING=OFF
        -DFLIGHT_BUILD_EXAMPLES=OFF
        -DFETCHCONTENT_FULLY_DISCONNECTED=ON
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME flight CONFIG_PATH lib/cmake/flight)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share" "${CURRENT_PACKAGES_DIR}/debug/lib/cxx")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")

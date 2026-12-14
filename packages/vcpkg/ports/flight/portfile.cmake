vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MartinDew/flight
    REF "v${VERSION}"
    SHA512 57be727b5a0f818c358ed0e1721f008fb411d233af326ca90cb4a54da84ff52166d5fe1f025f4cce2316d5e3cba8a767541fae09a542d42e17be28d5e034cffc
    HEAD_REF main
)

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

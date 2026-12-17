vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MartinDew/flight
    REF "v${VERSION}"
    SHA512 180b6e463a8e98f9d63d5c8a9551d24359e67c0be8f0b1ccbbda6e1d007340d9cc0241d684d8263187aafd62a637902b9bc889a011b5b3ca7a61017d4a4fb9be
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

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO MartinDew/flight
    REF "v${VERSION}"
    SHA512 52a0a8ca54ca83dcdc509f4812280178ceef5934f28a328763d5f2ec5f352c5d46008972b43d39d570c56d580c93e1bb0901a1c01bd4aa05542eea14a99d8764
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

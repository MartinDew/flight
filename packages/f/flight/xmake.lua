package("flight")
    set_kind("library", {moduleonly = false})
    set_homepage("https://github.com/MartinDew/flight")
    set_description("C++23 coroutine job scheduler distributed as the `flight` module.")
    set_license("MIT")

    add_urls("https://github.com/MartinDew/flight/archive/refs/tags/$(version).tar.gz",
             "https://github.com/MartinDew/flight.git")
    add_versions("v0.1.0", "3591d785abf498570cfd70d131fbfdc61302f21b2f9c222530114098dab4655c")
    add_versions("v0.1.1", "402a68172acdb2120ea67b81d1430e5efb714f2e09fcc65889cf030b0802faa4")

    add_configs("shared", {description = "Build shared library.", default = false, type = "boolean", readonly = true})

    add_deps("cmake", "ninja")

    on_check(function (package)
        assert(package:has_tool("cxx", "gcc", "clang", "cl") or package:has_tool("cxx", "gxx", "clangxx"),
               "flight needs a C++23 `import std` capable toolchain")
    end)

    on_load(function (package)
        if not package:config("shared") then
            package:add("defines", "FLIGHT_STATIC")
        end
    end)

    -- atomic_queue is fetched by flight's CMake and installed next to it; xmake-repo's copy ships no CMake config.
    on_install("linux", "macosx", "windows", "mingw", function (package)
        import("package.tools.cmake")
        local configs = {
            "-DBUILD_TESTING=OFF",
            "-DFLIGHT_BUILD_EXAMPLES=OFF",
            "-DCMAKE_CXX_STANDARD=23",
            "-DBUILD_SHARED_LIBS=" .. (package:config("shared") and "ON" or "OFF"),
            "-DCMAKE_BUILD_TYPE=" .. (package:is_debug() and "Debug" or "Release")
        }
        cmake.install(package, configs)
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("lib"), "cmake", "flight", "flightConfig.cmake")))
    end)

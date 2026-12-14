package("flight")
    set_kind("library")
    set_homepage("https://github.com/MartinDew/flight")
    set_description("C++23 coroutine job scheduler distributed as the `flight` module.")
    set_license("MIT")

    add_urls("https://github.com/MartinDew/flight/archive/refs/tags/$(version).tar.gz",
             "https://github.com/MartinDew/flight.git")
    add_versions("v0.1.0", "3591d785abf498570cfd70d131fbfdc61302f21b2f9c222530114098dab4655c")
    add_versions("v0.1.1", "402a68172acdb2120ea67b81d1430e5efb714f2e09fcc65889cf030b0802faa4")
    add_versions("v0.1.2", "b7f8c06b9a5bfca8b08fd182dcb92e788ce50927634e2dff550828ac1e7ed25f")

    add_deps("cmake >=4.4", "ninja")

    on_check(function (package)
        -- gcc defines __cpp_modules only under -fmodules-ts; other compilers define it unconditionally.
        local snippet = {test = "#ifndef __cpp_modules\n#error no modules\n#endif\nint main() {}"}
        local supported = package:check_cxxsnippets(snippet, {configs = {languages = "c++23"}})
                          or package:check_cxxsnippets(snippet, {configs = {languages = "c++23", force = {cxxflags = "-fmodules-ts"}}})
        assert(supported, "flight needs a C++23 compiler with module support")
    end)

    on_load(function (package)
        if not package:config("shared") then
            package:add("defines", "FLIGHT_STATIC")
        end
    end)

    -- atomic_queue is fetched by flight's CMake and installed next to it; xmake-repo's copy ships no CMake config.
    on_install("linux", "macosx", "windows", "mingw", function (package)
        import("core.base.json")
        import("core.base.semver")
        import("lib.detect.find_tool")
        import("package.tools.cmake")

        local configs = {
            "-DBUILD_TESTING=OFF",
            "-DFLIGHT_BUILD_EXAMPLES=OFF",
            "-DCMAKE_CXX_STANDARD=23",
            "-DBUILD_SHARED_LIBS=" .. (package:config("shared") and "ON" or "OFF"),
            "-DCMAKE_BUILD_TYPE=" .. (package:is_debug() and "Debug" or "Release")
        }
        -- CMake 4.4 still gates `import std` behind this per-release UUID; 4.5 made it stable and ignores it.
        local cmake_tool = find_tool("cmake", {version = true})
        if cmake_tool and cmake_tool.version and semver.compare(cmake_tool.version, "4.5") < 0 then
            table.insert(configs, "-DCMAKE_EXPERIMENTAL_CXX_IMPORT_STD=f35a9ac6-8463-4d38-8eec-5d6008153e7d")
        end
        cmake.install(package, configs)

        -- xmake finds package modules only through modules/<dir>/*.meta-info, not CMake's lib/cxx/miu.
        local modulesdir = path.join(package:installdir(), "modules", "flight")
        for _, file in ipairs(os.files(path.join(package:installdir("lib"), "cxx", "miu", "flight", "*.cppm"))) do
            local source = io.readfile(file):gsub("//[^\n]*", "")
            os.mv(file, modulesdir .. "/")
            local name = source:match("export%s+module%s+([%w_.:]+)%s*;") or source:match("module%s+([%w_.:]+)%s*;")
            json.savefile(path.join(modulesdir, path.basename(file) .. ".meta-info"),
                          {name = name, file = path.join("flight", path.filename(file)),
                           defines = package:config("shared") and {} or {"FLIGHT_STATIC"}})
        end
    end)

    on_test(function (package)
        assert(os.isfile(path.join(package:installdir("lib"), "cmake", "flight", "flightConfig.cmake")))
        assert(os.isfile(path.join(package:installdir(), "modules", "flight", "flight.meta-info")))
    end)

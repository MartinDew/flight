# flight packages

Recipes for installing flight through a package manager. Both build the CMake package
(`find_package(flight CONFIG)` / `flight::flight`) and need a C++23 `import std` toolchain and Ninja.

## xrepo / xmake
```
xrepo add-repo flight https://github.com/MartinDew/flight.git main
xrepo install flight::flight
```
In an `xmake.lua`: `add_repositories("flight https://github.com/MartinDew/flight.git main")` then
`add_requires("flight")`, or `add_requires("flight", {configs = {shared = true}})` for the shared library.
The recipe also installs xmake module metadata, so `import flight;` works with `set_policy("build.c++.modules", true)`.
It needs CMake 4.4 or newer; xmake-repo's `cmake` package stops at 4.3.4, so a system CMake is required for now.

## vcpkg
```
vcpkg install flight --overlay-ports=<path-to>/packages/vcpkg/ports
```
On a new release, bump `version` in `vcpkg.json`, then update `SHA512` in the port (vcpkg prints the expected hash on mismatch).

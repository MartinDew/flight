# flight packages

Recipes for installing flight through a package manager. Both build the CMake package
(`find_package(flight CONFIG)` / `flight::flight`) and need a C++23 `import std` toolchain and Ninja.

## xrepo / xmake
```
xrepo add-repo flight-local <path-to>/packages/xrepo
xrepo install flight-local::flight
```
In an `xmake.lua`: `add_repositories("flight-local <path-to>/packages/xrepo")` then `add_requires("flight")`.

## vcpkg
```
vcpkg install flight --overlay-ports=<path-to>/packages/vcpkg/ports
```
On a new release, bump `version` in `vcpkg.json`, then update `SHA512` in the port (vcpkg prints the expected hash on mismatch).

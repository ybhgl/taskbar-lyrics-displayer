# 与 vcpkg 内置 x64-windows 相同，仅 marisa-trie 改为静态链接：该包在 Windows 上只支持静态库，
# 由 OpenCC 引入并编进 opencc.dll。
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_PROVIDED_FORTRAN ON)

if(PORT STREQUAL "marisa-trie")
    set(VCPKG_LIBRARY_LINKAGE static)
endif()

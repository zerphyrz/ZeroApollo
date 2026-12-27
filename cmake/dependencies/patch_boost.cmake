# CMake 4 refuses source_group(TREE) for files outside of the tree, which Boost.Locale 1.89 relies on.
# It only sorts files in IDEs, so drop it. Runs in the Boost source directory and is safe to repeat.
set(file "libs/locale/CMakeLists.txt")
file(READ "${file}" content)
string(REGEX REPLACE "\nsource_group\\([^\n]*\\)" "" content "${content}")
file(WRITE "${file}" "${content}")

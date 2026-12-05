clang.exe --target=x86_64-pc-windows-msvc -c program.ll -o program.obj
clang-cl.exe /std:c++20 /MT launcher.cpp program.obj legacy_stdio_definitions.lib /Fe:program.exe
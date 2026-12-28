@echo off
rem Profiling build: Tracy client + PDB symbols (CodeView) + frame pointers.
rem Do NOT pass plain "-g" here: DNTOOLS_BUILD_PDB adds "-g -gcodeview" to the app and
rem vendored static libraries; plain "-g" emits DWARF and mixing DWARF+CodeView in the
rem LTO/PDB link crashes ld.lld (LLVM ERROR: cannot debug circular reference to unnamed type).
cmake -S . -B build-profile -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-fno-omit-frame-pointer" -DCMAKE_C_FLAGS="-fno-omit-frame-pointer" -DDNTOOLS_ENABLE_TRACY=ON -DDNTOOLS_BUILD_PDB=ON && cmake --build build-profile

PAUSE

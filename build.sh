#!/bin/sh
# 无 cmake 环境下直接用 c++ 编译并跑测试与示例。
set -e
cd "$(dirname "$0")"
mkdir -p build
CXX="${CXX:-c++}"
$CXX -std=c++17 -O2 -Iinclude src/allocator.cpp src/queue.cpp src/engine.cpp tests/test_matching.cpp -o build/fbt_test
$CXX -std=c++17 -O2 -Iinclude src/allocator.cpp src/queue.cpp src/engine.cpp examples/main.cpp -o build/fbt_demo
echo "--- tests ---"
./build/fbt_test
echo "--- demo ---"
./build/fbt_demo

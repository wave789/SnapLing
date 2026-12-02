#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ -d .deps/usr ]]; then source tools/dev-env.sh; fi
cmake --build build --parallel "${SNAPLING_JOBS:-4}"
# 发布文件名跟随已配置的 CMake 版本，避免同时覆盖旧发行包。
version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' build/CMakeCache.txt)"
: "${version:?找不到 SnapLing 构建版本}"
python3 tools/prepare-paddleocr-runtime.py --output build/paddleocr-runtime
cmake --install build --strip --prefix "$PWD/dist/SnapLing"
python3 tools/bundle-linux.py dist/SnapLing
cp README.md ARCHITECTURE.md BUILD.md TESTING.md LIMITATIONS.md THIRD_PARTY.md LICENSE dist/SnapLing/share/snapling/
tar -C dist -czf "dist/SnapLing-${version}-linux-$(uname -m).tar.gz" SnapLing
# 保留系统资源的可读权限，并从实际构建推导运行库依赖。
(cd build && umask 022 && cpack -G DEB)
cp "build/snapling-${version}-Linux.deb" dist/

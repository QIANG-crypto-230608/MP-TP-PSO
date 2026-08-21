#!/usr/bin/env bash

set -euo pipefail
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/common.sh"

cmake_args=(
  -S "$ARTIFACT_ROOT"
  -B "$BUILD_DIR"
  -DCMAKE_BUILD_TYPE=Release
  -DTP_PMT_DEPS_PREFIX="$DEPS_PREFIX"
)
if [[ -n ${CMAKE_GENERATOR:-} ]]; then
  cmake_args+=(-G "$CMAKE_GENERATOR")
fi

cmake "${cmake_args[@]}"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
echo "Built $BUILD_DIR/main"

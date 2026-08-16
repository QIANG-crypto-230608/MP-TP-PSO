#!/usr/bin/env bash

set -euo pipefail
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/common.sh"

securejoin_src="$THIRD_PARTY_ROOT/src/secure-join"
volepsi_src="$THIRD_PARTY_ROOT/src/volepsi"

mkdir -p "$DEPS_PREFIX"

checkout_revision "$SECUREJOIN_REPOSITORY" "$SECUREJOIN_COMMIT" "$securejoin_src"
replace_revision_once \
  "$securejoin_src/thirdparty/getLibOTe.cmake" \
  657f6da90bff5774a2d01c824e997572d5e8ba00 \
  "$LIBOTE_COMMIT"

if [[ ! -f $DEPS_PREFIX/lib/libsecureJoin.a ]]; then
  (
    cd "$securejoin_src"
    python3 build.py \
      --install="$DEPS_PREFIX" --par="$JOBS" \
      -DFETCH_ALL=ON \
      -DSECUREJOIN_ENABLE_BOOST=ON \
      -DSODIUM_MONTGOMERY=OFF \
      -DENABLE_BITPOLYMUL=OFF
  )
fi

checkout_revision "$VOLEPSI_REPOSITORY" "$VOLEPSI_COMMIT" "$volepsi_src"
replace_revision_once \
  "$volepsi_src/thirdparty/getLibOTe.cmake" \
  36cd7242e085eddba34feaa63733ec4c6ded66c7 \
  "$LIBOTE_COMMIT"

if [[ ! -f $DEPS_PREFIX/lib/libvolePSI.a ]]; then
  (
    cd "$volepsi_src"
    python3 build.py \
      --install="$DEPS_PREFIX" --par="$JOBS" --system \
      -DCMAKE_PREFIX_PATH="$DEPS_PREFIX" \
      -DVOLE_PSI_ENABLE_BOOST=ON \
      -DVOLE_PSI_ENABLE_GMW=ON \
      -DVOLE_PSI_ENABLE_BITPOLYMUL=OFF \
      -DVOLE_PSI_SODIUM_MONTGOMERY=OFF
  )
fi

generated_config="$volepsi_src/out/build/linux/volePSI/config.h"
if [[ -f $generated_config ]]; then
  mkdir -p "$DEPS_PREFIX/include/volePSI"
  cp "$generated_config" "$DEPS_PREFIX/include/volePSI/config.h"
fi

test -f "$DEPS_PREFIX/lib/libsecureJoin.a"
test -f "$DEPS_PREFIX/lib/libvolePSI.a"
echo "Dependencies installed under $DEPS_PREFIX"

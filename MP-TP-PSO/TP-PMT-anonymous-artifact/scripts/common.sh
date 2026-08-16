#!/usr/bin/env bash

set -euo pipefail

ARTIFACT_ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$ARTIFACT_ROOT/VERSIONS.env"

if [[ -z ${JOBS:-} ]]; then
  JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
fi

THIRD_PARTY_ROOT=${THIRD_PARTY_ROOT:-$ARTIFACT_ROOT/third_party}
DEPS_PREFIX=${DEPS_PREFIX:-$THIRD_PARTY_ROOT/install}
BUILD_DIR=${BUILD_DIR:-$ARTIFACT_ROOT/build}

checkout_revision() {
  local repository=$1
  local revision=$2
  local destination=$3

  if [[ ! -d $destination/.git ]]; then
    mkdir -p "$(dirname -- "$destination")"
    git clone --filter=blob:none "$repository" "$destination"
  fi

  if [[ $(git -C "$destination" rev-parse HEAD) == "$revision" ]]; then
    return 0
  fi
  if [[ -n $(git -C "$destination" status --porcelain) ]]; then
    echo "Refusing to change a modified dependency: $destination" >&2
    exit 1
  fi

  git -C "$destination" fetch --quiet origin "$revision"
  git -C "$destination" checkout --quiet --detach "$revision"
}

replace_revision_once() {
  local file=$1
  local old_revision=$2
  local new_revision=$3

  if grep -Fq -- "$new_revision" "$file"; then
    return 0
  fi
  if ! grep -Fq -- "$old_revision" "$file"; then
    echo "Expected dependency revision is missing from $file" >&2
    exit 1
  fi
  sed -i "s/$old_revision/$new_revision/g" "$file"
}

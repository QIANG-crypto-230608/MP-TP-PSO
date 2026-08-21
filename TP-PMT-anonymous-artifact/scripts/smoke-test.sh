#!/usr/bin/env bash

set -euo pipefail
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/common.sh"

binary="$BUILD_DIR/main"
if [[ ! -x $binary ]]; then
  echo "Missing $binary; run scripts/bootstrap.sh first" >&2
  exit 1
fi

run() {
  echo "+ $*"
  "$@"
}

run "$binary" --test tp-pmt   -n 2 -r 256 -i 32 -t 1
run "$binary" --test tp-psd   -n 2 -r 256 -i 32 -t 1
run "$binary" --test tp-psymd -n 2 -r 256 -i 32 -t 1
run "$binary" --test mp-pmt   --zenodo -n 3 -r 256 -i 32
run "$binary" --test mp-pmt2  --zenodo -n 3 -r 256 -i 32
run "$binary" --test mp-psi-agg --protocol mp0 --zenodo -n 2 -r 256 -i 32
run "$binary" --test mp-psi-agg --protocol mp1 --zenodo -n 3 -r 256 -i 32
run "$binary" --test mp-psi-agg --protocol mp2 --zenodo -n 3 -r 256 -i 32

echo "All release protocol entry points passed their functional smoke tests."
echo "The empty triple paths in these small checks select upstream fake triples; see docs/SECURITY.md."

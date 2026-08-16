#!/usr/bin/env bash

set -euo pipefail
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

"$script_dir/bootstrap-deps.sh"
"$script_dir/build.sh"

echo "Bootstrap complete. Run scripts/smoke-test.sh next."

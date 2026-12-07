#!/usr/bin/env bash

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

if ! command -v rg >/dev/null 2>&1; then
  echo "Install ripgrep before running the release checks" >&2
  exit 1
fi

fail=0

if rg -n --hidden \
    --glob '!build/**' --glob '!third_party/src/**' \
    --glob '!third_party/install/**' --glob '!.git/**' \
    '/(home|Users)/' .; then
  echo "Found a machine-specific absolute path" >&2
  fail=1
fi

if rg -n --hidden \
    --glob '!build/**' --glob '!third_party/src/**' \
    --glob '!third_party/install/**' --glob '!.git/**' \
    -- '-----BEGIN ((RSA|EC|DSA|OPENSSH|ENCRYPTED) )?PRIVATE KEY-----' .; then
  echo "Found private key material" >&2
  fail=1
fi

while IFS= read -r path; do
  echo "Found a generated or private artifact: $path" >&2
  fail=1
done < <(find . \
  \( -path './build' -o -path './third_party/src' \
     -o -path './third_party/install' -o -path './.git' \) -prune \
  -o -type f \( -name '.DS_Store' -o -name '._*' -o -name '*.pem' \
                  -o -name '*.key' -o -name '*.p12' -o -name '*.pfx' \
                  -o -name '*.pyc' -o -name '*.tar' -o -name '*.tar.gz' \
                  -o -name '*.zip' \) -print)

if ((fail)); then
  exit 1
fi
echo "Release hygiene checks passed."

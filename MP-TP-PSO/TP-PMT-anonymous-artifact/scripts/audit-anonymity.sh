#!/usr/bin/env bash

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

fail=0

private_patterns=(
  "$(printf '/%s/' 'home')"
  "$(printf '/%s/' 'Users')"
  "$(printf '%s%s' 'paic' 'lab')"
  "$(printf '%s%s' 'qiang' 'liu')"
  "$(printf '%s/%s' 'Documents' 'ql')"
  "$(printf '@%s' 'cau')"
)

for pattern in "${private_patterns[@]}"; do
  if rg -n -i -F --hidden \
      --glob '!build/**' --glob '!third_party/src/**' \
      --glob '!third_party/install/**' --glob '!.git/**' \
      -- "$pattern" .; then
    echo "Found a machine-specific path or private identifier" >&2
    fail=1
  fi
done

if rg -n -i --hidden \
    --glob '!build/**' --glob '!third_party/src/**' \
    --glob '!third_party/install/**' --glob '!.git/**' \
    '[[:alnum:]_.+-]+@(gmail|outlook|hotmail|qq|163|126)\.[[:alpha:]]+' .; then
  echo "Found a personal email address" >&2
  fail=1
fi

private_key_marker=$(printf '%s%s' 'BEGIN ' 'PRIVATE KEY')
if rg -n -F --hidden \
    --glob '!build/**' --glob '!third_party/src/**' \
    --glob '!third_party/install/**' --glob '!.git/**' \
    "$private_key_marker" .; then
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
echo "Anonymity and secret-material audit passed."

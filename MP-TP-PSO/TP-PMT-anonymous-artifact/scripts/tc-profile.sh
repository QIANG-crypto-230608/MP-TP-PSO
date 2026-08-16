#!/usr/bin/env bash

set -euo pipefail

interface=${TC_INTERFACE:-lo}
profile=${1:-show}

case "$profile" in
  lan)
    sudo tc qdisc replace dev "$interface" root netem delay 0.2ms rate 10gbit
    ;;
  1g)
    sudo tc qdisc replace dev "$interface" root netem delay 0.2ms rate 1gbit
    ;;
  100m)
    sudo tc qdisc replace dev "$interface" root netem delay 0.2ms rate 100mbit
    ;;
  clear)
    sudo tc qdisc del dev "$interface" root 2>/dev/null || true
    ;;
  show)
    ;;
  *)
    echo "Usage: $0 lan|1g|100m|show|clear" >&2
    exit 2
    ;;
esac

tc -s qdisc show dev "$interface"

# Reproducing the Final Benchmarks

## Common Controls

Use the following controls for every comparison:

1. Build the pinned dependency stack with `scripts/bootstrap.sh`.
2. Run `scripts/smoke-test.sh` before applying network shaping.
3. Use `--zenodo`, omit `-t` so each primitive receives one worker thread,
   and use identical `-n`, `-r`, and `-i` values across compared protocols.
4. Apply exactly one `tc` profile and record `tc -s qdisc show dev lo`.
5. Run no other benchmark or CPU-intensive job on the host.
6. Use a one-hour timeout per parameter point.

Example:

```bash
mkdir -p results
./scripts/tc-profile.sh 1g

timeout --signal=TERM --kill-after=30s 1h \
  ./build/main --test mp-pmt2 --zenodo -n 8 -r 2^18 -i 1024 \
  > results/mp-pmt2-n8-r18-i1024-1g.log 2>&1

status=$?
tc -s qdisc show dev lo > results/tc-1g.txt
printf '%s\n' "$status" > results/mp-pmt2-n8-r18-i1024-1g.status
./scripts/tc-profile.sh clear
```

Exit status `124` indicates a GNU `timeout` expiration. Stop leftover protocol
processes before reusing the fixed port ranges.

## Parameter Semantics

- `-n`: data-holding parties; `Q` is excluded.
- `-r`: set cardinality per party; decimal, `64K`, and `2^18` are accepted.
- `-i`: target intersection, including explicit zero.
- `--sigma`: generated element capacity in bits, from 1 through 128; default
  and evaluated value is 128.
- `--zenodo`: full logical pair concurrency and one primitive worker thread.

Two-party tests require `-n 2`. MP-TP-PMT-1, MP-TP-PMT-2, and PSI-AGG with
`mp1`/`mp2` accept two or more data-holding parties. PSI-AGG `mp0` requires
exactly two.

## Port Isolation

Default port families are:

```text
mq-ssPMT             22121
OT                    22122
TP-PSymD shuffle      22123
TP-PSymD shares to Q  22124, 22125
MP-TP-PMT-1 base      23000
MP-TP-PMT-2 base      25000
```

Do not execute two benchmark instances with overlapping ranges. Alternative
base ports are available through `--port`, `--ot-port`, `--shuffle-port`,
`--q-share-port`, `--mp-base-port`, and `--mp2-base-port`.

## Measurement Boundary

The printed total is the sum of protocol-stage wall times and application
payload bytes reported by the implementation. Receive-side mirrors are not
added a second time. Synthetic input generation and post-run correctness
validation are outside the total. TCP/IP/Ethernet headers are not included.

Record the complete command, host CPU allocation, dependency revisions,
network profile, exit status, stdout/stderr, and whether secure triple files
were supplied. Never compare a fake-triple functional run with a secure run
without labeling the distinction.

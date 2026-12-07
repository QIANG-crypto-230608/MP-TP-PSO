# MP-TP-PSO

This repository contains the final C++ implementations and benchmark drivers
for the TP-PMT protocol family. It intentionally excludes development
archives, obsolete entry points, build trees, raw results, machine-specific
paths, and the separately modified Zenodo baseline.

Clone the repository and run the commands below from its root directory:

```bash
git clone https://github.com/QIANG-crypto-230608/MP-TP-PSO.git
cd MP-TP-PSO
```

## Included Protocols

| `--test` | Protocol |
| --- | --- |
| `tp-pmt` | Two-party TP-PMT: concrete MPSU mq-ssPMT plus private reconstruction at `Q` |
| `tp-psd` | Two-party private set difference using TP-PMT and chosen-message OT |
| `tp-psymd` | Two-party private symmetric difference using bidirectional mq-ssPMT, OT, and correlated shuffle |
| `mp-pmt` | First multi-party TP-PMT construction using RsOprf, Paxos OKVS, and TP-PMT |
| `mp-pmt2` | Collusion-resistant multi-party TP-PMT construction using linked OPRF/so-OPRF and PEQT |
| `mp-psi-agg` | MP-TP-PSI-AGG using `mp0`, `mp1`, or `mp2` as its membership backend |

All set elements are represented as 128-bit `cryptoTools::block` values. The
benchmark payload domain for PSI-AGG is `Z_2^64`. Party `P_N` associates one
payload with each reference-set element; `Q` receives the intersection and the
sum of the payloads attached to intersecting elements.
The reusable protocol APIs preserve input order; callers must jointly
randomize `P_N`'s element-payload record order before invoking PSI-AGG. The
included benchmark generator already does this.

## Final Evaluation Mode

`--zenodo` selects the scheduling used for the final comparison with the
[Zenodo artifact](https://doi.org/10.5281/zenodo.14752132): every independent
pair job in a protocol stage is eligible to run concurrently, while each
underlying primitive uses one worker thread unless `-t` is explicitly given.
The mapping to the Zenodo parameters is:

```text
Zenodo N  -> -n N       data-holding parties, excluding Q
Zenodo n  -> -r n       set size per party
Zenodo t  -> -i t       intersection size
```

The implementation uses one TCP endpoint for every logical pair channel. It
does not multiplex all participants over one shared connection.

## Platform and Dependencies

The evaluated target is 64-bit Ubuntu Linux with an x86-64 CPU supporting
AES-NI and PCLMULQDQ. Install the system packages first:

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential cmake git pkg-config python3 iproute2 ripgrep \
  libsodium-dev libboost-all-dev libssl-dev libgmp-dev libfmt-dev \
  autoconf libtool nasm
```

Dependency commits are fixed in `VERSIONS.env`. Build everything with:

```bash
./scripts/bootstrap.sh
```

This installs dependencies below `third_party/install` and creates
`build/main`. On a machine that already has the same compatible dependency
stack, reuse it without embedding an absolute path in the repository:

```bash
DEPS_PREFIX=/path/to/install ./scripts/build.sh
```

Compilation parallelism can be controlled independently with `JOBS=8`.

## Functional Check

```bash
./scripts/smoke-test.sh
```

The smoke test exercises all six protocol entry points and all three PSI-AGG
backends with small inputs. Empty mq-ssPMT triple paths select the upstream
functional fake-triple mode; this is suitable only for correctness checks.
See `docs/SECURITY.md` before reporting secure benchmark results.

## Benchmark Commands

Two-party protocols:

```bash
./build/main --test tp-pmt   --zenodo -n 2 -r 2^16 -i 1024
./build/main --test tp-psd   --zenodo -n 2 -r 2^16 -i 1024
./build/main --test tp-psymd --zenodo -n 2 -r 2^16 -i 1024
```

Multi-party TP-PMT protocols:

```bash
./build/main --test mp-pmt  --zenodo -n 4 -r 2^18 -i 1024
./build/main --test mp-pmt2 --zenodo -n 4 -r 2^18 -i 1024
```

PSI-AGG with each backend:

```bash
./build/main --test mp-psi-agg --protocol mp0 --zenodo -n 2 -r 2^16 -i 1024
./build/main --test mp-psi-agg --protocol mp1 --zenodo -n 4 -r 2^16 -i 1024
./build/main --test mp-psi-agg --protocol mp2 --zenodo -n 4 -r 2^16 -i 1024
```

An explicitly supplied `-i 0` runs an empty-intersection test. If `-i` is
omitted, the benchmark default is `max(1,n/16)`.

Each run validates the result, reports every stage's elapsed time and
application communication in MiB (`bytes / 1024 / 1024`), and then prints the
total. Synthetic input generation is outside the reported protocol total.

## Network Emulation

All protocol channels use loopback TCP, so Linux `tc netem` affects the
benchmark. The supplied profiles retain the same 0.2 ms delay parameter and
change only bandwidth:

```bash
./scripts/tc-profile.sh lan    # 10 Gbps
./scripts/tc-profile.sh 1g     # 1 Gbps
./scripts/tc-profile.sh 100m   # 100 Mbps
./scripts/tc-profile.sh show
./scripts/tc-profile.sh clear
```

Run no unrelated loopback experiment at the same time. The `tc` command needs
administrator privileges and affects every process using the selected
interface.

## Repository Layout

```text
src/                    reusable protocol implementations and CLI
test/                   deterministic benchmark inputs and validation
third_party/mpsu/       minimal attributed mq-ssPMT/shuffle source subset
scripts/                dependency, build, smoke-test, tc, and audit helpers
docs/                   security and reproduction notes
```

## Release Hygiene

Run `./scripts/audit-release.sh` before publishing changes. It checks for
machine-specific paths, private-key material, and generated files that should
not be committed. Author names and public contact information are permitted.
The script is a basic hygiene check, not a comprehensive secret scanner or a
security audit. Keep credentials and one-time preprocessing material out of
version control.

This is a research prototype, not a hardened production deployment. See
`docs/SECURITY.md` for the threat model and preprocessing requirements, and
`THIRD_PARTY_NOTICES.md` for dependency attribution.

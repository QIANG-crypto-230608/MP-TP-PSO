# Security and Execution Scope

## Threat Model

The implementations are research prototypes for the semi-honest setting
described by the corresponding protocols. MP-TP-PMT-1 excludes collusion
between its final two data-holding parties. MP-TP-PMT-2 links only the OPRF
and shared-output OPRF instances that use the same `Q` key and is intended for
the stronger collusion setting described by that construction.

## Linked OPRF in MP-TP-PMT-2

For every `P_i`, `Q` generates one `AltModPrf` key. The `Q -> P_i` linked OPRF
uses secureJoin `AltModWPrf`; after the protocol, `Q` opens only its output
share to `P_i`. Combined with the receiver share, this reveals exactly the PRF
value prescribed by the OPRF functionality and does not reveal the key.

The `Q/P_N` shared-output OPRF reuses that key but does not open either share:
`Q` retains `z` and `P_N` retains `z_tilde`, with
`z XOR z_tilde = F_k(x)`. All other party-to-party OPRFs and the final PEQT
use independent volePSI RsOprf executions.

## TP-PMT Reconstruction

The mq-ssPMT output shares are not broadcast. `Q` generates a Curve25519
sealed-box public key; each data-holding party seals its share to `Q`, and only
`Q` reconstructs the membership vector. The benchmark uses libsodium's
`crypto_box_seal` interface.

## MP-TP-PSI-AGG Selection

As with the other protocol entry points, the reusable function preserves the
caller's input order. Its interface therefore requires `P_N` to randomly
permute its reference elements and payloads together before the call. The
benchmark input generator satisfies this precondition. For coordinate `j`,
the OT messages are `(bottom, r_j)` and `(x_j, r_j + y_j)`, where the masks
are uniform in `Z_2^64` subject to their sum being zero. Consequently, `Q`
recovers the selected reference elements and the aggregate payload, but not
the unselected elements or individual payloads.

The concrete chosen-message OT carries two 128-bit components per branch. A
SoftSpoken random-OT seed is expanded into independent element and payload
pads with domain-separated keyed BLAKE2b (`crypto_generichash`). Reusing the
same pad for both tuple components would reveal their XOR and is deliberately
avoided.

## Boolean Triples

The bundled MPSU code falls back to fake Boolean triples when a triple path is
empty, missing, truncated, or otherwise unreadable. Fake triples preserve the
functional data flow but provide no secure preprocessing. Therefore:

- `scripts/smoke-test.sh` is a correctness check, not a secure benchmark.
- TP-PMT and TP-PSD require one correctly paired sender/receiver triple stream.
- TP-PSymD invokes mq-ssPMT in both directions and requires two independent
  pairs of triple streams. No stream may be reused between roles or runs.
- A secure run must check the program output and reject every occurrence of
  `using fake triples` or `Error opening file`.

Pass the streams with:

```bash
--p1-triple PATH --p2-triple PATH
```

For TP-PSymD also pass:

```bash
--rev-p1-triple PATH --rev-p2-triple PATH
```

Triple generation and secure distribution are preprocessing responsibilities
and are not silently synthesized by this artifact.

## Shuffle Preprocessing

TP-PSymD uses the SK-MPSU correlated shuffle. The single-process benchmark
generates both correlation shares to emulate trusted preprocessing and reports
that generation as an offline stage. A distributed execution must provision
each party with only its own correlation share.

## Channels

The executable uses raw localhost TCP so that `tc netem` can shape the same
traffic measured in the evaluation. Raw TCP does not authenticate or encrypt
the channel. A deployment must provide authenticated confidential channels,
for example TLS, IPsec, or an equivalent mechanism consistent with the model.

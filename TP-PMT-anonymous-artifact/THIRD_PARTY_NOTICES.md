# Third-Party Software

The artifact bundles only the MPSU source files required by mq-ssPMT, LowMC,
GMW circuit construction, and the correlated shuffle. Their original licenses
are retained in the corresponding directories.

| Component | Pinned revision | Use |
| --- | --- | --- |
| [lx-1234/MPSU](https://github.com/lx-1234/MPSU) | `6fd757834e3024e37a3bf60234f32a95a3dadf07` | mq-ssPMT, ssVODM, LowMC, and circuit helpers |
| [real-world-cryptography/MPSU](https://github.com/real-world-cryptography/MPSU) | `be1312996730a0f6c438276e7e4d15f9c3ff44e4` | SK-MPSU correlated shuffle |
| [Visa-Research/secure-join](https://github.com/Visa-Research/secure-join) | `df62f360df0c2dfb8288f8f7b99ccf3472318e87` | linked shared-output OPRF in MP-TP-PMT-2 |
| [ladnir/volepsi](https://github.com/ladnir/volepsi) | `59e06bca81a3287257522cd261bad71e37780642` | RsOprf, Paxos OKVS, and GMW |
| [osu-crypto/libOTe](https://github.com/osu-crypto/libOTe) | `d21bc4d7aae941e276b92615252fd1760c902890` | base OT and SoftSpoken OT extension |
| [libsodium](https://github.com/jedisct1/libsodium) | system package | sealed-box delivery to the output party |

The dependency bootstrap fetches the unbundled projects at the revisions in
`VERSIONS.env`. Those projects remain governed by their upstream licenses.
Public upstream author and project names are attribution, not artifact-author
identity.

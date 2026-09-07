# Mosaic Third-Party Notices

Mosaic uses and interoperates with third-party software. Those components are **not** relicensed by the Mosaic Community, Commercial, or Private Preview licenses.

The authoritative provenance matrix is maintained in [`docs/LICENSING.md`](docs/LICENSING.md). Complete redistributable license texts and upstream notices are stored under [`third_party/licenses/`](third_party/licenses/) where required.

## Distribution rule

Every Mosaic distribution channel — Community, Commercial, Private Preview, internal release candidates, and enterprise/OEM builds — must preserve the license and attribution material required by the third-party components actually included in that build.

A commercial agreement may grant proprietary rights only to Mosaic-owned material for which the applicable Licensor owns or controls relicensing rights. It does not remove or narrow rights granted directly by third-party licenses.

## Currently tracked components

See `docs/LICENSING.md` for the current verified list, including the integration model and pinned upstream revision where applicable. The repository currently tracks components and references such as ANGLE, MoltenVK, StikJIT, SwiftTerm, libxpc-derived transport material, Apple open-source references, and other platform/dependency material documented there.

This summary is intentionally not a substitute for the component-specific license text.

## Adapted excerpts

When Mosaic incorporates or adapts source code under a permissive third-party license:

1. preserve the original copyright/license header when required;
2. add a prominent notice that Mosaic modified the file when the upstream license requires it;
3. record upstream repository, revision, path, license, and integration model in `docs/LICENSING.md`;
4. include the complete upstream license and applicable NOTICE text under `third_party/licenses/`; and
5. do not label the third-party-derived portion as exclusively Mosaic-owned.

## Release audit

Before external distribution, release tooling or a maintainer should verify that the exact dependency set present in the build matches this repository's provenance records and packaged license material.
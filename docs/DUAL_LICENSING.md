# Mosaic Dual-Licensing Model

This document defines the intended licensing architecture for Mosaic-owned code. It is a project policy document, not a replacement for the applicable license text.

## Goals

Mosaic is designed to support three distribution channels without maintaining separate incompatible codebases:

1. **Private Preview** — non-public prerelease builds for invited testers and supporters under `LICENSE-PRIVATE-PREVIEW.md`.
2. **Community** — source releases designated by the project as Community releases under `AGPL-3.0-only`.
3. **Commercial** — Mosaic-owned code licensed under `LICENSE-COMMERCIAL.md` plus an applicable Order Form or signed commercial agreement.

The same Mosaic-owned source may be offered under more than one license when the Licensor owns or controls the rights required to do so.

## Community licensing

Community releases of Mosaic-owned source are intended to remain available under **GNU Affero General Public License v3.0 only (`AGPL-3.0-only`)**.

A recipient who validly receives a Community release under AGPL retains the rights granted by that license for that release. A later commercial program does not revoke those open-source rights.

## Commercial licensing

Organizations that do not want to operate under AGPL obligations may obtain separate commercial rights for Mosaic-owned code from an authorized Licensor.

Commercial scope is defined by an Order Form or signed agreement and may include, for example:

- internal deployment;
- source access;
- private modifications;
- redistribution or OEM rights;
- embedding in proprietary products;
- support and maintenance;
- security response commitments; and
- negotiated warranty, indemnity, and liability terms.

No commercial license can grant proprietary rights over software that Mosaic does not own or control.

## Private Preview

Private Preview builds are prerelease testing artifacts, not Community releases unless expressly designated otherwise. Access may be tied to an invitation, supporter program, sponsorship, Patreon tier, or other authorized testing program.

The Preview license restricts redistribution of Mosaic-owned prerelease material while preserving any independent rights supplied by third-party licenses.

## Third-party software

Third-party code is never relicensed merely because it is included in Mosaic.

Every third-party dependency or adapted excerpt must have:

- verified provenance;
- a recorded upstream revision when practical;
- its applicable license text under `third_party/licenses/` when redistribution requires it;
- required copyright and attribution notices;
- modification notices where required; and
- an entry in `docs/LICENSING.md`.

Commercial distributions must ship the same required third-party notices as Community distributions.

## Contributions and relicensing rights

Dual licensing only remains practical if Mosaic has sufficient rights to offer contributed code under both Community and commercial terms.

External contributions therefore require the Mosaic Contributor License Agreement before merge. The contributor keeps copyright while granting the project broad copyright and patent permissions, including permission to sublicense the contribution under open-source and commercial Mosaic licenses.

A pull request alone is not treated as a copyright assignment.

Until an automated CLA workflow exists, maintainers must not merge an external contribution unless the contributor has accepted the CLA in a durable written form.

## File-level licensing

Mosaic-owned source files should continue to use their project SPDX identifier as appropriate for the Community source tree. A commercial customer receives separate rights by contract; commercial licensing does not require stripping SPDX metadata from the source.

Files containing adapted third-party code must retain the notices required by the upstream license and clearly record that Mosaic modified the file. Such files should not be represented as wholly Mosaic-owned.

## Release checklist

Before any public Community release or external commercial binary distribution:

1. audit the repository's copyright ownership and accepted contributor agreements;
2. verify every third-party dependency and adapted excerpt in `docs/LICENSING.md`;
3. ensure all required third-party license texts and NOTICE material are packaged;
4. confirm that source/header notices accurately distinguish Mosaic-owned and third-party material;
5. verify which exact source revision corresponds to the distributed build;
6. publish the Community source required by AGPL when distributing under the Community license;
7. use an executed commercial Order Form for customers receiving proprietary commercial rights; and
8. obtain jurisdiction-specific legal review for the final external commercial and Preview terms.

## No automatic relicensing

Moving a file, linking it into another target, vendoring it, or placing it under `src/` does not change its copyright owner or license. Licensing decisions must follow provenance and actual rights, not repository layout.
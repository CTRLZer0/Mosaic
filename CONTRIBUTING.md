# Contributing to Mosaic

Mosaic welcomes technically rigorous contributions, but its licensing model requires clear provenance and relicensing rights before external code can be merged.

## Contributor License Agreement

External contributors must accept the Mosaic Contributor License Agreement in `docs/legal/CONTRIBUTOR_LICENSE_AGREEMENT.md` before a contribution is merged.

The CLA does **not** transfer ownership of your copyright. It grants the Mosaic project sufficient rights to:

- include and modify the contribution;
- distribute Community releases under AGPL-3.0-only;
- offer Mosaic-owned/contributed portions under commercial Mosaic licenses;
- maintain private prerelease/testing distributions; and
- enforce or defend the rights granted for the contribution.

Until an automated CLA-signing workflow is configured, maintainers must obtain durable written acceptance of the CLA before merging an external contribution.

## Original work and provenance

By contributing, you must be able to identify where the code came from and have the right to submit it.

Do not submit:

- proprietary code you are not authorized to relicense;
- copied Apple SDK implementation source or other confidential platform source;
- code whose license is incompatible with the proposed integration model;
- generated code whose training/source restrictions prevent redistribution; or
- adapted third-party code without preserving required copyright, license, attribution, NOTICE, and modification notices.

When adapting permissively licensed third-party code, include the upstream project, exact revision/path when practical, license, and a short description of the changes in the pull request. Update `docs/LICENSING.md` and `third_party/licenses/` when required.

## License boundaries

Mosaic-owned Community source is licensed under `AGPL-3.0-only`. Third-party components retain their original licenses. A commercial Mosaic license covers only material for which the applicable Licensor owns or controls the necessary relicensing rights.

See:

- `LICENSE`
- `LICENSE-COMMERCIAL.md`
- `LICENSE-PRIVATE-PREVIEW.md`
- `docs/DUAL_LICENSING.md`
- `docs/LICENSING.md`

## Engineering expectations

Contributions should follow Mosaic's existing architecture rather than introducing application-specific parallel runtimes where an existing subsystem can be extended. New behavior should include deterministic tests where practical and preserve subsystem boundaries for loader, execution, compatibility, VFS, WindowServer, input, graphics, and platform adapters.

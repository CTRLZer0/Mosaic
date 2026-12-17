# Contributing to Mosaic

Mosaic welcomes technically rigorous contributions. All contributions must have clear provenance and be compatible with Mosaic's `AGPL-3.0-only` license.

## Original work and provenance

By contributing, you must be able to identify where the code came from and have the right to submit it.

Do not submit:

- proprietary code you are not authorized to contribute;
- copied Apple SDK implementation source or other confidential platform source;
- code whose license is incompatible with `AGPL-3.0-only`;
- generated code whose training/source restrictions prevent redistribution; or
- adapted third-party code without preserving required copyright, license, attribution, NOTICE, and modification notices.

When adapting permissively licensed third-party code, include the upstream project, exact revision/path when practical, license, and a short description of the changes in the pull request. Update `docs/LICENSING.md` and `third_party/licenses/` when required.

## License boundaries

Mosaic-owned source is licensed under `AGPL-3.0-only`. Third-party components retain their original licenses.

See:

- `LICENSE`
- `docs/LICENSING.md`

## Engineering expectations

Contributions should follow Mosaic's existing architecture rather than introducing application-specific parallel runtimes where an existing subsystem can be extended. New behavior should include deterministic tests where practical and preserve subsystem boundaries for loader, execution, compatibility, VFS, WindowServer, input, graphics, and platform adapters.

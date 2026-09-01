# ADR 0009 — Virtual CLI runtime for process-restricted guests

**Status:** Accepted for initial implementation  
**Date:** 2026-08-27

## Context

Desktop macOS applications frequently assume that `/bin/sh`, command-line utilities, `system()`, `popen()` and eventually `posix_spawn()` are available. This is especially important for developer tools and agent-style applications such as Codex, which treat terminal execution as part of the application runtime rather than as an optional UI feature.

Mosaic cannot map that assumption directly onto iOS. A guest loaded inside the Mosaic AOT runner shares the iOS process and sandbox, and ordinary child-process creation is restricted. Falling back to the host's executable namespace would also break Mosaic's isolation model and make behavior device-dependent.

## Decision

Mosaic provides a bounded **in-process virtual CLI runtime** in `src/process`.

The runtime parses a deliberately useful shell subset and executes known commands as native Mosaic builtins. Unknown commands return shell-compatible status `127`; they are never forwarded to an arbitrary host executable.

The first compatibility surface supports:

- shell entry points: `sh`, `bash`, `zsh` with `-c`;
- shell composition: quoting, escapes, environment expansion, `;`, newlines, `&&`, `||`, pipelines, `<`, `>`, `>>`;
- environment and discovery: `env`, `printenv`, `export`, `unset`, `command`, `type`, `which`, `pwd`, `cd`;
- filesystem utilities: `ls`, `cat`, `mkdir`, `rmdir`, `touch`, `cp`, `mv`, `rm`, `stat`, `readlink`, `realpath`, `basename`, `dirname`;
- text utilities: `grep`, `head`, `tail`, `sort`, `uniq`, `wc`, `echo`, `printf`;
- system predicates/information: `true`, `false`, `test`, `[`, `date`, `id`, `whoami`, `uname`.

`MosaicSys` interposes `system()`, `popen()` and `pclose()` and routes them into this runtime. `popen()` is intentionally read-only and synchronous in the first revision.

## Isolation and resource policy

Every command executes under a configured virtual root and working directory. Path resolution rejects lexical traversal and symlink resolution outside that root. Destructive operations reject the virtual root itself.

The parser and executor also impose explicit limits on command bytes, argument count, command-chain length, input size and output size. There is no command substitution, background execution, arbitrary host fallback or implicit network access in this layer.

## Provider boundary

This ADR does **not** make every desktop executable a builtin. Larger tools should use dedicated providers while preserving the same command surface. Expected follow-up providers include:

1. Git provider (`git status`, `diff`, `rev-parse`, `ls-files`, commit/index operations), preferably backed by a reusable Git engine rather than shelling out.
2. Network tools (`curl`, `ssh`) through explicit Mosaic networking providers.
3. Language/toolchain providers (`python`, `node`, compilers) where their runtimes can be embedded or translated safely.
4. A virtual `posix_spawn`/`exec` process table and PTY/session model for applications that require asynchronous child-process semantics.

The terminal UI is therefore a consumer of the process layer, not the implementation of it.

## Consequences

Applications using common shell glue can make progress on iOS without creating real child processes. Behavior is deterministic and testable, and future command providers can be added behind one execution contract.

The compatibility subset is intentionally incomplete. Scripts that require command substitution, job control, PTYs, signals, asynchronous processes or unsupported executables must receive an explicit unsupported/not-found result until those process semantics are implemented.

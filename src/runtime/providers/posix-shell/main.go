// Mosaic — embedded POSIX shell engine.
// Copyright (C) 2026 seregonwar and Mosaic contributors.
// License: GNU Affero General Public License v3.0
// SPDX-License-Identifier: AGPL-3.0-only
//
// Module: mvdan/sh interpreter with external execution delegated to Mosaic.
// Changelog:
// - 2026-08-30: derive host/guest boundaries from the invocation environment so
//               nested sh commands retain the caller's VFS root.
// - 2026-08-29: route command -v through Mosaic and normalize host/guest cwd boundaries.
package main

/*
#include <stdint.h>
#include <stdlib.h>

typedef enum MosaicBrokerStream {
    MOSAIC_BROKER_STDOUT = 1,
    MOSAIC_BROKER_STDERR = 2,
} MosaicBrokerStream;

typedef int (*MosaicBrokerWriteCallback)(void* context,
                                         MosaicBrokerStream stream,
                                         const void* bytes,
                                         size_t length);

typedef struct MosaicBrokerRequest {
    int argc;
    const char* const* argv;
    const char* const* envp;
    const char* cwd;
    const void* stdin_bytes;
    size_t stdin_length;
    MosaicBrokerWriteCallback write;
    void* write_context;
} MosaicBrokerRequest;

typedef int (*MosaicBrokerRunFunction)(void* context,
                                       const MosaicBrokerRequest* request);

typedef struct MosaicCommandBrokerV1 {
    unsigned abi_version;
    void* context;
    MosaicBrokerRunFunction run;
} MosaicCommandBrokerV1;

extern int mosaicShellWrite(uintptr_t handle, int stream, void* bytes, size_t length);
extern int mosaic_posix_shell_take_signal(void* invocation);

static int mosaic_shell_write_bridge(void* context, MosaicBrokerStream stream,
                                     const void* bytes, size_t length) {
    return mosaicShellWrite((uintptr_t)context, (int)stream, (void*)bytes, length);
}

static int mosaic_shell_broker_run(MosaicCommandBrokerV1* broker,
                                   int argc, const char* const* argv,
                                   const char* const* envp, const char* cwd,
                                   const void* stdin_bytes, size_t stdin_length,
                                   uintptr_t writer_handle) {
    if (broker == NULL || broker->abi_version != 1 || broker->run == NULL) return 126;
    MosaicBrokerRequest request = {
        argc, argv, envp, cwd,
        stdin_bytes, stdin_length,
        mosaic_shell_write_bridge, (void*)writer_handle
    };
    return broker->run(broker->context, &request);
}
*/
import "C"

import (
    "context"
    "errors"
    "io"
    "io/fs"
    "os"
    "path/filepath"
    "runtime/cgo"
    "strings"
    "unsafe"

    "mvdan.cc/sh/v3/expand"
    "mvdan.cc/sh/v3/interp"
    "mvdan.cc/sh/v3/syntax"
)

const mosaicCommandVMarker = "__mosaic_command_v"

type shellWriters struct {
    stdout io.Writer
    stderr io.Writer
}

func guestRoot(env expand.Environ) string {
    if env != nil {
        if root := env.Get("MOSAIC_CLI_ROOT").String(); root != "" {
            return filepath.Clean(root)
        }
    }
    root := os.Getenv("MOSAIC_CLI_ROOT")
    if root == "" {
        return "/"
    }
    return filepath.Clean(root)
}

func pathInside(root, child string) (string, bool) {
    rel, err := filepath.Rel(root, child)
    if err != nil || rel == ".." || strings.HasPrefix(rel, "../") {
        return "", false
    }
    return rel, true
}

// The C++ provider must chdir to a real directory because mvdan's Runner.Dir
// validates it through the host filesystem. Convert that host directory back
// into a guest path whenever it crosses the Mosaic command broker boundary.
func hostDirToGuest(env expand.Environ, dir string) (string, error) {
    root := guestRoot(env)
    clean := filepath.Clean(dir)
    if root != "/" {
        if rel, ok := pathInside(root, clean); ok {
            if rel == "." {
                return "/", nil
            }
            return "/" + filepath.ToSlash(rel), nil
        }
    }
    if filepath.IsAbs(clean) {
        // A directory already expressed in the virtual namespace is valid as
        // long as normal lexical cleanup cannot climb above '/'.
        return filepath.Clean("/" + strings.TrimPrefix(clean, "/")), nil
    }
    return "", os.ErrPermission
}

func guestToHost(env expand.Environ, dir, path string) (string, error) {
    if path == "/dev/null" {
        return path, nil
    }
    root := guestRoot(env)
    guestDir, err := hostDirToGuest(env, dir)
    if err != nil {
        return "", err
    }
    guest := path
    if !filepath.IsAbs(guest) {
        guest = filepath.Join(guestDir, guest)
    }
    guest = filepath.Clean("/" + strings.TrimPrefix(guest, "/"))
    host := filepath.Join(root, strings.TrimPrefix(guest, "/"))
    if _, ok := pathInside(root, host); !ok {
        return "", os.ErrPermission
    }
    return host, nil
}

func environmentPairs(env expand.Environ) []string {
    pairs := make([]string, 0, 64)
    env.Each(func(name string, variable expand.Variable) bool {
        if !variable.IsSet() {
            return true
        }
        // mvdan forwards exported variables through Each. Keeping all declared
        // values here is harmless for the isolated child and preserves script
        // compatibility with temporary assignments.
        pairs = append(pairs, name+"="+variable.String())
        return true
    })
    return pairs
}

func cStrings(values []string) (**C.char, func()) {
    if len(values) == 0 {
        block := C.calloc(1, C.size_t(unsafe.Sizeof(uintptr(0))))
        return (**C.char)(block), func() { C.free(block) }
    }
    block := C.calloc(C.size_t(len(values)+1), C.size_t(unsafe.Sizeof(uintptr(0))))
    slice := unsafe.Slice((**C.char)(block), len(values)+1)
    for index, value := range values {
        slice[index] = C.CString(value)
    }
    cleanup := func() {
        for index := range values {
            C.free(unsafe.Pointer(slice[index]))
        }
        C.free(block)
    }
    return (**C.char)(block), cleanup
}

func stdinBytes(reader io.Reader) ([]byte, error) {
    if reader == nil {
        return nil, nil
    }
    if file, ok := reader.(*os.File); ok && file.Fd() == os.Stdin.Fd() {
        // Interactive top-level commands are launched directly by Mosaic's
        // terminal process path. Do not consume the terminal to EOF here.
        return nil, nil
    }
    return io.ReadAll(io.LimitReader(reader, 16*1024*1024+1))
}

// mvdan implements `command -v` internally with host os.Stat/LookPath. That is
// incorrect for Mosaic because package commands live in ToolRegistry rather
// than the host PATH. Rewrite only the lookup form into a private external
// command; the execution middleware below translates it back to Mosaic's
// reserved `command -v` builtin through CommandBroker.
func mosaicCallHandler(bashCompatibility bool) interp.CallHandlerFunc {
    return func(_ context.Context, args []string) ([]string, error) {
        if len(args) >= 3 && args[0] == "command" && args[1] == "-v" {
            rewritten := make([]string, 1, len(args)-1)
            rewritten[0] = mosaicCommandVMarker
            rewritten = append(rewritten, args[2:]...)
            return rewritten, nil
        }
        // mvdan/sh deliberately does not implement Bash's pseudo-signal RETURN.
        // Installers commonly use it only for function-local cleanup. Treat
        // registering/clearing that pseudo-trap as a successful no-op in Bash
        // mode rather than aborting the entire script with exit status 2.
        if bashCompatibility && len(args) >= 2 && args[0] == "trap" &&
            args[len(args)-1] == "RETURN" {
            return []string{":"}, nil
        }
        return args, nil
    }
}

func brokerMiddleware(broker *C.MosaicCommandBrokerV1) func(interp.ExecHandlerFunc) interp.ExecHandlerFunc {
    return func(next interp.ExecHandlerFunc) interp.ExecHandlerFunc {
        return func(ctx context.Context, args []string) error {
            if broker == nil || len(args) == 0 {
                return next(ctx, args)
            }
            hc := interp.HandlerCtx(ctx)
            input, err := stdinBytes(hc.Stdin)
            if err != nil {
                return err
            }
            if len(input) > 16*1024*1024 {
                return errors.New("mosaic shell: child stdin exceeds 16 MiB")
            }

            brokerArgs := args
            if args[0] == mosaicCommandVMarker {
                brokerArgs = make([]string, 2, len(args)+1)
                brokerArgs[0] = "command"
                brokerArgs[1] = "-v"
                brokerArgs = append(brokerArgs, args[1:]...)
            }

            argv, freeArgv := cStrings(brokerArgs)
            defer freeArgv()
            envValues := environmentPairs(hc.Env)
            envp, freeEnv := cStrings(envValues)
            defer freeEnv()
            guestCwd, err := hostDirToGuest(hc.Env, hc.Dir)
            if err != nil {
                return err
            }
            cwd := C.CString(guestCwd)
            defer C.free(unsafe.Pointer(cwd))

            writers := cgo.NewHandle(shellWriters{stdout: hc.Stdout, stderr: hc.Stderr})
            defer writers.Delete()
            var inputPtr unsafe.Pointer
            if len(input) != 0 {
                inputPtr = unsafe.Pointer(&input[0])
            }
            status := int(C.mosaic_shell_broker_run(
                broker,
                C.int(len(brokerArgs)),
                (**C.char)(argv),
                (**C.char)(envp),
                cwd,
                inputPtr,
                C.size_t(len(input)),
                C.uintptr_t(writers),
            ))
            if status == 0 {
                return nil
            }
            if status > 0 && status <= 255 {
                return interp.ExitStatus(uint8(status))
            }
            return interp.ExitStatus(126)
        }
    }
}

func openHandler(ctx context.Context, path string, flag int, perm os.FileMode) (io.ReadWriteCloser, error) {
    hc := interp.HandlerCtx(ctx)
    host, err := guestToHost(hc.Env, hc.Dir, path)
    if err != nil {
        return nil, &os.PathError{Op: "open", Path: path, Err: err}
    }
    file, err := os.OpenFile(host, flag, perm)
    if err != nil {
        return nil, &os.PathError{Op: "open", Path: path, Err: err}
    }
    return file, nil
}

func readDirHandler(ctx context.Context, path string) ([]fs.DirEntry, error) {
    hc := interp.HandlerCtx(ctx)
    host, err := guestToHost(hc.Env, hc.Dir, path)
    if err != nil {
        return nil, &os.PathError{Op: "readdir", Path: path, Err: err}
    }
    entries, err := os.ReadDir(host)
    if err != nil {
        return nil, &os.PathError{Op: "readdir", Path: path, Err: err}
    }
    return entries, nil
}

func statHandler(ctx context.Context, path string, follow bool) (fs.FileInfo, error) {
    hc := interp.HandlerCtx(ctx)
    host, err := guestToHost(hc.Env, hc.Dir, path)
    if err != nil {
        return nil, &os.PathError{Op: "stat", Path: path, Err: err}
    }
    if follow {
        return os.Stat(host)
    }
    return os.Lstat(host)
}

func accessHandler(ctx context.Context, path string, mode interp.AccessMode) error {
    info, err := statHandler(ctx, path, true)
    if err != nil {
        return err
    }
    permissions := info.Mode().Perm()
    if mode&interp.AccessRead != 0 && permissions&0400 == 0 {
        return os.ErrPermission
    }
    if mode&interp.AccessWrite != 0 && permissions&0200 == 0 {
        return os.ErrPermission
    }
    if mode&interp.AccessExec != 0 && permissions&0100 == 0 {
        return os.ErrPermission
    }
    return nil
}

//export mosaicShellWrite
func mosaicShellWrite(handle C.uintptr_t, stream C.int, bytes unsafe.Pointer, length C.size_t) C.int {
    if length == 0 {
        return 0
    }
    writers := cgo.Handle(handle).Value().(shellWriters)
    data := C.GoBytes(bytes, C.int(length))
    var err error
    if stream == C.MOSAIC_BROKER_STDERR {
        _, err = writers.stderr.Write(data)
    } else {
        _, err = writers.stdout.Write(data)
    }
    if err != nil {
        return -1
    }
    return 0
}

//export mosaic_posix_shell_run
func mosaic_posix_shell_run(source *C.char, sourceName *C.char, dir *C.char, dialect C.int,
    argc C.int, argv **C.char, envc C.int, envp **C.char,
    broker *C.MosaicCommandBrokerV1, invocation unsafe.Pointer) C.int {
    if source == nil {
        return 2
    }
    script := C.GoString(source)
    name := "stdin"
    if sourceName != nil {
        name = C.GoString(sourceName)
    }
    cwd := "/"
    if dir != nil {
        cwd = C.GoString(dir)
    }

    args := unsafe.Slice(argv, int(argc))
    params := make([]string, 0, len(args))
    for _, value := range args {
        if value != nil {
            params = append(params, C.GoString(value))
        }
    }
    envValues := make([]string, 0, int(envc))
    if envp != nil && envc > 0 {
        values := unsafe.Slice(envp, int(envc))
        for _, value := range values {
            if value != nil {
                envValues = append(envValues, C.GoString(value))
            }
        }
    }

    language := syntax.LangPOSIX
    bashCompatibility := dialect == 1
    if bashCompatibility {
        language = syntax.LangBash
    }
    parser := syntax.NewParser(syntax.Variant(language))
    program, err := parser.Parse(strings.NewReader(script), name)
    if err != nil {
        _, _ = os.Stderr.WriteString(err.Error() + "\n")
        return 2
    }

    options := []interp.RunnerOption{
        interp.Dir(cwd),
        interp.Env(expand.ListEnviron(envValues...)),
        interp.StdIO(os.Stdin, os.Stdout, os.Stderr),
        interp.Params(append([]string{"--"}, params...)...),
        interp.CallHandler(mosaicCallHandler(bashCompatibility)),
        interp.ExecHandlers(brokerMiddleware(broker)),
        interp.OpenHandler(openHandler),
        interp.ReadDirHandler2(readDirHandler),
        interp.StatHandler(statHandler),
        interp.AccessHandler(accessHandler),
    }
    runner, err := interp.New(options...)
    if err != nil {
        _, _ = os.Stderr.WriteString(err.Error() + "\n")
        return 2
    }
    runner.SignalPoll = func() int { return int(C.mosaic_posix_shell_take_signal(invocation)) }
    if err = runner.Run(context.Background(), program); err != nil {
        var status interp.ExitStatus
        if errors.As(err, &status) {
            return C.int(status)
        }
        _, _ = os.Stderr.WriteString(err.Error() + "\n")
        return 1
    }
    return 0
}

func main() {}

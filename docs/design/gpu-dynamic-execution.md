# GPU Dynamic Execution Engine

Status: experimental research prototype

## Goal

Mosaic needs a dynamic execution path for workloads that normally depend on JIT or hardware virtualization while iOS/iPadOS does not expose arbitrary writable+executable CPU memory to ordinary applications and does not expose Hypervisor.framework.

The GPU execution engine explores a different contract: dynamic guest work is lowered to Mosaic IR stored as data, while a public Metal compute pipeline executes that IR. No guest bytes are ever mapped as CPU executable pages.

This is not an attempt to treat GPU memory as executable ARM64 memory. Metal remains the only authority that creates GPU executable code.

## Why Metal is technically interesting

Apple's public Metal API provides several primitives that make a more advanced tier possible:

- `MTLDevice::newLibraryWithSource` can compile Metal source at runtime.
- Metal libraries are compiled to Metal IR and then to a GPU-specific binary by the system compiler.
- `MTLStorageModeShared` allows CPU and GPU to access the same system-memory-backed resource on Apple GPUs, subject to synchronization.
- visible function tables expose callable shader functions through GPU function pointers.
- function stitching can construct new functions from precompiled functions at runtime.
- indirect command buffers include indirect compute commands and can reduce CPU submission overhead.
- compute pipeline state reports `threadExecutionWidth`; scheduling must use the live device width instead of assuming a SIMD width.

Relevant Apple documentation:

- https://developer.apple.com/documentation/metal/mtldevice/makelibrary(source:options:)
- https://developer.apple.com/documentation/metal/metal-libraries
- https://developer.apple.com/documentation/metal/mtlstoragemode/shared
- https://developer.apple.com/documentation/metal/mtlvisiblefunctiontable
- https://developer.apple.com/documentation/metal/mtlindirectcomputecommand
- https://developer.apple.com/documentation/metal/mtlcomputepipelinestate/threadexecutionwidth

## Architecture

```text
                 guest dynamic code / virtual CPU
                              |
                         frontend decoder
                              |
                         Mosaic micro-IR
                              |
                   execution-policy scheduler
                    /          |          \
                   /           |           \
           CPU interpreter   AOT tier    Metal tier
                                            |
                                  shared guest state
                                            |
                                  public Metal compute
```

The engine is intentionally independent from the hypervisor facade. A future microVM, x86/ARM DBT backend, WASM engine, emulator, or language runtime adapter can all target the same IR contract.

## Execution tiers

### Tier 0: fixed Metal IR interpreter

The first implementation uses one pre-defined compute kernel. Guest code is represented only as `MicroOp` data in an `MTLBuffer`. This proves correctness and the absence of CPU executable-memory requirements, but it is not expected to beat a CPU JIT for serial branch-heavy code.

### Tier 1: persistent shared state and batched contexts

Keep program, guest memory, register files, translation metadata, and exit records in persistent shared buffers. Dispatch many independent contexts/vCPUs together so command submission and GPU occupancy are amortized.

This is the first tier where GPU execution should be benchmarked seriously against a software interpreter.

### Tier 2: hot-block Metal compilation

Profile IR blocks. For blocks with predictable control flow and sufficient arithmetic intensity, lower the block to generated Metal source and ask the public Metal compiler to create an optimized compute function. Cache the resulting `MTLComputePipelineState` by normalized IR hash + device identity + compiler policy.

Do not claim this is universally faster than JIT. Promotion is conditional on measured cost and expected reuse.

### Tier 3: stitched micro-op functions

Represent common IR operations as precompiled visible functions. Use function stitching / visible function tables to assemble specialized execution graphs without producing CPU machine code. This may reduce source-generation and compilation costs while retaining dynamic specialization.

### Tier 4: GPU-driven scheduling

Use indirect compute commands where supported and profitable. A scheduler kernel can classify ready work and generate subsequent compute dispatches, reducing CPU-GPU round trips. Capability bits must only become true when Mosaic implements and validates each path on the live device.

## MicroVM use

A Mosaic Hypervisor.framework compatibility facade can map `hv_vm_*` / `hv_vcpu_*` semantics onto a software microVM backed by this execution engine:

```text
macOS app -> Hypervisor.framework facade -> Mosaic microVM -> Mosaic IR
                                                       |-> CPU tier
                                                       `-> Metal tier
```

Metal does not provide EL2 and this design must never be described as hardware virtualization. It is a software virtualization backend with heterogeneous CPU/GPU execution.

## JIT-replacement scope

The engine can directly replace a JIT only when Mosaic controls or can adapt the runtime's code-generation boundary. Good targets include emulators, DBT, virtual CPUs, WASM engines, and language runtimes with an interchangeable backend.

It is not automatically a transparent replacement for an arbitrary application that allocates native machine code and calls it directly. Such applications need a runtime-specific adapter or a virtual execution boundary that turns generated machine code back into guest data.

### Virtual JIT gateway

The long-term generic compatibility path should virtualize the *contract* of a JIT rather than trying to recreate executable CPU memory:

```text
runtime requests dynamic-code storage
              |
              v
      Mosaic virtual JIT region       (RW, never CPU executable)
              |
        runtime writes code bytes
              |
       generation/cache invalidation
              |
   execute transition routed to Mosaic
              |
         decode -> Mosaic IR
              |
      heterogeneous execution
       /                    \
 CPU threaded/AOT tier     Metal tier
```

A future `VirtualJITRegion` manager should:

1. track guest regions that are logically executable even though the host mapping remains RW/NX;
2. preserve write/protect/generation semantics expected by the guest runtime;
3. invalidate decoded IR and optimized blocks when the guest modifies code;
4. route execution transitions through a statically signed Mosaic gateway;
5. reconstruct guest register/stack state at each transition;
6. exit back to native/AOT code when a dynamic trace calls a known host target;
7. impose instruction/time budgets so a malformed dynamic region cannot monopolize a runner or GPU command queue.

For Mosaic-managed Mach-O guests, the preferred first implementation is AOT rewriting of known indirect control-transfer sites so targets inside a virtual JIT region enter the gateway explicitly. A Mach exception based execute-fault gateway may be investigated separately, but it must not become a product dependency until its iOS sandbox, security, latency, and exception-behavior requirements are validated on physical devices.

This is what makes the GPU execution engine potentially reusable for third-party JIT consumers: the runtime can continue producing its normal machine-code bytes, while Mosaic treats those bytes as a guest ISA and executes them through its own engine.

## Security model

- Never request or create W+X CPU pages.
- Never reinterpret `MTLBuffer` contents as host executable code.
- Guest-provided values are data, not Metal source, in the baseline tier.
- Generated Metal source in later tiers must be emitted only by Mosaic's validated IR compiler; raw guest text must never be concatenated into shader source.
- Validate register indices, branch targets, memory ranges, instruction budgets, and buffer sizes on every untrusted execution path.
- Keep GPU execution behind an explicit experimental feature gate until correctness, watchdog behavior, memory isolation, thermal behavior, and cancellation are tested on physical devices.

## Performance questions to answer

A benchmark is required before promoting the backend:

1. dispatch + synchronization latency for 1, 8, 32, 128, and 1024 contexts;
2. fixed IR interpreter throughput versus the CPU interpreter;
3. break-even execution count for runtime Metal compilation of a hot block;
4. branch-divergence sensitivity;
5. shared-buffer versus copy-in/copy-out cost;
6. effect of `threadExecutionWidth`-aligned batches;
7. pipeline-cache hit/miss cost;
8. sustained power/thermal behavior on iPhone and iPad SoCs;
9. watchdog-safe maximum kernel duration;
10. performance of memory-heavy, ALU-heavy, SIMD-friendly, and branch-heavy guest blocks separately;
11. virtual-JIT gateway transition cost versus interpreter/JIT entry cost;
12. code-cache invalidation cost for self-modifying or tiered runtimes.

## Initial prototype

`src/gpuexec` implements Tier 0 behind `MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC`. It deliberately starts with a tiny IR and synchronous execution. The next patch should add persistent contexts and a benchmark harness before adding either the Hypervisor.framework facade or the Virtual JIT gateway.

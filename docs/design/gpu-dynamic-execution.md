# Mosaic XEC — eXecution Compilation

Status: experimental research prototype

## Goal

**Mosaic XEC** is Mosaic's heterogeneous dynamic-execution architecture for workloads that
normally depend on JIT compilation, dynamic binary translation, or software virtualization
while iOS/iPadOS does not expose arbitrary writable+executable CPU memory to ordinary
applications and does not expose Hypervisor.framework.

XEC virtualizes dynamic execution rather than attempting to recreate unrestricted CPU
executable memory. Dynamic guest code is treated as data, lowered to **XIR (XEC Intermediate
Representation)**, and dispatched to an execution tier selected for the workload.

The Metal tier is one part of XEC, not the definition of XEC itself. Mosaic never treats GPU
memory as executable ARM64 memory and never reinterprets guest bytes as host executable code.
Metal remains the authority that creates GPU executable code; CPU XEC executes only code that
was compiled and signed as part of Mosaic.

## Why Metal is technically interesting

Apple's public Metal API provides several primitives that make an advanced heterogeneous tier
possible:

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
                 dynamic guest code / virtual CPU
                              |
                      frontend / gateway
                              |
                              v
                         Mosaic XIR
                              |
                     XEC scheduler/profiler
                    /          |          \
                   /           |           \
        CPU superop tier    AOT/native    Metal tier
                   \           |           /
                    \          |          /
                     persistent shared state
```

The execution substrate is intentionally independent from the hypervisor facade. A future
microVM, x86/ARM DBT backend, WASM engine, emulator, or language-runtime adapter can target the
same XIR contract.

XEC is not added as another legacy `ExecutionProvider` competing with Mosaic's AOT product
policy. AOT remains the supported application-launch path; XEC is a lower-level execution
substrate for dynamic regions that cannot be represented by the normal file-backed AOT path.

## XIR

XIR is the stable data ABI between frontends and execution tiers. It is designed to be:

- architecture-neutral enough for multiple guest decoders;
- fixed-width and trivially copyable where GPU sharing benefits from it;
- validation-friendly before untrusted work reaches an execution tier;
- independent of Metal-specific ownership or Objective-C types;
- never mapped as host CPU executable memory.

The initial instruction set is deliberately small. It exists to establish ABI, state,
validation, profiling, and scheduling contracts before expanding ISA coverage.

## Execution tiers

### Tier 0: fixed Metal XIR interpreter

The first implementation uses one pre-defined compute kernel. Guest code is represented only
as XIR instruction data in an `MTLBuffer`. This proves correctness and the absence of CPU
executable-memory requirements, but it is not expected to beat a CPU JIT for serial
branch-heavy code.

### Tier 1: persistent shared arena and batched contexts

Keep program/XIR, guest memory, register files, translation metadata, profiler counters, and
exit records in persistent shared resources. Dispatch independent contexts/vCPUs together so
submission and synchronization costs can be amortized.

This is the first tier where Metal execution should be benchmarked seriously against a CPU
execution engine.

### Tier 2: CPU superinstruction engine

CPU XEC consumes XIR as data but executes statically compiled and signed native primitives.
Common instruction sequences can be fused into prebuilt superinstructions so hot scalar and
branch-heavy paths avoid a one-dispatch-per-guest-op interpreter design without generating new
CPU executable pages.

The superinstruction catalog must remain finite, measurable, and generated from real workload
profiles rather than growing combinatorially.

### Tier 3: hot-block Metal compilation

Profile XIR blocks. For blocks with predictable control flow and sufficient arithmetic
intensity, lower the block to generated Metal source and ask the public Metal compiler to
create an optimized compute function. Cache the resulting `MTLComputePipelineState` by
normalized XIR hash + device identity + compiler policy.

Do not claim this is universally faster than JIT. Promotion is conditional on measured cost,
expected reuse, divergence, and synchronization overhead.

### Tier 4: stitched Metal functions

Represent common XIR operations as precompiled visible functions. Use function stitching /
visible function tables to assemble specialized execution graphs without producing CPU machine
code. This may reduce source-generation and compilation cost while retaining dynamic
specialization.

### Tier 5: GPU-driven scheduling

Use indirect compute commands where supported and profitable. A scheduler kernel can classify
ready work and generate subsequent compute dispatches, reducing CPU-GPU round trips. Capability
bits must only become true when Mosaic implements and validates each path on the live device.

## MicroVM use

A Mosaic Hypervisor.framework compatibility facade can map `hv_vm_*` / `hv_vcpu_*` semantics
onto a software microVM backed by XEC:

```text
macOS app -> Hypervisor.framework facade -> Mosaic microVM -> XIR
                                                       |-> CPU XEC
                                                       `-> Metal XEC
```

Metal does not provide EL2 and this design must never be described as hardware virtualization.
It is a software virtualization backend with heterogeneous CPU/GPU execution.

## JIT-replacement scope

XEC can replace a JIT when Mosaic controls or can adapt the runtime's dynamic-code boundary.
Good targets include emulators, DBT, virtual CPUs, WASM engines, and language runtimes with an
interchangeable execution backend.

It is not automatically a transparent replacement for an arbitrary application that allocates
native machine code and calls it directly. Such applications need a runtime-specific adapter
or a virtual execution boundary that turns generated machine code back into guest data.

### Virtual JIT Gateway

The long-term generic compatibility path virtualizes the *contract* of a JIT rather than
trying to recreate executable CPU memory:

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
             decode
              |
             XIR
              |
             XEC
       /               \
   CPU tier          Metal tier
```

A future `VirtualJITRegion` manager should:

1. track guest regions that are logically executable even though the host mapping remains RW/NX;
2. preserve write/protect/generation semantics expected by the guest runtime;
3. invalidate decoded XIR and optimized blocks when the guest modifies code;
4. route execution transitions through a statically signed Mosaic gateway;
5. reconstruct guest register/stack state at each transition;
6. exit back to native/AOT code when a dynamic trace calls a known host target;
7. impose instruction/time budgets so malformed dynamic regions cannot monopolize a runner or GPU command queue.

For Mosaic-managed Mach-O guests, the preferred first implementation is AOT rewriting of known
indirect control-transfer sites so targets inside a virtual JIT region enter the gateway
explicitly. A Mach-exception execute-fault gateway may be investigated separately, but it must
not become a product dependency until its iOS sandbox, security, latency, and exception
behavior are validated on physical devices.

This gateway is what can make XEC reusable for third-party JIT consumers: the runtime may
continue producing its normal machine-code bytes while Mosaic treats those bytes as a guest ISA
and executes their semantics through XEC.

## Security model

- Never request or create W+X CPU pages.
- Never reinterpret `MTLBuffer` contents as host executable code.
- Guest-provided values are data, not Metal source, in the baseline tier.
- Generated Metal source in later tiers must be emitted only by Mosaic's validated XIR compiler; raw guest text must never be concatenated into shader source.
- Validate register indices, branch targets, memory ranges, instruction budgets, and buffer sizes on every untrusted execution path.
- Keep dynamic execution behind an explicit experimental feature gate until correctness, watchdog behavior, memory isolation, thermal behavior, cancellation, and physical-device behavior are tested.
- Preserve Mosaic's existing application sandbox and AOT product policy; XEC must not become an implicit fallback for ordinary launches.

## Performance questions to answer

A benchmark is required before promoting an XEC tier:

1. dispatch + synchronization latency for 1, 8, 32, 128, and 1024 contexts;
2. fixed Metal XIR interpreter throughput versus the CPU baseline;
3. CPU superinstruction throughput and dispatch reduction;
4. break-even execution count for runtime Metal compilation of a hot block;
5. branch-divergence sensitivity;
6. persistent shared-arena versus copy-in/copy-out cost;
7. effect of `threadExecutionWidth`-aligned batches;
8. pipeline-cache hit/miss cost;
9. sustained power/thermal behavior on iPhone and iPad SoCs;
10. watchdog-safe maximum kernel duration;
11. performance of memory-heavy, ALU-heavy, SIMD-friendly, and branch-heavy guest blocks separately;
12. Virtual JIT Gateway transition cost versus interpreter/JIT entry cost;
13. code-cache invalidation cost for self-modifying or tiered runtimes.

## Initial prototype

`src/gpuexec` currently implements the first Metal-backed XEC execution contract behind
`MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC`. The module name is retained while the architecture is
still experimental; public-facing design terminology is **Mosaic XEC**, and the portable IR
contract is **XIR**.

The next implementation milestones are persistent execution sessions/shared arenas, a CPU
superinstruction baseline, scheduler/profiler contracts, and measured CPU-vs-Metal benchmarks
before adding either the Hypervisor.framework facade or the Virtual JIT Gateway.

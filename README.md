# Custom Allocators Benchmark

A small C++ benchmark comparing `new`/`delete` against three custom memory allocators.

## Allocators

| Allocator | Alloc | Free | Notes |
|---|---|---|---|
| **BumpAllocator** | O(1) pointer bump | Not individual — `reset()` frees everything at once | Fastest possible allocator; no per-block overhead |
| **PoolAllocator** | O(1) pop from free list | O(1) push to free list | Fixed-size blocks only; free-list pointers stored in the free memory itself |
| **FreeListAllocator** | O(n) first-fit search | O(1) mark as free | Variable-size blocks, mini-malloc style; splits blocks but does **not** coalesce free neighbors |


Runs 1,000,000 allocations of 64 bytes each through every allocator and prints the elapsed time in milliseconds for:

- `new` / `delete`
- Bump allocator
- Pool allocator
- Free-list allocator

A `volatile` sink variable is used to prevent the compiler from optimizing away the benchmark loops.

## Expected Takeaways

- **Bump** is the fastest since it has no free-list bookkeeping and no branching.
- **Pool** is nearly as fast, with real per-block free support.
- **Free-list** is slower due to the first-fit linear search, and will degrade further with fragmentation since it doesn't coalesce blocks.
- **new/delete** typically sits behind all three due to general-purpose heap overhead.

## Limitations

- `FreeListAllocator` does not coalesce adjacent free blocks, so long-running workloads with mixed alloc/free sizes will fragment.
- None of the allocators are thread-safe.
- No bounds/overflow checking — these are minimal educational implementations, not production-ready.
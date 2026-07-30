// Three custom allocators:
//   1. BumpAllocator   - fastest, but can only free everything at once
//   2. PoolAllocator   - fixed-size blocks, fast alloc AND free
//   3. FreeListAllocator - variable-size blocks, like a mini malloc

#include <iostream>
#include <chrono>
#include <cstdlib>
#include <cstring>

using namespace std;

// ============================================================
// 1. BUMP ALLOCATOR
// ============================================================
// The simplest allocator possible. We grab one big block of memory up front
// Every alloc() just moves a pointer forward.
// There is no individual free() — you free everything at once with reset().
class BumpAllocator {
public:
    BumpAllocator(size_t totalSize) {
        buffer = static_cast<char*>(malloc(totalSize));
        capacity = totalSize;
        offset = 0;
    }

    ~BumpAllocator() {
        free(buffer);
    }

    void* alloc(size_t size) {
        // Round up to 8-byte alignment so any type can safely use the memory.
        size_t alignedSize = (size + 7) & ~size_t(7);

        if (offset + alignedSize > capacity) {
            return nullptr; // out of memory
        }

        void* result = buffer + offset;
        offset += alignedSize;
        return result;
    }

    // "Free" everything at once by just moving the pointer back to the start.
    void reset() {
        offset = 0;
    }

private:
    char* buffer;
    size_t capacity;
    size_t offset;
};


// ============================================================
// 2. POOL ALLOCATOR
// ============================================================
// Splits memory into equal-sized blocks up front. Free blocks are
// linked together into a "free list" using the free memory itself
// (no extra bookkeeping memory needed). alloc() pops a block off the
// list, free() pushes it back. Both are O(1).
class PoolAllocator {
public:
    PoolAllocator(size_t blockSize, size_t numBlocks) {
        // Each block must be at least big enough to hold a pointer,
        // since we store the "next free block" pointer inside free blocks.
        this->blockSize = blockSize < sizeof(void*) ? sizeof(void*) : blockSize;

        buffer = static_cast<char*>(malloc(this->blockSize * numBlocks));

        // Thread every block onto the free list.
        freeListHead = buffer;
        for (size_t i = 0; i < numBlocks - 1; i++) {
            char* block = buffer + i * this->blockSize;
            char* nextBlock = buffer + (i + 1) * this->blockSize;
            *reinterpret_cast<char**>(block) = nextBlock;
        }
        // Last block points to nothing.
        char* lastBlock = buffer + (numBlocks - 1) * this->blockSize;
        *reinterpret_cast<char**>(lastBlock) = nullptr;
    }

    ~PoolAllocator() {
        free(buffer);
    }

    void* alloc() {
        if (freeListHead == nullptr) {
            return nullptr; // pool exhausted
        }
        void* result = freeListHead;
        // Move the free list head to whatever this block was pointing to.
        freeListHead = *reinterpret_cast<char**>(freeListHead);
        return result;
    }

    // Named dealloc() instead of free() so it can't be confused with (or
    // accidentally shadow) the standard library's free() function.
    void dealloc(void* ptr) {
        // Push this block back onto the front of the free list.
        *reinterpret_cast<char**>(ptr) = static_cast<char*>(freeListHead);
        freeListHead = static_cast<char*>(ptr);
    }

private:
    char* buffer;
    void* freeListHead;
    size_t blockSize;
};


// ============================================================
// 3. FREE-LIST ALLOCATOR (variable-size)
// ============================================================
// A simplified version of how malloc works. We keep a linked list of
// "blocks", each with a small header telling us its size and whether
// it's free. alloc() walks the list looking for the first free block
// that's big enough (first-fit). free() just marks the block as free
// again (this simple version does not merge neighboring free blocks,
// to keep things easy to follow).
struct BlockHeader {
    size_t size;       // size of the usable memory after this header
    bool isFree;
    BlockHeader* next; // next block in memory order
};

class FreeListAllocator {
public:
    FreeListAllocator(size_t totalSize) {
        buffer = static_cast<char*>(malloc(totalSize));

        // The whole buffer starts as one big free block.
        head = reinterpret_cast<BlockHeader*>(buffer);
        head->size = totalSize - sizeof(BlockHeader);
        head->isFree = true;
        head->next = nullptr;
    }

    ~FreeListAllocator() {
        free(buffer);
    }

    void* alloc(size_t size) {
        // Round up to 8-byte alignment.
        size_t alignedSize = (size + 7) & ~size_t(7);

        BlockHeader* current = head;
        while (current != nullptr) {
            if (current->isFree && current->size >= alignedSize) {
                // If there's enough leftover room, split this block in two
                // so we don't waste the rest of a big block on a small request.
                size_t leftover = current->size - alignedSize;
                if (leftover > sizeof(BlockHeader) + 8) {
                    BlockHeader* newBlock = reinterpret_cast<BlockHeader*>(
                        reinterpret_cast<char*>(current) + sizeof(BlockHeader) + alignedSize);
                    newBlock->size = leftover - sizeof(BlockHeader);
                    newBlock->isFree = true;
                    newBlock->next = current->next;

                    current->size = alignedSize;
                    current->next = newBlock;
                }

                current->isFree = false;
                // Return the memory right after the header.
                return reinterpret_cast<char*>(current) + sizeof(BlockHeader);
            }
            current = current->next;
        }
        return nullptr; // no block big enough was found
    }

    // Named dealloc() instead of free() so it can't be confused with (or
    // accidentally shadow) the standard library's free() function.
    void dealloc(void* ptr) {
        // The header sits right before the memory we handed out.
        BlockHeader* block = reinterpret_cast<BlockHeader*>(
            static_cast<char*>(ptr) - sizeof(BlockHeader));
        block->isFree = true;
        // Note: a more advanced version would merge this block with
        // free neighbors here ("coalescing") to fight fragmentation.
    }

private:
    char* buffer;
    BlockHeader* head;
};


// ============================================================
// BENCHMARK HELPERS
// ============================================================
// Same style of timing loop as before: run N alloc/free operations,
// return how long it took in milliseconds.

// <sink> is written to on every allocation and printed at the end of main().
// Without this, the compiler can notice that some of these loops have no
// visible effect on the program's output and delete the entire loop as
// "dead code" during optimization - which would make the timing meaningless.
// Marking it volatile forces the compiler to keep every write around.
volatile char sink = 0;

double benchmark_new_delete(int n, size_t size) {
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
        char* p = new char[size];
        p[0] = 1;
        sink ^= p[0];
        delete[] p;
    }
    auto end = chrono::steady_clock::now();
    return chrono::duration<double, milli>(end - start).count();
}

double benchmark_bump(int n, size_t size) {
    BumpAllocator allocator(n * (size + 8)); // big enough to hold everything
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
        char* p = static_cast<char*>(allocator.alloc(size));
        p[0] = 1;
        sink ^= p[0];
    }
    auto end = chrono::steady_clock::now();
    allocator.reset(); // "free" everything at once
    return chrono::duration<double, milli>(end - start).count();
}

double benchmark_pool(int n, size_t size) {
    PoolAllocator allocator(size, n);
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
        char* p = static_cast<char*>(allocator.alloc());
        p[0] = 1;
        sink ^= p[0];
        allocator.dealloc(p);
    }
    auto end = chrono::steady_clock::now();
    return chrono::duration<double, milli>(end - start).count();
}

double benchmark_freelist(int n, size_t size) {
    FreeListAllocator allocator(n * (size + sizeof(BlockHeader) + 8));
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
        char* p = static_cast<char*>(allocator.alloc(size));
        p[0] = 1;
        sink ^= p[0];
        allocator.dealloc(p);
    }
    auto end = chrono::steady_clock::now();
    return chrono::duration<double, milli>(end - start).count();
}


// ============================================================
// MAIN
// ============================================================
int main() {
    int n = 1000000;
    size_t size = 64;

    cout << "Benchmarking " << n << " allocations of " << size << " bytes each.\n\n";

    double t1 = benchmark_new_delete(n, size);
    cout << "new/delete:            " << t1 << " ms\n";

    double t2 = benchmark_bump(n, size);
    cout << "Bump allocator:        " << t2 << " ms\n";

    double t3 = benchmark_pool(n, size);
    cout << "Pool allocator:        " << t3 << " ms\n";

    double t4 = benchmark_freelist(n, size);
    cout << "Free-list allocator:   " << t4 << " ms\n";

    cout << "(checksum " << static_cast<int>(sink) << ", ignore this - it just stops the compiler from cheating)\n";
    return 0;
}
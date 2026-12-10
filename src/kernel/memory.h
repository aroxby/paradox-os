#ifndef WORKSPACES_PARADOX_OS_SRC_KERNEL_MEMORY_H
#define WORKSPACES_PARADOX_OS_SRC_KERNEL_MEMORY_H

#include "efi.hpp"
#include <cstdint>

struct EFIMemoryMap {
    EFI_MEMORY_DESCRIPTOR *memoryMap;
    UINTN descriptorSize;
    UINTN descriptorCount;
};

class Heap {
  public:
    class Entry {
      public:
        static constexpr uint64_t USED_MASK = INT64_MIN;
        explicit Entry(uint64_t size, bool used = false) : size(size) {
            if (used) {
                this->size |= USED_MASK;
            }
        }

        bool isUsed() const { return (size & USED_MASK) != 0; }

        uint64_t getSize() const { return size & ~USED_MASK; }

        Entry *next() const { return (Entry *)((uint8_t *)this + getSize() + sizeof(Entry)); }

      private:
        uint64_t size;
    };

    explicit Heap(const EFIMemoryMap &map);

    uint64_t totalSize() const { return size; }

    void dump() const;

    void *alloc(size_t allocSize);

    void free(void *ptr);

  private:
    uint64_t base;
    uint64_t size;
};

bool HeapTest(Heap &heap);

#endif // WORKSPACES_PARADOX_OS_SRC_KERNEL_MEMORY_H

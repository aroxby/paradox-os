#include "efi.hpp"
#include "io.h"
#include "qemu.h"
#include "result.h"

struct EFIMemoryMap {
    EFI_MEMORY_DESCRIPTOR *memoryMap;
    UINTN descriptorSize;
    UINTN descriptorCount;
};

static Result<EFIMemoryMap> exitBootServices(EFI_HANDLE imageHandle) {
    // Source: https://stackoverflow.com/a/39674958
    EFI_STATUS result;
    UINTN mapSize = 0, mapKey, descriptorSize;
    EFI_MEMORY_DESCRIPTOR *memoryMap = nullptr;
    UINT32 descriptorVersion;

    // Get the required size for the memory map
    result = uefi_call_wrapper((void *)BS->GetMemoryMap, 5, &mapSize, memoryMap, &mapKey, &descriptorSize,
                               &descriptorVersion);
    if (result != EFI_BUFFER_TOO_SMALL) {
        return std::unexpected(result);
    }

    // Allocating the pool creates at least one new descriptor (2 if allocated around a page boundary)
    mapSize += 2 * descriptorSize;
    memoryMap = (EFI_MEMORY_DESCRIPTOR *)AllocatePool(mapSize);
    if (memoryMap == nullptr) {
        return std::unexpected(EFI_OUT_OF_RESOURCES);
    }

    // Get the actual memory map
    result = uefi_call_wrapper((void *)BS->GetMemoryMap, 5, &mapSize, memoryMap, &mapKey, &descriptorSize,
                               &descriptorVersion);
    if (EFI_ERROR(result)) {
        return std::unexpected(result);
    }

    // Exit boot services
    result = uefi_call_wrapper((void *)BS->ExitBootServices, 2, imageHandle, mapKey);
    if (EFI_ERROR(result)) {
        return std::unexpected(result);
    }

    return Result<EFIMemoryMap>(EFIMemoryMap{
        .memoryMap = memoryMap, .descriptorSize = descriptorSize, .descriptorCount = mapSize / descriptorSize});
}

[[noreturn]] static void quit(unsigned char status) {
    qemuQuit(status);
    for (;;) {
    }
}

#include <cstdint>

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

      private:
        uint64_t size;
    };

    explicit Heap(const EFIMemoryMap &map) : base(0), size(0) {
        // Hack: Just use the largest region of conventional memory
        UINTN largestRegionIdx = 0;
        UINTN largestRegionSize = 0;
        for (UINTN i = 0; i < map.descriptorCount; i++) {
            EFI_MEMORY_DESCRIPTOR *desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map.memoryMap + (i * map.descriptorSize));

            if (desc->Type == EfiConventionalMemory && desc->NumberOfPages > largestRegionSize) {
                largestRegionSize = desc->NumberOfPages;
                largestRegionIdx = i;
            }
        }

        if (largestRegionSize < sizeof(Entry)) {
            return;
        }

        EFI_MEMORY_DESCRIPTOR *largestDesc =
            (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map.memoryMap + (largestRegionIdx * map.descriptorSize));
        base = largestDesc->PhysicalStart;
        size = largestRegionSize * 4096;
        *(Entry *)base = Entry(size - sizeof(Entry));
    }

    uint64_t totalSize() const { return size; }

    void *alloc(size_t allocSize) {
        Entry *entry = (Entry *)base;

        while (entry->getSize() < allocSize + sizeof(Entry) || entry->isUsed()) {
            entry = (Entry *)((uint8_t *)entry + entry->getSize() + sizeof(Entry));
            if ((uint64_t)entry >= base + size) {
                return nullptr;
            }
        }

        auto remainingSize = entry->getSize() - allocSize - sizeof(Entry);
        *entry = Entry(allocSize, true);
        void *result = (void *)((uint8_t *)entry + sizeof(Entry));

        entry = (Entry *)((uint8_t *)result + allocSize);
        // Currently, remainingSize is always at least sizeof(Entry) because we count both entries in the size
        // calculation This is a bug that prevents a single allocation from using the entire heap
        if (entry <= (Entry *)(base + size - sizeof(Entry)) && remainingSize >= sizeof(Entry)) {
            *entry = Entry(remainingSize - sizeof(Entry));
            serial::puts("Remaining space: ");
            serial::writeUint(entry->getSize());
            serial::puts("\n");
        }
        return result;
    }

    void free(void *ptr) {
        Entry *entry = (Entry *)((uint8_t *)ptr - sizeof(Entry));
        *entry = Entry(entry->getSize());
        serial::puts("Will free block at address: 0x");
        serial::writeHex((uint64_t)entry + sizeof(Entry));
        serial::puts("\n");
        serial::puts("Block size: ");
        serial::writeUint(entry->getSize());
        serial::puts("\n");

        Entry *prevEntry = (Entry *)base;
        while ((uint8_t *)prevEntry + prevEntry->getSize() + sizeof(Entry) < (uint8_t *)entry) {
            prevEntry = (Entry *)((uint8_t *)prevEntry + prevEntry->getSize() + sizeof(Entry));
        }
        if (prevEntry != entry && !prevEntry->isUsed()) {
            *prevEntry = Entry(prevEntry->getSize() + entry->getSize() + sizeof(Entry));
            entry = prevEntry;
            serial::puts("Joined with previous block at address: 0x");
            serial::writeHex((uint64_t)prevEntry + sizeof(Entry));
            serial::puts("\n");
            serial::puts("New block size: ");
            serial::writeUint(entry->getSize());
            serial::puts("\n");
        } else {
            serial::puts("Didn't join with previous block at address: 0x");
            serial::writeHex((uint64_t)prevEntry + sizeof(Entry));
            serial::puts("\n");
        }

        Entry *nextEntry = (Entry *)((uint8_t *)entry + entry->getSize() + sizeof(Entry));
        if (nextEntry <= (Entry *)(base + size - sizeof(Entry)) && !nextEntry->isUsed()) {
            *entry = Entry(entry->getSize() + nextEntry->getSize() + sizeof(Entry));
            serial::puts("Joined with next block at address: 0x");
            serial::writeHex((uint64_t)nextEntry + sizeof(Entry));
            serial::puts("\n");
            serial::puts("New block size: ");
            serial::writeUint(entry->getSize());
            serial::puts("\n");
        } else {
            serial::puts("Didn't join with next block at address: 0x");
            serial::writeHex((uint64_t)nextEntry + sizeof(Entry));
            serial::puts("\n");
        }
    }

  private:
    uint64_t base;
    uint64_t size;
};

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE imageHandle, EFI_SYSTEM_TABLE *systemTable) {
    InitializeLib(imageHandle, systemTable);

    Print(EFI_STR("Graphic output stops here but console output continues!\n"));
    auto memoryMapResult = exitBootServices(imageHandle);
    if (!memoryMapResult) {
        serial::puts("Failed to exit boot services: 0x");
        // TODO: Create a printf style function for serial output
        serial::writeHex(memoryMapResult.error());
        serial::puts("\n");
        quit(1);
    }
    Heap heap = Heap(memoryMapResult.value());

    serial::puts("Testing heap allocation...\n");

    void *x = heap.alloc(heap.totalSize() - 2 * sizeof(Heap::Entry)); // Allocate the entire heap
    serial::puts("Allocated entire heap at address: 0x");
    serial::writeHex((uint64_t)x);
    serial::puts("\n");
    if (x == nullptr) {
        serial::puts("Second Heap allocation failed!\n");
        quit(1);
    }
    heap.free(x); // Free the entire heap

    void *a = heap.alloc(1024 * 1024); // Allocate 1MB to test the heap
    serial::puts("Allocated 1MB at address: 0x");
    serial::writeHex((uint64_t)a);
    serial::puts("\n");
    void *b = heap.alloc(2048 * 1024); // Allocate 1MB to test the heap
    serial::puts("Allocated 2MB at address: 0x");
    serial::writeHex((uint64_t)b);
    serial::puts("\n");
    void *c = heap.alloc(4096 * 1024); // Allocate 1MB to test the heap
    serial::puts("Allocated 4MB at address: 0x");
    serial::writeHex((uint64_t)c);
    serial::puts("\n");
    heap.free(b); // Free the first allocation
    serial::puts("Freed 2MB at address: 0x");
    serial::writeHex((uint64_t)b);
    serial::puts("\n");
    heap.free(a); // Free the second allocation
    serial::puts("Freed 1MB at address: 0x");
    serial::writeHex((uint64_t)a);
    serial::puts("\n");
    heap.free(c); // Free the third allocation
    serial::puts("Freed 4MB at address: 0x");
    serial::writeHex((uint64_t)c);
    serial::puts("\n");

    if (a == nullptr || b == nullptr || c == nullptr) {
        serial::puts("Heap allocation failed!\n");
        quit(1);
    }

    void *y = heap.alloc(heap.totalSize() - 2 * sizeof(Heap::Entry)); // Allocate the entire heap
    serial::puts("Allocated entire heap at address: 0x");
    serial::writeHex((uint64_t)y);
    serial::puts("\n");
    if (y == nullptr) {
        serial::puts("Second Heap allocation failed!\n");
        quit(1);
    }
    heap.free(y); // Free the entire heap

    serial::puts("Available memory: ");
    serial::writeUint(heap.totalSize() / 1024 / 1024);
    serial::puts("MB\n");

    if (!heap.totalSize()) {
        serial::puts("No usable memory found!\n");
        quit(1);
    }

    quit(0);
    return EFI_SUCCESS;
}

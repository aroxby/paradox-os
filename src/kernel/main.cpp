#include "efi.hpp"
#include "io.h"
#include "memory.h"
#include "qemu.h"
#include "result.h"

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

class Thread {
  public:
    using Entry = void (*)();

    Entry entry;
    void *rsp;

    Thread(Entry entry, void *rsp) : entry(entry), rsp(rsp) {}
};

static uintptr_t kernel_rsp;

[[gnu::no_callee_saved_registers, gnu::optimize("no-omit-frame-pointer")]]
void switch_context(uintptr_t *old_rsp, uintptr_t new_rsp);

void exampleThreadEntry() {
    serial::puts("Example thread running!\n");
    uintptr_t dummy_rsp; // No reference to our own thread so no place to save rsp
    switch_context(&dummy_rsp, kernel_rsp);
    serial::puts("Failed to thread!\n");
    quit(1);
}

[[gnu::no_callee_saved_registers, gnu::optimize("no-omit-frame-pointer")]]
void switch_context(uintptr_t *old_rsp, uintptr_t new_rsp) {
    asm volatile("movq %%rsp, %[old_rsp]\n\t"
                 "movq %[new_rsp], %%rsp\n\t"
                 : [old_rsp] "=m"(*old_rsp)
                 : [new_rsp] "r"(new_rsp)
                 : "memory");
}

void switch_to_thread(Thread &thread) { switch_context(&kernel_rsp, reinterpret_cast<uintptr_t>(thread.rsp)); }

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

    serial::puts("Available memory: ");
    serial::writeUint(heap.totalSize() / 1024 / 1024);
    serial::puts("MB\n");

    if (!heap.totalSize()) {
        serial::puts("No usable memory found!\n");
        quit(1);
    }

    void **stack = (void **)heap.alloc(4096); // Allocate a 4KB stack for the example thread
    Thread exampleThread(exampleThreadEntry, stack + 4096 / sizeof(void **));

    void **stackSetup = reinterpret_cast<void **>(exampleThread.rsp);
    *--stackSetup = reinterpret_cast<void *>(exampleThread.entry);
    // *--stackSetup = reinterpret_cast<void *>(0); // New RBP
    exampleThread.rsp = stackSetup;

    switch_to_thread(exampleThread);

    serial::puts("Switched back to kernel context!\n");

    quit(0);
    return EFI_SUCCESS;
}

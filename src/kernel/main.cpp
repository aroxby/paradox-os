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
    using Entry = void (*)(Thread *self);

    void *rsp;
    explicit Thread(void *rsp) : rsp(rsp) {}

    void createStack(Entry entry) {
        // Mask off the lower 4 bits to ensure the stack is 16-byte aligned
        void **stackSetup = reinterpret_cast<void **>(reinterpret_cast<uintptr_t>(rsp) & ~uintptr_t(0xF));
        // Padding to fix alignment inside entry (this can be replaced with a thread exit when one comes along)
        *--stackSetup = reinterpret_cast<void *>(0);
        *--stackSetup = reinterpret_cast<void *>(entry);
        *--stackSetup = reinterpret_cast<void *>(this); // First argument
        *--stackSetup = reinterpret_cast<void *>(trampoline);
        *--stackSetup = reinterpret_cast<void *>(0); // New RBP
        rsp = stackSetup;
    }

  private:
    // Trampoline pops the argument into RDI, then jumps to the real entry function
    [[gnu::naked]]
    static void trampoline() {
        asm volatile("popq %%rdi\n\t" // Pop 0xDEADBEEFCABEBABE into RDI (1st SysV arg)
                     "ret\n\t"        // Pop 'entry' into RIP and jump to it
                     ::
                         : "memory");
    }
};

static Thread kernelThread(nullptr);

[[gnu::naked, gnu::no_callee_saved_registers]]
void switchContext(uintptr_t *old_rsp, uintptr_t new_rsp) {
    asm volatile("pushq %%rbp\n\t"
                 "movq %%rsp, (%%rdi)\n\t"
                 "movq %%rsi, %%rsp\n\t"
                 "popq %%rbp\n\t"
                 "ret\n\t" ::
                     : "memory");
}

void switchThread(Thread &src, Thread &dst) {
    switchContext(reinterpret_cast<uintptr_t *>(&src.rsp), reinterpret_cast<uintptr_t>(dst.rsp));
}

static void exampleThreadEntry(Thread *self) {
    serial::puts("Example thread running!\n");
    switchThread(*self, kernelThread);
    serial::puts("And back to the example thread!\n");
    switchThread(*self, kernelThread);
    serial::puts("Thread should not reach here!\n");
    quit(1);
}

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
    Thread exampleThread(stack + 4096 / sizeof(void **));
    exampleThread.createStack(exampleThreadEntry);

    switchThread(kernelThread, exampleThread);
    serial::puts("Switched back to kernel thread!\n");
    switchThread(kernelThread, exampleThread);
    serial::puts("And back to the kernel once again!\n");

    quit(0);
    return EFI_SUCCESS;
}

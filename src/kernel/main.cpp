#include "efi.hpp"
#include "qemu.h"

#define COM1 0x3F8

static inline void outb(UINT16 port, UINT8 val) { asm volatile("outb %0, %1" : : "a"(val), "Nd"(port)); }

static inline UINT8 inb(UINT16 port) {
    UINT8 ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

namespace serial {
static void putc(char c) { outb(COM1, (UINT8)c); }

static void puts(const char *s) {
    while (*s) {
        putc(*s++);
    }
}
} // namespace serial

static EFI_STATUS exitBootServices(EFI_HANDLE imageHandle) {
    // Source: https://stackoverflow.com/a/39674958
    EFI_STATUS result;
    UINTN mapSize = 0, mapKey, descriptorSize;
    EFI_MEMORY_DESCRIPTOR *memoryMap = nullptr;
    UINT32 descriptorVersion;

    // Get the required size for the memory map
    result = uefi_call_wrapper((void *)BS->GetMemoryMap, 5, &mapSize, memoryMap, &mapKey, &descriptorSize,
                               &descriptorVersion);
    if (result != EFI_BUFFER_TOO_SMALL) {
        return result;
    }

    // Allocating the pool creates at least one new descriptor (2 if allocated around a page boundary)
    mapSize += 2 * descriptorSize;
    memoryMap = (EFI_MEMORY_DESCRIPTOR *)AllocatePool(mapSize);
    if (memoryMap == nullptr) {
        return EFI_OUT_OF_RESOURCES;
    }

    // Get the actual memory map
    result = uefi_call_wrapper((void *)BS->GetMemoryMap, 5, &mapSize, memoryMap, &mapKey, &descriptorSize,
                               &descriptorVersion);
    if (EFI_ERROR(result)) {
        return result;
    }

    // Exit boot services
    result = uefi_call_wrapper((void *)BS->ExitBootServices, 2, imageHandle, mapKey);
    return result;
}

[[noreturn]] static void quit(unsigned char status) {
    qemuQuit(status);
    for (;;) {
    }
}

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE imageHandle, EFI_SYSTEM_TABLE *systemTable) {
    InitializeLib(imageHandle, systemTable);

    Print(EFI_STR("Graphic output stops here but console output continues!\n"));
    EFI_STATUS rc = exitBootServices(imageHandle);
    if (EFI_ERROR(rc)) {
        serial::puts("Failed to exit boot services: 0x");
        // TODO: Create a printf style function for serial output
        serial::putc('0' + ((rc & 0xF0) >> 4));
        serial::putc('0' + (rc & 0xF));
        serial::puts("\n");
        quit(1);
    }

    serial::puts("This would be a great time to test out some multi-tasking!\n");
    quit(0);
    return EFI_SUCCESS;
}

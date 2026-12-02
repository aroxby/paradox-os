#include "efi.hpp"
#include "qemu.h"

#define COM1 0x3F8

static inline void outb(UINT16 port, UINT8 val) { __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port)); }

static inline UINT8 inb(UINT16 port) {
    UINT8 ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

void putcSerial(char c) { outb(COM1, (UINT8)c); }

void putsSerial(const char *s) {
    while (*s) {
        putcSerial(*s++);
    }
}

[[noreturn]] static void quit(unsigned char status) {
    qemuQuit(status);
    for (;;) {
    }
}

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE imageHandle, EFI_SYSTEM_TABLE *systemTable) {
    InitializeLib(imageHandle, systemTable);
    Print(EFI_STR("Graphic output stops here but console output continues!\n"));
    putsSerial("Ready to exit boot services and setup a GDT...\n");
    quit(0);
    return EFI_SUCCESS;
}

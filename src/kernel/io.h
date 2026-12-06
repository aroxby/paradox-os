#ifndef WORKSPACES_PARADOX_OS_SRC_KERNEL_IO_H
#define WORKSPACES_PARADOX_OS_SRC_KERNEL_IO_H

#include "efi.hpp"

namespace serial {
    const constexpr uint16_t COM1 = 0x3F8;
    void putc(char c);
    void puts(const char *s);

    void writeHex(uint64_t value);
    void writeUint(uint64_t value);
} // namespace serial

#endif // WORKSPACES_PARADOX_OS_SRC_KERNEL_IO_H

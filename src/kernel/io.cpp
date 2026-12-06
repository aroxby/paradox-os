#include "io.h"

static inline void outb(uint16_t port, uint8_t val) { asm volatile("outb %0, %1" : : "a"(val), "Nd"(port)); }

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

void serial::putc(char c) { outb(COM1, (uint8_t)c); }

void serial::puts(const char *s) {
    while (*s) {
        serial::putc(*s++);
    }
}

void serial::writeHex(uint64_t value) {
    char buffer[17];
    for (int i = 0; i < 16; ++i) {
        uint8_t nibble = (value >> (60 - i * 4)) & 0xF;
        buffer[i] = (nibble < 10) ? ('0' + nibble) : ('A' + nibble - 10);
    }
    buffer[16] = '\0';
    serial::puts(buffer);
}

void serial::writeUint(uint64_t value) {
    char buffer[21];
    int i = 20;
    buffer[i] = '\0';
    if (value == 0) {
        buffer[--i] = '0';
    } else {
        while (value > 0 && i > 0) {
            buffer[--i] = '0' + (value % 10);
            value /= 10;
        }
    }
    serial::puts(&buffer[i]);
}

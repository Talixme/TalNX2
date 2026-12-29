#pragma once
#include <stddef.h>
extern "C"
{
    void* memcpy(void* to, const void* from, size_t size);
    void* memset(void* to, int value, size_t size);
    void* memchr(const void* in, int value, size_t size);
}

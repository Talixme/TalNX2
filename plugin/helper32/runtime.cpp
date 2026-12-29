// what the compiler needs. the code of the c library isn't made for modules
#include <string.h>
#include <stdint.h>

extern "C"
{
    void* memcpy(void* to, const void* from, size_t size)
    {
        uint8_t* a = (uint8_t*)to;
        const uint8_t* b = (const uint8_t*)from;
        for (; size >= 4; size -= 4, a += 4, b += 4)
        {
            typedef uint32_t __attribute__((aligned(1), may_alias)) Word;
            *(Word*)a = *(const Word*)b;
        }
        while (size-- != 0)
            *a++ = *b++;
        return to;
    }

    void* memset(void* to, int value, size_t size)
    {
        uint8_t* a = (uint8_t*)to;
        while (size-- != 0)
            *a++ = value;
        return to;
    }

    void* memchr(const void* in, int value, size_t size)
    {
        for (const uint8_t* a = (const uint8_t*)in; size-- != 0; a++)
            if (*a == (uint8_t)value)
                return (void*)a;
        return nullptr;
    }

    void __aeabi_memcpy(void* a, const void* b, size_t n) { memcpy(a, b, n); }
    void __aeabi_memcpy4(void* a, const void* b, size_t n) { memcpy(a, b, n); }
    void __aeabi_memcpy8(void* a, const void* b, size_t n) { memcpy(a, b, n); }
    void __aeabi_memset(void* a, size_t n, int c) { memset(a, c, n); }
    void __aeabi_memset4(void* a, size_t n, int c) { memset(a, c, n); }
    void __aeabi_memset8(void* a, size_t n, int c) { memset(a, c, n); }
    void __aeabi_memclr(void* a, size_t n) { memset(a, 0, n); }
    void __aeabi_memclr4(void* a, size_t n) { memset(a, 0, n); }
    void __aeabi_memclr8(void* a, size_t n) { memset(a, 0, n); }
    void __aeabi_idiv0() {}
    void __aeabi_ldiv0() {}
    void __aeabi_unwind_cpp_pr0() {}
}

/* SPDX-License-Identifier: MPL-2.0
 * The few C functions the driver needs: it is linked without a C library. */
#include <stddef.h>

void *memcpy(void *to, const void *from, size_t n)
{
    char *d = to;
    const char *s = from;
    while (n--) *d++ = *s++;
    return to;
}

void *memset(void *to, int value, size_t n)
{
    char *d = to;
    while (n--) *d++ = (char)value;
    return to;
}

void *memchr(const void *in, int value, size_t n)
{
    const unsigned char *s = in;
    for (; n; --n, ++s)
        if (*s == (unsigned char)value) return (void *)s;
    return NULL;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) ++a, ++b;
    return (unsigned char)*a - (unsigned char)*b;
}

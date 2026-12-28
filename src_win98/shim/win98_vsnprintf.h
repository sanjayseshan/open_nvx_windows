/* Formatter shared by nvx.vxd and nvxrm.dll; include once per module. */
#ifndef NVX_WIN98_VSNPRINTF_H
#define NVX_WIN98_VSNPRINTF_H
#include <stddef.h>
#include <stdint.h>

static void nvx_fmt_put(char *buffer, size_t size, size_t *length, char ch)
{
    if (*length + 1 < size)
        buffer[*length] = ch;
    ++*length;
}

/* Small kernel-safe formatter for RM diagnostics. The OpenRM strings use
 * integer, pointer, character, and string conversions; no CRT is linked into
 * a VxD. */
int __attribute__((cdecl)) _vsnprintf(char *buffer, size_t size, const char *format,
                       __builtin_va_list args)
{
    size_t length = 0;
    const char *p;
    if (!buffer || !size || !format)
        return -1;
    for (p = format; *p; ++p) {
        unsigned width = 0, precision = 0;
        char pad = ' ', spec, lengthKind = 0;
        if (*p != '%') {
            nvx_fmt_put(buffer, size, &length, *p);
            continue;
        }
        ++p;
        if (*p == '%') {
            nvx_fmt_put(buffer, size, &length, '%');
            continue;
        }
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#') ++p;
        if (*p == '0') { pad = '0'; ++p; }
        if (*p == '*') { int w = __builtin_va_arg(args, int); width = w > 0 ? (unsigned)w : 0U; ++p; }
        while (*p >= '0' && *p <= '9')
            width = width * 10U + (unsigned)(*p++ - '0');
        if (*p == '.') {
            ++p;
            if (*p == '*') { int w = __builtin_va_arg(args, int); precision = w > 0 ? (unsigned)w : 0U; ++p; }
            while (*p >= '0' && *p <= '9')
                precision = precision * 10U + (unsigned)(*p++ - '0');
            pad = ' ';
        }
        if (*p == 'h' || *p == 'l' || *p == 'z' || *p == 'I') {
            lengthKind = *p++;
            if (lengthKind == 'l' && *p == 'l') { ++p; lengthKind = 'L'; }
            else if (lengthKind == 'I' && *p == '6' && p[1] == '4') {
                p += 2; lengthKind = 'L';
            }
        }
        spec = *p;
        if (spec == 's') {
            const char *s = __builtin_va_arg(args, const char *);
            size_t n = 0, i;
            if (!s) s = "(null)";
            while (s[n] && (!precision || n < precision)) ++n;
            for (i = n; i < width; ++i)
                nvx_fmt_put(buffer, size, &length, ' ');
            for (i = 0; i < n; ++i)
                nvx_fmt_put(buffer, size, &length, s[i]);
        } else if (spec == 'c') {
            nvx_fmt_put(buffer, size, &length, (char)__builtin_va_arg(args, int));
        } else if (spec == 'd' || spec == 'i' || spec == 'u' ||
                   spec == 'x' || spec == 'X' || spec == 'o' ||
                   spec == 'p') {
            char digits[32];
            size_t n = 0, i;
            uint64_t value;
            unsigned base = (spec == 'x' || spec == 'X' || spec == 'p') ? 16U :
                            (spec == 'o' ? 8U : 10U);
            int negative = 0;
            if (spec == 'p')
                value = (uint64_t)(uintptr_t)__builtin_va_arg(args, void *);
            else if (spec == 'd' || spec == 'i') {
                int64_t signedValue;
                if (lengthKind == 'L') signedValue = __builtin_va_arg(args, long long);
                else if (lengthKind == 'l' || lengthKind == 'z')
                    signedValue = __builtin_va_arg(args, long);
                else signedValue = __builtin_va_arg(args, int);
                negative = signedValue < 0;
                value = negative ? (uint64_t)(-(signedValue + 1)) + 1U :
                                   (uint64_t)signedValue;
            } else if (lengthKind == 'L') value = __builtin_va_arg(args, unsigned long long);
            else if (lengthKind == 'l' || lengthKind == 'z')
                value = __builtin_va_arg(args, unsigned long);
            else value = __builtin_va_arg(args, unsigned int);
            do {
                unsigned d = (unsigned)(value % base);
                digits[n++] = (char)(d < 10U ? '0' + d :
                    (spec == 'X' ? 'A' : 'a') + d - 10U);
                value /= base;
            } while (value && n < sizeof(digits));
            if (precision > n)
                while (n < precision && n < sizeof(digits)) digits[n++] = '0';
            if (negative) digits[n++] = '-';
            while (n < width && n < sizeof(digits)) digits[n++] = pad;
            for (i = 0; i < n; ++i)
                nvx_fmt_put(buffer, size, &length, digits[n - i - 1]);
        } else {
            nvx_fmt_put(buffer, size, &length, '%');
            if (!spec)
                break;
            nvx_fmt_put(buffer, size, &length, spec);
        }
    }
    buffer[length < size ? length : size - 1] = '\0';
    return length >= size ? -1 : (int)length;
}

#endif

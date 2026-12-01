/*
 * Binary serialization library for c/c++
 *
 * By Haipo Yang <yang@haipo.me>, 2012, 2013.
 *
 * This code is in the public domain. 
 * You may use this code any way you wish, private, educational,
 * or commercial. It's free.
 */

# ifndef _GNU_SOURCE
# define _GNU_SOURCE /* for strnlen */
# endif

# include <string.h>
# include <stdarg.h>
# include <limits.h>

# include "packf.h"

# define FROM_ARG 1
# define FROM_PTR 2

/* Consume `need` bytes from remaining length `x`, rejecting sizes that
 * do not fit in a non-negative int (API returns int byte counts). */
# define IF_LESS(x, n) do {                                             \
    size_t need_ = (size_t)(n);                                         \
    if (need_ > (size_t)INT_MAX || (x) < 0 || (size_t)(x) < need_)      \
        return PACKF_OUT_OF_BUF;                                        \
    (x) -= (int)need_;                                                  \
} while (0)

# define CHECK_ARRAY_OFFSET(type1, array_size, offset_var) do {         \
    if ((array_size) < 0)                                               \
        return PACKF_INVALID_ARG;                                       \
    if ((array_size) > 0 &&                                             \
        (size_t)(array_size) > (size_t)INT_MAX / sizeof(type1))         \
        return PACKF_INVALID_ARG;                                       \
    (offset_var) = (int)(sizeof(type1) * (size_t)(array_size));         \
} while (0)

# define NEG_RET(x) do {                                                \
    int ret_ = (x);                                                     \
    if (ret_ < 0) return ret_;                                          \
} while (0)

# include <endian.h>

/* Byte order of the data on the wire. Big endian (network byte order) is
 * the default; '<' and '>' in the format string switch it. */
# define ORDER_BE 0
# define ORDER_LE 1

# if __BYTE_ORDER == __LITTLE_ENDIAN
#  define HOST_ORDER ORDER_LE
# else
#  define HOST_ORDER ORDER_BE
# endif

# ifndef __FLOAT_WORD_ORDER
# define __FLOAT_WORD_ORDER __BYTE_ORDER
# endif

# if __FLOAT_WORD_ORDER == __LITTLE_ENDIAN
#  define HOST_FLOAT_ORDER ORDER_LE
# else
#  define HOST_FLOAT_ORDER ORDER_BE
# endif

/* Copy n (<= 8) bytes with the byte order reversed. Works on raw bytes, so
 * a swapped float/double never exists as a floating-point value, and dst
 * may be unaligned or equal to src. Sizes 2, 4 and 8 are written as shifts
 * on an integer, which compilers turn into a single bswap; a byte-by-byte
 * loop through a temporary is not recognized and is about 2x slower. */
static inline void copy_rev(void *dst, void const *src, size_t n)
{
    switch (n)
    {
        case 2:
        {
            uint16_t v;
            memcpy(&v, src, 2);
            v = (uint16_t)(v >> 8 | v << 8);
            memcpy(dst, &v, 2);
            break;
        }
        case 4:
        {
            uint32_t v;
            memcpy(&v, src, 4);
            v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
            memcpy(dst, &v, 4);
            break;
        }
        case 8:
        {
            uint64_t v;
            memcpy(&v, src, 8);
            v = ((v >> 56) & 0xFFull)       | ((v >> 40) & 0xFF00ull) |
                ((v >> 24) & 0xFF0000ull)   | ((v >> 8)  & 0xFF000000ull) |
                ((v << 8)  & 0xFF00000000ull)     | ((v << 24) & 0xFF0000000000ull) |
                ((v << 40) & 0xFF000000000000ull) | (v << 56);
            memcpy(dst, &v, 8);
            break;
        }
        default:
        {
            unsigned char tmp[8];
            unsigned char const *s = src;
            size_t i;

            for (i = 0; i < n; ++i)
                tmp[i] = s[n - 1 - i];
            memcpy(dst, tmp, n);
            break;
        }
    }
}

/* Size in bytes of the LV length prefix selected by c, or 0 if c is not
 * an LV prefix character. */
static inline int lv_size(char c)
{
    switch (c)
    {
        case '-': return 1;
        case '=': return 2;
        case '#': return 4;
    }
    return 0;
}

/* Length member of an LV field in a local struct: size (1, 2 or 4) bytes
 * in host byte order. Unaligned-safe, as #pragma pack(1) structs are not
 * guaranteed to satisfy natural alignment for multi-byte types. */
static inline void store_len(void *dst, uint32_t v, int size)
{
    if (size == 1)
    {
        uint8_t v8 = (uint8_t)v;
        memcpy(dst, &v8, sizeof(v8));
    }
    else if (size == 2)
    {
        uint16_t v16 = (uint16_t)v;
        memcpy(dst, &v16, sizeof(v16));
    }
    else
        memcpy(dst, &v, sizeof(v));
}

static inline uint32_t load_len(void const *src, int size)
{
    if (size == 1)
    {
        uint8_t v8;
        memcpy(&v8, src, sizeof(v8));
        return v8;
    }
    else if (size == 2)
    {
        uint16_t v16;
        memcpy(&v16, src, sizeof(v16));
        return v16;
    }
    else
    {
        uint32_t v32;
        memcpy(&v32, src, sizeof(v32));
        return v32;
    }
}

/* LV length prefix on the wire: size (1, 2 or 4) bytes in the given byte
 * order. */
static inline void store_len_wire(void *dst, uint32_t v, int size, int order)
{
    unsigned char *p = dst;
    int i;

    for (i = 0; i < size; ++i)
    {
        int shift = 8 * (order == ORDER_LE ? i : size - 1 - i);
        p[i] = (unsigned char)((v >> shift) & 0xFF);
    }
}

static inline uint32_t load_len_wire(void const *src, int size, int order)
{
    unsigned char const *p = src;
    uint32_t v = 0;
    int i;

    for (i = 0; i < size; ++i)
    {
        int shift = 8 * (order == ORDER_LE ? i : size - 1 - i);
        v |= (uint32_t)p[i] << shift;
    }
    return v;
}

# define IS_DIGIT(c) ((c) >= '0' && (c) <= '9')

/* Parse n decimal digits into *out. Returns 0, or -1 on overflow. */
static inline int parse_uint(char const *s, size_t n, int *out)
{
    int r = 0;
    size_t i;

    for (i = 0; i < n; ++i)
    {
        int digit = s[i] - '0';

        if (r > (INT_MAX - digit) / 10)
            return -1;
        r = r * 10 + digit;
    }

    *out = r;
    return 0;
}

# define PARSE_NUM(str_num, end, num_var, empty_val) do {               \
    if ((str_num) == (end))                                             \
        (num_var) = (empty_val);                                        \
    else if (parse_uint((str_num),                                      \
                          (size_t)((end) - (str_num)), &(num_var)) < 0) \
        return PACKF_INVALID_ARG;                                       \
} while (0)

/* Size of a struct body in local memory, computed from the format alone.
 * Accumulated in size_t and bounded by INT_MAX, so that a large count in
 * the format cannot overflow an int. */
static int local_struct_len(char const *format)
{
    size_t len = 0;
    int u_len, num, lv, has_num, bracket_stack;
    char const *f = format, *str_num;
    char type;

    while (*f)
    {
        if (*f == ' ' || *f == '<' || *f == '>')
        {
            ++f;
            continue;
        }

        lv = lv_size(*f);
        if (lv)
            ++f;

        str_num = f;
        while (IS_DIGIT(*f))
            ++f;
        has_num = f != str_num;
        PARSE_NUM(str_num, f, num, 1);

        type = *(f++);
        if (!type)
            return PACKF_EXPECT_FORMAT;

        switch (type)
        {
            case 'a':
            case 'c':
            case 's':
            case 'S':
                u_len = 1;
                break;
            case 'w':
                u_len = 2;
                break;
            case 'd':
            case 'f':
                u_len = 4;
                break;
            case 'D':
            case 'F':
                u_len = 8;
                break;
            case '[':
                NEG_RET(u_len = local_struct_len(f));
                bracket_stack = 1;
                while (bracket_stack)
                {
                    if (!(*f))
                        return PACKF_NOT_MATCH;
                    else if (*f == '[')
                        ++bracket_stack;
                    else if (*f == ']')
                        --bracket_stack;

                    ++f;
                }

                break;
            case ']':
                if (lv || has_num)
                    return PACKF_NOT_FORMAT;
                return (int)len;
            default:
                return PACKF_NOT_FORMAT;
        }

        if (u_len && (size_t)num > (size_t)INT_MAX / (size_t)u_len)
            return PACKF_INVALID_ARG;
        len += (size_t)lv + (size_t)num * (size_t)u_len;
        if (len > (size_t)INT_MAX)
            return PACKF_INVALID_ARG;
    }

    return (int)len;
}

/* Largest length an LV prefix of lv_type bytes can carry. Lengths are
 * ints throughout, so a 4-byte prefix is limited to INT_MAX. */
# define LV_MAX(lv_type)                                                \
    ((lv_type) == 1 ? 0xFF : (lv_type) == 2 ? 0xFFFF : INT_MAX)

/* Write the LV length prefix at des (space must already be reserved) and
 * advance des. Fails if lv_len does not fit in the prefix. */
# define PUT_LV_LEN(des) do {                                           \
    if (lv_len > LV_MAX(lv_type)) return PACKF_BE_CUT_OFF;              \
    store_len_wire(des, (uint32_t)lv_len, lv_type, order);              \
    (des) = (char *)(des) + lv_type;                                    \
} while (0)

/* Reserve space for the LV length prefix, then write it. */
# define SET_LV_LEN(des) do {                                           \
    IF_LESS(*left_len, lv_type);                                        \
    PUT_LV_LEN(des);                                                    \
} while (0)

# define SET_LV(des, src) do {                                          \
    if (lv_type)                                                        \
    {                                                                   \
        if (from == FROM_ARG) lv_len = va_arg(va, int);                 \
        else                                                            \
        {                                                               \
            uint32_t len_ = load_len(src, lv_type);                     \
            if (len_ > (uint32_t)INT_MAX) return PACKF_INVALID_ARG;     \
            lv_len = (int)len_;                                         \
            (src) = (char *)(src) + lv_type;                            \
        }                                                               \
        if (lv_len < 0) return PACKF_INVALID_ARG;                       \
        if (num != -1 && lv_len > num) return PACKF_BE_CUT_OFF;         \
        SET_LV_LEN(des);                                                \
    }                                                                   \
} while (0)

# define DO_PACKF(type1, type2, host_order) do {                        \
    type1 tmp_;                                                         \
    int swap_ = (sizeof(type1) > 1 && order != (host_order));           \
    SET_LV(*net, *locale);                                              \
    if (num == -1 && !lv_type)                                          \
    {                                                                   \
        IF_LESS(*left_len, sizeof(type1));                              \
        if (from == FROM_ARG)                                           \
        {                                                               \
            tmp_ = (type1)(va_arg(va, type2));                          \
            src = (char *)&tmp_;                                        \
        }                                                               \
        else                                                            \
        {                                                               \
            src = *locale;                                              \
            *locale = (char *)*locale + sizeof(type1);                  \
        }                                                               \
        if (swap_)                                                      \
            copy_rev(*net, src, sizeof(type1));                         \
        else                                                            \
            memcpy(*net, src, sizeof(type1));                           \
        *net = (char *)*net + sizeof(type1);                            \
    }                                                                   \
    else                                                                \
    {                                                                   \
        if (from == FROM_ARG)                                           \
            src = va_arg(va, char *);                                   \
        else                                                            \
            src = *locale;                                              \
        des = *net;                                                     \
        array_size = lv_type ? lv_len : num;                            \
        CHECK_ARRAY_OFFSET(type1, array_size, offset);                  \
        if (offset)                                                     \
        {                                                               \
            IF_LESS(*left_len, offset);                                 \
            if (swap_)                                                  \
            {                                                           \
                for (i = 0; i < array_size; i++)                        \
                    copy_rev(des + i * sizeof(type1),                   \
                               src + i * sizeof(type1), sizeof(type1)); \
            }                                                           \
            else                                                        \
                memcpy(des, src, (size_t)offset);                       \
            *net = (char *)*net + offset;                               \
        }                                                               \
        if (from == FROM_PTR)                                           \
        {                                                               \
            if (lv_type && num != -1)                                   \
                *locale = (char *)*locale + num * sizeof(type1);        \
            else                                                        \
                *locale = (char *)*locale + offset;                     \
        }                                                               \
    }                                                                   \
} while (0)

static int do_pack(void **net, int *left_len, char const *format,
        int from, va_list va, void **locale, int depth, int order)
{
    int buf_len = *left_len;
    int num, i, array_size, offset, bracket_stack, lv_len = 0;
    char const *f = format, *str_num;
    char *src, *des;
    char type, lv_type;
    int struct_len_locale = 0;
    void *struct_start_locale, *struct_start_net, *p_struct_len;

    while (*f)
    {
        if (*f == ' ')
        {
            ++f;
            continue;
        }

        /* Byte order switch: applies to the following fields, and to
         * nested structs, but does not leak out of the enclosing []. */
        if (*f == '<' || *f == '>')
        {
            order = (*f == '<') ? ORDER_LE : ORDER_BE;
            ++f;
            continue;
        }

        lv_type = (char)lv_size(*f);
        if (lv_type)
            ++f;

        str_num = f;
        while (IS_DIGIT(*f))
            ++f;
        PARSE_NUM(str_num, f, num, -1);

        type = *(f++);
        if (!type)
            return PACKF_EXPECT_FORMAT;

        switch (type)
        {
            case '[':
                if (lv_type && num == -1)
                {
                    if (from == FROM_ARG)
                        *locale = va_arg(va, char *);

                    /* Reserve the length prefix before packing the body,
                     * so the body cannot be written past the buffer end. */
                    IF_LESS(*left_len, lv_type);
                    p_struct_len = *net;
                    struct_start_net = *net = (char *)*net + lv_type;
                    if (from == FROM_PTR)
                        *locale = (char *)*locale + lv_type;
                    NEG_RET(do_pack(net, left_len, f, FROM_PTR,
                                va, locale, depth + 1, order));
                    lv_len = (char *)*net - (char *)struct_start_net;
                    PUT_LV_LEN(p_struct_len);
                }
                else
                {
                    SET_LV(*net, *locale);
                    if (from == FROM_ARG)
                        *locale = va_arg(va, char *);

                    array_size = lv_type ? lv_len : (num == -1 ? 1 : num);
                    for (i = 0; i < array_size; i++)
                    {
                        struct_start_locale = *locale;
                        NEG_RET(do_pack(net, left_len, f, FROM_PTR,
                                    va, locale, depth + 1, order));
                        struct_len_locale = (char *)*locale -
                            (char *)struct_start_locale;
                    }
                    if (lv_type && from == FROM_PTR)
                    {
                        if (array_size == 0)
                            NEG_RET(struct_len_locale = local_struct_len(f));
                        *locale = (char *)*locale +
                            (size_t)struct_len_locale * (size_t)(num - lv_len);
                    }
                }

                bracket_stack = 1;
                while (bracket_stack)
                {
                    if (!(*f))
                        return PACKF_NOT_MATCH;
                    else if (*f == '[')
                        ++bracket_stack;
                    else if (*f == ']')
                        --bracket_stack;

                    ++f;
                }

                break;
            case ']':
                /* ']' takes no LV prefix or count. */
                if (lv_type || num != -1)
                    return PACKF_NOT_FORMAT;
                /* A top-level ']' has no matching '['. */
                if (depth == 0)
                    return PACKF_NOT_MATCH;
                return 0;
            case 's':
            case 'S':
                des = *net;
                if (from == FROM_ARG)
                    src = va_arg(va, char *);
                else
                    src = (char *)*locale + lv_type;

                if (lv_type)
                {
                    lv_len = 0;
                    if (num == -1)
                        lv_len = strlen(src);
                    else if (num)
                    {
                        lv_len = strnlen(src, num - 1);
                        if (src[lv_len])
                            return PACKF_BE_CUT_OFF;
                    }

                    SET_LV_LEN(des);

                    if (lv_len)
                    {
                        IF_LESS(*left_len, lv_len);
                        memcpy(des, src, lv_len);
                    }

                    offset = lv_type + lv_len;
                    *net = (char *)*net + offset;
                    if (from == FROM_PTR)
                    {
                        if (num == -1)
                            *locale = (char *)*locale + offset + 1;
                        else
                            *locale = (char *)*locale + lv_type + num;
                    }
                }
                else
                {
                    if (num == -1)
                    {
                        offset = strlen(src) + 1;
                        IF_LESS(*left_len, offset);
                        strcpy(des, src);
                    }
                    else if (type == 's')
                    {
                        offset = num;
                        IF_LESS(*left_len, offset);

                        for (i = 0; i < offset; ++i)
                            if (!(des[i] = src[i]))
                                break;

                        if (offset && i == offset)
                        {
                            des[i - 1] = '\0';
                            return PACKF_BE_CUT_OFF;
                        }

                        for (++i; i < offset; ++i)
                            des[i] = '\0';
                    }
                    else
                    {
                        offset = strnlen(src, num);
                        if (num && offset == num)
                            return PACKF_BE_CUT_OFF;
                        offset += num ? 1 : 0;
                        IF_LESS(*left_len, offset);

                        for (i = 0; i < offset; ++i)
                            if (!(des[i] = src[i]))
                                break;
                    }

                    *net = (char *)*net + offset;
                    if (from == FROM_PTR)
                    {
                        if (num >= 0 && type == 'S')
                            *locale = (char *)*locale + num;
                        else
                            *locale = (char *)*locale + offset;
                    }
                }

                break;
            case 'a':
                SET_LV(*net, *locale);

                offset = lv_type ? lv_len : (num == -1 ? 1 : num);
                IF_LESS(*left_len, offset);
                memset(*net, 0, offset);
                *net = (char *)*net + offset;
                if (from == FROM_PTR)
                {
                    if (lv_type && num != -1)
                        *locale = (char *)*locale + num;
                    else
                        *locale = (char *)*locale + offset;
                }

                break;
            case 'c':
                DO_PACKF(int8_t, int, HOST_ORDER);

                break;
            case 'w':
                DO_PACKF(int16_t, int, HOST_ORDER);

                break;
            case 'd':
                DO_PACKF(int32_t, int, HOST_ORDER);

                break;
            case 'D':
                DO_PACKF(int64_t, int64_t, HOST_ORDER);

                break;
            case 'f':
                DO_PACKF(float, double, HOST_FLOAT_ORDER);

                break;
            case 'F':
                DO_PACKF(double, double, HOST_FLOAT_ORDER);

                break;
            default:
                return PACKF_NOT_FORMAT;
        }
    }

    return buf_len - *left_len;
}

# define SET_LEN(des, len) store_len(des, (uint32_t)(len), lv_type)

/* Read the LV length prefix at src and advance src. A 4-byte prefix can
 * declare more than an int holds; no buffer is that large, so reject it
 * before it could turn into a negative length. */
# define GET_LV_LEN(src) do {                                           \
    uint32_t len_;                                                      \
    IF_LESS(*left_len, lv_type);                                        \
    len_ = load_len_wire(src, lv_type, order);                          \
    if (len_ > (uint32_t)INT_MAX) return PACKF_OUT_OF_BUF;              \
    lv_len = (int)len_;                                                 \
    (src) = (char *)(src) + lv_type;                                    \
} while (0)

# define GET_LV(des, src) do {                                          \
    if (lv_type)                                                        \
    {                                                                   \
        GET_LV_LEN(src);                                                \
        if (num != -1 && lv_len > num) return PACKF_BE_CUT_OFF;         \
        if (from == FROM_ARG) SET_LEN(va_arg(va, char *), lv_len);      \
        else { SET_LEN(des, lv_len); (des) = (char *)des + lv_type; }   \
    }                                                                   \
} while (0)

# define DO_UNPACKF(type, host_order) do {                              \
    int swap_ = (sizeof(type) > 1 && order != (host_order));            \
    GET_LV(*locale, *net);                                              \
    if (num == -1 && !lv_type)                                          \
    {                                                                   \
        IF_LESS(*left_len, sizeof(type));                               \
        if (from == FROM_ARG)                                           \
            des = va_arg(va, char *);                                   \
        else                                                            \
        {                                                               \
            des = *locale;                                              \
            *locale = (char *)*locale + sizeof(type);                   \
        }                                                               \
        if (swap_)                                                      \
            copy_rev(des, *net, sizeof(type));                          \
        else                                                            \
            memcpy(des, *net, sizeof(type));                            \
        *net = (char *)*net + sizeof(type);                             \
    }                                                                   \
    else                                                                \
    {                                                                   \
        if (from == FROM_ARG)                                           \
            des = va_arg(va, char *);                                   \
        else                                                            \
            des = *locale;                                              \
        src = *net;                                                     \
        array_size = lv_type ? lv_len : num;                            \
        CHECK_ARRAY_OFFSET(type, array_size, offset);                   \
        if (offset)                                                     \
        {                                                               \
            IF_LESS(*left_len, offset);                                 \
            if (swap_)                                                  \
            {                                                           \
                for (i = 0; i < array_size; i++)                        \
                    copy_rev(des + i * sizeof(type),                    \
                               src + i * sizeof(type), sizeof(type));   \
            }                                                           \
            else                                                        \
                memcpy(des, src, (size_t)offset);                       \
            *net = (char *)*net + offset;                               \
        }                                                               \
        if (from == FROM_PTR)                                           \
        {                                                               \
            if (lv_type && num != -1)                                   \
                *locale = (char *)*locale + num * sizeof(type);         \
            else                                                        \
                *locale = (char *)*locale + offset;                     \
        }                                                               \
    }                                                                   \
} while (0)

static int do_unpack(void **net, int *left_len, char const *format,
        int from, va_list va, void **locale, int depth, int order)
{
    int buf_len = *left_len;
    int num, i, array_size, offset, bracket_stack, lv_len = 0;
    char const *f = format, *str_num;
    char *src, *des;
    char type, lv_type;
    int struct_len_locale = 0, struct_len_net = 0;
    void *struct_start_locale, *struct_start_net;

    while (*f)
    {
        if (*f == ' ')
        {
            ++f;
            continue;
        }

        /* Byte order switch: applies to the following fields, and to
         * nested structs, but does not leak out of the enclosing []. */
        if (*f == '<' || *f == '>')
        {
            order = (*f == '<') ? ORDER_LE : ORDER_BE;
            ++f;
            continue;
        }

        lv_type = (char)lv_size(*f);
        if (lv_type)
            ++f;

        str_num = f;
        while (IS_DIGIT(*f))
            ++f;
        PARSE_NUM(str_num, f, num, -1);

        type = *(f++);
        if (!type)
            return PACKF_EXPECT_FORMAT;

        switch (type)
        {
            case '[':
                if (lv_type && num == -1)
                {
                    if (from == FROM_ARG)
                        *locale = va_arg(va, char *);

                    GET_LV_LEN(*net);
                    /* The declared struct length must fit in the input,
                     * and is consumed from it as a whole. */
                    IF_LESS(*left_len, lv_len);
                    struct_len_net = lv_len;
                    struct_start_net = *net;
                    if (from == FROM_PTR)
                    {
                        SET_LEN(*locale, lv_len);
                        *locale = (char *)*locale + lv_type;
                    }
                    NEG_RET(do_unpack(net, &struct_len_net, f, FROM_PTR,
                                va, locale, depth + 1, order));
                    *net = (char *)struct_start_net + lv_len;
                }
                else
                {
                    GET_LV(*locale, *net);
                    if (from == FROM_ARG)
                        *locale = va_arg(va, char *);

                    array_size = lv_type ? lv_len : (num == -1 ? 1 : num);
                    for (i = 0; i < array_size; i++)
                    {
                        struct_start_locale = *locale;
                        NEG_RET(do_unpack(net, left_len, f, FROM_PTR,
                                    va, locale, depth + 1, order));
                        struct_len_locale = (char *)*locale -
                            (char *)struct_start_locale;
                    }
                    if (lv_type && from == FROM_PTR)
                    {
                        if (array_size == 0)
                            NEG_RET(struct_len_locale = local_struct_len(f));
                        *locale = (char *)*locale +
                            (size_t)struct_len_locale * (size_t)(num - lv_len);
                    }
                }

                bracket_stack = 1;
                while (bracket_stack)
                {
                    if (!(*f))
                        return PACKF_NOT_MATCH;
                    else if (*f == '[')
                        ++bracket_stack;
                    else if (*f == ']')
                        --bracket_stack;

                    ++f;
                }

                break;
            case ']':
                /* ']' takes no LV prefix or count. */
                if (lv_type || num != -1)
                    return PACKF_NOT_FORMAT;
                /* A top-level ']' has no matching '['. */
                if (depth == 0)
                    return PACKF_NOT_MATCH;
                return 0;
            case 's':
            case 'S':
                src = *net;
                if (from == FROM_ARG)
                    des = va_arg(va, char *);
                else
                    des = (char *)*locale;

                if (lv_type)
                {
                    GET_LV_LEN(src);

                    if ((num == 0 && lv_len) || (num > 0 && lv_len > num - 1))
                        return PACKF_BE_CUT_OFF;

                    if (from == FROM_PTR)
                    {
                        SET_LEN(des, lv_len);
                        des += lv_type;
                    }

                    if (lv_len)
                    {
                        IF_LESS(*left_len, lv_len);
                        memcpy(des, src, lv_len);
                    }

                    if (num != 0)
                        *(des + lv_len) = '\0';

                    offset = lv_type + lv_len;
                    *net = (char *)*net + offset;
                    if (from == FROM_PTR)
                    {
                        if (num == -1)
                            *locale = (char *)*locale + offset + 1;
                        else
                            *locale = (char *)*locale + lv_type + num;
                    }
                }
                else
                {
                    if (num == -1)
                    {
                        size_t slen;

                        if (*left_len < 0)
                            return PACKF_OUT_OF_BUF;
                        slen = strnlen(src, (size_t)(*left_len));
                        if (slen >= (size_t)(*left_len))
                            return PACKF_OUT_OF_BUF;
                        offset = (int)slen + 1;
                        IF_LESS(*left_len, offset);
                        memcpy(des, src, (size_t)offset);
                    }
                    else if (type == 's')
                    {
                        offset = num;
                        IF_LESS(*left_len, offset);

                        for (i = 0; i < offset; ++i)
                            if (!(des[i] = src[i]))
                                break;

                        if (offset && i == offset)
                        {
                            des[i - 1] = 0;
                            return PACKF_BE_CUT_OFF;
                        }
                    }
                    else
                    {
                        size_t max_scan;

                        if (*left_len < 0)
                            return PACKF_OUT_OF_BUF;
                        max_scan = (size_t)num;
                        if (max_scan > (size_t)(*left_len))
                            max_scan = (size_t)(*left_len);
                        offset = (int)strnlen(src, max_scan);
                        if (num && offset == num)
                            return PACKF_BE_CUT_OFF;
                        offset += num ? 1 : 0;
                        IF_LESS(*left_len, offset);
                        memcpy(des, src, (size_t)offset);
                    }

                    *net = (char *)*net + offset;
                    if (from == FROM_PTR)
                    {
                        if (num >= 0 && type == 'S')
                            *locale = (char *)*locale + num;
                        else
                            *locale = (char *)*locale + offset;
                    }
                }

                break;
            case 'a':
                GET_LV(*locale, *net);

                offset = lv_type ? lv_len : (num == -1 ? 1 : num);
                IF_LESS(*left_len, offset);
                *net = (char *)*net + offset;
                if (from == FROM_PTR)
                {
                    memset(*locale, 0, offset);
                    if (lv_type && num != -1)
                        *locale = (char *)*locale + num;
                    else
                        *locale = (char *)*locale + offset;
                }

                break;
            case 'c':
                DO_UNPACKF(int8_t, HOST_ORDER);

                break;
            case 'w':
                DO_UNPACKF(int16_t, HOST_ORDER);

                break;
            case 'd':
                DO_UNPACKF(int32_t, HOST_ORDER);

                break;
            case 'D':
                DO_UNPACKF(int64_t, HOST_ORDER);

                break;
            case 'f':
                DO_UNPACKF(float, HOST_FLOAT_ORDER);

                break;
            case 'F':
                DO_UNPACKF(double, HOST_FLOAT_ORDER);

                break;
            default:
                return PACKF_NOT_FORMAT;
        }
    }

    return buf_len - *left_len;
}

static int check_buf_size(size_t max)
{
    if (max > (size_t)INT_MAX)
        return PACKF_INVALID_ARG;
    return 0;
}

static int check_left(int *left)
{
    if (!left || *left < 0)
        return PACKF_INVALID_ARG;
    return 0;
}

int packf(void *dest, size_t max, char const *format, ...)
{
    va_list va;
    int ret, left_len;
    void *net = dest, *locale = NULL;

    if (!dest)
        return PACKF_NULL_POINTER;
    if ((ret = check_buf_size(max)) < 0)
        return ret;
    if (!format)
        return 0;

    left_len = (int)max;

    va_start(va, format);
    ret = do_pack(&net, &left_len, format, FROM_ARG, va, &locale, 0, ORDER_BE);
    va_end(va);

    return ret;
}

int unpackf(void const *src, size_t max, char const *format, ...)
{
    va_list va;
    int ret, left_len;
    /* The unpack path only reads through net; the cast drops const
     * because do_unpack shares its cursor type with the vunpack API. */
    void *net = (void *)src, *locale = NULL;

    if (!src)
        return PACKF_NULL_POINTER;
    if ((ret = check_buf_size(max)) < 0)
        return ret;
    if (!format)
        return 0;

    left_len = (int)max;

    va_start(va, format);
    ret = do_unpack(&net, &left_len, format, FROM_ARG, va, &locale, 0, ORDER_BE);
    va_end(va);

    return ret;
}

int vpackf(void **current, int *left, char const *format, ...)
{
    va_list va;
    int ret, left_len;
    void *net, *locale = NULL;

    if (!current || !*current || !left)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (!format)
        return 0;

    net = *current;
    left_len = *left;

    va_start(va, format);
    ret = do_pack(&net, &left_len, format, FROM_ARG, va, &locale, 0, ORDER_BE);
    va_end(va);

    if (ret > 0)
    {
        *current = net;
        *left    = left_len;
    }

    return ret;
}

int vunpackf(void **current, int *left, char const *format, ...)
{
    va_list va;
    int ret, left_len;
    void *net, *locale = NULL;

    if (!current || !*current || !left)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (!format)
        return 0;

    net = *current;
    left_len = *left;

    va_start(va, format);
    ret = do_unpack(&net, &left_len, format, FROM_ARG, va, &locale, 0, ORDER_BE);
    va_end(va);

    if (ret > 0)
    {
        *current = net;
        *left    = left_len;
    }

    return ret;
}

int vpacka(void **current, int *left, char const *format, va_list arg)
{
    int ret, left_len;
    void *net, *locale = NULL;

    if (!current || !*current || !left)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (!format)
        return 0;

    net = *current;
    left_len = *left;
    ret = do_pack(&net, &left_len, format, FROM_ARG, arg, &locale, 0, ORDER_BE);

    if (ret > 0)
    {
        *current = net;
        *left    = left_len;
    }

    return ret;
}

int vunpacka(void **current, int *left, char const *format, va_list arg)
{
    int ret, left_len;
    void *net, *locale = NULL;

    if (!current || !*current || !left)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (!format)
        return 0;

    net = *current;
    left_len = *left;
    ret = do_unpack(&net, &left_len, format, FROM_ARG, arg, &locale, 0, ORDER_BE);

    if (ret > 0)
    {
        *current = net;
        *left    = left_len;
    }

    return ret;
}

int vpackn(void **current, int *left, void const *buf, size_t n)
{
    int ret;

    if (!current || !*current || !left || !buf)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (n > (size_t)INT_MAX)
        return PACKF_INVALID_ARG;

    IF_LESS(*left, n);
    memcpy(*current, buf, n);
    *current = (char *)*current + n;

    return (int)n;
}

int vunpackn(void **current, int *left, void *buf, size_t n)
{
    int ret;

    if (!current || !*current || !left || !buf)
        return PACKF_NULL_POINTER;
    if ((ret = check_left(left)) < 0)
        return ret;
    if (n > (size_t)INT_MAX)
        return PACKF_INVALID_ARG;

    IF_LESS(*left, n);
    memcpy(buf, *current, n);
    *current = (char *)*current + n;

    return (int)n;
}


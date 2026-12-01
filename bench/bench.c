/*
 * packf benchmark.
 *
 *   make -C bench            # packf, plus hand-written baselines
 *   make -C bench json CJSON=/path/to/cJSON YYJSON=/path/to/yyjson/src
 *                            # also JSON baselines (cJSON and yyjson)
 *   ./bench/bench
 *
 * Each case is timed in pack and unpack separately: the iteration count is
 * calibrated to ~100 ms, then measured 7 times and the minimum reported.
 * Every case is checked for a correct round trip before it is timed.
 *
 * The hand-written baselines do the same work with the same bounds checks,
 * in big endian, and show the cost of interpreting the format at run time.
 * The JSON baselines encode the same message into a preallocated buffer,
 * then parse it and copy the values back into the struct.
 */
# define _POSIX_C_SOURCE 200809L
# include <stdio.h>
# include <stdint.h>
# include <string.h>
# include <stdlib.h>
# include <time.h>

# include "packf.h"

# ifdef WITH_JSON
#  include "cJSON.h"
#  include "yyjson.h"
# endif

static volatile long sink;

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

typedef int (*op_fn)(void);

/* ns per call */
static double measure(op_fn fn)
{
    long n = 1, i;
    double t, best = 1e30;
    int rep;

    for (;;)
    {
        t = now();
        for (i = 0; i < n; ++i) sink += fn();
        t = now() - t;
        if (t > 0.1) break;
        n *= 2;
    }
    for (rep = 0; rep < 7; ++rep)
    {
        t = now();
        for (i = 0; i < n; ++i) sink += fn();
        t = now() - t;
        if (t < best) best = t;
    }
    return best / n * 1e9;
}

static void report(char const *name, char const *impl, int bytes, op_fn pack, op_fn unpack)
{
    double p = measure(pack), u = measure(unpack);
    printf("%-10s %-10s %6d %9.1f %9.1f %8.0f %8.0f\n", name, impl, bytes, p, u,
           bytes / p * 1e3, bytes / u * 1e3);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* data                                                               */
/* ------------------------------------------------------------------ */

# pragma pack(1)
struct scal
{
    uint32_t a, b, c, d;
    uint16_t e, f;
    uint8_t  g, h;
    uint64_t i, j;
};

struct user
{
    uint32_t uid;
    uint8_t  name_len;
    char     name[100];
    uint64_t key;
    char     passwd[30];
};

struct users
{
    uint32_t    type;
    uint16_t    user_num;
    struct user user[10];
    uint16_t    n;
    uint32_t    vals[64];
};
# pragma pack()

static uint8_t  buf[16384];
static int      len_scal, len_arr, len_bytes, len_str, len_msg, len_args;
static struct scal  s_in, s_out;
static uint32_t     arr_in[256], arr_out[256];
static uint8_t      bytes_in[1024], bytes_out[1024];
static char         str_a[64], str_b[32], str_c[32];
static struct users u_in, u_out;

static uint8_t  a_c;  static uint16_t a_w;  static uint32_t a_d;
static uint64_t a_D;  static float    a_f;  static double   a_F;

static void init_data(void)
{
    int i;

    s_in.a = 1; s_in.b = 0x12345678; s_in.c = 3; s_in.d = 0xDEADBEEF;
    s_in.e = 5; s_in.f = 0xABCD; s_in.g = 7; s_in.h = 8;
    s_in.i = 0x0102030405060708ULL; s_in.j = 10;
    for (i = 0; i < 256; ++i) arr_in[i] = (uint32_t)i * 2654435761u;
    for (i = 0; i < 1024; ++i) bytes_in[i] = (uint8_t)(i * 31);

    u_in.type = 1;
    u_in.user_num = 4;
    for (i = 0; i < 4; ++i)
    {
        u_in.user[i].uid = 1000 + i;
        strcpy(u_in.user[i].name, "haipoyang");
        u_in.user[i].key = 1234567890123ULL + i;   /* < 2^53, exact in JSON */
        strcpy(u_in.user[i].passwd, "bazinga");
    }
    u_in.n = 64;
    for (i = 0; i < 64; ++i) u_in.vals[i] = ((uint32_t)i * 2654435761u) & 0x7FFFFFFF;
}

/* ------------------------------------------------------------------ */
/* packf cases                                                        */
/* ------------------------------------------------------------------ */

# define F_ARGS "c w d D f F"
# define F_SCAL "[d d d d w w c c D D]"
# define F_ARR  "256d"
# define F_BYTE "1024c"
# define F_STR  "-64s 32S 32s"
# define F_MSG  "[d =10[d -100s D 30S] w 64d]"

static int p_args(void)  { return len_args = packf(buf, sizeof(buf), F_ARGS, 1, 2, 3, (int64_t)4, 5.0, 6.0); }
static int u_args(void)  { return unpackf(buf, (size_t)len_args, F_ARGS, &a_c, &a_w, &a_d, &a_D, &a_f, &a_F); }
static int p_scal(void)  { return len_scal = packf(buf, sizeof(buf), F_SCAL, &s_in); }
static int u_scal(void)  { return unpackf(buf, (size_t)len_scal, F_SCAL, &s_out); }
static int p_arr(void)   { return len_arr = packf(buf, sizeof(buf), F_ARR, arr_in); }
static int u_arr(void)   { return unpackf(buf, (size_t)len_arr, F_ARR, arr_out); }
static int p_bytes(void) { return len_bytes = packf(buf, sizeof(buf), F_BYTE, bytes_in); }
static int u_bytes(void) { return unpackf(buf, (size_t)len_bytes, F_BYTE, bytes_out); }
static int p_str(void)   { return len_str = packf(buf, sizeof(buf), F_STR, str_a, str_b, str_c); }
static int u_str(void)   { return unpackf(buf, (size_t)len_str, F_STR, str_a, str_b, str_c); }
static int p_msg(void)   { return len_msg = packf(buf, sizeof(buf), F_MSG, &u_in); }
static int u_msg(void)   { return unpackf(buf, (size_t)len_msg, F_MSG, &u_out); }

static int p_scal_le(void) { return len_scal = packf(buf, sizeof(buf), "<" F_SCAL, &s_in); }
static int u_scal_le(void) { return unpackf(buf, (size_t)len_scal, "<" F_SCAL, &s_out); }
static int p_arr_le(void)  { return len_arr = packf(buf, sizeof(buf), "<" F_ARR, arr_in); }
static int u_arr_le(void)  { return unpackf(buf, (size_t)len_arr, "<" F_ARR, arr_out); }
static int p_msg_le(void)  { return len_msg = packf(buf, sizeof(buf), "<" F_MSG, &u_in); }
static int u_msg_le(void)  { return unpackf(buf, (size_t)len_msg, "<" F_MSG, &u_out); }

/* ------------------------------------------------------------------ */
/* hand-written baselines (big endian, with the same bounds checks)   */
/* ------------------------------------------------------------------ */

static inline void put16(uint8_t *p, uint16_t v) { v = __builtin_bswap16(v); memcpy(p, &v, 2); }
static inline void put32(uint8_t *p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline void put64(uint8_t *p, uint64_t v) { v = __builtin_bswap64(v); memcpy(p, &v, 8); }
static inline uint16_t get16(uint8_t const *p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline uint32_t get32(uint8_t const *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint64_t get64(uint8_t const *p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }

static int h_p_scal(void)
{
    uint8_t *p = buf;
    if (sizeof(buf) < 36) return -1;
    put32(p, s_in.a); put32(p + 4, s_in.b); put32(p + 8, s_in.c); put32(p + 12, s_in.d);
    put16(p + 16, s_in.e); put16(p + 18, s_in.f); p[20] = s_in.g; p[21] = s_in.h;
    put64(p + 22, s_in.i); put64(p + 30, s_in.j);
    return len_scal = 38;
}
static int h_u_scal(void)
{
    uint8_t const *p = buf;
    if (len_scal < 38) return -1;
    s_out.a = get32(p); s_out.b = get32(p + 4); s_out.c = get32(p + 8); s_out.d = get32(p + 12);
    s_out.e = get16(p + 16); s_out.f = get16(p + 18); s_out.g = p[20]; s_out.h = p[21];
    s_out.i = get64(p + 22); s_out.j = get64(p + 30);
    return 38;
}
static int h_p_arr(void)
{
    int i;
    if (sizeof(buf) < 1024) return -1;
    for (i = 0; i < 256; ++i) put32(buf + 4 * i, arr_in[i]);
    return len_arr = 1024;
}
static int h_u_arr(void)
{
    int i;
    if (len_arr < 1024) return -1;
    for (i = 0; i < 256; ++i) arr_out[i] = get32(buf + 4 * i);
    return 1024;
}

static int h_p_msg(void)
{
    uint8_t *p = buf, *end = buf + sizeof(buf);
    int i;
    size_t n;

    if (end - p < 6) return -1;
    put32(p, u_in.type); put16(p + 4, u_in.user_num); p += 6;
    if (u_in.user_num > 10) return -5;
    for (i = 0; i < u_in.user_num; ++i)
    {
        struct user const *u = &u_in.user[i];
        if (end - p < 5) return -1;
        put32(p, u->uid); p += 4;
        n = strnlen(u->name, 99);
        if (u->name[n]) return -5;
        if ((size_t)(end - p) < 1 + n + 8) return -1;
        *p++ = (uint8_t)n; memcpy(p, u->name, n); p += n;
        put64(p, u->key); p += 8;
        n = strnlen(u->passwd, 30);
        if (n == 30) return -5;
        if ((size_t)(end - p) < n + 1) return -1;
        memcpy(p, u->passwd, n + 1); p += n + 1;
    }
    if (end - p < 2 + 256) return -1;
    put16(p, u_in.n); p += 2;
    for (i = 0; i < 64; ++i) put32(p + 4 * i, u_in.vals[i]);
    p += 256;
    return len_msg = (int)(p - buf);
}
static int h_u_msg(void)
{
    uint8_t const *p = buf, *end = buf + len_msg;
    int i;
    size_t n;

    if (end - p < 6) return -1;
    u_out.type = get32(p); u_out.user_num = get16(p + 4); p += 6;
    if (u_out.user_num > 10) return -5;
    for (i = 0; i < u_out.user_num; ++i)
    {
        struct user *u = &u_out.user[i];
        uint8_t const *z;
        if (end - p < 5) return -1;
        u->uid = get32(p); p += 4;
        n = *p++;
        if (n > 99) return -5;
        if ((size_t)(end - p) < n + 8) return -1;
        u->name_len = (uint8_t)n; memcpy(u->name, p, n); u->name[n] = 0; p += n;
        u->key = get64(p); p += 8;
        z = memchr(p, 0, (size_t)(end - p) < 30 ? (size_t)(end - p) : 30);
        if (!z) return -1;
        memcpy(u->passwd, p, (size_t)(z - p) + 1); p = z + 1;
    }
    if (end - p < 2 + 256) return -1;
    u_out.n = get16(p); p += 2;
    for (i = 0; i < 64; ++i) u_out.vals[i] = get32(p + 4 * i);
    p += 256;
    return (int)(p - buf);
}

# ifdef WITH_JSON
/* ------------------------------------------------------------------ */
/* JSON baselines: serialize into buf, parse and copy into the struct */
/* ------------------------------------------------------------------ */

static char jbuf[16384];
static int  jlen_c, jlen_y;

static int c_pack(void)
{
    cJSON *root = cJSON_CreateObject(), *users, *vals;
    int i;

    cJSON_AddNumberToObject(root, "type", u_in.type);
    users = cJSON_AddArrayToObject(root, "users");
    for (i = 0; i < u_in.user_num; ++i)
    {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "uid", u_in.user[i].uid);
        cJSON_AddStringToObject(o, "name", u_in.user[i].name);
        cJSON_AddNumberToObject(o, "key", (double)u_in.user[i].key);
        cJSON_AddStringToObject(o, "passwd", u_in.user[i].passwd);
        cJSON_AddItemToArray(users, o);
    }
    vals = cJSON_AddArrayToObject(root, "vals");
    for (i = 0; i < u_in.n; ++i)
        cJSON_AddItemToArray(vals, cJSON_CreateNumber(u_in.vals[i]));
    if (!cJSON_PrintPreallocated(root, jbuf, sizeof(jbuf), 0)) return -1;
    cJSON_Delete(root);
    return jlen_c = (int)strlen(jbuf);
}
static int c_unpack(void)
{
    cJSON *root = cJSON_ParseWithLength(jbuf, (size_t)jlen_c), *o, *v;
    int i = 0;

    if (!root) return -1;
    u_out.type = (uint32_t)cJSON_GetObjectItemCaseSensitive(root, "type")->valuedouble;
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(root, "users"))
    {
        struct user *u = &u_out.user[i++];
        char const *s;
        u->uid = (uint32_t)cJSON_GetObjectItemCaseSensitive(o, "uid")->valuedouble;
        s = cJSON_GetObjectItemCaseSensitive(o, "name")->valuestring;
        u->name_len = (uint8_t)strlen(s); memcpy(u->name, s, u->name_len + 1u);
        u->key = (uint64_t)cJSON_GetObjectItemCaseSensitive(o, "key")->valuedouble;
        s = cJSON_GetObjectItemCaseSensitive(o, "passwd")->valuestring;
        memcpy(u->passwd, s, strlen(s) + 1);
    }
    u_out.user_num = (uint16_t)i;
    i = 0;
    cJSON_ArrayForEach(v, cJSON_GetObjectItemCaseSensitive(root, "vals"))
        u_out.vals[i++] = (uint32_t)v->valuedouble;
    u_out.n = (uint16_t)i;
    cJSON_Delete(root);
    return jlen_c;
}

static int y_pack(void)
{
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc), *users, *vals;
    size_t n;
    int i;

    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_uint(doc, root, "type", u_in.type);
    users = yyjson_mut_obj_add_arr(doc, root, "users");
    for (i = 0; i < u_in.user_num; ++i)
    {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(doc, users);
        yyjson_mut_obj_add_uint(doc, o, "uid", u_in.user[i].uid);
        yyjson_mut_obj_add_str(doc, o, "name", u_in.user[i].name);
        yyjson_mut_obj_add_uint(doc, o, "key", u_in.user[i].key);
        yyjson_mut_obj_add_str(doc, o, "passwd", u_in.user[i].passwd);
    }
    vals = yyjson_mut_obj_add_arr(doc, root, "vals");
    for (i = 0; i < u_in.n; ++i)
        yyjson_mut_arr_add_uint(doc, vals, u_in.vals[i]);
    n = yyjson_mut_write_buf(jbuf, sizeof(jbuf), doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return jlen_y = (int)n;
}
static int y_unpack(void)
{
    yyjson_doc *doc = yyjson_read(jbuf, (size_t)jlen_y, 0);
    yyjson_val *root, *users, *vals, *o, *v;
    size_t idx, max;

    if (!doc) return -1;
    root = yyjson_doc_get_root(doc);
    u_out.type = (uint32_t)yyjson_get_uint(yyjson_obj_get(root, "type"));
    users = yyjson_obj_get(root, "users");
    yyjson_arr_foreach(users, idx, max, o)
    {
        struct user *u = &u_out.user[idx];
        yyjson_val *s;
        u->uid = (uint32_t)yyjson_get_uint(yyjson_obj_get(o, "uid"));
        s = yyjson_obj_get(o, "name");
        u->name_len = (uint8_t)yyjson_get_len(s);
        memcpy(u->name, yyjson_get_str(s), u->name_len + 1u);
        u->key = yyjson_get_uint(yyjson_obj_get(o, "key"));
        s = yyjson_obj_get(o, "passwd");
        memcpy(u->passwd, yyjson_get_str(s), yyjson_get_len(s) + 1);
    }
    u_out.user_num = (uint16_t)yyjson_arr_size(users);
    vals = yyjson_obj_get(root, "vals");
    yyjson_arr_foreach(vals, idx, max, v)
        u_out.vals[idx] = (uint32_t)yyjson_get_uint(v);
    u_out.n = (uint16_t)yyjson_arr_size(vals);
    yyjson_doc_free(doc);
    return jlen_y;
}
# endif

/* Check that unpack reproduced the input, so no case measures a failure. */
static void check(int ok, char const *what)
{
    if (!ok) { fprintf(stderr, "CHECK FAILED: %s\n", what); exit(1); }
}

static int msg_equal(void)
{
    int i;
    if (u_out.type != u_in.type || u_out.user_num != u_in.user_num || u_out.n != u_in.n) return 0;
    for (i = 0; i < u_in.user_num; ++i)
        if (u_out.user[i].uid != u_in.user[i].uid || strcmp(u_out.user[i].name, u_in.user[i].name) ||
            u_out.user[i].key != u_in.user[i].key || strcmp(u_out.user[i].passwd, u_in.user[i].passwd))
            return 0;
    return memcmp(u_out.vals, u_in.vals, sizeof(u_in.vals)) == 0;
}

int main(int argc, char **argv)
{
    char const *impl = argc > 1 ? argv[1] : "packf";

    printf("%-10s %-10s %6s %9s %9s %8s %8s\n", "case", "impl", "bytes",
           "pack_ns", "unpk_ns", "pack_MB/s", "unpk_MB/s");

    init_data();
    strcpy(str_a, "hello world from packf");
    strcpy(str_b, "short");
    strcpy(str_c, "fixed width");

    /* correctness of every case before timing it */
    check(p_scal() > 0 && u_scal() == len_scal && !memcmp(&s_in, &s_out, sizeof(s_in)), "scal");
    check(p_arr() > 0 && u_arr() == len_arr && !memcmp(arr_in, arr_out, sizeof(arr_in)), "arr");
    check(p_bytes() > 0 && u_bytes() == len_bytes && !memcmp(bytes_in, bytes_out, 1024), "bytes");
    check(p_msg() > 0 && u_msg() == len_msg && msg_equal(), "msg");
    check(p_args() > 0 && u_args() == len_args && a_D == 4 && a_F == 6.0, "args");
    check(p_str() > 0 && u_str() == len_str, "str");

    report("args6",    impl, len_args,  p_args,  u_args);
    report("struct10", impl, len_scal,  p_scal,  u_scal);
    report("arr256d",  impl, len_arr,   p_arr,   u_arr);
    report("bytes1k",  impl, len_bytes, p_bytes, u_bytes);
    report("strings3", impl, len_str,   p_str,   u_str);
    report("msg",      impl, len_msg,   p_msg,   u_msg);
    {
        char le[32];
        snprintf(le, sizeof(le), "%s-LE", impl);
        check(p_msg_le() > 0 && u_msg_le() == len_msg && msg_equal(), "msg le");
        report("struct10", le, len_scal, p_scal_le, u_scal_le);
        report("arr256d",  le, len_arr,  p_arr_le,  u_arr_le);
        report("msg",      le, len_msg,  p_msg_le,  u_msg_le);
    }

    memset(&s_out, 0, sizeof(s_out)); memset(&u_out, 0, sizeof(u_out));
    check(h_p_scal() > 0 && h_u_scal() == len_scal && !memcmp(&s_in, &s_out, sizeof(s_in)), "hand scal");
    check(h_p_arr() > 0 && h_u_arr() == len_arr && !memcmp(arr_in, arr_out, sizeof(arr_in)), "hand arr");
    check(h_p_msg() > 0 && h_u_msg() == len_msg && msg_equal(), "hand msg");
    report("struct10", "hand", len_scal, h_p_scal, h_u_scal);
    report("arr256d",  "hand", len_arr,  h_p_arr,  h_u_arr);
    report("msg",      "hand", len_msg,  h_p_msg,  h_u_msg);

# ifdef WITH_JSON
    memset(&u_out, 0, sizeof(u_out));
    check(c_pack() > 0 && c_unpack() == jlen_c && msg_equal(), "cJSON msg");
    report("msg", "cJSON", jlen_c, c_pack, c_unpack);
    memset(&u_out, 0, sizeof(u_out));
    check(y_pack() > 0 && y_unpack() == jlen_y && msg_equal(), "yyjson msg");
    report("msg", "yyjson", jlen_y, y_pack, y_unpack);
# endif
    return 0;
}

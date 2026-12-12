/*
 * M5Stack QuickJS OS — JS filesystem helpers (see js_fs.h)
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <sys/unistd.h>
#include <dirent.h>

#include "js_fs.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

#define FS_READ_CAP 262144   /* 256 KB per readText */

/* Relative paths default to /storage; absolute paths pass through. */
static void fs_full(const char *rel, char *out, size_t sz)
{
    if (rel[0] == '/') snprintf(out, sz, "%s", rel);
    else               snprintf(out, sz, "/storage/%s", rel);
}

static JSValue js_fs_read_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_NULL;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_NULL;
    char full[192];
    fs_full(rel, full, sizeof(full));
    JS_FreeCString(ctx, rel);

    FILE *f = fopen(full, "rb");
    if (!f) return JS_NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > FS_READ_CAP) { fclose(f); return JS_NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return JS_NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = 0;
    JSValue out = JS_NewStringLen(ctx, buf, n);
    free(buf);
    return out;
}

static JSValue js_fs_write_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    const char *data = JS_ToCString(ctx, argv[1]);
    if (!rel || !data) { JS_FreeCString(ctx, rel); JS_FreeCString(ctx, data); return JS_FALSE; }
    size_t len = strlen(data);
    char full[192];
    fs_full(rel, full, sizeof(full));
    FILE *f = fopen(full, "wb");
    bool ok = false;
    if (f) { ok = (fwrite(data, 1, len, f) == len); fclose(f); }
    JS_FreeCString(ctx, rel);
    JS_FreeCString(ctx, data);
    return JS_NewBool(ctx, ok);
}

static JSValue js_fs_append_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 2) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    const char *data = JS_ToCString(ctx, argv[1]);
    if (!rel || !data) { JS_FreeCString(ctx, rel); JS_FreeCString(ctx, data); return JS_FALSE; }
    char full[192];
    fs_full(rel, full, sizeof(full));
    FILE *f = fopen(full, "ab");
    bool ok = false;
    if (f) { ok = (fwrite(data, 1, strlen(data), f) > 0); fclose(f); }
    JS_FreeCString(ctx, rel);
    JS_FreeCString(ctx, data);
    return JS_NewBool(ctx, ok);
}

static JSValue js_fs_exists(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    fs_full(rel, full, sizeof(full));
    struct stat st;
    bool ok = (stat(full, &st) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

static JSValue js_fs_remove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    fs_full(rel, full, sizeof(full));
    struct stat st;
    bool ok;
    if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ok = (rmdir(full) == 0);
    else                                            ok = (unlink(full) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

static JSValue js_fs_size(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_NewInt32(ctx, -1);
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_NewInt32(ctx, -1);
    char full[192];
    fs_full(rel, full, sizeof(full));
    struct stat st;
    int32_t sz = (stat(full, &st) == 0) ? (int32_t)st.st_size : -1;
    JS_FreeCString(ctx, rel);
    return JS_NewInt32(ctx, sz);
}

static JSValue js_fs_list(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *rel = (argc >= 1) ? JS_ToCString(ctx, argv[0]) : NULL;
    char dir[192];
    if (rel) { fs_full(rel, dir, sizeof(dir)); JS_FreeCString(ctx, rel); }
    else snprintf(dir, sizeof(dir), "/storage");

    DIR *d = opendir(dir);
    if (!d) return JS_NULL;
    JSValue arr = JS_NewArray(ctx);
    uint32_t idx = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[464];   /* dir(192) + '/' + NAME_MAX(255) + slack */
        snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        struct stat st;
        bool isdir = (stat(full, &st) == 0) && S_ISDIR(st.st_mode);
        JSValue e = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, e, "name", JS_NewString(ctx, de->d_name));
        JS_SetPropertyStr(ctx, e, "dir", JS_NewBool(ctx, isdir));
        JS_SetPropertyStr(ctx, e, "size", JS_NewInt32(ctx, isdir ? 0 : (int32_t)st.st_size));
        JS_SetPropertyUint32(ctx, arr, idx++, e);
    }
    closedir(d);
    return arr;
}

static JSValue js_fs_mkdir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    if (argc < 1) return JS_FALSE;
    const char *rel = JS_ToCString(ctx, argv[0]);
    if (!rel) return JS_FALSE;
    char full[192];
    fs_full(rel, full, sizeof(full));
    bool ok = (mkdir(full, 0777) == 0);
    JS_FreeCString(ctx, rel);
    return JS_NewBool(ctx, ok);
}

void js_fs_init_js(JSContext *ctx)
{
    JSValue obj = JS_NewObject(ctx);
    static const JSCFunctionListEntry funcs[] = {
        JS_CFUNC_DEF("readText",   1, js_fs_read_text),
        JS_CFUNC_DEF("writeText",  2, js_fs_write_text),
        JS_CFUNC_DEF("appendText", 2, js_fs_append_text),
        JS_CFUNC_DEF("exists",     1, js_fs_exists),
        JS_CFUNC_DEF("remove",     1, js_fs_remove),
        JS_CFUNC_DEF("size",       1, js_fs_size),
        JS_CFUNC_DEF("list",       1, js_fs_list),
        JS_CFUNC_DEF("mkdir",      1, js_fs_mkdir),
    };
    JS_SetPropertyFunctionList(ctx, obj, funcs, countof(funcs));
    JS_SetPropertyStr(ctx, JS_GetGlobalObject(ctx), "fs", obj);
}

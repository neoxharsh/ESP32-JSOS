/*
 * M5Stack QuickJS OS — TCP REPL (see js_repl.h)
 *
 * Wire protocol: plain TCP, one JS expression/statement per line
 * ('\n' or '\r\n' terminated). Responses are the result value (or
 * "ERR: ..."), preceded by any console.log output the eval produced.
 * "exit"/"quit" closes the connection.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "quickjs.h"
#include "js_repl.h"

static const char *TAG = "js-repl";

#define REPL_PORT       3333
#define REPL_LINE_MAX   512
#define REPL_QUEUE_LEN  8
#define REPL_OUT_MAX    1024

extern JSContext *g_ctx;   /* provided by main.c */

typedef struct {
    char *code;
    char *out;
    size_t outsz;
    SemaphoreHandle_t done;
    bool cancelled;
} repl_sync_req_t;

static QueueHandle_t s_q_in = NULL;    /* char* lines to evaluate (main task) */
static QueueHandle_t s_q_out = NULL;   /* char* responses to send (server task) */
static QueueHandle_t s_q_sync = NULL;  /* repl_sync_req_t* for web /api/eval */
static SemaphoreHandle_t s_sync_mux = NULL;
static volatile bool s_capturing = false;
static char s_capture_buf[REPL_OUT_MAX];
static int s_capture_len = 0;

/* ------------------------------------------------------------------ */
/* Value -> string (compact JSON-ish, depth-limited)                   */
/* ------------------------------------------------------------------ */

/* Primitive values -> string. Objects/arrays go through JSON.stringify
 * (value_to_json), so this never needs key enumeration. */
static void val_to_str(JSContext *ctx, JSValueConst v, char *buf, int cap, int depth)
{
    (void)depth;
    if (cap <= 0) return;
    buf[0] = 0;
    if (JS_IsUndefined(v)) { snprintf(buf, (size_t)cap, "undefined"); return; }
    if (JS_IsNull(v))      { snprintf(buf, (size_t)cap, "null"); return; }
    if (JS_IsBool(v)) {
        snprintf(buf, (size_t)cap, "%s", JS_ToBool(ctx, v) == 1 ? "true" : "false");
        return;
    }
    if (JS_IsNumber(v)) {
        double d; JS_ToFloat64(ctx, &d, v);
        if (d == (double)(long long)d) snprintf(buf, (size_t)cap, "%lld", (long long)d);
        else                           snprintf(buf, (size_t)cap, "%g", d);
        return;
    }
    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        if (s) { snprintf(buf, (size_t)cap, "%s", s); JS_FreeCString(ctx, s); }
        return;
    }
    if (JS_IsFunction(ctx, v) || JS_IsSymbol(v)) {
        JSValue sn = JS_ToString(ctx, v);
        const char *s = JS_ToCString(ctx, sn);
        snprintf(buf, (size_t)cap, "%s", s ? s : "?");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, sn);
        return;
    }
    snprintf(buf, (size_t)cap, "[object]");
}

/* For objects/arrays use the context's own JSON.stringify — cleaner output
 * and handles keys properly. Returns a malloc'd string or NULL. */
static char *value_to_json(JSContext *ctx, JSValueConst v)
{
    JSValue json_obj = JS_GetGlobalObject(ctx);
    JSValue stringify = JS_GetPropertyStr(ctx, json_obj, "JSON");
    if (!JS_IsUndefined(stringify)) {
        stringify = JS_GetPropertyStr(ctx, stringify, "stringify");
    }
    JS_FreeValue(ctx, json_obj);
    char *out = NULL;
    if (JS_IsFunction(ctx, stringify)) {
        JSValue arg = JS_DupValue(ctx, v);
        JSValue res = JS_Call(ctx, stringify, stringify, 1, &arg);
        JS_FreeValue(ctx, arg);
        if (!JS_IsException(res)) {
            const char *s = JS_ToCString(ctx, res);
            if (s) out = strdup(s);
            JS_FreeCString(ctx, s);
        } else {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeValue(ctx, res);
    }
    JS_FreeValue(ctx, stringify);
    return out;
}

/* ------------------------------------------------------------------ */
/* Evaluation (main task only — called from js_repl_poll)              */
/* ------------------------------------------------------------------ */

void js_repl_capture(const char *text)
{
    if (!s_capturing) return;
    int n = (int)strlen(text);
    if (s_capture_len + n + 2 < (int)sizeof(s_capture_buf)) {
        memcpy(s_capture_buf + s_capture_len, text, (size_t)n);
        s_capture_len += n;
        s_capture_buf[s_capture_len++] = '\n';
        s_capture_buf[s_capture_len] = 0;
    }
}

bool js_repl_capturing(void)
{
    return s_capturing;
}

static void repl_eval_to_buf(const char *code, char *resp, size_t respsz)
{
    s_capture_len = 0;
    s_capture_buf[0] = 0;
    s_capturing = true;
    JSValue res = JS_Eval(g_ctx, code, strlen(code), "<repl>", JS_EVAL_TYPE_GLOBAL);
    s_capturing = false;

    int o = 0;
    if (respsz > 0) resp[0] = 0;
    if (s_capture_len > 0) {
        o += snprintf(resp + o, respsz - (size_t)o, "%s", s_capture_buf);
        if (o >= (int)respsz) o = (int)respsz - 1;
        s_capture_len = 0;
        s_capture_buf[0] = 0;
    }

    if (JS_IsException(res)) {
        JSValue e = JS_GetException(g_ctx);
        const char *msg = JS_ToCString(g_ctx, e);
        snprintf(resp + o, respsz - (size_t)o, "ERR: %s\n", msg ? msg : "?");
        JS_FreeCString(g_ctx, msg);
        JS_FreeValue(g_ctx, e);
    } else {
        /* Primitives: direct. Objects/arrays: JSON.stringify. */
        bool plain = JS_IsNumber(res) || JS_IsString(res) || JS_IsBool(res) ||
                     JS_IsNull(res) || JS_IsUndefined(res) ||
                     JS_IsFunction(g_ctx, res) || JS_IsSymbol(res);
        if (plain) {
            val_to_str(g_ctx, res, resp + o, (int)respsz - o, 0);
            o = (int)strlen(resp);
        } else {
            char *js = value_to_json(g_ctx, res);
            if (js) {
                int n = (int)strlen(js);
                if (o + n < (int)respsz - 2) {
                    memcpy(resp + o, js, (size_t)n);
                    o += n;
                }
                free(js);
            }
        }
        if (o == 0 || resp[o - 1] != '\n') {
            snprintf(resp + o, respsz - (size_t)o, "\n");
        }
        JS_FreeValue(g_ctx, res);
    }
}

static void repl_eval_line(const char *line)
{
    char resp[REPL_OUT_MAX];
    repl_eval_to_buf(line, resp, sizeof(resp));

    char *out = strdup(resp);
    if (out && s_q_out) {
        if (xQueueSend(s_q_out, &out, 0) != pdTRUE) free(out);
    } else {
        free(out);
    }
}

bool js_repl_eval_sync(const char *code, int timeout_ms, char *out, size_t outsz)
{
    if (!code || !s_q_sync || !s_sync_mux || !out || outsz == 0) return false;
    repl_sync_req_t *req = calloc(1, sizeof(*req));
    if (!req) return false;
    req->code = strdup(code);
    req->out = out;
    req->outsz = outsz;
    req->done = xSemaphoreCreateBinary();
    if (!req->code || !req->done) {
        free(req->code);
        if (req->done) vSemaphoreDelete(req->done);
        free(req);
        return false;
    }

    if (xQueueSend(s_q_sync, &req, pdMS_TO_TICKS(500)) != pdTRUE) {
        free(req->code);
        vSemaphoreDelete(req->done);
        free(req);
        return false;
    }

    if (xSemaphoreTake(req->done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
        free(req->code);
        vSemaphoreDelete(req->done);
        free(req);
        return true;
    }

    xSemaphoreTake(s_sync_mux, portMAX_DELAY);
    req->cancelled = true;
    xSemaphoreGive(s_sync_mux);
    return false;
}

void js_repl_poll(void)
{
    if (s_q_in) {
        char *line = NULL;
        while (xQueueReceive(s_q_in, &line, 0) == pdTRUE && line) {
            repl_eval_line(line);
            free(line);
        }
    }
    if (s_q_sync) {
        repl_sync_req_t *req = NULL;
        while (xQueueReceive(s_q_sync, &req, 0) == pdTRUE && req) {
            char buf[REPL_OUT_MAX];
            repl_eval_to_buf(req->code, buf, sizeof(buf));
            xSemaphoreTake(s_sync_mux, portMAX_DELAY);
            bool dead = req->cancelled;
            if (!dead) {
                snprintf(req->out, req->outsz, "%s", buf);
                xSemaphoreGive(req->done);
            }
            xSemaphoreGive(s_sync_mux);
            if (dead) {
                free(req->code);
                vSemaphoreDelete(req->done);
                free(req);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* TCP server (own task — bytes only, never touches QuickJS)           */
/* ------------------------------------------------------------------ */

static void repl_server_task(void *arg)
{
    const char *banner =
        "M5Stack QuickJS OS — REPL (port 3333)\r\n"
        "Type JavaScript, Enter to evaluate. 'exit' quits.\r\n"
        "Try: wifi.status()  time.now()  m5stack.memInfo()  fs.list()\r\n";

    int lsock = -1;
    int bound = 0;
    for (int attempt = 1; attempt <= 3 && !bound; attempt++) {
        lsock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (lsock < 0) {
            ESP_LOGE(TAG, "repl socket() failed (attempt %d/3, errno %d)", attempt, errno);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        int one = 1;
        setsockopt(lsock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in sa = {0};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = INADDR_ANY;
        sa.sin_port = htons(REPL_PORT);
        int brc = bind(lsock, (struct sockaddr *)&sa, sizeof(sa));
        int lrc = (brc == 0) ? listen(lsock, 1) : -1;
        int err = errno;
        if (brc == 0 && lrc == 0) {
            bound = 1;
            break;
        }
        ESP_LOGE(TAG, "repl bind/listen failed (attempt %d/3: bind=%d listen=%d errno %d)",
                 attempt, brc, lrc, err);
        close(lsock);
        lsock = -1;
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    if (!bound) {
        ESP_LOGE(TAG, "repl giving up — JS console unavailable this boot");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "REPL listening on port %d", REPL_PORT);

    int client = -1;
    char linebuf[REPL_LINE_MAX + 1];
    int linelen = 0;

    while (1) {
        if (client < 0) {
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(lsock, &rs);
            struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
            if (select(lsock + 1, &rs, NULL, NULL, &tv) <= 0) continue;
            client = accept(lsock, NULL, NULL);
            if (client < 0) continue;
            send(client, banner, strlen(banner), 0);
            linelen = 0;
            ESP_LOGI(TAG, "REPL client connected");
            continue;
        }

        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(client, &rs);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 50000 };
        /* rs ONLY: checking write readiness tight-spins IDLE1 into task WDT panic. */
        int act = select(client + 1, &rs, NULL, NULL, &tv);

        /* 1. Send any queued responses. */
        char *resp = NULL;
        while (xQueueReceive(s_q_out, &resp, 0) == pdTRUE && resp) {
            send(client, resp, strlen(resp), 0);
            free(resp);
        }

        /* 2. Receive input lines. */
        if (act > 0 && FD_ISSET(client, &rs)) {
            char c;
            ssize_t n = recv(client, &c, 1, 0);
            if (n <= 0) {
                close(client);
                client = -1;
                linelen = 0;
                ESP_LOGI(TAG, "REPL client disconnected");
                continue;
            }
            if (c == '\r') continue;
            if (c == '\n' || linelen >= REPL_LINE_MAX) {
                linebuf[linelen] = 0;
                /* trim trailing spaces */
                while (linelen > 0 && (linebuf[linelen - 1] == ' ' || linebuf[linelen - 1] == '\t'))
                    linebuf[--linelen] = 0;
                if (linelen > 0) {
                    if (!strcmp(linebuf, "exit") || !strcmp(linebuf, "quit")) {
                        const char *bye = "bye\r\n";
                        send(client, bye, strlen(bye), 0);
                        close(client);
                        client = -1;
                        linelen = 0;
                        continue;
                    }
                    char *copy = malloc((size_t)linelen + 1);
                    if (copy) {
                        memcpy(copy, linebuf, (size_t)linelen + 1);
                        if (xQueueSend(s_q_in, &copy, 0) != pdTRUE) free(copy);
                    }
                }
                linelen = 0;
            } else {
                linebuf[linelen++] = c;
            }
        }
    }
}

void js_repl_start(void)
{
    if (s_q_in) return;
    s_q_in = xQueueCreate(REPL_QUEUE_LEN, sizeof(char *));
    s_q_out = xQueueCreate(REPL_QUEUE_LEN, sizeof(char *));
    s_q_sync = xQueueCreate(4, sizeof(repl_sync_req_t *));
    s_sync_mux = xSemaphoreCreateMutex();
    xTaskCreate(repl_server_task, "js-repl", 4096, NULL, 4, NULL);
}

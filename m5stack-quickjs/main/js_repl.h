/*
 * M5Stack QuickJS OS — TCP REPL (js_repl)
 *
 * A JavaScript console over the network:  nc <fire-ip> 3333
 *
 * QuickJS is single-threaded, so the REPL never evaluates from its own
 * task: the server task only ferries bytes, and js_repl_poll() — called
 * from the main app loop — performs the actual JS_Eval on the main task.
 * console.log output produced during an eval is captured and returned
 * with the result.
 */
#ifndef JS_REPL_H
#define JS_REPL_H

#include <stdbool.h>
#include <stddef.h>
#include "quickjs.h"

void js_repl_start(void);                    /* spawn the TCP server task */
void js_repl_poll(void);                     /* call from app_loop() — evaluates queued lines */
void js_repl_capture(const char *text);      /* console.log hook — no-op when not evaluating */
bool js_repl_capturing(void);
bool js_repl_eval_sync(const char *code, int timeout_ms, char *out, size_t outsz);

#endif /* JS_REPL_H */

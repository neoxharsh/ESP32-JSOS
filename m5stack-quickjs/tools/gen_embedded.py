#!/usr/bin/env python3
"""Generate main/js_embedded.h from apps/*.js.

IMPORTANT: sizes must be UTF-8 *byte* lengths, not character counts.
The C string literals are UTF-8 encoded, and js_app_loader.c deploys
files with fwrite(content, 1, size). Using len(text) (characters)
truncates any file containing multi-byte characters (e.g. em-dashes in
comments) by 2 bytes per such character, producing truncated JS files
that fail with "unexpected end of string" on the device.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
APPS_DIR = os.path.normpath(os.path.join(HERE, '..', 'apps'))
OUT_FILE = os.path.normpath(os.path.join(HERE, '..', 'main', 'js_embedded.h'))

files = sorted(f for f in os.listdir(APPS_DIR) if f.endswith('.js'))
apps_data = []

for f in files:
    with open(os.path.join(APPS_DIR, f), 'r', encoding='utf-8') as file:
        content = file.read()
    # Escape quotes and backslashes for C string
    escaped = content.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\r', '\\r')
    size = len(content.encode('utf-8'))  # byte count, NOT character count
    apps_data.append(f'{{ "{f}", "{escaped}", {size} }}')

header = f'''#ifndef JS_EMBEDDED_H
#define JS_EMBEDDED_H

#include <stddef.h>

typedef struct {{
    const char *filename;
    const char *content;
    size_t size;
}} embedded_app_t;

static const embedded_app_t embedded_apps[] = {{
    {",\n    ".join(apps_data)}
}};

static const size_t embedded_apps_count = {len(apps_data)};

#endif
'''

with open(OUT_FILE, 'w', encoding='utf-8') as f:
    f.write(header)

print(f"Wrote {OUT_FILE} ({len(apps_data)} apps)")
for f in files:
    data = open(os.path.join(APPS_DIR, f), 'rb').read()
    print(f"  {f}: {len(data)} bytes")
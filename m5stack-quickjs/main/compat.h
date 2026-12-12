#pragma once
#include <malloc.h>
#ifndef malloc_usable_size
#define malloc_usable_size(p) 0
#endif
#ifndef CONFIG_VERSION
#define CONFIG_VERSION "unknown"
#endif

#pragma once

#include <cstddef>
#include "../sdk/amx/amx.h"

extern void *pAMXFunctions;
extern void (*logprintf)(const char *format, ...);

extern AMX *g_amx;
extern cell g_savedSysreqD;

extern int PAWN_MOCKER_PORT;
constexpr size_t MAX_RECV_BUFFER = 4 * 1024 * 1024; // 4 MB fixed limit

#pragma once

#include <cstddef>
#include <string>
#include "../sdk/amx/amx.h"

extern void *pAMXFunctions;
extern void (*logprintf)(const char *format, ...);

extern AMX *g_amx;
extern cell g_savedSysreqD;

extern int PAWN_MOCKER_PORT;
extern std::string g_authToken;
extern size_t g_maxCallLog;
extern size_t g_maxRequestsPerTick;

constexpr size_t MAX_RECV_BUFFER = 4 * 1024 * 1024; // 4 MB fixed receive buffer limit
constexpr size_t MAX_SEND_BUFFER = 4 * 1024 * 1024; // 4 MB fixed send buffer limit
constexpr size_t DEFAULT_MAX_CALL_LOG = 1024;
constexpr size_t DEFAULT_MAX_REQUESTS_PER_TICK = 32;

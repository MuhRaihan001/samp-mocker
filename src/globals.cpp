#include "globals.h"

void (*logprintf)(const char *format, ...) = nullptr;

AMX *g_amx = nullptr;
cell g_savedSysreqD = 0;

int PAWN_MOCKER_PORT = 7777;
std::string g_authToken;
size_t g_maxCallLog = DEFAULT_MAX_CALL_LOG;
size_t g_maxRequestsPerTick = DEFAULT_MAX_REQUESTS_PER_TICK;

#pragma once

#include <cstddef>
#include <vector>
#include "../sdk/amx/amx.h"

extern void *pAMXFunctions;
extern void (*logprintf)(const char *format, ...);

// Primary AMX (index 0, typically the gamemode) and list of all loaded AMX instances.
extern AMX *g_amx;
extern std::vector<AMX *> g_amxList;

AMX *GetAmxByIndex(int index);
bool IsAmxLoaded(AMX *amx);

extern int PAWN_MOCKER_PORT;
extern size_t g_maxRecvBuffer;

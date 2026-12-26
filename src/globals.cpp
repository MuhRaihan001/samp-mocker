#include "globals.h"
#include <algorithm>

void (*logprintf)(const char *format, ...) = nullptr;

AMX *g_amx = nullptr;
std::vector<AMX *> g_amxList;

AMX *GetAmxByIndex(int index) {
    if (index < 0 || (size_t)index >= g_amxList.size()) {
        return nullptr;
    }
    return g_amxList[(size_t)index];
}

bool IsAmxLoaded(AMX *amx) {
    if (!amx) return false;
    return std::find(g_amxList.begin(), g_amxList.end(), amx) != g_amxList.end();
}

int PAWN_MOCKER_PORT = 7777;
size_t g_maxRecvBuffer = 4 * 1024 * 1024; // 4MB default

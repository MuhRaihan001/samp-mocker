#include "globals.h"

void (*logprintf)(const char *format, ...) = nullptr;

AMX *g_amx = nullptr;
cell g_savedSysreqD = 0;

int PAWN_MOCKER_PORT = 7777;

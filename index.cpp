#include <cstdio>
#include <cstdlib>

#include "sdk/amx/amx.h"
#include "sdk/plugincommon.h"

#include "src/globals.h"
#include "src/amx_native_utils.h"
#include "src/runtime_adapter.h"
#include "src/mock_native.h"
#include "src/socket_server.h"

PLUGIN_EXPORT unsigned int PLUGIN_CALL Supports() {
    return SUPPORTS_VERSION | SUPPORTS_AMX_NATIVES | SUPPORTS_PROCESS_TICK;
}

PLUGIN_EXPORT bool PLUGIN_CALL Load(void **ppData) {
    pAMXFunctions = ppData[PLUGIN_DATA_AMX_EXPORTS];
    logprintf = (void (*)(const char *, ...))ppData[PLUGIN_DATA_LOGPRINTF];

    if (const char *portEnv = std::getenv("PAWN_MOCKER_PORT")) {
        try {
            int parsed = std::stoi(portEnv);
            if (parsed > 0 && parsed <= 65535) {
                PAWN_MOCKER_PORT = parsed;
            } else {
                logprintf("[PAWN-MOCKER] PAWN_MOCKER_PORT out of range (1-65535), using default port %d", PAWN_MOCKER_PORT);
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_PORT invalid, using default port %d", PAWN_MOCKER_PORT);
        }
    }

    if (const char *tokenEnv = std::getenv("PAWN_MOCKER_TOKEN")) {
        g_authToken = tokenEnv;
    }

    if (const char *callLogEnv = std::getenv("PAWN_MOCKER_MAX_CALL_LOG")) {
        try {
            long long parsed = std::stoll(callLogEnv);
            if (parsed >= 0) {
                g_maxCallLog = (size_t)parsed;
            } else {
                logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_CALL_LOG must be >= 0, using default %u", (unsigned int)g_maxCallLog);
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_CALL_LOG invalid, using default %u", (unsigned int)g_maxCallLog);
        }
    }

    if (const char *tickEnv = std::getenv("PAWN_MOCKER_MAX_REQUESTS_PER_TICK")) {
        try {
            long long parsed = std::stoll(tickEnv);
            if (parsed > 0) {
                g_maxRequestsPerTick = (size_t)parsed;
            } else {
                logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_REQUESTS_PER_TICK must be > 0, using default %u", (unsigned int)g_maxRequestsPerTick);
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_REQUESTS_PER_TICK invalid, using default %u", (unsigned int)g_maxRequestsPerTick);
        }
    }

    if (!InitListenSocket(PAWN_MOCKER_PORT)) {
        return false;
    }

    logprintf("[PAWN-MOCKER] listening on 127.0.0.1:%d (maxRecvBuffer=%u, maxCallLog=%u, maxReqPerTick=%u, auth=%s)",
        PAWN_MOCKER_PORT,
        (unsigned int)MAX_RECV_BUFFER,
        (unsigned int)g_maxCallLog,
        (unsigned int)g_maxRequestsPerTick,
        g_authToken.empty() ? "off" : "token");
    return true;
}

PLUGIN_EXPORT void PLUGIN_CALL Unload() {
    if (g_amx) {
        ResetAllMocks(g_amx);
        RuntimeAdapter::RestoreAmxAfterMocking(g_amx, g_savedSysreqD);
        g_amx = nullptr;
        g_savedSysreqD = 0;
    }
    CloseSockets();
}

PLUGIN_EXPORT void PLUGIN_CALL AmxLoad(AMX *amx) {
    if (!RuntimeAdapter::IsGamemodeAmx(amx)) {
        if (logprintf) {
            logprintf("[PAWN-MOCKER] ignoring non-gamemode AMX (filterscript)");
        }
        return;
    }

    if (g_amx && g_amx != amx) {
        ResetAllMocks(g_amx);
        RuntimeAdapter::RestoreAmxAfterMocking(g_amx, g_savedSysreqD);
    }

    g_amx = amx;
    g_savedSysreqD = RuntimeAdapter::PrepareAmxForMocking(amx);

    if (logprintf) {
        logprintf("[PAWN-MOCKER] gamemode AMX registered (SYSREQ.D disabled)");
    }
}

PLUGIN_EXPORT void PLUGIN_CALL AmxUnload(AMX *amx) {
    if (g_amx == amx) {
        ResetAllMocks(amx);
        RuntimeAdapter::RestoreAmxAfterMocking(amx, g_savedSysreqD);
        g_amx = nullptr;
        g_savedSysreqD = 0;
    }
}

PLUGIN_EXPORT void PLUGIN_CALL ProcessTick() {
    PollSocket();
}

#include "src/globals.cpp"
#include "src/amx_native_utils.cpp"
#include "src/runtime_adapter.cpp"
#include "src/mock_native.cpp"
#include "src/handlers.cpp"
#include "src/socket_server.cpp"

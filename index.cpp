#include <cstdio>
#include <cstdlib>

#include "sdk/amx/amx.h"
#include "sdk/plugincommon.h"

#include "src/globals.h"
#include "src/amx_native_utils.h"
#include "src/mock_native.h"
#include "src/socket_server.h"

static bool IsGamemodeAmx(AMX *amx) {
    if (!amx || !amx->base) return false;

    int idx = 0;
    // Filterscripts define OnFilterScriptInit / OnFilterScriptExit — never select them.
    if (amx_FindPublic(amx, "OnFilterScriptInit", &idx) == AMX_ERR_NONE ||
        amx_FindPublic(amx, "OnFilterScriptExit", &idx) == AMX_ERR_NONE) {
        return false;
    }

    // Gamemodes define OnGameModeInit / OnGameModeExit, or have a main() entry point (cip >= 0).
    if (amx_FindPublic(amx, "OnGameModeInit", &idx) == AMX_ERR_NONE ||
        amx_FindPublic(amx, "OnGameModeExit", &idx) == AMX_ERR_NONE) {
        return true;
    }

    AMX_HEADER *hdr = GetHeader(amx);
    return hdr && hdr->cip >= 0;
}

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

    if (const char *callLogEnv = std::getenv("PAWN_MOCKER_MAX_CALL_LOG")) {
        try {
            long long parsed = std::stoll(callLogEnv);
            if (parsed >= 0) {
                g_maxCallLog = (size_t)parsed;
            } else {
                logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_CALL_LOG must be >= 0, using default %zu", g_maxCallLog);
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_CALL_LOG invalid, using default %zu", g_maxCallLog);
        }
    }

    if (const char *tickEnv = std::getenv("PAWN_MOCKER_MAX_REQUESTS_PER_TICK")) {
        try {
            long long parsed = std::stoll(tickEnv);
            if (parsed > 0) {
                g_maxRequestsPerTick = (size_t)parsed;
            } else {
                logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_REQUESTS_PER_TICK must be > 0, using default %zu", g_maxRequestsPerTick);
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_REQUESTS_PER_TICK invalid, using default %zu", g_maxRequestsPerTick);
        }
    }

    if (!InitListenSocket(PAWN_MOCKER_PORT)) {
        return false;
    }

    logprintf("[PAWN-MOCKER] listening on 127.0.0.1:%d (maxRecvBuffer=%zu, maxCallLog=%zu, maxReqPerTick=%zu)",
        PAWN_MOCKER_PORT, MAX_RECV_BUFFER, g_maxCallLog, g_maxRequestsPerTick);
    return true;
}

PLUGIN_EXPORT void PLUGIN_CALL Unload() {
    if (g_amx) {
        ResetAllMocks(g_amx);
        g_amx->sysreq_d = g_savedSysreqD;
        g_amx = nullptr;
        g_savedSysreqD = 0;
    }
    CloseSockets();
}

PLUGIN_EXPORT void PLUGIN_CALL AmxLoad(AMX *amx) {
    if (!IsGamemodeAmx(amx)) {
        if (logprintf) {
            logprintf("[PAWN-MOCKER] ignoring non-gamemode AMX (filterscript)");
        }
        return;
    }

    if (g_amx && g_amx != amx) {
        ResetAllMocks(g_amx);
        g_amx->sysreq_d = g_savedSysreqD;
    }

    g_amx = amx;
    g_savedSysreqD = amx->sysreq_d;
    // Disable SYSREQ.D optimization so AMX always resolves natives through the native table
    // via SYSREQ.C even after a native has been called before mock activation.
    // Compatible with CrashDetect (which also disables sysreq_d and hooks amx->callback).
    amx->sysreq_d = 0;

    if (logprintf) {
        if (amx->flags & AMX_FLAG_JITC) {
            logprintf("[PAWN-MOCKER] WARNING: gamemode AMX is JIT-compiled; native mocking may not intercept JIT calls");
        }
        logprintf("[PAWN-MOCKER] gamemode AMX registered (SYSREQ.D disabled)");
    }
}

PLUGIN_EXPORT void PLUGIN_CALL AmxUnload(AMX *amx) {
    if (g_amx == amx) {
        ResetAllMocks(amx);
        amx->sysreq_d = g_savedSysreqD;
        g_amx = nullptr;
        g_savedSysreqD = 0;
    }
}

PLUGIN_EXPORT void PLUGIN_CALL ProcessTick() {
    PollSocket();
}

#include "src/globals.cpp"
#include "src/amx_native_utils.cpp"
#include "src/mock_native.cpp"
#include "src/handlers.cpp"
#include "src/socket_server.cpp"

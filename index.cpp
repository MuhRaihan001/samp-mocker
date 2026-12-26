#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "sdk/amx/amx.h"
#include "sdk/plugincommon.h"

#include "src/globals.h"
#include "src/mock_native.h"
#include "src/socket_server.h"

PLUGIN_EXPORT unsigned int PLUGIN_CALL Supports() {
    return SUPPORTS_VERSION | SUPPORTS_AMX_NATIVES | SUPPORTS_PROCESS_TICK;
}

PLUGIN_EXPORT bool PLUGIN_CALL Load(void **ppData) {
    pAMXFunctions = ppData[PLUGIN_DATA_AMX_EXPORTS];
    logprintf = (void (*)(const char *, ...))ppData[PLUGIN_DATA_LOGPRINTF];

    if (const char *envVal = std::getenv("PAWN_MOCKER_MAX_RECV_BUFFER")) {
        try {
            size_t parsed = (size_t)std::stoul(envVal);
            if (parsed > 0) {
                g_maxRecvBuffer = parsed;
            }
        } catch (...) {
            logprintf("[PAWN-MOCKER] PAWN_MOCKER_MAX_RECV_BUFFER invalid, using default value of %zu bytes", g_maxRecvBuffer);
        }
    }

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

    if (!InitListenSocket(PAWN_MOCKER_PORT)) {
        return false;
    }

    logprintf("[PAWN-MOCKER] listening on 127.0.0.1:%d (maxRecvBuffer=%zu bytes)", PAWN_MOCKER_PORT, g_maxRecvBuffer);
    return true;
}

PLUGIN_EXPORT void PLUGIN_CALL Unload() {
    ResetAllMocks(nullptr);
    g_amxList.clear();
    g_amx = nullptr;
    CloseSockets();
}

PLUGIN_EXPORT void PLUGIN_CALL AmxLoad(AMX *amx) {
    if (!IsAmxLoaded(amx)) {
        g_amxList.push_back(amx);
        if (!g_amx) {
            g_amx = amx;
        }
        logprintf("[PAWN-MOCKER] AMX #%zu registered%s",
            g_amxList.size() - 1,
            g_amxList.size() == 1 ? " (default target)" : "");
    }
}

PLUGIN_EXPORT void PLUGIN_CALL AmxUnload(AMX *amx) {
    ResetAllMocks(amx);
    auto it = std::find(g_amxList.begin(), g_amxList.end(), amx);
    if (it != g_amxList.end()) {
        g_amxList.erase(it);
    }
    g_amx = g_amxList.empty() ? nullptr : g_amxList[0];
}

PLUGIN_EXPORT void PLUGIN_CALL ProcessTick() {
    PollSocket();
}

#include "src/globals.cpp"
#include "src/amx_native_utils.cpp"
#include "src/mock_native.cpp"
#include "src/handlers.cpp"
#include "src/socket_server.cpp"

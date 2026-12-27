#include "runtime_adapter.h"
#include "amx_native_utils.h"
#include "globals.h"

namespace RuntimeAdapter {

bool IsGamemodeAmx(AMX *amx) {
    if (!amx || !amx->base) return false;

    int idx = 0;
    // Check gamemode indicators FIRST: many Pawn includes (YSI, foreach, sscanf,
    // open.mp stdlib, etc.) also define OnFilterScriptInit inside gamemodes.
    if (amx_FindPublic(amx, "OnGameModeInit", &idx) == AMX_ERR_NONE ||
        amx_FindPublic(amx, "OnGameModeExit", &idx) == AMX_ERR_NONE) {
        return true;
    }

    // Gamemodes have a main() entry point (cip >= 0); filterscripts have cip == -1.
    AMX_HEADER *hdr = GetHeader(amx);
    if (hdr && hdr->cip >= 0) {
        return true;
    }

    // Pure filterscripts (no OnGameModeInit/Exit and no main()) are ignored.
    if (amx_FindPublic(amx, "OnFilterScriptInit", &idx) == AMX_ERR_NONE ||
        amx_FindPublic(amx, "OnFilterScriptExit", &idx) == AMX_ERR_NONE) {
        return false;
    }

    return false;
}

cell PrepareAmxForMocking(AMX *amx) {
    if (!amx) return 0;

    cell saved = amx->sysreq_d;
    // Disable SYSREQ.D optimization so AMX always resolves natives via SYSREQ.C
    // through the native table, even if a native was called before mock activation.
    // Compatible with CrashDetect (which also disables sysreq_d without conflicting).
    amx->sysreq_d = 0;

    if (logprintf && (amx->flags & AMX_FLAG_JITC)) {
        logprintf("[PAWN-MOCKER] WARNING: gamemode AMX is JIT-compiled; native mocking may not intercept JIT calls");
    }
    return saved;
}

void RestoreAmxAfterMocking(AMX *amx, cell savedSysreqD) {
    if (!amx) return;
    amx->sysreq_d = savedSysreqD;
}

void EnsureSysreqDisabled(AMX *amx) {
    if (amx) {
        amx->sysreq_d = 0;
    }
}

} // namespace RuntimeAdapter

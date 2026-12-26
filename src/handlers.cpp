#include "handlers.h"
#include "globals.h"
#include "amx_native_utils.h"
#include "mock_native.h"
#include <vector>
#include <string>

static AMX *ResolveAmx(const json &cmd, json &outError) {
    int amxIndex = cmd.value("amxIndex", 0);
    if (g_amxList.empty()) {
        outError["error"] = "no AMX loaded yet (is the gamemode running?)";
        return nullptr;
    }
    AMX *amx = GetAmxByIndex(amxIndex);
    if (!amx) {
        outError["error"] = "AMX index out of range: " + std::to_string(amxIndex) +
            " (loaded count: " + std::to_string(g_amxList.size()) + ")";
        return nullptr;
    }
    return amx;
}

static void ReleaseAllocatedStrings(AMX *amx, const std::vector<cell> &allocatedAddrs) {
    // Release in reverse order because amx_Release resets amx->hea to the given address.
    for (auto it = allocatedAddrs.rbegin(); it != allocatedAddrs.rend(); ++it) {
        amx_Release(amx, *it);
    }
}

json HandleInvoke(const json &cmd) {
    json response;

    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", cmd.value("callback", std::string()));
    if (name.empty()) {
        response["error"] = "field 'name' (or 'callback') is empty";
        return response;
    }

    int index;
    if (amx_FindPublic(amx, name.c_str(), &index) != AMX_ERR_NONE) {
        response["error"] = "public function not found: " + name +
            " (make sure the function is declared 'public', not just 'stock')";
        return response;
    }

    json params = cmd.value("params", json::array());
    if (!params.is_array()) {
        response["error"] = "field 'params' must be an array of {type,value}, got type: " +
            std::string(params.type_name());
        return response;
    }
    for (const auto &p : params) {
        if (!p.is_object()) {
            response["error"] = "each element of 'params' must be an object {type,value}, got type: " +
                std::string(p.type_name());
            return response;
        }
    }

    std::vector<cell> allocatedAddrs;

    for (auto it = params.rbegin(); it != params.rend(); ++it) {
        std::string type = (*it).value("type", "i");

        if (type == "s") {
            std::string val = (*it).value("value", std::string());
            cell amxAddr;
            cell *physAddr = nullptr;
            int allotErr = amx_Allot(amx, (int)val.size() + 1, &amxAddr, &physAddr);
            if (allotErr != AMX_ERR_NONE || !physAddr) {
                ReleaseAllocatedStrings(amx, allocatedAddrs);
                response["error"] = "amx_Allot failed for string parameter (out of AMX heap?)";
                return response;
            }
            amx_SetString(physAddr, val.c_str(), 0, 0, val.size() + 1);
            amx_Push(amx, amxAddr);
            allocatedAddrs.push_back(amxAddr);
        } else if (type == "f") {
            float f = (*it).value("value", 0.0f);
            amx_Push(amx, amx_ftoc(f));
        } else {
            int i = (*it).value("value", 0);
            amx_Push(amx, (cell)i);
        }
    }

    if (logprintf) {
        logprintf("[PAWN-MOCKER] invoking public function: %s(%s)", name.c_str(), params.dump().c_str());
    }

    cell retval = 0;
    int err = amx_Exec(amx, &retval, index);

    ReleaseAllocatedStrings(amx, allocatedAddrs);

    if (err != AMX_ERR_NONE) {
        response["error"] = "amx_Exec failed, error code: " + std::to_string(err);
        return response;
    }

    std::string returnType = cmd.value("returnType", "i");
    response["ok"] = true;
    response["name"] = name;
    if (returnType == "f") {
        response["return"] = amx_ctof(retval);
    } else {
        response["return"] = (int)retval;
    }
    return response;
}

json HandleGetVar(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", std::string());
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    cell amxAddr;
    if (amx_FindPubVar(amx, name.c_str(), &amxAddr) != AMX_ERR_NONE) {
        response["error"] = "pubvar not found: " + name;
        return response;
    }

    cell *physAddr = nullptr;
    amx_GetAddr(amx, amxAddr, &physAddr);
    if (!physAddr) {
        response["error"] = "amx_GetAddr failed for pubvar: " + name;
        return response;
    }

    std::string type = cmd.value("type", "i");
    if (type == "f") {
        response["value"] = amx_ctof(*physAddr);
    } else if (type == "s") {
        int len = 0;
        amx_StrLen(physAddr, &len);

        std::string val(len, '\0');
        if (len > 0) {
            int err = amx_GetString(&val[0], physAddr, 0, len + 1);
            if (err != AMX_ERR_NONE) {
                response["error"] = "amx_GetString failed for pubvar: " + name;
                return response;
            }
        }
        response["value"] = val;
    } else {
        response["value"] = (long long)*physAddr;
    }

    response["ok"] = true;
    response["name"] = name;
    return response;
}

json HandleSetVar(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", std::string());
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    cell amxAddr;
    if (amx_FindPubVar(amx, name.c_str(), &amxAddr) != AMX_ERR_NONE) {
        response["error"] = "pubvar not found: " + name;
        return response;
    }

    cell *physAddr = nullptr;
    amx_GetAddr(amx, amxAddr, &physAddr);
    if (!physAddr) {
        response["error"] = "amx_GetAddr failed for pubvar: " + name;
        return response;
    }

    std::string type = cmd.value("type", "i");
    if (type == "f") {
        float f = cmd.value("value", 0.0f);
        *physAddr = amx_ftoc(f);
    } else if (type == "s") {
        std::string val = cmd.value("value", std::string());
        size_t writeLimit = val.size() + 1;
        int maxLen = cmd.value("maxLen", 0);
        if (maxLen > 0 && (size_t)maxLen < writeLimit) {
            writeLimit = (size_t)maxLen;
        }
        amx_SetString(physAddr, val.c_str(), 0, 0, writeLimit);
    } else {
        int i = cmd.value("value", 0);
        *physAddr = (cell)i;
    }

    response["ok"] = true;
    response["name"] = name;
    return response;
}

static bool ParseMockName(const json &cmd, std::string &outName, json &outError) {
    outName = cmd.value("name", std::string());
    if (outName.empty()) {
        outError["error"] = "field 'name' is empty";
        return false;
    }
    return true;
}

// No-op if the trampoline is already installed, so the stored originalAddress is not overwritten.
static bool SetupTrampoline(AMX *amx, int nativeIdx, int slotIdx, MockSlot &slot) {
    if (slot.installed) return true;

    ucell originalAddr;
    std::string unused;
    if (!GetNativeInfo(amx, nativeIdx, &originalAddr, &unused)) {
        return false;
    }
    slot.originalAddress = originalAddr;
    SetNativeAddress(amx, nativeIdx, (ucell)g_trampolines[slotIdx]);
    slot.installed = true;
    return true;
}

static MockStep ParseMockStep(const json &obj) {
    MockStep step;
    if (obj.is_number_float()) {
        step.hasReturnOverride = true;
        float f = obj.get<float>();
        step.returnOverride = amx_ftoc(f);
        return step;
    }
    if (obj.is_number_integer()) {
        step.hasReturnOverride = true;
        step.returnOverride = (cell)obj.get<int>();
        return step;
    }
    if (!obj.is_object()) {
        return step;
    }

    if (obj.contains("returnValue") && !obj["returnValue"].is_null()) {
        step.hasReturnOverride = true;
        std::string returnType = obj.value("returnType", "i");
        if (returnType == "f") {
            float f = obj.value("returnValue", 0.0f);
            step.returnOverride = amx_ftoc(f);
        } else {
            step.returnOverride = (cell)obj.value("returnValue", 0);
        }
    }

    if (obj.contains("writes") && obj["writes"].is_array()) {
        step.writes = obj["writes"].get<std::vector<json>>();
    }
    return step;
}

static void ApplyMockConfig(const json &cmd, MockSlot &slot) {
    slot.callLog.clear();
    slot.defaultStep = ParseMockStep(cmd);

    slot.sequence.clear();
    slot.sequenceIndex = 0;
    if (cmd.contains("sequence") && cmd["sequence"].is_array()) {
        for (const auto &item : cmd["sequence"]) {
            slot.sequence.push_back(ParseMockStep(item));
        }
    }

    slot.paramTypes = (cmd.contains("paramTypes") && cmd["paramTypes"].is_array())
        ? cmd["paramTypes"].get<std::vector<std::string>>()
        : std::vector<std::string>{};
}

json HandleMockNative(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name;
    if (!ParseMockName(cmd, name, response)) {
        return response;
    }

    int nativeIdx = FindNativeIndexByName(amx, name);
    if (nativeIdx < 0) {
        response["error"] = "native not found: " + name;
        return response;
    }

    int slotIdx = AllocMockSlot(amx, name);
    if (slotIdx < 0) {
        response["error"] = "mock slots full (max " + std::to_string(MAX_MOCKED_NATIVES) + ")";
        return response;
    }

    MockSlot &slot = g_mockSlots[slotIdx];
    if (!SetupTrampoline(amx, nativeIdx, slotIdx, slot)) {
        response["error"] = "failed to read original native info: " + name;
        return response;
    }

    slot.active = true;
    ApplyMockConfig(cmd, slot);

    response["ok"] = true;
    response["name"] = name;
    response["mocked"] = true;
    return response;
}

json HandleSpyNative(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name;
    if (!ParseMockName(cmd, name, response)) {
        return response;
    }

    int nativeIdx = FindNativeIndexByName(amx, name);
    if (nativeIdx < 0) {
        response["error"] = "native not found: " + name;
        return response;
    }

    int slotIdx = AllocMockSlot(amx, name);
    if (slotIdx < 0) {
        response["error"] = "mock slots full (max " + std::to_string(MAX_MOCKED_NATIVES) + ")";
        return response;
    }

    MockSlot &slot = g_mockSlots[slotIdx];
    if (!SetupTrampoline(amx, nativeIdx, slotIdx, slot)) {
        response["error"] = "failed to read original native info: " + name;
        return response;
    }

    slot.active = false;
    slot.callLog.clear();
    slot.defaultStep = MockStep{};
    slot.sequence.clear();
    slot.sequenceIndex = 0;
    slot.paramTypes = (cmd.contains("paramTypes") && cmd["paramTypes"].is_array())
        ? cmd["paramTypes"].get<std::vector<std::string>>()
        : std::vector<std::string>{};

    response["ok"] = true;
    response["name"] = name;
    response["spied"] = true;
    response["mocked"] = false;
    return response;
}

json HandleUnmockNative(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", std::string());
    int slotIdx = FindMockSlot(amx, name);
    if (slotIdx < 0) {
        response["error"] = "this native is not currently mocked or spied: " + name;
        return response;
    }

    MockSlot &slot = g_mockSlots[slotIdx];
    if (slot.installed) {
        int idx = FindNativeIndexByName(amx, name);
        if (idx >= 0) SetNativeAddress(amx, idx, slot.originalAddress);
    }
    FreeMockSlot(slotIdx);

    response["ok"] = true;
    response["name"] = name;
    response["mocked"] = false;
    return response;
}

json HandleGetNativeCalls(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", std::string());
    int slotIdx = FindMockSlot(amx, name);
    if (slotIdx < 0) {
        response["error"] = "this native is not currently mocked or spied: " + name;
        return response;
    }

    MockSlot &slot = g_mockSlots[slotIdx];
    response["ok"] = true;
    response["name"] = name;
    response["callCount"] = (int)slot.callLog.size();
    response["calls"] = slot.callLog;
    return response;
}

json HandleClearNativeCalls(const json &cmd) {
    json response;
    AMX *amx = ResolveAmx(cmd, response);
    if (!amx) return response;

    std::string name = cmd.value("name", std::string());
    int slotIdx = FindMockSlot(amx, name);
    if (slotIdx < 0) {
        response["error"] = "this native is not currently mocked or spied: " + name;
        return response;
    }

    g_mockSlots[slotIdx].callLog.clear();
    response["ok"] = true;
    response["name"] = name;
    return response;
}

json HandleResetMocks(const json &cmd) {
    json response;
    if (cmd.contains("amxIndex")) {
        AMX *amx = ResolveAmx(cmd, response);
        if (!amx) return response;
        ResetAllMocks(amx);
    } else {
        ResetAllMocks(nullptr);
    }
    response["ok"] = true;
    return response;
}

json HandleListAmx(const json &cmd) {
    (void)cmd;
    json response;
    json list = json::array();
    for (size_t i = 0; i < g_amxList.size(); i++) {
        AMX *amx = g_amxList[i];
        json entry;
        entry["index"] = (int)i;
        entry["natives"] = GetNativeCount(amx);
        entry["isDefault"] = (i == 0);
        list.push_back(entry);
    }
    response["ok"] = true;
    response["count"] = (int)g_amxList.size();
    response["amx"] = list;
    return response;
}

json HandleSetConfig(const json &cmd) {
    json response;

    if (cmd.contains("maxRecvBuffer")) {
        long long raw = cmd.value("maxRecvBuffer", (long long)0);
        if (raw <= 0) {
            response["error"] = "field 'maxRecvBuffer' must be > 0";
            return response;
        }
        g_maxRecvBuffer = (size_t)raw;
        logprintf("[PAWN-MOCKER] maxRecvBuffer changed to %zu bytes", g_maxRecvBuffer);
    }

    response["ok"] = true;
    response["maxRecvBuffer"] = (long long)g_maxRecvBuffer;
    response["serverPort"] = (long long)PAWN_MOCKER_PORT;
    return response;
}

json HandleGetConfig(const json &cmd) {
    (void)cmd;
    json response;
    response["ok"] = true;
    response["maxRecvBuffer"] = (long long)g_maxRecvBuffer;
    response["serverPort"] = (long long)PAWN_MOCKER_PORT;
    return response;
}

json Dispatch(const json &cmd) {
    std::string action = cmd.value("action", std::string());
    if (action.empty()) {
        if (cmd.contains("callback")) action = "invoke";
    }

    if (action == "invoke")             return HandleInvoke(cmd);
    if (action == "getvar")             return HandleGetVar(cmd);
    if (action == "setvar")             return HandleSetVar(cmd);
    if (action == "mocknative")         return HandleMockNative(cmd);
    if (action == "spynative")          return HandleSpyNative(cmd);
    if (action == "unmocknative")       return HandleUnmockNative(cmd);
    if (action == "getnativecalls")     return HandleGetNativeCalls(cmd);
    if (action == "clearnativecalls")   return HandleClearNativeCalls(cmd);
    if (action == "resetmocks")         return HandleResetMocks(cmd);
    if (action == "listamx")            return HandleListAmx(cmd);
    if (action == "setconfig")          return HandleSetConfig(cmd);
    if (action == "getconfig")          return HandleGetConfig(cmd);
    if (action == "ping") {
        json r; r["ok"] = true; r["pong"] = true; return r;
    }

    json response;
    response["error"] = "unknown action: " + action;
    return response;
}

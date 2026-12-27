#include "handlers.h"
#include "globals.h"
#include "amx_native_utils.h"
#include "runtime_adapter.h"
#include "mock_native.h"
#include <vector>
#include <string>

static constexpr int MAX_PAWN_PARAM_INDEX = 256;

struct PreparedParam {
    MockValueType kind = MockValueType::Int;
    cell          cellValue = 0;
    std::string   strValue;
    cell          amxAddr = 0;
};

static bool ParseValueType(const std::string &str, MockValueType &outType) {
    if (str == "i") {
        outType = MockValueType::Int;
        return true;
    }
    if (str == "f") {
        outType = MockValueType::Float;
        return true;
    }
    if (str == "s") {
        outType = MockValueType::String;
        return true;
    }
    return false;
}

static bool ParseReturnOverride(const json &obj, const std::string &prefix,
                                bool &outHasOverride, cell &outValue, json &outError) {
    std::string returnType = "i";
    if (obj.contains("returnType") && !obj["returnType"].is_null()) {
        if (!obj["returnType"].is_string()) {
            outError["error"] = prefix + "returnType must be 'i' or 'f'";
            return false;
        }
        returnType = obj["returnType"].get<std::string>();
        if (returnType != "i" && returnType != "f") {
            outError["error"] = prefix + "invalid returnType: " + returnType + " (expected 'i' or 'f')";
            return false;
        }
    }

    outHasOverride = false;
    outValue = 0;
    if (obj.contains("returnValue") && !obj["returnValue"].is_null()) {
        outHasOverride = true;
        if (returnType == "f") {
            if (!obj["returnValue"].is_number()) {
                outError["error"] = prefix + "returnValue must be a number for returnType 'f'";
                return false;
            }
            float f = obj["returnValue"].get<float>();
            outValue = amx_ftoc(f);
        } else {
            if (!obj["returnValue"].is_number_integer()) {
                outError["error"] = prefix + "returnValue must be an integer for returnType 'i'";
                return false;
            }
            outValue = (cell)obj["returnValue"].get<long long>();
        }
    }
    return true;
}

static void ReleaseAllocatedStrings(AMX *amx, const std::vector<cell> &allocatedAddrs) {
    // Release in reverse order because amx_Release resets amx->hea to the given address.
    for (auto it = allocatedAddrs.rbegin(); it != allocatedAddrs.rend(); ++it) {
        amx_Release(amx, *it);
    }
}

json HandleInvoke(const json &cmd) {
    json response;

    if (!g_amx) {
        response["error"] = "no gamemode AMX loaded yet (is the gamemode running?)";
        return response;
    }

    if (!cmd.contains("name") || !cmd["name"].is_string()) {
        response["error"] = "field 'name' must be a non-empty string";
        return response;
    }
    std::string name = cmd["name"].get<std::string>();
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    std::string returnType = "i";
    if (cmd.contains("returnType")) {
        if (!cmd["returnType"].is_string()) {
            response["error"] = "field 'returnType' must be 'i' or 'f'";
            return response;
        }
        returnType = cmd["returnType"].get<std::string>();
        if (returnType != "i" && returnType != "f") {
            response["error"] = "invalid 'returnType': " + returnType + " (expected 'i' or 'f')";
            return response;
        }
    }

    int index = 0;
    if (amx_FindPublic(g_amx, name.c_str(), &index) != AMX_ERR_NONE) {
        response["error"] = "public function not found: " + name +
            " (make sure the function is declared 'public', not just 'stock')";
        return response;
    }

    json params = cmd.contains("params") ? cmd["params"] : json::array();
    if (!params.is_array()) {
        response["error"] = "field 'params' must be an array of {type,value}, got type: " +
            std::string(params.type_name());
        return response;
    }

    // Phase 1: Validate and convert ALL parameters before touching AMX heap or stack.
    std::vector<PreparedParam> prepared;
    prepared.reserve(params.size());

    for (size_t idx = 0; idx < params.size(); idx++) {
        const auto &p = params[idx];
        if (!p.is_object()) {
            response["error"] = "params[" + std::to_string(idx) + "] must be an object {type,value}, got type: " +
                std::string(p.type_name());
            return response;
        }

        std::string typeStr = "i";
        if (p.contains("type")) {
            if (!p["type"].is_string()) {
                response["error"] = "params[" + std::to_string(idx) + "].type must be a string ('i', 'f', or 's')";
                return response;
            }
            typeStr = p["type"].get<std::string>();
        }

        MockValueType kind;
        if (!ParseValueType(typeStr, kind)) {
            response["error"] = "params[" + std::to_string(idx) + "].type is invalid: " + typeStr +
                " (expected 'i', 'f', or 's')";
            return response;
        }

        if (!p.contains("value")) {
            response["error"] = "params[" + std::to_string(idx) + "] is missing required field 'value'";
            return response;
        }

        const auto &val = p["value"];
        PreparedParam item;
        item.kind = kind;
        if (kind == MockValueType::String) {
            if (!val.is_string()) {
                response["error"] = "params[" + std::to_string(idx) + "].value must be a string for type 's'";
                return response;
            }
            item.strValue = val.get<std::string>();
        } else if (kind == MockValueType::Float) {
            if (!val.is_number()) {
                response["error"] = "params[" + std::to_string(idx) + "].value must be a number for type 'f'";
                return response;
            }
            float f = val.get<float>();
            item.cellValue = amx_ftoc(f);
        } else {
            if (!val.is_number_integer()) {
                response["error"] = "params[" + std::to_string(idx) + "].value must be an integer for type 'i'";
                return response;
            }
            item.cellValue = (cell)val.get<long long>();
        }

        prepared.push_back(std::move(item));
    }

    // Phase 2: Allocate ALL string buffers before pushing anything onto the AMX stack.
    std::vector<cell> allocatedAddrs;
    for (auto it = prepared.rbegin(); it != prepared.rend(); ++it) {
        if (it->kind == MockValueType::String) {
            cell amxAddr = 0;
            cell *physAddr = nullptr;
            int allotErr = amx_Allot(g_amx, (int)it->strValue.size() + 1, &amxAddr, &physAddr);
            if (allotErr != AMX_ERR_NONE || !physAddr) {
                ReleaseAllocatedStrings(g_amx, allocatedAddrs);
                response["error"] = "amx_Allot failed for string parameter (out of AMX heap?)";
                return response;
            }
            amx_SetString(physAddr, it->strValue.c_str(), 0, 0, it->strValue.size() + 1);
            it->amxAddr = amxAddr;
            allocatedAddrs.push_back(amxAddr);
        }
    }

    // Phase 3: Push all validated parameters in reverse order, rolling back stack on failure.
    const cell savedStk = g_amx->stk;
    const int savedParamCount = g_amx->paramcount;

    for (auto it = prepared.rbegin(); it != prepared.rend(); ++it) {
        cell toPush = (it->kind == MockValueType::String) ? it->amxAddr : it->cellValue;
        int pushErr = amx_Push(g_amx, toPush);
        if (pushErr != AMX_ERR_NONE) {
            g_amx->stk = savedStk;
            g_amx->paramcount = savedParamCount;
            ReleaseAllocatedStrings(g_amx, allocatedAddrs);
            response["error"] = "amx_Push failed, error code: " + std::to_string(pushErr);
            return response;
        }
    }

    if (logprintf) {
        logprintf("[PAWN-MOCKER] invoking public function: %s(%s)",
            name.c_str(), SafeDumpJson(params).c_str());
    }

    cell retval = 0;
    int err = amx_Exec(g_amx, &retval, index);

    ReleaseAllocatedStrings(g_amx, allocatedAddrs);

    if (err != AMX_ERR_NONE) {
        g_amx->stk = savedStk;
        g_amx->paramcount = savedParamCount;
        response["error"] = "amx_Exec failed, error code: " + std::to_string(err);
        return response;
    }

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
    if (!g_amx) {
        response["error"] = "no gamemode AMX loaded yet";
        return response;
    }
    if (!cmd.contains("name") || !cmd["name"].is_string()) {
        response["error"] = "field 'name' must be a non-empty string";
        return response;
    }
    std::string name = cmd["name"].get<std::string>();
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    std::string typeStr = "i";
    if (cmd.contains("type") && !cmd["type"].is_null()) {
        if (!cmd["type"].is_string()) {
            response["error"] = "field 'type' must be 'i', 'f', or 's'";
            return response;
        }
        typeStr = cmd["type"].get<std::string>();
    }
    MockValueType varType;
    if (!ParseValueType(typeStr, varType)) {
        response["error"] = "invalid 'type': " + typeStr + " (expected 'i', 'f', or 's')";
        return response;
    }

    cell amxAddr = 0;
    if (amx_FindPubVar(g_amx, name.c_str(), &amxAddr) != AMX_ERR_NONE) {
        response["error"] = "pubvar not found: " + name;
        return response;
    }

    cell *physAddr = nullptr;
    amx_GetAddr(g_amx, amxAddr, &physAddr);
    if (!physAddr) {
        response["error"] = "amx_GetAddr failed for pubvar: " + name;
        return response;
    }

    if (varType == MockValueType::Float) {
        response["value"] = amx_ctof(*physAddr);
    } else if (varType == MockValueType::String) {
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
    if (!g_amx) {
        response["error"] = "no gamemode AMX loaded yet";
        return response;
    }
    if (!cmd.contains("name") || !cmd["name"].is_string()) {
        response["error"] = "field 'name' must be a non-empty string";
        return response;
    }
    std::string name = cmd["name"].get<std::string>();
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    std::string typeStr = "i";
    if (cmd.contains("type") && !cmd["type"].is_null()) {
        if (!cmd["type"].is_string()) {
            response["error"] = "field 'type' must be 'i', 'f', or 's'";
            return response;
        }
        typeStr = cmd["type"].get<std::string>();
    }
    MockValueType varType;
    if (!ParseValueType(typeStr, varType)) {
        response["error"] = "invalid 'type': " + typeStr + " (expected 'i', 'f', or 's')";
        return response;
    }

    if (!cmd.contains("value")) {
        response["error"] = "field 'value' is required";
        return response;
    }

    const auto &val = cmd["value"];
    int maxLen = 0;
    if (varType == MockValueType::String) {
        if (!val.is_string()) {
            response["error"] = "field 'value' must be a string for type 's'";
            return response;
        }
        if (cmd.contains("maxLen") && !cmd["maxLen"].is_null()) {
            if (!cmd["maxLen"].is_number_integer() || cmd["maxLen"].get<long long>() <= 0) {
                response["error"] = "field 'maxLen' must be a positive integer";
                return response;
            }
            maxLen = (int)cmd["maxLen"].get<long long>();
        }
    } else if (varType == MockValueType::Float) {
        if (!val.is_number()) {
            response["error"] = "field 'value' must be a number for type 'f'";
            return response;
        }
    } else {
        if (!val.is_number_integer()) {
            response["error"] = "field 'value' must be an integer for type 'i'";
            return response;
        }
    }

    cell amxAddr = 0;
    if (amx_FindPubVar(g_amx, name.c_str(), &amxAddr) != AMX_ERR_NONE) {
        response["error"] = "pubvar not found: " + name;
        return response;
    }

    cell *physAddr = nullptr;
    amx_GetAddr(g_amx, amxAddr, &physAddr);
    if (!physAddr) {
        response["error"] = "amx_GetAddr failed for pubvar: " + name;
        return response;
    }

    if (varType == MockValueType::Float) {
        float f = val.get<float>();
        *physAddr = amx_ftoc(f);
    } else if (varType == MockValueType::String) {
        std::string str = val.get<std::string>();
        size_t writeLimit = str.size() + 1;
        if (maxLen > 0 && (size_t)maxLen < writeLimit) {
            writeLimit = (size_t)maxLen;
        }
        amx_SetString(physAddr, str.c_str(), 0, 0, writeLimit);
    } else {
        *physAddr = (cell)val.get<long long>();
    }

    response["ok"] = true;
    response["name"] = name;
    return response;
}

static bool SetupTrampoline(AMX *amx, int nativeIdx, int slotIdx, MockSlot &slot) {
    if (slot.installed) return true;

    ucell originalAddr = 0;
    std::string unused;
    if (!GetNativeInfo(amx, nativeIdx, &originalAddr, &unused)) {
        return false;
    }
    slot.originalAddress = originalAddr;
    SetNativeAddress(amx, nativeIdx, (ucell)g_trampolines[slotIdx]);
    slot.installed = true;
    return true;
}

static bool ParseWritesConfig(const json &writesJson, const std::string &basePrefix,
                              std::vector<MockWrite> &outWrites, json &outError) {
    if (!writesJson.is_array()) {
        outError["error"] = basePrefix + "must be an array";
        return false;
    }

    outWrites.reserve(writesJson.size());
    for (size_t i = 0; i < writesJson.size(); i++) {
        const auto &w = writesJson[i];
        const std::string prefix = basePrefix + "[" + std::to_string(i) + "]";

        if (!w.is_object()) {
            outError["error"] = prefix + " must be an object";
            return false;
        }

        if (!w.contains("param") || !w["param"].is_number_integer()) {
            outError["error"] = prefix + ".param must be an integer >= 1";
            return false;
        }
        long long paramIdx = w["param"].get<long long>();
        if (paramIdx < 1 || paramIdx > MAX_PAWN_PARAM_INDEX) {
            outError["error"] = prefix + ".param out of range (1-" +
                std::to_string(MAX_PAWN_PARAM_INDEX) + ")";
            return false;
        }

        std::string typeStr = "i";
        if (w.contains("type")) {
            if (!w["type"].is_string()) {
                outError["error"] = prefix + ".type must be a string ('i', 'f', or 's')";
                return false;
            }
            typeStr = w["type"].get<std::string>();
        }

        MockValueType valueType;
        if (!ParseValueType(typeStr, valueType)) {
            outError["error"] = prefix + ".type is invalid: " + typeStr +
                " (expected 'i', 'f', or 's')";
            return false;
        }

        if (!w.contains("value")) {
            outError["error"] = prefix + " is missing required field 'value'";
            return false;
        }

        MockWrite parsed;
        parsed.paramIndex = (int)paramIdx;
        parsed.type = valueType;

        const auto &val = w["value"];
        if (valueType == MockValueType::String) {
            if (!val.is_string()) {
                outError["error"] = prefix + ".value must be a string for type 's'";
                return false;
            }
            parsed.strValue = val.get<std::string>();
        } else if (valueType == MockValueType::Float) {
            if (!val.is_number()) {
                outError["error"] = prefix + ".value must be a number for type 'f'";
                return false;
            }
            float f = val.get<float>();
            parsed.cellValue = amx_ftoc(f);
        } else {
            if (!val.is_number_integer()) {
                outError["error"] = prefix + ".value must be an integer for type 'i'";
                return false;
            }
            parsed.cellValue = (cell)val.get<long long>();
        }

        if (w.contains("maxLen") && !w["maxLen"].is_null()) {
            if (valueType != MockValueType::String) {
                outError["error"] = prefix + ".maxLen is only valid for type 's'";
                return false;
            }
            if (!w["maxLen"].is_number_integer()) {
                outError["error"] = prefix + ".maxLen must be a positive integer";
                return false;
            }
            long long maxLen = w["maxLen"].get<long long>();
            if (maxLen <= 0) {
                outError["error"] = prefix + ".maxLen must be > 0";
                return false;
            }
            parsed.maxLen = (int)maxLen;
        }

        if (w.contains("sizeParam") && !w["sizeParam"].is_null()) {
            if (valueType != MockValueType::String) {
                outError["error"] = prefix + ".sizeParam is only valid for type 's'";
                return false;
            }
            if (!w["sizeParam"].is_number_integer()) {
                outError["error"] = prefix + ".sizeParam must be an integer >= 1";
                return false;
            }
            long long sizeParam = w["sizeParam"].get<long long>();
            if (sizeParam < 1 || sizeParam > MAX_PAWN_PARAM_INDEX) {
                outError["error"] = prefix + ".sizeParam out of range (1-" +
                    std::to_string(MAX_PAWN_PARAM_INDEX) + ")";
                return false;
            }
            if ((int)sizeParam == parsed.paramIndex) {
                outError["error"] = prefix + ".sizeParam cannot equal param";
                return false;
            }
            parsed.sizeParam = (int)sizeParam;
        }

        if (valueType == MockValueType::String && parsed.maxLen <= 0 && parsed.sizeParam <= 0) {
            outError["error"] = prefix + " with type 's' requires either 'maxLen' (> 0) or 'sizeParam' (>= 1)";
            return false;
        }

        outWrites.push_back(std::move(parsed));
    }

    return true;
}

static bool ParseParamTypesConfig(const json &paramTypesJson, std::vector<MockValueType> &outTypes, json &outError) {
    if (!paramTypesJson.is_array()) {
        outError["error"] = "field 'paramTypes' must be an array of 'i', 'f', or 's'";
        return false;
    }

    outTypes.reserve(paramTypesJson.size());
    for (size_t i = 0; i < paramTypesJson.size(); i++) {
        const auto &item = paramTypesJson[i];
        if (!item.is_string()) {
            outError["error"] = "paramTypes[" + std::to_string(i) + "] must be a string ('i', 'f', or 's')";
            return false;
        }
        MockValueType parsed;
        std::string s = item.get<std::string>();
        if (!ParseValueType(s, parsed)) {
            outError["error"] = "paramTypes[" + std::to_string(i) + "] is invalid: " + s +
                " (expected 'i', 'f', or 's')";
            return false;
        }
        outTypes.push_back(parsed);
    }

    return true;
}

static bool ParseWhenRulesConfig(const json &whenJson, std::vector<MockRule> &outRules, json &outError) {
    if (!whenJson.is_array()) {
        outError["error"] = "field 'when' must be an array of conditional mock rules";
        return false;
    }

    outRules.reserve(whenJson.size());
    for (size_t i = 0; i < whenJson.size(); i++) {
        const auto &r = whenJson[i];
        const std::string prefix = "when[" + std::to_string(i) + "]";

        if (!r.is_object()) {
            outError["error"] = prefix + " must be an object";
            return false;
        }
        if (!r.contains("args") || !r["args"].is_array() || r["args"].empty()) {
            outError["error"] = prefix + ".args must be a non-empty array of argument matchers (number, string, or null)";
            return false;
        }

        MockRule rule;
        rule.matchers.reserve(r["args"].size());
        for (size_t j = 0; j < r["args"].size(); j++) {
            const auto &arg = r["args"][j];
            MockArgMatcher m;
            if (arg.is_null()) {
                m.kind = MockMatcherKind::Any;
            } else if (arg.is_number_integer()) {
                m.kind = MockMatcherKind::Int;
                m.intValue = arg.get<long long>();
            } else if (arg.is_number_float()) {
                m.kind = MockMatcherKind::Float;
                m.floatValue = arg.get<double>();
            } else if (arg.is_string()) {
                m.kind = MockMatcherKind::String;
                m.strValue = arg.get<std::string>();
            } else {
                outError["error"] = prefix + ".args[" + std::to_string(j) +
                    "] must be an integer, float, string, or null (wildcard)";
                return false;
            }
            rule.matchers.push_back(std::move(m));
        }

        if (!ParseReturnOverride(r, prefix + ".", rule.hasReturnOverride, rule.returnOverride, outError)) {
            return false;
        }

        if (r.contains("writes") && !r["writes"].is_null()) {
            if (!ParseWritesConfig(r["writes"], prefix + ".writes", rule.writes, outError)) {
                return false;
            }
        }

        outRules.push_back(std::move(rule));
    }

    return true;
}

// Validates ALL fields into local temporaries before mutating `slot`.
static bool ApplyMockConfig(const json &cmd, MockSlot &slot, json &outError) {
    bool hasReturnOverride = false;
    cell returnOverride = 0;
    if (!ParseReturnOverride(cmd, "field ", hasReturnOverride, returnOverride, outError)) {
        return false;
    }

    size_t callLogCapacity = g_maxCallLog;
    if (cmd.contains("maxCallLog") && !cmd["maxCallLog"].is_null()) {
        if (!cmd["maxCallLog"].is_number_integer()) {
            outError["error"] = "field 'maxCallLog' must be an integer >= 0";
            return false;
        }
        long long rawCap = cmd["maxCallLog"].get<long long>();
        if (rawCap < 0) {
            outError["error"] = "field 'maxCallLog' must be >= 0";
            return false;
        }
        callLogCapacity = (size_t)rawCap;
    }

    std::vector<MockWrite> parsedWrites;
    if (cmd.contains("writes") && !cmd["writes"].is_null()) {
        if (!ParseWritesConfig(cmd["writes"], "writes", parsedWrites, outError)) {
            return false;
        }
    }

    std::vector<MockRule> parsedRules;
    if (cmd.contains("when") && !cmd["when"].is_null()) {
        if (!ParseWhenRulesConfig(cmd["when"], parsedRules, outError)) {
            return false;
        }
    }

    std::vector<MockValueType> parsedParamTypes;
    if (cmd.contains("paramTypes") && !cmd["paramTypes"].is_null()) {
        if (!ParseParamTypesConfig(cmd["paramTypes"], parsedParamTypes, outError)) {
            return false;
        }
    }

    // All validation passed — commit atomically to the slot.
    ClearSlotCallLog(slot);
    slot.callLogCapacity = callLogCapacity;
    slot.hasReturnOverride = hasReturnOverride;
    slot.returnOverride = returnOverride;
    slot.writes = std::move(parsedWrites);
    slot.rules = std::move(parsedRules);
    slot.paramTypes = std::move(parsedParamTypes);
    return true;
}

json HandleMockNative(const json &cmd) {
    json response;
    if (!g_amx) {
        response["error"] = "no gamemode AMX loaded yet";
        return response;
    }

    std::string name = cmd.value("name", std::string());
    if (name.empty()) {
        response["error"] = "field 'name' is empty";
        return response;
    }

    int nativeIdx = FindNativeIndexByName(g_amx, name);
    if (nativeIdx < 0) {
        response["error"] = "native not found: " + name;
        return response;
    }

    RuntimeAdapter::EnsureSysreqDisabled(g_amx);

    int slotIdx = AllocMockSlot(name);
    if (slotIdx < 0) {
        response["error"] = "mock slots full (max " + std::to_string(MAX_MOCKED_NATIVES) + ")";
        return response;
    }

    MockSlot &slot = g_mockSlots[slotIdx];
    bool wasInstalled = slot.installed;

    if (!ApplyMockConfig(cmd, slot, response)) {
        if (!wasInstalled) {
            g_nameToSlot.erase(name);
            slot = MockSlot{};
        }
        return response;
    }

    if (!SetupTrampoline(g_amx, nativeIdx, slotIdx, slot)) {
        g_nameToSlot.erase(name);
        slot = MockSlot{};
        response["error"] = "failed to read original native info: " + name;
        return response;
    }

    response["ok"] = true;
    response["name"] = name;
    response["mocked"] = true;
    return response;
}

json HandleUnmockNative(const json &cmd) {
    json response;
    std::string name = cmd.value("name", std::string());
    auto it = g_nameToSlot.find(name);
    if (it == g_nameToSlot.end()) {
        response["error"] = "this native is not currently mocked: " + name;
        return response;
    }

    MockSlot &slot = g_mockSlots[it->second];
    if (g_amx && slot.installed) {
        int idx = FindNativeIndexByName(g_amx, name);
        if (idx >= 0) SetNativeAddress(g_amx, idx, slot.originalAddress);
    }
    slot = MockSlot{};
    g_nameToSlot.erase(it);

    response["ok"] = true;
    response["name"] = name;
    response["mocked"] = false;
    return response;
}

json HandleGetNativeCalls(const json &cmd) {
    json response;
    std::string name = cmd.value("name", std::string());
    auto it = g_nameToSlot.find(name);
    if (it == g_nameToSlot.end()) {
        response["error"] = "this native is not currently mocked: " + name;
        return response;
    }

    MockSlot &slot = g_mockSlots[it->second];
    json calls = GetOrderedCallLog(slot);
    size_t dropped = (slot.totalCallCount > slot.callLog.size())
        ? (slot.totalCallCount - slot.callLog.size())
        : 0;

    response["ok"] = true;
    response["name"] = name;
    response["callCount"] = (long long)slot.totalCallCount;
    response["droppedCalls"] = (long long)dropped;
    response["maxCallLog"] = (long long)slot.callLogCapacity;
    response["calls"] = std::move(calls);
    return response;
}

json HandleClearNativeCalls(const json &cmd) {
    json response;
    std::string name = cmd.value("name", std::string());
    auto it = g_nameToSlot.find(name);
    if (it == g_nameToSlot.end()) {
        response["error"] = "this native is not currently mocked: " + name;
        return response;
    }

    ClearSlotCallLog(g_mockSlots[it->second]);
    response["ok"] = true;
    response["name"] = name;
    return response;
}

json HandleResetMocks(const json &cmd) {
    (void)cmd;
    json response;
    ResetAllMocks(g_amx);
    response["ok"] = true;
    return response;
}

json Dispatch(const json &cmd) {
    if (!cmd.is_object()) {
        json response;
        response["error"] = "request must be a JSON object";
        return response;
    }

    std::string action = cmd.value("action", std::string());

    if (action == "invoke")             return HandleInvoke(cmd);
    if (action == "getvar")             return HandleGetVar(cmd);
    if (action == "setvar")             return HandleSetVar(cmd);
    if (action == "mocknative")         return HandleMockNative(cmd);
    if (action == "unmocknative")       return HandleUnmockNative(cmd);
    if (action == "getnativecalls")     return HandleGetNativeCalls(cmd);
    if (action == "clearnativecalls")   return HandleClearNativeCalls(cmd);
    if (action == "resetmocks")         return HandleResetMocks(cmd);
    if (action == "ping") {
        json r; r["ok"] = true; r["pong"] = true; return r;
    }

    json response;
    response["error"] = "unknown action: " + action;
    return response;
}

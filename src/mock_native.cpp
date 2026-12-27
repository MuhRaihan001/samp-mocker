#include "mock_native.h"
#include "amx_native_utils.h"
#include "globals.h"
#include <cmath>
#include <utility>

MockSlot g_mockSlots[MAX_MOCKED_NATIVES];
std::unordered_map<std::string, int> g_nameToSlot;

static void RecordCall(MockSlot &slot, json &&args) {
    slot.totalCallCount++;
    if (slot.callLogCapacity == 0) {
        return;
    }

    if (slot.callLog.size() < slot.callLogCapacity) {
        slot.callLog.push_back(std::move(args));
    } else {
        slot.callLog[slot.callLogHead] = std::move(args);
        slot.callLogHead = (slot.callLogHead + 1) % slot.callLogCapacity;
    }
}

void ClearSlotCallLog(MockSlot &slot) {
    slot.callLog.clear();
    slot.callLogHead = 0;
    slot.totalCallCount = 0;
}

json GetOrderedCallLog(const MockSlot &slot) {
    json out = json::array();
    if (slot.callLog.empty()) {
        return out;
    }

    if (slot.callLog.size() < slot.callLogCapacity || slot.callLogHead == 0) {
        for (const auto &entry : slot.callLog) {
            out.push_back(entry);
        }
        return out;
    }

    for (size_t i = slot.callLogHead; i < slot.callLog.size(); i++) {
        out.push_back(slot.callLog[i]);
    }
    for (size_t i = 0; i < slot.callLogHead; i++) {
        out.push_back(slot.callLog[i]);
    }
    return out;
}

static bool RuleMatchesArgs(const MockRule &rule, const json &args) {
    if (rule.matchers.size() > args.size()) {
        return false;
    }
    for (size_t i = 0; i < rule.matchers.size(); i++) {
        const MockArgMatcher &m = rule.matchers[i];
        if (m.kind == MockMatcherKind::Any) continue;

        const json &actual = args[i];
        switch (m.kind) {
            case MockMatcherKind::Int:
                if (!actual.is_number_integer() || actual.get<long long>() != m.intValue) {
                    return false;
                }
                break;
            case MockMatcherKind::Float:
                if (!actual.is_number() || std::fabs(actual.get<double>() - m.floatValue) > 1e-4) {
                    return false;
                }
                break;
            case MockMatcherKind::String:
                if (!actual.is_string() || actual.get<std::string>() != m.strValue) {
                    return false;
                }
                break;
            case MockMatcherKind::Any:
                break;
        }
    }
    return true;
}

static void ApplyWrites(AMX *amx, cell *params, int argc, const std::vector<MockWrite> &writes) {
    for (const auto &w : writes) {
        if (w.paramIndex < 1 || w.paramIndex > argc) continue;

        cell *physAddr = nullptr;
        if (amx_GetAddr(amx, params[w.paramIndex], &physAddr) != AMX_ERR_NONE || !physAddr) {
            continue;
        }

        switch (w.type) {
            case MockValueType::String: {
                size_t writeLimit = w.strValue.size() + 1;

                if (w.maxLen > 0 && (size_t)w.maxLen < writeLimit) {
                    writeLimit = (size_t)w.maxLen;
                }

                if (w.sizeParam > 0) {
                    if (w.sizeParam > argc) continue;
                    int paramLen = (int)params[w.sizeParam];
                    if (paramLen <= 0) continue;
                    if ((size_t)paramLen < writeLimit) {
                        writeLimit = (size_t)paramLen;
                    }
                }

                amx_SetString(physAddr, w.strValue.c_str(), 0, 0, writeLimit);
                break;
            }
            case MockValueType::Float:
            case MockValueType::Int:
                *physAddr = w.cellValue;
                break;
        }
    }
}

// Generic per-slot trampoline. Only used within this TU to build g_trampolines.
template <std::size_t N>
static cell AMX_NATIVE_CALL MockTrampoline(AMX *amx, cell *params) {
    MockSlot &slot = g_mockSlots[N];

    int argc = (int)(params[0] / sizeof(cell));
    json args = json::array();
    for (int i = 1; i <= argc; i++) {
        MockValueType type = ((size_t)(i - 1) < slot.paramTypes.size())
            ? slot.paramTypes[(size_t)(i - 1)]
            : MockValueType::Int;

        if (type == MockValueType::String) {
            cell *physAddr = nullptr;
            amx_GetAddr(amx, params[i], &physAddr);
            if (physAddr) {
                int len = 0;
                amx_StrLen(physAddr, &len);
                std::string val(len, '\0');
                if (len > 0) {
                    amx_GetString(&val[0], physAddr, 0, len + 1);
                }
                args.push_back(val);
            } else {
                args.push_back(nullptr);
            }
        } else if (type == MockValueType::Float) {
            args.push_back(amx_ctof(params[i]));
        } else {
            args.push_back((long long)params[i]);
        }
    }

    if (logprintf) {
        logprintf("[PAWN-MOCKER] native called: %s(%s) [mocked]",
            slot.name.c_str(), SafeDumpJson(args).c_str());
    }

    // Match conditional rules against decoded args before moving args into callLog.
    const MockRule *matchedRule = nullptr;
    for (const auto &rule : slot.rules) {
        if (RuleMatchesArgs(rule, args)) {
            matchedRule = &rule;
            break;
        }
    }

    RecordCall(slot, std::move(args));

    if (matchedRule) {
        ApplyWrites(amx, params, argc, matchedRule->writes);
        return matchedRule->hasReturnOverride ? matchedRule->returnOverride : 0;
    }

    ApplyWrites(amx, params, argc, slot.writes);
    return slot.hasReturnOverride ? slot.returnOverride : 0;
}

template <std::size_t... I>
static constexpr std::array<AMX_NATIVE, sizeof...(I)> MakeTrampolineTable(std::index_sequence<I...>) {
    return { &MockTrampoline<I>... };
}

const std::array<AMX_NATIVE, MAX_MOCKED_NATIVES> g_trampolines =
    MakeTrampolineTable(std::make_index_sequence<MAX_MOCKED_NATIVES>{});

int AllocMockSlot(const std::string &name) {
    auto it = g_nameToSlot.find(name);
    if (it != g_nameToSlot.end()) return it->second;

    for (int i = 0; i < MAX_MOCKED_NATIVES; i++) {
        if (!g_mockSlots[i].used) {
            g_mockSlots[i].used = true;
            g_mockSlots[i].name = name;
            g_nameToSlot[name] = i;
            return i;
        }
    }
    return -1;
}

void ResetAllMocks(AMX *amx) {
    for (int i = 0; i < MAX_MOCKED_NATIVES; i++) {
        MockSlot &slot = g_mockSlots[i];
        if (!slot.used) continue;
        if (amx && slot.installed && slot.originalAddress) {
            int idx = FindNativeIndexByName(amx, slot.name);
            if (idx >= 0) {
                SetNativeAddress(amx, idx, slot.originalAddress);
            }
        }
        slot = MockSlot{};
    }
    g_nameToSlot.clear();
}

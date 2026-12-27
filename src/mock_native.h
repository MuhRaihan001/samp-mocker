#pragma once

#include <string>
#include <vector>
#include <array>
#include <unordered_map>
#include <cstddef>
#include "../sdk/amx/amx.h"
#include "../json.hpp"

using json = nlohmann::json;

inline std::string SafeDumpJson(const json &value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

static_assert(sizeof(AMX_NATIVE) == sizeof(ucell),
    "pawn-mocker requires a 32-bit build where sizeof(AMX_NATIVE) == sizeof(ucell)");

const int MAX_MOCKED_NATIVES = 512;

enum class MockValueType {
    Int,
    Float,
    String
};

struct MockWrite {
    int           paramIndex = 0; // 1-based Pawn parameter index
    MockValueType type = MockValueType::Int;
    cell          cellValue = 0;  // Int or Float (IEEE-754 cell)
    std::string   strValue;       // String value
    int           maxLen = 0;     // 0 = unset, > 0 = explicit string limit
    int           sizeParam = 0;  // 0 = unset, >= 1 = 1-based param holding buffer length
};

enum class MockMatcherKind {
    Any,    // null wildcard: matches any argument at this position
    Int,
    Float,
    String
};

struct MockArgMatcher {
    MockMatcherKind kind = MockMatcherKind::Any;
    long long       intValue = 0;
    double          floatValue = 0.0;
    std::string     strValue;
};

struct MockRule {
    std::vector<MockArgMatcher> matchers;
    bool                        hasReturnOverride = false;
    cell                        returnOverride = 0;
    std::vector<MockWrite>      writes;
};

struct MockSlot {
    bool                       used = false;
    bool                       installed = false;
    std::string                name;
    ucell                      originalAddress = 0;
    bool                       hasReturnOverride = false;
    cell                       returnOverride = 0;
    std::vector<json>          callLog;          // Ring buffer storage
    size_t                     callLogCapacity = 0;
    size_t                     callLogHead = 0;  // Next overwrite index when full
    size_t                     totalCallCount = 0;
    std::vector<MockWrite>     writes;
    std::vector<MockRule>      rules;            // Conditional argument-matched rules
    std::vector<MockValueType> paramTypes;
};

extern MockSlot g_mockSlots[MAX_MOCKED_NATIVES];
extern std::unordered_map<std::string, int> g_nameToSlot;
extern const std::array<AMX_NATIVE, MAX_MOCKED_NATIVES> g_trampolines;

int AllocMockSlot(const std::string &name);
void ResetAllMocks(AMX *amx);
void ClearSlotCallLog(MockSlot &slot);
json GetOrderedCallLog(const MockSlot &slot);

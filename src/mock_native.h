#pragma once

#include <string>
#include <vector>
#include <array>
#include <cstddef>
#include "../sdk/amx/amx.h"
#include "../json.hpp"

using json = nlohmann::json;

static_assert(sizeof(AMX_NATIVE) == sizeof(ucell),
    "pawn-mocker requires a 32-bit build where sizeof(AMX_NATIVE) == sizeof(ucell)");

const int MAX_MOCKED_NATIVES = 512;

struct MockStep {
    bool              hasReturnOverride = false;
    cell              returnOverride = 0;
    std::vector<json> writes;
};

struct MockSlot {
    bool                     used = false;
    bool                     installed = false;
    bool                     active = false;
    AMX                     *amx = nullptr;
    std::string              name;
    ucell                    originalAddress = 0;
    MockStep                 defaultStep;
    std::vector<MockStep>    sequence;
    size_t                   sequenceIndex = 0;
    std::vector<json>        callLog;
    std::vector<std::string> paramTypes;
};

extern MockSlot g_mockSlots[MAX_MOCKED_NATIVES];
extern const std::array<AMX_NATIVE, MAX_MOCKED_NATIVES> g_trampolines;

int FindMockSlot(AMX *amx, const std::string &name);
int AllocMockSlot(AMX *amx, const std::string &name);
void FreeMockSlot(int slotIdx);
void ResetAllMocks(AMX *amx);

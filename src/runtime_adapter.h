#pragma once

#include "../sdk/amx/amx.h"

// Runtime abstraction isolating SA-MP / open.mp AMX lifecycle specifics
// (gamemode detection, SYSREQ.D management, JIT diagnostics) from core
// mocking, handler, and socket logic.

namespace RuntimeAdapter {

// Returns true if the AMX represents a gamemode (compatible with SA-MP and
// open.mp, including gamemodes whose includes also define OnFilterScriptInit).
bool IsGamemodeAmx(AMX *amx);

// Prepares a newly loaded gamemode AMX for native table mocking by disabling
// SYSREQ.D bytecode caching and returning the previous sysreq_d value.
cell PrepareAmxForMocking(AMX *amx);

// Restores the saved sysreq_d value on an AMX during unload.
void RestoreAmxAfterMocking(AMX *amx, cell savedSysreqD);

// Ensures SYSREQ.D remains disabled before installing a native mock.
void EnsureSysreqDisabled(AMX *amx);

} // namespace RuntimeAdapter

// Minimal test gamemode for verifying pawn-mocker on a local SA-MP server.
// Compile with pawncc and run with `plugins pawn-mocker.dll` (or .so).

#include <a_samp>

public gTestInt = 10;

main() {
    print("[test_gamemode] loaded");
}

public OnGameModeInit() {
    return 1;
}

forward TestCallGetMaxPlayers();
public TestCallGetMaxPlayers() {
    return GetMaxPlayers();
}

forward Float:TestCallDistance(playerid, Float:x, Float:y, Float:z);
public Float:TestCallDistance(playerid, Float:x, Float:y, Float:z) {
    return GetPlayerDistanceFromPoint(playerid, x, y, z);
}

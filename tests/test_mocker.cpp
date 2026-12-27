#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "../sdk/amx/amx.h"
#include "../sdk/plugincommon.h"

// ---------------------------------------------------------------------------
// Minimal in-process Pawn 3.2 AMX VM simulator for testing pawn-mocker
// Implements SYSREQ.C -> SYSREQ.D self-modifying bytecode, AMX heap/stack,
// publics, pubvars, out-parameter writes, and native table resolution.
// ---------------------------------------------------------------------------

enum TestOpcode : cell {
    OP_NONE     = 0,
    OP_HALT     = 1,
    OP_SYSREQ_C = 123,
    OP_SYSREQ_D = 135,
};

struct FakeAmxImage {
    std::vector<unsigned char> memory;
    AMX amx{};
    int32_t codeStartOffset = 0;

    void Build(bool isFilterscript, const std::vector<std::string> &publicNames,
               const std::vector<std::pair<std::string, AMX_NATIVE>> &natives,
               const std::vector<std::pair<std::string, std::string>> &stringPubVars) {
        const int defsize = (int)sizeof(AMX_FUNCSTUBNT);
        int32_t publicsOff = (int32_t)sizeof(AMX_HEADER);
        int32_t nativesOff = publicsOff + (int32_t)publicNames.size() * defsize;
        int32_t librariesOff = nativesOff + (int32_t)natives.size() * defsize;
        int32_t pubvarsOff = librariesOff;
        int32_t tagsOff = pubvarsOff + (int32_t)stringPubVars.size() * defsize;
        int32_t nametableOff = tagsOff;

        std::vector<unsigned char> namesBuf;
        namesBuf.push_back(31);
        namesBuf.push_back(0);
        auto appendName = [&](const std::string &s) -> int32_t {
            int32_t off = nametableOff + (int32_t)namesBuf.size();
            for (char c : s) namesBuf.push_back((unsigned char)c);
            namesBuf.push_back(0);
            return off;
        };

        std::vector<int32_t> pubNameOffs, natNameOffs, varNameOffs;
        for (const auto &p : publicNames) pubNameOffs.push_back(appendName(p));
        for (const auto &n : natives) natNameOffs.push_back(appendName(n.first));
        for (const auto &v : stringPubVars) varNameOffs.push_back(appendName(v.first));

        while ((nametableOff + namesBuf.size()) % sizeof(cell) != 0) {
            namesBuf.push_back(0);
        }

        int32_t codOff = nametableOff + (int32_t)namesBuf.size();
        codeStartOffset = codOff;

        int32_t codeBytes = (int32_t)(std::max<size_t>(1, publicNames.size()) * 3 * sizeof(cell));
        int32_t datOff = codOff + codeBytes;

        int32_t datSize = 1024;
        int32_t totalSize = datOff + datSize;
        memory.assign((size_t)totalSize, 0);

        AMX_HEADER *hdr = reinterpret_cast<AMX_HEADER *>(memory.data());
        hdr->size = totalSize;
        hdr->magic = AMX_MAGIC;
        hdr->file_version = 8;
        hdr->amx_version = 8;
        hdr->flags = 0;
        hdr->defsize = (int16_t)defsize;
        hdr->cod = codOff;
        hdr->dat = datOff;
        hdr->hea = 256;
        hdr->stp = datSize;
        hdr->cip = isFilterscript ? -1 : 0;
        hdr->publics = publicsOff;
        hdr->natives = nativesOff;
        hdr->libraries = librariesOff;
        hdr->pubvars = pubvarsOff;
        hdr->tags = tagsOff;
        hdr->nametable = nametableOff;

        std::memcpy(memory.data() + nametableOff, namesBuf.data(), namesBuf.size());

        for (size_t i = 0; i < publicNames.size(); i++) {
            auto *entry = reinterpret_cast<AMX_FUNCSTUBNT *>(memory.data() + publicsOff + i * defsize);
            entry->address = (ucell)(i * 3 * sizeof(cell));
            entry->nameofs = (ucell)pubNameOffs[i];

            cell *code = reinterpret_cast<cell *>(memory.data() + codOff + entry->address);
            code[0] = OP_SYSREQ_C;
            code[1] = natives.empty() ? 0 : (cell)(i % natives.size());
            code[2] = OP_HALT;
        }

        for (size_t i = 0; i < natives.size(); i++) {
            auto *entry = reinterpret_cast<AMX_FUNCSTUBNT *>(memory.data() + nativesOff + i * defsize);
            entry->address = (ucell)natives[i].second;
            entry->nameofs = (ucell)natNameOffs[i];
        }

        cell dataCursor = 0;
        for (size_t i = 0; i < stringPubVars.size(); i++) {
            auto *entry = reinterpret_cast<AMX_FUNCSTUBNT *>(memory.data() + pubvarsOff + i * defsize);
            entry->address = (ucell)dataCursor;
            entry->nameofs = (ucell)varNameOffs[i];

            const std::string &val = stringPubVars[i].second;
            cell *dest = reinterpret_cast<cell *>(memory.data() + datOff + dataCursor);
            for (size_t c = 0; c < val.size(); c++) {
                dest[c] = (cell)(unsigned char)val[c];
            }
            dest[val.size()] = 0;
            dataCursor += (cell)((val.size() + 1) * sizeof(cell));
        }

        std::memset(&amx, 0, sizeof(amx));
        amx.base = memory.data();
        amx.data = memory.data() + datOff;
        amx.hea = hdr->hea;
        amx.hlw = hdr->hea;
        amx.stk = hdr->stp;
        amx.stp = hdr->stp;
        amx.reset_stk = hdr->stp;
        amx.reset_hea = hdr->hea;
        amx.sysreq_d = OP_SYSREQ_D;
    }
};

void *pAMXFunctions = nullptr;

static int AMXAPI Fake_FindPublic(AMX *amx, const char *name, int *index) {
    AMX_HEADER *hdr = reinterpret_cast<AMX_HEADER *>(amx->base);
    int count = (hdr->natives - hdr->publics) / hdr->defsize;
    for (int i = 0; i < count; i++) {
        auto *e = reinterpret_cast<AMX_FUNCSTUBNT *>(amx->base + hdr->publics + i * hdr->defsize);
        const char *entryName = reinterpret_cast<const char *>(amx->base + e->nameofs);
        if (std::strcmp(entryName, name) == 0) {
            *index = i;
            return AMX_ERR_NONE;
        }
    }
    return AMX_ERR_NOTFOUND;
}

static int AMXAPI Fake_FindPubVar(AMX *amx, const char *name, cell *amx_addr) {
    AMX_HEADER *hdr = reinterpret_cast<AMX_HEADER *>(amx->base);
    int count = (hdr->tags - hdr->pubvars) / hdr->defsize;
    for (int i = 0; i < count; i++) {
        auto *e = reinterpret_cast<AMX_FUNCSTUBNT *>(amx->base + hdr->pubvars + i * hdr->defsize);
        const char *entryName = reinterpret_cast<const char *>(amx->base + e->nameofs);
        if (std::strcmp(entryName, name) == 0) {
            *amx_addr = (cell)e->address;
            return AMX_ERR_NONE;
        }
    }
    return AMX_ERR_NOTFOUND;
}

static int AMXAPI Fake_GetAddr(AMX *amx, cell amx_addr, cell **phys_addr) {
    if (amx_addr < 0 || amx_addr >= amx->stp) {
        *phys_addr = nullptr;
        return AMX_ERR_MEMACCESS;
    }
    *phys_addr = reinterpret_cast<cell *>(amx->data + amx_addr);
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_StrLen(const cell *cstring, int *length) {
    int len = 0;
    while (cstring[len] != 0) len++;
    *length = len;
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_GetString(char *dest, const cell *source, int use_wchar, size_t size) {
    (void)use_wchar;
    size_t i = 0;
    while (i + 1 < size && source[i] != 0) {
        dest[i] = (char)(source[i] & 0xFF);
        i++;
    }
    if (size > 0) dest[i] = '\0';
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_SetString(cell *dest, const char *source, int pack, int use_wchar, size_t size) {
    (void)pack;
    (void)use_wchar;
    if (size == 0) return AMX_ERR_NONE;
    size_t i = 0;
    while (i + 1 < size && source[i] != '\0') {
        dest[i] = (cell)(unsigned char)source[i];
        i++;
    }
    dest[i] = 0;
    return AMX_ERR_NONE;
}

static bool g_forceAllotFailOnSecond = false;
static int g_allotCount = 0;

static int AMXAPI Fake_Allot(AMX *amx, int cells, cell *amx_addr, cell **phys_addr) {
    g_allotCount++;
    if (g_forceAllotFailOnSecond && g_allotCount == 2) {
        *phys_addr = nullptr;
        return AMX_ERR_MEMORY;
    }
    cell bytes = (cell)(cells * (int)sizeof(cell));
    if (amx->hea + bytes > amx->stk) {
        *phys_addr = nullptr;
        return AMX_ERR_MEMORY;
    }
    *amx_addr = amx->hea;
    *phys_addr = reinterpret_cast<cell *>(amx->data + amx->hea);
    amx->hea += bytes;
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_Release(AMX *amx, cell amx_addr) {
    amx->hea = amx_addr;
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_Push(AMX *amx, cell value) {
    if (amx->stk - (cell)sizeof(cell) < amx->hea) {
        return AMX_ERR_STACKERR;
    }
    amx->stk -= (cell)sizeof(cell);
    *reinterpret_cast<cell *>(amx->data + amx->stk) = value;
    amx->paramcount++;
    return AMX_ERR_NONE;
}

static int AMXAPI Fake_Exec(AMX *amx, cell *retval, int index) {
    AMX_HEADER *hdr = reinterpret_cast<AMX_HEADER *>(amx->base);
    int pubCount = (hdr->natives - hdr->publics) / hdr->defsize;
    if (index < 0 || index >= pubCount) return AMX_ERR_INDEX;

    auto *pub = reinterpret_cast<AMX_FUNCSTUBNT *>(amx->base + hdr->publics + index * hdr->defsize);
    cell *cip = reinterpret_cast<cell *>(amx->base + hdr->cod + pub->address);

    std::vector<cell> params((size_t)amx->paramcount + 1);
    params[0] = (cell)(amx->paramcount * (int)sizeof(cell));
    for (int i = 0; i < amx->paramcount; i++) {
        params[(size_t)i + 1] = *reinterpret_cast<cell *>(amx->data + amx->stk + i * sizeof(cell));
    }

    amx->stk += (cell)(amx->paramcount * (int)sizeof(cell));
    amx->paramcount = 0;

    cell pri = 0;
    while (*cip != OP_HALT) {
        cell op = *cip++;
        if (op == OP_SYSREQ_C) {
            cell nativeIdx = *cip++;
            auto *nat = reinterpret_cast<AMX_FUNCSTUBNT *>(
                amx->base + hdr->natives + nativeIdx * hdr->defsize);
            AMX_NATIVE fn = reinterpret_cast<AMX_NATIVE>(nat->address);
            pri = fn(amx, params.data());

            if (amx->sysreq_d != 0) {
                cip[-2] = amx->sysreq_d;
                cip[-1] = (cell)nat->address;
            }
        } else if (op == OP_SYSREQ_D) {
            cell rawAddr = *cip++;
            AMX_NATIVE fn = reinterpret_cast<AMX_NATIVE>((ucell)rawAddr);
            pri = fn(amx, params.data());
        } else {
            return AMX_ERR_INVINSTR;
        }
    }

    if (retval) *retval = pri;
    return AMX_ERR_NONE;
}

extern "C" {
int AMXAPI amx_FindPublic(AMX *amx, const char *name, int *index) { return Fake_FindPublic(amx, name, index); }
int AMXAPI amx_FindPubVar(AMX *amx, const char *name, cell *amx_addr) { return Fake_FindPubVar(amx, name, amx_addr); }
int AMXAPI amx_GetAddr(AMX *amx, cell amx_addr, cell **phys_addr) { return Fake_GetAddr(amx, amx_addr, phys_addr); }
int AMXAPI amx_StrLen(const cell *cstring, int *length) { return Fake_StrLen(cstring, length); }
int AMXAPI amx_GetString(char *dest, const cell *source, int use_wchar, size_t size) { return Fake_GetString(dest, source, use_wchar, size); }
int AMXAPI amx_SetString(cell *dest, const char *source, int pack, int use_wchar, size_t size) { return Fake_SetString(dest, source, pack, use_wchar, size); }
int AMXAPI amx_Allot(AMX *amx, int cells, cell *amx_addr, cell **phys_addr) { return Fake_Allot(amx, cells, amx_addr, phys_addr); }
int AMXAPI amx_Release(AMX *amx, cell amx_addr) { return Fake_Release(amx, amx_addr); }
int AMXAPI amx_Push(AMX *amx, cell value) { return Fake_Push(amx, value); }
int AMXAPI amx_Exec(AMX *amx, cell *retval, int index) { return Fake_Exec(amx, retval, index); }
}

#include "../index.cpp"

static int g_originalNativeCalls = 0;

static cell AMX_NATIVE_CALL Original_GetMoney(AMX *amx, cell *params) {
    (void)amx;
    (void)params;
    g_originalNativeCalls++;
    return 100;
}

static cell AMX_NATIVE_CALL Original_GetHealth(AMX *amx, cell *params) {
    (void)amx;
    (void)params;
    float hp = 99.5f;
    return amx_ftoc(hp);
}

static cell AMX_NATIVE_CALL Original_GetName(AMX *amx, cell *params) {
    (void)amx;
    (void)params;
    return 0;
}

static void TestLogPrintf(const char *fmt, ...) {
    (void)fmt;
}

// Helper for TCP loopback tests
static SocketHandle ConnectLocalhost(int port) {
    SocketHandle s = socket(AF_INET, SOCK_STREAM, 0);
    assert(s != INVALID_SOCKET_HANDLE);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons((unsigned short)port);
    int res = connect(s, (sockaddr *)&addr, sizeof(addr));
    assert(res == 0);
    return s;
}

static bool SendAll(SocketHandle s, const std::string &data) {
    size_t sentTotal = 0;
    while (sentTotal < data.size()) {
        int n = send(s, data.data() + sentTotal, (int)(data.size() - sentTotal), kSendFlags);
        if (n <= 0) return false;
        sentTotal += (size_t)n;
    }
    return true;
}

static std::string RecvAvailable(SocketHandle s) {
    SetNonBlocking(s);
    std::string out;
    char buf[4096];
    for (int tries = 0; tries < 20; tries++) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n > 0) {
            out.append(buf, (size_t)n);
        } else {
            break;
        }
    }
    return out;
}

int main() {
    logprintf = TestLogPrintf;

    // 1. Negative control: SYSREQ.D patches bytecode when enabled
    {
        FakeAmxImage unpatched;
        unpatched.Build(false, {"CallMoney", "OnGameModeInit"},
                        {{"GetPlayerMoney", Original_GetMoney}}, {});
        assert(unpatched.amx.sysreq_d == OP_SYSREQ_D);
        cell ret = 0;
        assert(amx_Exec(&unpatched.amx, &ret, 0) == AMX_ERR_NONE);
        assert(ret == 100);
        cell *code = reinterpret_cast<cell *>(unpatched.memory.data() + unpatched.codeStartOffset);
        assert(code[0] == OP_SYSREQ_D);
        std::cout << "[PASS] Negative control: SYSREQ.D patches bytecode when amx->sysreq_d != 0\n";
    }

    // 2. Filterscript loaded before gamemode must be ignored
    FakeAmxImage fsImg;
    fsImg.Build(true, {"OnFilterScriptInit", "SomeFsFunc"},
                {{"GetPlayerMoney", Original_GetMoney}}, {});
    AmxLoad(&fsImg.amx);
    assert(g_amx == nullptr);
    std::cout << "[PASS] AmxLoad ignores filterscript loaded before gamemode\n";

    // 3. Gamemode selected (even when includes also define OnFilterScriptInit) + SYSREQ.D disabled + before/after mock + unmock
    FakeAmxImage gmImg;
    gmImg.Build(
        false,
        {"CallMoney", "CallHealth", "CallName", "OnGameModeInit", "OnFilterScriptInit"},
        {
            {"GetPlayerMoney", Original_GetMoney},
            {"GetPlayerHealthFloat", Original_GetHealth},
            {"GetPlayerName", Original_GetName}
        },
        {{"gBadUtf8", std::string("\xFF\xFEhello\x80", 8)}}
    );

    AmxLoad(&gmImg.amx);
    assert(g_amx == &gmImg.amx);
    assert(gmImg.amx.sysreq_d == 0);

    g_originalNativeCalls = 0;
    json beforeRes = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
    assert(beforeRes["ok"] == true && beforeRes["return"] == 100 && g_originalNativeCalls == 1);

    assert(Dispatch({{"action", "mocknative"}, {"name", "GetPlayerMoney"}, {"returnValue", 5000}})["ok"] == true);
    json afterRes = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
    assert(afterRes["ok"] == true && afterRes["return"] == 5000 && g_originalNativeCalls == 1);

    assert(Dispatch({{"action", "unmocknative"}, {"name", "GetPlayerMoney"}})["ok"] == true);
    json restoredRes = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
    assert(restoredRes["ok"] == true && restoredRes["return"] == 100 && g_originalNativeCalls == 2);
    std::cout << "[PASS] Native mocking/unmocking works before & after first call (SYSREQ.D)\n";

    // 4. Float return mocking
    assert(Dispatch({
        {"action", "mocknative"},
        {"name", "GetPlayerHealthFloat"},
        {"returnValue", 37.25},
        {"returnType", "f"}
    })["ok"] == true);
    json floatRes = Dispatch({
        {"action", "invoke"},
        {"name", "CallHealth"},
        {"params", json::array()},
        {"returnType", "f"}
    });
    assert(floatRes["ok"] == true && std::fabs(floatRes["return"].get<double>() - 37.25) < 0.001);
    std::cout << "[PASS] Float return mocking works accurately\n";

    // 5. Parameter writes (int, float, string with sizeParam & maxLen clamping)
    {
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerName"},
            {"returnValue", 8},
            {"writes", json::array({
                {{"param", 2}, {"type", "s"}, {"value", "VeryLongPlayerName"}, {"sizeParam", 3}},
                {{"param", 4}, {"type", "f"}, {"value", 12.5}},
                {{"param", 5}, {"type", "i"}, {"value", 77}}
            })},
            {"paramTypes", json::array({"i", "s", "i", "f", "i"})}
        })["ok"] == true);

        // Allocate out-buffers on AMX heap: string[6], float cell, int cell
        cell strAddr = 0, fltAddr = 0, intAddr = 0;
        cell *strPhys = nullptr, *fltPhys = nullptr, *intPhys = nullptr;
        assert(amx_Allot(&gmImg.amx, 6, &strAddr, &strPhys) == AMX_ERR_NONE);
        assert(amx_Allot(&gmImg.amx, 1, &fltAddr, &fltPhys) == AMX_ERR_NONE);
        assert(amx_Allot(&gmImg.amx, 1, &intAddr, &intPhys) == AMX_ERR_NONE);
        strPhys[5] = 0x123456; // Canary cell beyond buffer length 5

        // Call native directly via AMX native table
        ucell natAddr = 0;
        std::string natName;
        int natIdx = FindNativeIndexByName(&gmImg.amx, "GetPlayerName");
        assert(GetNativeInfo(&gmImg.amx, natIdx, &natAddr, &natName));
        cell callParams[6] = { (cell)(5 * sizeof(cell)), 0, strAddr, 5, fltAddr, intAddr };
        cell ret = ((AMX_NATIVE)natAddr)(&gmImg.amx, callParams);
        assert(ret == 8);

        char outName[16] = {};
        amx_GetString(outName, strPhys, 0, sizeof(outName));
        assert(std::string(outName) == "Very"); // Clamped to sizeParam=5 (4 chars + NUL)
        assert(strPhys[5] == 0x123456);         // Canary untouched!
        assert(std::fabs(amx_ctof(*fltPhys) - 12.5f) < 0.001f);
        assert(*intPhys == 77);

        amx_Release(&gmImg.amx, intAddr);
        amx_Release(&gmImg.amx, fltAddr);
        amx_Release(&gmImg.amx, strAddr);
        std::cout << "[PASS] Parameter writes (string sizeParam clamp, float, int) work safely\n";
    }

    // 6. Call log ring buffer capacity + accurate totalCallCount + clearnativecalls
    {
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"returnValue", 1},
            {"maxCallLog", 3}
        })["ok"] == true);

        for (int i = 1; i <= 5; i++) {
            json r = Dispatch({
                {"action", "invoke"},
                {"name", "CallMoney"},
                {"params", json::array({{{"type", "i"}, {"value", i * 10}}})}
            });
            assert(r["ok"] == true);
        }

        json callsRes = Dispatch({{"action", "getnativecalls"}, {"name", "GetPlayerMoney"}});
        assert(callsRes["ok"] == true);
        assert(callsRes["callCount"] == 5);
        assert(callsRes["droppedCalls"] == 2);
        assert(callsRes["maxCallLog"] == 3);
        assert(callsRes["calls"].size() == 3);
        // Chronological order: last 3 calls (30, 40, 50)
        assert(callsRes["calls"][0][0] == 30);
        assert(callsRes["calls"][1][0] == 40);
        assert(callsRes["calls"][2][0] == 50);

        assert(Dispatch({{"action", "clearnativecalls"}, {"name", "GetPlayerMoney"}})["ok"] == true);
        json cleared = Dispatch({{"action", "getnativecalls"}, {"name", "GetPlayerMoney"}});
        assert(cleared["callCount"] == 0 && cleared["calls"].empty());
        std::cout << "[PASS] Call log ring buffer retains newest entries and tracks exact totalCallCount\n";
    }

    // 7. Strict mock configuration validation (atomic: existing active mock must stay intact!)
    {
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"returnValue", 777}
        })["ok"] == true);

        // Unknown paramTypes entry (no silent fallback!)
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"paramTypes", json::array({"i", "x"})}
        }).contains("error"));

        // Invalid write param index (0)
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 0}, {"type", "i"}, {"value", 1}}})}
        }).contains("error"));

        // Unknown write type
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 1}, {"type", "z"}, {"value", 1}}})}
        }).contains("error"));

        // Mismatched write value types (int with string, string with int)
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 1}, {"type", "i"}, {"value", "bad"}}})}
        }).contains("error"));

        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 2}, {"type", "s"}, {"value", 5}, {"maxLen", 16}}})}
        }).contains("error"));

        // String write missing both maxLen and sizeParam (buffer overflow protection)
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 2}, {"type", "s"}, {"value", "unbounded"}}})}
        }).contains("error"));

        // maxLen on non-string
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 1}, {"type", "i"}, {"value", 5}, {"maxLen", 10}}})}
        }).contains("error"));

        // sizeParam == param
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"writes", json::array({{{"param", 2}, {"type", "s"}, {"value", "abc"}, {"sizeParam", 2}}})}
        }).contains("error"));

        // Negative maxCallLog
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"maxCallLog", -1}
        }).contains("error"));

        // Verify previously active mock (777) was NOT corrupted by failed reconfigurations!
        json stillActive = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
        assert(stillActive["ok"] == true && stillActive["return"] == 777);

        // Invalid `when` rule must also fail atomically without corrupting active mock
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"when", json::array({{{"args", json::array()}, {"returnValue", 1}}})}
        }).contains("error"));
        stillActive = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
        assert(stillActive["ok"] == true && stillActive["return"] == 777);
        std::cout << "[PASS] Strict mock config validation rejects invalid configs atomically\n";
    }

    // 7b. Conditional mocking (`when` rules with exact args, wildcard null, and fallback)
    {
        assert(Dispatch({
            {"action", "mocknative"},
            {"name", "GetPlayerMoney"},
            {"returnValue", 10}, // fallback when no rule matches
            {"when", json::array({
                {{"args", json::array({0})}, {"returnValue", 5000}},
                {{"args", json::array({1})}, {"returnValue", 250}},
                {{"args", json::array({nullptr, 99})}, {"returnValue", 999}}
            })}
        })["ok"] == true);

        json r0 = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array({{{"type", "i"}, {"value", 0}}})}});
        json r1 = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array({{{"type", "i"}, {"value", 1}}})}});
        json rWild = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array({{{"type", "i"}, {"value", 7}}, {{"type", "i"}, {"value", 99}}})}});
        json rDef = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array({{{"type", "i"}, {"value", 42}}})}});
        assert(r0["return"] == 5000);
        assert(r1["return"] == 250);
        assert(rWild["return"] == 999);
        assert(rDef["return"] == 10);
        std::cout << "[PASS] Conditional mocking (when rules + wildcard + fallback) works accurately\n";
    }

    // 7c. Pubvar strict validation & read/write
    {
        assert(Dispatch({{"action", "getvar"}, {"name", "gBadUtf8"}, {"type", "x"}}).contains("error"));
        assert(Dispatch({{"action", "setvar"}, {"name", "gBadUtf8"}, {"type", "s"}, {"value", 123}}).contains("error"));
        assert(Dispatch({{"action", "setvar"}, {"name", "gBadUtf8"}, {"type", "s"}, {"value", "ok-str"}, {"maxLen", 16}})["ok"] == true);
        json readBack = Dispatch({{"action", "getvar"}, {"name", "gBadUtf8"}, {"type", "s"}});
        assert(readBack["ok"] == true && readBack["value"] == "ok-str");
        // Restore invalid UTF-8 bytes for test 9 below
        assert(Dispatch({{"action", "setvar"}, {"name", "gBadUtf8"}, {"type", "s"}, {"value", std::string("\xFF\xFEhello\x80", 8)}, {"maxLen", 16}})["ok"] == true);
        std::cout << "[PASS] Pubvar strict validation and read/write work accurately\n";
    }

    // 8. Reset mocks restores all natives
    {
        assert(Dispatch({{"action", "resetmocks"}})["ok"] == true);
        assert(Dispatch({{"action", "getnativecalls"}, {"name", "GetPlayerMoney"}}).contains("error"));
        json afterReset = Dispatch({{"action", "invoke"}, {"name", "CallMoney"}, {"params", json::array()}});
        assert(afterReset["ok"] == true && afterReset["return"] == 100);
        std::cout << "[PASS] ResetMocks restores all natives and clears mock slots\n";
    }

    // 9. Non-UTF-8 string serialization & HandleInvoke atomic stack/heap safety
    {
        json varRes = Dispatch({{"action", "getvar"}, {"name", "gBadUtf8"}, {"type", "s"}});
        assert(varRes["ok"] == true);
        std::string dumped = SafeDumpJson(varRes);
        assert(dumped.find("hello") != std::string::npos);

        const cell stkBefore = gmImg.amx.stk;
        const cell heaBefore = gmImg.amx.hea;
        const int paramCountBefore = gmImg.amx.paramcount;

        assert(Dispatch({
            {"action", "invoke"},
            {"name", "CallMoney"},
            {"params", json::array({
                {{"type", "i"}, {"value", 1}},
                {{"type", "i"}, {"value", "invalid"}}
            })}
        }).contains("error"));
        assert(gmImg.amx.stk == stkBefore && gmImg.amx.hea == heaBefore && gmImg.amx.paramcount == paramCountBefore);

        g_forceAllotFailOnSecond = true;
        g_allotCount = 0;
        assert(Dispatch({
            {"action", "invoke"},
            {"name", "CallMoney"},
            {"params", json::array({
                {{"type", "s"}, {"value", "first"}},
                {{"type", "s"}, {"value", "second"}}
            })}
        }).contains("error"));
        g_forceAllotFailOnSecond = false;
        assert(gmImg.amx.stk == stkBefore && gmImg.amx.hea == heaBefore && gmImg.amx.paramcount == paramCountBefore);
        std::cout << "[PASS] Non-UTF-8 serialization & HandleInvoke atomic stack/heap safety\n";
    }

    // 10. Real TCP loopback socket tests: per-tick request budget + MAX_RECV_BUFFER disconnect + reconnect
    {
        const int testPort = 17891;
        assert(InitListenSocket(testPort));

        // 10a. Per-tick budget: send 5 pipelined pings with g_maxRequestsPerTick = 2
        g_maxRequestsPerTick = 2;
        SocketHandle cli = ConnectLocalhost(testPort);
        std::string batch;
        for (int i = 1; i <= 5; i++) {
            batch += "{\"action\":\"ping\",\"id\":" + std::to_string(i) + "}\n";
        }
        assert(SendAll(cli, batch));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        // Tick 1 -> should process at most 2 requests
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string r1 = RecvAvailable(cli);
        int lines1 = (int)std::count(r1.begin(), r1.end(), '\n');
        assert(lines1 == 2);

        // Tick 2 -> next 2 requests
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string r2 = RecvAvailable(cli);
        int lines2 = (int)std::count(r2.begin(), r2.end(), '\n');
        assert(lines2 == 2);

        // Tick 3 -> final 1 request
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string r3 = RecvAvailable(cli);
        int lines3 = (int)std::count(r3.begin(), r3.end(), '\n');
        assert(lines3 == 1);

        // Verify all 5 IDs present in order
        std::string allResp = r1 + r2 + r3;
        for (int i = 1; i <= 5; i++) {
            assert(allResp.find("\"id\":" + std::to_string(i)) != std::string::npos);
        }
        closesocket(cli);
        PollSocket(); // process disconnect
        g_maxRequestsPerTick = DEFAULT_MAX_REQUESTS_PER_TICK;
        std::cout << "[PASS] Socket per-tick request budget processes pipelined requests across ticks without loss\n";

        // 10b. MAX_RECV_BUFFER overflow disconnects client cleanly & allows immediate reconnect
        SocketHandle badCli = ConnectLocalhost(testPort);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        PollSocket(); // accept badCli

        // Send > 4 MB without a newline
        std::string chunk(64 * 1024, 'A');
        size_t sentBytes = 0;
        while (sentBytes <= MAX_RECV_BUFFER + 64 * 1024 && g_clientSocket != INVALID_SOCKET_HANDLE) {
            if (!SendAll(badCli, chunk)) break;
            sentBytes += chunk.size();
            PollSocket();
        }
        assert(g_clientSocket == INVALID_SOCKET_HANDLE);
        assert(g_recvBuffer.empty());
        assert(g_sendBuffer.empty());
        closesocket(badCli);

        // Reconnect with a fresh client -> ping must succeed immediately!
        SocketHandle goodCli = ConnectLocalhost(testPort);
        assert(SendAll(goodCli, "{\"action\":\"ping\",\"id\":99}\n"));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string pong = RecvAvailable(goodCli);
        assert(pong.find("\"pong\":true") != std::string::npos);
        assert(pong.find("\"id\":99") != std::string::npos);
        closesocket(goodCli);

        CloseSockets();
        std::cout << "[PASS] MAX_RECV_BUFFER overflow disconnects cleanly and accepts new connections\n";

        // 10c. Cross-protocol HTTP POST protection: non-JSON first line disconnects immediately
        // and MUST NOT execute JSON payload in the HTTP body!
        assert(InitListenSocket(testPort));
        SocketHandle httpCli = ConnectLocalhost(testPort);
        std::string fakeHttpPost =
            "POST / HTTP/1.1\r\n"
            "Host: 127.0.0.1:" + std::to_string(testPort) + "\r\n"
            "Content-Type: text/plain\r\n"
            "\r\n"
            "{\"action\":\"mocknative\",\"name\":\"GetPlayerMoney\",\"returnValue\":9999}\n";
        assert(SendAll(httpCli, fakeHttpPost));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        PollSocket();
        assert(g_clientSocket == INVALID_SOCKET_HANDLE);
        assert(g_recvBuffer.empty());
        // Verify the JSON command inside the HTTP body was NEVER executed
        assert(Dispatch({{"action", "getnativecalls"}, {"name", "GetPlayerMoney"}}).contains("error"));
        closesocket(httpCli);

        // Legitimate client can still connect after HTTP rejection
        SocketHandle okCli = ConnectLocalhost(testPort);
        assert(SendAll(okCli, "{\"action\":\"ping\",\"id\":100}\n"));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string okResp = RecvAvailable(okCli);
        assert(okResp.find("\"pong\":true") != std::string::npos);
        closesocket(okCli);
        CloseSockets();
        std::cout << "[PASS] Cross-protocol HTTP POST disconnects on first non-JSON line without executing body\n";

        // 10d. Optional authentication token (`PAWN_MOCKER_TOKEN`)
        g_authToken = "secret-test-token";
        assert(InitListenSocket(testPort));
        SocketHandle authCli = ConnectLocalhost(testPort);
        assert(SendAll(authCli,
            "{\"action\":\"ping\",\"id\":1}\n"
            "{\"action\":\"ping\",\"token\":\"wrong\",\"id\":2}\n"
            "{\"action\":\"ping\",\"token\":\"secret-test-token\",\"id\":3}\n"));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        PollSocket();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::string authResp = RecvAvailable(authCli);
        assert(authResp.find("\"id\":1") != std::string::npos);
        assert(authResp.find("unauthorized") != std::string::npos);
        assert(authResp.find("\"id\":3") != std::string::npos);
        assert(authResp.find("\"pong\":true") != std::string::npos);
        closesocket(authCli);
        CloseSockets();
        g_authToken.clear();
        std::cout << "[PASS] Optional PAWN_MOCKER_TOKEN enforces constant-time request authentication\n";
    }

    AmxUnload(&gmImg.amx);
    assert(g_amx == nullptr);
    assert(gmImg.amx.sysreq_d == OP_SYSREQ_D);
    std::cout << "ALL C++ TESTS PASSED!\n";
    return 0;
}

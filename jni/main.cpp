#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <stdio.h>

MYMODCFG(local.jackqte, JackQTE, 1.0, user)

#define QTE_TARGET_HITS  5
#define QTE_DURATION_MS  3200
#define BYPASS_MS        4000

struct CVector { float x, y, z; };
typedef uint8_t (*Bool1_t)(void*);
typedef void*   (*GetPad_t)(int);
typedef int     (*GetRef_t)(void*);
typedef void*   (*GetEnt_t)(int);
typedef void    (*Help_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef void*   (*TaskNew_t)(unsigned);
typedef void*   (*EnterDrv_t)(void*, void*);
typedef void*   (*Wander_t)(void*, void*, int, float);
typedef void*   (*Flee_t)(void*, void*, bool, float, int, int, float);
typedef void    (*SetTask_t)(void*, void*, int, bool);
typedef void*   (*OutC_t)(void*, void*, int, bool);
typedef uint8_t (*TaskProc_t)(void*, void*);
typedef void*   (*TaskDtor_t)(void*);

static Bool1_t IsAlive, GetMeleeAtk;
static GetPad_t GetPad;
static GetRef_t GetPedRef, GetVehRef;
static GetEnt_t GetPedH, GetVehH;
static Help_t SetHelp;
static TaskNew_t TaskNew;
static EnterDrv_t EnterDrvC;
static Wander_t WanderC;
static Flee_t FleeC;
static SetTask_t SetTask;
static OutC_t OutC; static TaskProc_t OutP; static TaskDtor_t OutD;
static uint32_t* g_timeMs = nullptr;

static void* g_lastPlayer = nullptr;
static uint32_t g_prevT = 0;

static bool g_qte = false, g_wasAtk = false;
static int g_qteVehRef = 0, g_qteDrvRef = 0, g_qteHits = 0;
static uint32_t g_qteEndMs = 0, g_bypassUntil = 0, g_blockVehUntil = 0;
static int g_bypassVehRef = 0, g_blockVehRef = 0;

static void Say(const char* txt) {
    if(!SetHelp || !txt) return;
    uint16_t w[96]; int i = 0;
    for(; txt[i] && i < 95; ++i) w[i] = (uint16_t)(uint8_t)txt[i];
    w[i] = 0; SetHelp("JQTE", w, true, false, false, 2600);
}
static void GetPos(void* e, CVector* o) {
    uint8_t* m = *(uint8_t**)((uint8_t*)e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)((uint8_t*)e + 4);
    o->x = p[0]; o->y = p[1]; o->z = p[2];
}
static inline void* Drv(uint8_t* v) { return *(void**)(v + 0x464); }
static inline uint8_t* Intel(void* p) { return *(uint8_t**)((uint8_t*)p + 0x440); }
static void GivePrimary(void* p, void* t) {
    uint8_t* in = Intel(p);
    if(in) SetTask(in + 4, t, 3, false);
}
static void WarpOut(void* p, void* v) {
    alignas(8) uint8_t b[0x80];
    OutC(b, v, 0, false); OutP(b, p); OutD(b);
}

static void StartQTE(void* ped, uint8_t* v, void* drv, uint32_t now) {
    g_qte = true;
    g_qteVehRef = GetVehRef(v);
    g_qteDrvRef = GetPedRef(drv);
    g_qteHits = 0;
    g_qteEndMs = now + QTE_DURATION_MS;
    g_wasAtk = true;
    GivePrimary(ped, nullptr); // libera CJ ao lado da porta para mostrar o botao de soco
    Say("ROUBO! Aperte SOCO rapido (0/5)!");
}

DECL_HOOK(void*, EnterCar_CreateFirstSubTask, void* self, void* ped)
{
    if(g_lastPlayer && ped == g_lastPlayer) {
        uint8_t* v = *(uint8_t**)((uint8_t*)self + 0x0C);
        if(v) {
            int vRef = GetVehRef(v);
            uint32_t now = *g_timeMs;
            if(vRef == g_blockVehRef && now < g_blockVehUntil) return nullptr;
            if(!g_qte && !(vRef == g_bypassVehRef && now < g_bypassUntil)) {
                void* d = Drv(v);
                if(d && d != ped && IsAlive(d)) {
                    StartQTE(ped, v, d, now);
                    return nullptr;
                }
            }
        }
    }
    return EnterCar_CreateFirstSubTask(self, ped);
}

DECL_HOOKv(DragPedOut_StartAnim, void* self, const void* ped)
{
    if(g_lastPlayer && ped == g_lastPlayer && !g_qte) {
        uint8_t* v = *(uint8_t**)((uint8_t*)self + 0x0C);
        if(v) {
            int vRef = GetVehRef(v);
            uint32_t now = *g_timeMs;
            if(!(vRef == g_bypassVehRef && now < g_bypassUntil)) {
                void* d = Drv(v);
                if(d && d != ped && IsAlive(d)) {
                    StartQTE((void*)ped, v, d, now);
                    return;
                }
            }
        }
    }
    DragPedOut_StartAnim(self, ped);
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);
    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_prevT) {
        g_lastPlayer = self; g_prevT = now; g_qte = false;
        return;
    }
    g_prevT = now;

    if(!g_qte) return;

    uint8_t* v = (uint8_t*)GetVehH(g_qteVehRef);
    uint8_t* d = (uint8_t*)GetPedH(g_qteDrvRef);
    if(!v || !d || !IsAlive(d)) { g_qte = false; return; }

    // Mantem carro segurado durante o QTE para o jogador conseguir apertar soco
    float* vVel = (float*)(v + 0x44);
    vVel[0] *= 0.25f; vVel[1] *= 0.25f;

    void* pad = GetPad(0);
    bool atk = pad && GetMeleeAtk(pad);
    if(atk && !g_wasAtk) {
        ++g_qteHits;
        char msg[64];
        snprintf(msg, sizeof(msg), "ROUBO! Aperte SOCO rapido (%d/%d)!", g_qteHits, QTE_TARGET_HITS);
        Say(msg);
    }
    g_wasAtk = atk;

    if(g_qteHits >= QTE_TARGET_HITS) {
        // Sucesso: tira o motorista, faz ele fugir e CJ assume o carro
        g_qte = false;
        g_bypassVehRef = g_qteVehRef; g_bypassUntil = now + BYPASS_MS;
        WarpOut(d, v);
        void* ft = TaskNew(0x80);
        if(ft) { FleeC(ft, self, true, 60.0f, 12000, 0, 0.0f); GivePrimary(d, ft); }
        void* et = TaskNew(0x80);
        if(et) { EnterDrvC(et, v); GivePrimary(self, et); }
        Say("Sucesso! Voce tirou o motorista!");
        return;
    }

    if(now >= g_qteEndMs) {
        // Falha: motorista chuta CJ para tras e foge com o carro
        g_qte = false;
        g_blockVehRef = g_qteVehRef; g_blockVehUntil = now + 3500;

        CVector pPos, vPos; GetPos(self, &pPos); GetPos(v, &vPos);
        float dx = pPos.x - vPos.x, dy = pPos.y - vPos.y;
        float len = (dx*dx + dy*dy > 0.01f) ? __builtin_sqrtf(dx*dx + dy*dy) : 1.0f;
        float* pVel = (float*)((uint8_t*)self + 0x44);
        pVel[0] += (dx / len) * 0.24f;
        pVel[1] += (dy / len) * 0.24f;
        pVel[2] += 0.09f;

        void* wt = TaskNew(0x80);
        if(wt) { WanderC(wt, v, 2, 36.0f); GivePrimary(d, wt); }
        Say("Falhou! O motorista te chutou e fugiu!");
    }
}

#define SYM(v, t, n) if(!(v = (t)aml->GetSym(h, n))) return
extern "C" void OnModLoad()
{
    void* h = aml->GetLibHandle("libGTASA.so"); if(!h) return;
    SYM(IsAlive, Bool1_t, "_ZNK4CPed7IsAliveEv");
    SYM(GetPad, GetPad_t, "_ZN4CPad6GetPadEi");
    SYM(GetMeleeAtk, Bool1_t, "_ZN4CPad14GetMeleeAttackEv");
    SYM(GetPedRef, GetRef_t, "_ZN6CPools9GetPedRefEP4CPed");
    SYM(GetVehRef, GetRef_t, "_ZN6CPools13GetVehicleRefEP8CVehicle");
    SYM(GetPedH, GetEnt_t, "_ZN6CPools6GetPedEi");
    SYM(GetVehH, GetEnt_t, "_ZN6CPools10GetVehicleEi");
    SYM(SetHelp, Help_t, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SYM(TaskNew, TaskNew_t, "_ZN5CTasknwEj");
    SYM(EnterDrvC, EnterDrv_t, "_ZN28CTaskComplexEnterCarAsDriverC1EP8CVehicle");
    SYM(WanderC, Wander_t, "_ZN26CTaskComplexCarDriveWanderC1EP8CVehicleif");
    SYM(FleeC, Flee_t, "_ZN27CTaskComplexSmartFleeEntityC1EP7CEntitybfiif");
    SYM(SetTask, SetTask_t, "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(OutC, OutC_t, "_ZN23CTaskSimpleCarSetPedOutC1EP8CVehicleib");
    SYM(OutP, TaskProc_t, "_ZN23CTaskSimpleCarSetPedOut10ProcessPedEP4CPed");
    SYM(OutD, TaskDtor_t, "_ZN23CTaskSimpleCarSetPedOutD1Ev");
    SYM(g_timeMs, uint32_t*, "_ZN6CTimer22m_snTimeInMillisecondsE");

    HOOKSYM(EnterCar_CreateFirstSubTask, h, "_ZN20CTaskComplexEnterCar18CreateFirstSubTaskEP4CPed");
    HOOKSYM(DragPedOut_StartAnim, h, "_ZN28CTaskSimpleCarSlowDragPedOut9StartAnimEPK4CPed");
    HOOKSYM(PlayerPed_ProcessControl, h, "_ZN10CPlayerPed14ProcessControlEv");
}

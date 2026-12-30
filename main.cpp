#include <mod/amlmod.h>
#include <mod/logger.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <math.h>

MYMOD(com.user.treefall, TreeFall, 0.2, User)
NEEDGAME(com.rockstargames.gtasa)

#define DIR "/storage/emulated/0/Android_unprotected/data/com.rockstargames.gtasa/mods/"
static void Log(const char* fmt, ...)
{
    FILE* f = fopen(DIR "TreeFall.log", "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f); fclose(f);
}

struct Config { float peluru, kecepatan, idMin, idMax, serpihan; };
static Config cfg = { 6, 12, 615, 792, 12 };
static void LoadConfig()
{
    struct { const char* key; float* v; } keys[] = {
        { "peluru_sampai_tumbang", &cfg.peluru }, { "kecepatan_tabrak", &cfg.kecepatan },
        { "id_pohon_min", &cfg.idMin }, { "id_pohon_max", &cfg.idMax }, { "serpihan", &cfg.serpihan } };
    FILE* f = fopen(DIR "TreeFall.ini", "r");
    if (!f)
    {
        f = fopen(DIR "TreeFall.ini", "w");
        if (!f) return;
        for (auto& k : keys) fprintf(f, "%s=%.0f\n", k.key, *k.v);
        fclose(f);
        return;
    }
    char line[96], key[48]; float val;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, " %47[a-z_] = %f", key, &val) == 2 && val >= 0 && val < 20000)
            for (auto& k : keys) if (!strcmp(key, k.key)) *k.v = val;
    fclose(f);
}

struct V3 { float x, y, z; };
struct Matrix { V3 right; uint32_t flags; V3 up; uint32_t p1; V3 at; uint32_t p2; V3 pos; uint32_t p3; };

static void (*UpdateFrame)(void*);
static void (*AddWood)(void*, V3&, V3&, int, float);
static bool (*LineOfSight)(const V3&, const V3&, void*, void**, bool, bool, bool, bool, bool, bool, bool, bool);
static void* (*FindPlayerVehicle)(int, bool);
static void* fx;

struct Tree { void* ent; int model, hits; float angle, speed; bool falling; V3 dir; Matrix base; void* frame; float ground; };
static Tree trees[24];
static int nextTree;

static int ModelOf(void* e) { return *(uint16_t*)((uintptr_t)e + 0x26); }
static void* FrameOf(void* e)
{
    uintptr_t obj = *(uintptr_t*)((uintptr_t)e + 0x18);
    return obj ? *(void**)(obj + 4) : nullptr;
}
static bool IsTree(void* e)
{
    if (!e) return false;
    int m = ModelOf(e);
    return m >= (int)cfg.idMin && m <= (int)cfg.idMax && FrameOf(e);
}

static Tree* Get(void* e)
{
    for (Tree& t : trees) if (t.ent == e && t.model == ModelOf(e)) return &t;
    Tree& t = trees[nextTree];
    nextTree = (nextTree + 1) % 24;
    t = {};
    t.ent = e; t.model = ModelOf(e); t.frame = FrameOf(e);
    t.base = *(Matrix*)((uintptr_t)t.frame + 0x10);
    return &t;
}

static void Chips(V3 pos, V3 dir, int count)
{
    if (AddWood && fx && count > 0) AddWood(fx, pos, dir, count, 1.0f);
}

static void Fall(Tree* t, float dx, float dy, float startSpeed = 0.35f)
{
    if (t->falling) return;
    float len = sqrtf(dx * dx + dy * dy);
    t->dir = len > 0.01f ? V3{ dx / len, dy / len, 0 } : V3{ 1, 0, 0 };
    t->falling = true;
    t->speed = startSpeed;
    *(uint32_t*)((uintptr_t)t->ent + 0x1C) &= ~1u; // matikan tabrakan (bUsesCollision)
    // cari tanah di pangkal pohon (tabrakan pohon sudah mati, jadi sinar menembusnya)
    V3 top = t->base.pos, bottom = t->base.pos;
    top.z += 1.0f; bottom.z -= 20.0f;
    alignas(8) unsigned char col[128] = {};
    void* hit = nullptr;
    t->ground = LineOfSight(top, bottom, col, &hit, true, false, false, false, false, false, false, false)
              ? ((V3*)col)->z : t->base.pos.z - 2.0f;
    V3 p = t->base.pos; p.z = t->ground + 1.0f;
    Chips(p, t->dir, (int)cfg.serpihan * 3);
    Log("TUMBANG model=%d pusat=%.2f tanah=%.2f", t->model, t->base.pos.z, t->ground);
}

// Putar vektor ke arah jatuh
static V3 Tilt(V3 v, V3 d, float a)
{
    float along = v.x * d.x + v.y * d.y, c = cosf(a), s = sinf(a);
    float na = along * c + v.z * s, nz = v.z * c - along * s;
    return { v.x + d.x * (na - along), v.y + d.y * (na - along), nz };
}

static double lastTime;
static V3 lastCar;
static void* lastVehicle;

static void Update()
{
    timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    double now = ts.tv_sec + ts.tv_nsec * 1e-9;
    float dt = (float)(now - lastTime);
    lastTime = now;
    if (dt <= 0 || dt > 0.25f) { lastVehicle = nullptr; return; }

    for (Tree& t : trees)
    {
        if (!t.ent || !t.falling) continue;
        if (FrameOf(t.ent) != t.frame || ModelOf(t.ent) != t.model) { t.ent = nullptr; continue; } // sudah dimuat ulang
        t.speed += 2.5f * sinf(t.angle + 0.1f) * dt; // gravitasi: makin miring makin cepat
        t.angle += t.speed * dt;
        if (t.angle > 1.5f)
        {
            t.angle = 1.5f;
            t.speed = t.speed > 0.4f ? -t.speed * 0.25f : 0; // memantul kecil
        }
        Matrix* m = (Matrix*)((uintptr_t)t.frame + 0x10);
        m->right = Tilt(t.base.right, t.dir, t.angle);
        m->up = Tilt(t.base.up, t.dir, t.angle);
        m->at = Tilt(t.base.at, t.dir, t.angle);
        V3 arm = { 0, 0, t.base.pos.z - t.ground }; // dari pangkal ke pusat model
        V3 r = Tilt(arm, t.dir, t.angle);
        m->pos = { t.base.pos.x + r.x, t.base.pos.y + r.y, t.ground + r.z };
        m->flags = 0;
        UpdateFrame(t.frame);
    }

    // mobil pemain menabrak pohon
    void* car = FindPlayerVehicle(-1, false);
    if (!car) { lastVehicle = nullptr; return; }
    Matrix* cm = *(Matrix**)((uintptr_t)car + 0x14);
    if (!cm) return;
    V3 p = cm->pos;
    if (car == lastVehicle)
    {
        float vx = (p.x - lastCar.x) / dt, vy = (p.y - lastCar.y) / dt, v = sqrtf(vx * vx + vy * vy);
        if (v >= cfg.kecepatan && v < 90)
        {
            float nx = vx / v, ny = vy / v, ahead = 2.0f + v * 0.03f;
            for (int i = -1; i <= 1; ++i) // tiga sinar: kiri, tengah, kanan
            {
                V3 a = { p.x - ny * i * 0.9f, p.y + nx * i * 0.9f, p.z };
                V3 b = { a.x + nx * ahead, a.y + ny * ahead, a.z };
                alignas(8) unsigned char col[128] = {};
                void* hit = nullptr;
                if (LineOfSight(a, b, col, &hit, true, false, false, true, true, false, false, false) && IsTree(hit))
                    Fall(Get(hit), nx, ny, 1.0f + v * 0.08f);
            }
        }
    }
    lastVehicle = car;
    lastCar = p;
}

DECL_HOOKv(GameProcess)
{
    GameProcess();
    Update();
}

DECL_HOOKv(BulletImpact, void* weapon, void* owner, void* victim, V3* start, V3* end, void* col, int extra)
{
    BulletImpact(weapon, owner, victim, start, end, col, extra);
    if (!victim || !start || !end || !col) return;
    static int logged;
    if (logged < 40) { ++logged; Log("peluru kena model=%d", ModelOf(victim)); }
    if (!IsTree(victim)) return;

    LoadConfig();
    Tree* t = Get(victim);
    V3 hit = *(V3*)col; // titik kena
    V3 back = { start->x - end->x, start->y - end->y, 0.3f };
    float len = sqrtf(back.x * back.x + back.y * back.y) + 0.001f;
    back.x /= len; back.y /= len;
    Chips(hit, back, (int)cfg.serpihan); // kulit kayu terkelupas
    if (++t->hits >= (int)cfg.peluru) Fall(t, -back.x, -back.y);
}

ON_MOD_LOAD()
{
    remove(DIR "TreeFall.log");
    void* game = aml->GetLibHandle("libGTASA.so");
    if (!game) return;
    const char* bullet = "_ZN7CWeapon14DoBulletImpactEP7CEntityS1_P7CVectorS3_P9CColPointi";
    SETSYM_TO(UpdateFrame, game, "_Z20RwFrameUpdateObjectsP7RwFrame");
    SETSYM_TO(AddWood, game, "_ZN4Fx_c7AddWoodER7CVectorS1_if");
    SETSYM_TO(fx, game, "g_fx");
    SETSYM_TO(LineOfSight, game, "_ZN6CWorld18ProcessLineOfSightERK7CVectorS2_R9CColPointRP7CEntitybbbbbbbb");
    SETSYM_TO(FindPlayerVehicle, game, "_Z17FindPlayerVehicleib");
    Log("TreeFall 0.2: frame=%d kayu=%d fx=%d sinar=%d kendaraan=%d peluru=%d", !!UpdateFrame, !!AddWood, !!fx,
        !!LineOfSight, !!FindPlayerVehicle, !!aml->GetSym(game, bullet));
    if (!UpdateFrame || !LineOfSight || !FindPlayerVehicle) return;
    LoadConfig();
    HOOKSYM(BulletImpact, game, bullet);
    HOOKSYM(GameProcess, game, "_ZN5CGame7ProcessEv");
}

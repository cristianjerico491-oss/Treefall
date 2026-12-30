#include <mod/amlmod.h>
#include <mod/logger.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "physics.h"

MYMOD(com.user.treefall, TreeFall, 0.5, User)
NEEDGAME(com.rockstargames.gtasa)

#define DIR "/storage/emulated/0/Android_unprotected/data/com.rockstargames.gtasa/mods/"
static void Log(const char* fmt, ...)
{
    FILE* f = fopen(DIR "TreeFall.log", "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f); fclose(f);
}

struct Config { float peluru, kecepatan, idMin, idMax, serpihan, tinggi, radius, hilang, rem, gergaji; };
static Config cfg = { 6, 8, 615, 792, 12, 7, 0.4f, 0, 50, 8 };
static void LoadConfig()
{
    struct { const char* key; float* v; } keys[] = {
        { "peluru_sampai_tumbang", &cfg.peluru }, { "kecepatan_tabrak", &cfg.kecepatan },
        { "id_pohon_min", &cfg.idMin }, { "id_pohon_max", &cfg.idMax }, { "serpihan", &cfg.serpihan },
        { "tinggi_batang", &cfg.tinggi }, { "radius_batang", &cfg.radius }, { "hilang_setelah_detik", &cfg.hilang },
        { "rem_mobil_persen", &cfg.rem }, { "hit_gergaji_per_detik", &cfg.gergaji } };
    FILE* f = fopen(DIR "TreeFall.ini", "r");
    if (!f)
    {
        f = fopen(DIR "TreeFall.ini", "w");
        if (!f) return;
        for (auto& k : keys) fprintf(f, "%s=%g\n", k.key, *k.v);
        fclose(f);
        return;
    }
    char line[96], key[48]; float val;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, " %47[a-z_] = %f", key, &val) == 2 && val >= 0 && val < 20000)
            for (auto& k : keys) if (!strcmp(key, k.key)) *k.v = val;
    fclose(f);
}

struct Matrix { V3 right; uint32_t flags; V3 up; uint32_t p1; V3 at; uint32_t p2; V3 pos; uint32_t p3; };

static void (*UpdateFrame)(void*);
static void (*AddWood)(void*, V3&, V3&, int, float);
static bool (*LineOfSight)(const V3&, const V3&, void*, void**, bool, bool, bool, bool, bool, bool, bool, bool);
static void* (*FindPlayerVehicle)(int, bool);
static void* fx;
static void* (*GetPad)(int);
static int (*PadAttack)(void*, void*, bool);
static void* (*FindPlayerPed)(int);
static int nextSlot;

struct Tree { void* ent; int model, hits; float angle, speed; bool falling; V3 dir; Matrix base; void* frame; float ground, rest, hp; int slot; V3 from, to; };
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

static bool Ray(V3 a, V3 b, V3* point, void** ent)
{
    alignas(8) unsigned char col[128] = {};
    void* e = nullptr;
    if (!LineOfSight(a, b, col, &e, true, false, false, true, true, false, false, false)) return false;
    if (point) *point = *(V3*)col;
    if (ent) *ent = e;
    return true;
}

static void Fall(Tree* t, float dx, float dy, float speed = 0.3f)
{
    if (t->falling || t->rest < 0) return;
    float len = sqrtf(dx * dx + dy * dy);
    V3 dir = len > 0.01f ? V3{ dx / len, dy / len, 0 } : V3{ 1, 0, 0 };
    t->falling = true;
    t->dir = dir;
    *(uint32_t*)((uintptr_t)t->ent + 0x1C) &= ~1u; // tabrakan game diganti tabrakan dari Jolt

    V3 base = t->base.pos, hit;
    V3 top = base, bottom = base;
    top.z += 1.0f; bottom.z -= 20.0f;
    t->ground = Ray(top, bottom, &hit, nullptr) ? hit.z : base.z - 2.0f;
    base.z = t->ground;

    float ground[GRID * GRID];
    for (int y = 0; y < GRID; ++y)
        for (int x = 0; x < GRID; ++x)
        {
            V3 a = { base.x + (x - GRID / 2) * STEP, base.y + (y - GRID / 2) * STEP, base.z + 4.0f };
            V3 b = { a.x, a.y, base.z - 10.0f };
            ground[y * GRID + x] = Ray(a, b, &hit, nullptr) ? hit.z : base.z;
        }
    float height = cfg.tinggi < 2 ? 2 : cfg.tinggi > 20 ? 20 : cfg.tinggi;
    float radius = cfg.radius < 0.15f ? 0.15f : cfg.radius > 1.5f ? 1.5f : cfg.radius;

    t->slot = nextSlot;
    nextSlot = (nextSlot + 1) % TREES;
    for (Tree& o : trees) // slot lama: biarkan pohonnya diam di posisi terakhir
        if (&o != t && o.falling && o.slot == t->slot) { o.falling = false; o.rest = -1; }
    PhysAdd(t->slot, base, height, radius, ground, dir, speed);
    t->from = base;
    t->to = { base.x, base.y, base.z + height };
    Chips({ base.x, base.y, base.z + 1.0f }, dir, (int)cfg.serpihan * 3);
    Log("TUMBANG model=%d pusat=%.2f tanah=%.2f", t->model, t->base.pos.z, t->ground);
}

// Batang rebah dibuat padat: dorong keluar apa pun yang menembusnya
static bool PushOut(V3& p, float reach)
{
    bool pushed = false;
    for (Tree& t : trees)
    {
        if (!t.ent || (!t.falling && t.rest >= 0)) continue;
        V3 a = t.from, b = t.to;
        float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
        float len2 = x * x + y * y + z * z;
        if (len2 < 1 || z * z > 0.5f * len2) continue; // masih tegak / belum rebah
        float k = ((p.x - a.x) * x + (p.y - a.y) * y) / (x * x + y * y);
        if (k < 0 || k > 1) continue;
        float dx = p.x - (a.x + x * k), dy = p.y - (a.y + y * k), dz = p.z - (a.z + z * k);
        float d = sqrtf(dx * dx + dy * dy), min = cfg.radius + reach;
        if (d >= min || d < 0.01f || fabsf(dz) > 1.6f) continue;
        p.x += dx / d * (min - d);
        p.y += dy / d * (min - d);
        pushed = true;
    }
    return pushed;
}

static void Damage(void* ent, V3 point, V3 away, float amount)
{
    Tree* t = Get(ent);
    if (t->falling || t->rest < 0) return;
    Chips(point, { -away.x, -away.y, 0.3f }, (int)cfg.serpihan);
    t->hp += amount;
    if (t->hp >= cfg.peluru) Fall(t, away.x, away.y);
}

// Kurangi laju mobil. Offset kecepatan dicek dulu: harus cocok dengan laju terukur
static void Brake(void* car, float vx, float vy)
{
    float* move = (float*)((uintptr_t)car + 0x48); // m_vecMoveSpeed, satuan meter per 1/50 detik
    float mx = move[0] * 50, my = move[1] * 50;
    float err = sqrtf((mx - vx) * (mx - vx) + (my - vy) * (my - vy));
    if (!(err < 0.35f * sqrtf(vx * vx + vy * vy)))
    {
        Log("rem batal: laju terbaca %.1f,%.1f terukur %.1f,%.1f", mx, my, vx, vy);
        return;
    }
    float keep = 1.0f - (cfg.rem > 90 ? 90 : cfg.rem) / 100.0f;
    move[0] *= keep;
    move[1] *= keep;
    Log("mobil direm");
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

    PhysStep(dt < 0.05f ? dt : 0.05f);
    for (Tree& t : trees)
    {
        if (!t.ent || !t.falling) continue;
        if (FrameOf(t.ent) != t.frame || ModelOf(t.ent) != t.model) // sudah dimuat ulang
        {
            PhysRemove(t.slot); t.ent = nullptr; continue;
        }
        Matrix* m = (Matrix*)((uintptr_t)t.frame + 0x10);
        m->right = PhysVector(t.slot, t.base.right);
        m->up = PhysVector(t.slot, t.base.up);
        m->at = PhysVector(t.slot, t.base.at);
        m->pos = PhysPoint(t.slot, t.base.pos);
        m->flags = 0;
        UpdateFrame(t.frame);
        V3 foot = { t.base.pos.x, t.base.pos.y, t.ground };
        float h = sqrtf((t.to.x - t.from.x) * (t.to.x - t.from.x) + (t.to.y - t.from.y) * (t.to.y - t.from.y) +
                        (t.to.z - t.from.z) * (t.to.z - t.from.z));
        t.from = PhysPoint(t.slot, foot);
        t.to = PhysPoint(t.slot, { foot.x, foot.y, foot.z + h });
        t.rest += dt;
        if (cfg.hilang > 0 && t.rest >= cfg.hilang)
        {
            Chips(t.from, t.dir, (int)cfg.serpihan * 3);
            *(uint32_t*)((uintptr_t)t.ent + 0x1C) &= ~0x80u;
            PhysRemove(t.slot); t.ent = nullptr;
        }
    }

    // pukulan / chainsaw: tombol serang ditahan dan ada pohon tepat di depan CJ
    void* ped = FindPlayerPed(-1);
    Matrix* pm = ped ? *(Matrix**)((uintptr_t)ped + 0x14) : nullptr;
    if (!pm) return;
    static float sawTimer;
    sawTimer += dt;
    void* pad = GetPad ? GetPad(0) : nullptr;
    if (pad && PadAttack && PadAttack(pad, ped, false) && cfg.gergaji > 0 && sawTimer >= 1.0f / cfg.gergaji)
    {
        sawTimer = 0;
        V3 a = pm->pos, b = { a.x + pm->up.x * 1.8f, a.y + pm->up.y * 1.8f, a.z }, hit;
        void* e = nullptr;
        if (Ray(a, b, &hit, &e) && IsTree(e)) Damage(e, hit, pm->up, 1);
    }
    if (!FindPlayerVehicle(-1, false) && PushOut(pm->pos, 0.35f))
        UpdateFrame(FrameOf(ped));

    // mobil pemain menabrak pohon
    void* car = FindPlayerVehicle(-1, false);
    if (!car) { lastVehicle = nullptr; return; }
    Matrix* cm = *(Matrix**)((uintptr_t)car + 0x14);
    if (!cm) return;
    V3 p = cm->pos;
    if (PushOut(cm->pos, 1.0f))
    {
        float* move = (float*)((uintptr_t)car + 0x48);
        float speed = sqrtf(move[0] * move[0] + move[1] * move[1]);
        if (speed < 5.0f) { move[0] *= 0.8f; move[1] *= 0.8f; }
        p = cm->pos;
    }
    if (car == lastVehicle)
    {
        float vx = (p.x - lastCar.x) / dt, vy = (p.y - lastCar.y) / dt, v = sqrtf(vx * vx + vy * vy);
        if (v >= cfg.kecepatan && v < 90)
        {
            float nx = vx / v, ny = vy / v, ahead = 3.0f + v * 0.15f;
            for (int i = -1; i <= 1; ++i) // tiga sinar: kiri, tengah, kanan
            {
                V3 a = { p.x - ny * i * 0.9f, p.y + nx * i * 0.9f, p.z };
                V3 b = { a.x + nx * ahead, a.y + ny * ahead, a.z };
                alignas(8) unsigned char col[128] = {};
                void* hit = nullptr;
                if (LineOfSight(a, b, col, &hit, true, false, false, true, true, false, false, false) && IsTree(hit))
                {
                    Tree* t = Get(hit);
                    if (!t->falling && t->rest >= 0)
                    {
                        Fall(t, nx, ny, 1.0f + v * 0.08f);
                        Brake(car, vx, vy);
                    }
                }
            }
        }
    }
    lastVehicle = car;
    lastCar = p;
}

// Game menimpa sumbu tegak pohon untuk goyang angin. Pada pohon rebah itu membuatnya gepeng
DECL_HOOKv(TreeWind, void* entity)
{
    for (const Tree& t : trees)
        if (t.ent == entity && (t.falling || t.rest < 0) && FrameOf(entity) == t.frame) return;
    TreeWind(entity);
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
    V3 hit = *(V3*)col;
    V3 away = { end->x - start->x, end->y - start->y, 0 };
    float len = sqrtf(away.x * away.x + away.y * away.y) + 0.001f;
    away.x /= len; away.y /= len;
    Damage(victim, hit, away, 1);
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
    Log("TreeFall 0.5: frame=%d kayu=%d fx=%d sinar=%d kendaraan=%d peluru=%d", !!UpdateFrame, !!AddWood, !!fx,
        !!LineOfSight, !!FindPlayerVehicle, !!aml->GetSym(game, bullet));
    if (!UpdateFrame || !LineOfSight || !FindPlayerVehicle) return;
    SETSYM_TO(GetPad, game, "_ZN4CPad6GetPadEi");
    SETSYM_TO(PadAttack, game, "_ZN4CPad9GetWeaponEP4CPedb");
    SETSYM_TO(FindPlayerPed, game, "_Z13FindPlayerPedi");
    Log("pad=%d serang=%d pemain=%d", !!GetPad, !!PadAttack, !!FindPlayerPed);
    if (!FindPlayerPed) return;
    PhysInit();
    LoadConfig();
    const char* wind = "_ZN7CEntity25ModifyMatrixForTreeInWindEv";
    Log("angin=%d", !!aml->GetSym(game, wind));
    HOOKSYM(TreeWind, game, wind);
    HOOKSYM(BulletImpact, game, bullet);
    HOOKSYM(GameProcess, game, "_ZN5CGame7ProcessEv");
}

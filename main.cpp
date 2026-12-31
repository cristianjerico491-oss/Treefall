#include <mod/amlmod.h>
#include <mod/logger.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "physics.h"

MYMOD(com.user.treefall, TreeFall, 1.2, User)
NEEDGAME(com.rockstargames.gtasa)

#define DIR "/storage/emulated/0/Android_unprotected/data/com.rockstargames.gtasa/mods/"
static void Log(const char* fmt, ...)
{
    FILE* f = fopen(DIR "TreeFall.log", "a");
    if (!f) return;
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f); fclose(f);
}

struct Config { float peluru, kecepatan, idMin, idMax, serpihan, tinggi, radius, hilang, rem, gergaji, jarak, miring, penghalang; };
static Config cfg = { 12, 8, 615, 792, 12, 7, 0.4f, 0, 50, 8, 1.0f, 4, 0 };
static void LoadConfig()
{
    struct { const char* key; float* v; } keys[] = {
        { "peluru_sampai_tumbang", &cfg.peluru }, { "kecepatan_tabrak", &cfg.kecepatan },
        { "id_pohon_min", &cfg.idMin }, { "id_pohon_max", &cfg.idMax }, { "serpihan", &cfg.serpihan },
        { "tinggi_batang", &cfg.tinggi }, { "radius_batang", &cfg.radius }, { "hilang_setelah_detik", &cfg.hilang },
        { "rem_mobil_persen", &cfg.rem }, { "hit_gergaji_per_detik", &cfg.gergaji }, { "jarak_gergaji", &cfg.jarak }, { "miring_per_tahap", &cfg.miring }, { "tinggi_penghalang", &cfg.penghalang } };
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
static void* (*FindPlayerPed)(int);
static int nextSlot;

struct Tree { void* ent; int model, hits; float angle, speed; bool falling; V3 dir; Matrix base; void* frame; float ground, rest, hp; int slot; V3 from, to; int stage; float lean, leanVel; };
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
    Tree* found = nullptr;
    for (Tree& t : trees)
        if (t.ent == e)
        {
            if (t.model == ModelOf(e) && t.frame == FrameOf(e)) return &t;
            if (t.falling) PhysRemove(t.slot);
            found = &t; // data lama: isi ulang
        }
    for (int i = 0; !found && i < 24; ++i)
    {
        Tree& c = trees[nextTree];
        nextTree = (nextTree + 1) % 24;
        if (!c.falling) found = &c;
    }
    Tree& t = found ? *found : trees[0];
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
    PhysAdd(t->slot, base, height, radius, ground, dir, speed, t->lean);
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
        // p = pusat badan, kaki sekitar 1 m di bawahnya: kalau kaki sudah lewat batang, biarkan meloncat
        float feet = p.z - 1.0f, top = a.z + z * k + cfg.penghalang;
        if (d >= min || d < 0.01f || feet > top || fabsf(dz) > 2.5f) continue;
        p.x += dx / d * (min - d);
        p.y += dy / d * (min - d);
        pushed = true;
    }
    return pushed;
}

// ---------- Intip bentuk model (hanya membaca, dicatat sekali per model) ----------
static void (*ForAllAtomics)(void*, void* (*)(void*, void*), void*);

static void* LogAtomic(void* atomic, void* data)
{
    uintptr_t geo = *(uintptr_t*)((uintptr_t)atomic + 0x18);
    if (!geo) return atomic;
    int tris = *(int*)(geo + 0x10), verts = *(int*)(geo + 0x14);
    if (tris > 0 && tris < 100000 && verts > 0 && verts < 100000)
        Log("model=%d segitiga=%d titik=%d", *(int*)data, tris, verts);
    return atomic;
}

static void Inspect(void* ent)
{
    static int seen[32], count;
    int model = ModelOf(ent);
    for (int i = 0; i < count; ++i) if (seen[i] == model) return;
    if (count == 32) return;
    seen[count++] = model;
    void* obj = *(void**)((uintptr_t)ent + 0x18);
    if (!obj) return;
    uint8_t type = *(uint8_t*)obj; // 1 = atomic, 2 = clump
    if (type == 1) LogAtomic(obj, &model);
    else if (type == 2 && ForAllAtomics) ForAllAtomics(obj, LogAtomic, &model);
}

static void Damage(void* ent, V3 point, V3 away, float amount)
{
    Inspect(ent);
    Tree* t = Get(ent);
    if (t->falling || t->rest < 0) return;
    Chips(point, { -away.x, -away.y, 0.3f }, (int)cfg.serpihan);
    if (t->hp == 0) // hit pertama: catat arah roboh dan tinggi tanah
    {
        float len = sqrtf(away.x * away.x + away.y * away.y);
        t->dir = len > 0.01f ? V3{ away.x / len, away.y / len, 0 } : V3{ 1, 0, 0 };
        V3 top = t->base.pos, bottom = t->base.pos, hit;
        top.z += 1.0f; bottom.z -= 20.0f;
        uint32_t* flags = (uint32_t*)((uintptr_t)ent + 0x1C);
        uint32_t old = *flags;
        *flags &= ~1u; // supaya sinar tidak kena pohon ini sendiri
        t->ground = Ray(top, bottom, &hit, nullptr) ? hit.z : t->base.pos.z - 2.0f;
        *flags = old;
    }
    t->hp += amount;
    float need = cfg.peluru < 1 ? 1 : cfg.peluru;
    if (t->hp >= need) { Fall(t, t->dir.x, t->dir.y, 0.05f); return; }
    int stage = (int)(t->hp * 4 / need); // 3 tahap retak sebelum roboh
    if (stage > t->stage)
    {
        t->stage = stage;
        t->leanVel += 0.5f; // hentakan lalu bergoyang
        V3 crack = { t->base.pos.x, t->base.pos.y, t->ground + 1.0f };
        Chips(crack, { -t->dir.x, -t->dir.y, 0.5f }, (int)cfg.serpihan * 2);
        Log("retak tahap %d (hit %.0f)", stage, t->hp);
    }
}

// Pohon retak: miring bertahap dan bergoyang seperti pegas
static void UpdateCracks(float dt)
{
    if (dt > 0.05f) dt = 0.05f;
    for (Tree& t : trees)
    {
        if (!t.ent || t.falling || t.rest < 0 || t.stage == 0) continue;
        if (FrameOf(t.ent) != t.frame || ModelOf(t.ent) != t.model) { t.ent = nullptr; continue; }
        float target = t.stage * cfg.miring * 0.0174533f;
        t.leanVel += (30.0f * (target - t.lean) - 3.0f * t.leanVel) * dt;
        t.lean += t.leanVel * dt;
        if (!(t.lean > -0.5f && t.lean < 0.6f)) { t.lean = target; t.leanVel = 0; }

        float c = cosf(t.lean), s = sinf(t.lean);
        auto tilt = [&](V3 v) {
            float along = v.x * t.dir.x + v.y * t.dir.y, na = along * c + v.z * s;
            return V3{ v.x + t.dir.x * (na - along), v.y + t.dir.y * (na - along), v.z * c - along * s };
        };
        Matrix* m = (Matrix*)((uintptr_t)t.frame + 0x10);
        V3 arm = tilt({ 0, 0, t.base.pos.z - t.ground });
        m->right = tilt(t.base.right);
        m->up = tilt(t.base.up);
        m->at = tilt(t.base.at);
        m->pos = { t.base.pos.x + arm.x, t.base.pos.y + arm.y, t.ground + arm.z };
        m->flags = 0;
        UpdateFrame(t.frame);
    }
}


static double lastTime;
static V3 lastCar;
static void* lastVehicle;

// Sepeda dan motor tidak boleh menumbangkan pohon
static bool IsBike(int model)
{
    static const int bikes[] = { 448, 461, 462, 463, 468, 471, 481, 509, 510, 521, 522, 523, 581, 586 };
    for (int m : bikes) if (m == model) return true;
    return false;
}

// Satu sabetan/pukulan: batang rebah terhentak, batang berdiri terkikis
static const char* Melee(Matrix* pm)
{
    V3 a = pm->pos, f = pm->up;
    V3 tip = { a.x + f.x * 1.1f, a.y + f.y * 1.1f, a.z - 0.4f };
    for (Tree& t : trees)
    {
        if (!t.ent || !t.falling) continue;
        float x = t.to.x - t.from.x, y = t.to.y - t.from.y, z = t.to.z - t.from.z;
        float k = ((tip.x - t.from.x) * x + (tip.y - t.from.y) * y + (tip.z - t.from.z) * z) / (x * x + y * y + z * z + 0.01f);
        k = k < 0 ? 0 : k > 1 ? 1 : k;
        V3 c = { t.from.x + x * k, t.from.y + y * k, t.from.z + z * k };
        float dx = tip.x - c.x, dy = tip.y - c.y, dz = tip.z - c.z;
        float reach = cfg.radius + 0.9f;
        if (dx * dx + dy * dy + dz * dz > reach * reach) continue;
        Chips(c, { -f.x, -f.y, 0.5f }, (int)cfg.serpihan);
        PhysKick(t.slot, c, { f.x * 350, f.y * 350, 150 });
        return "batang rebah";
    }
    static const float side[] = { 0, -0.5f, 0.5f }; // lurus, agak kiri, agak kanan
    for (float s : side)
        for (float h = 0.0f; h >= -0.5f; h -= 0.5f)
        {
            V3 from = { a.x, a.y, a.z + h };
            V3 to = { from.x + (f.x - f.y * s) * 2.0f, from.y + (f.y + f.x * s) * 2.0f, from.z };
            V3 hit; void* e = nullptr;
            if (Ray(from, to, &hit, &e) && IsTree(e)) { Damage(e, hit, f, 1); return "pohon"; }
        }
    return "meleset";
}

// Selama menyerang, CJ ditahan supaya gergaji berhenti di permukaan batang
static bool HoldBack(Matrix* pm)
{
    bool moved = PushOut(pm->pos, cfg.jarak);
    V3 f = pm->up;
    for (float h = 0.0f; h >= -0.5f; h -= 0.5f)
    {
        V3 from = { pm->pos.x, pm->pos.y, pm->pos.z + h };
        V3 to = { from.x + f.x * cfg.jarak, from.y + f.y * cfg.jarak, from.z };
        V3 hit; void* e = nullptr;
        if (!Ray(from, to, &hit, &e) || !IsTree(e)) continue;
        float d = sqrtf((hit.x - from.x) * (hit.x - from.x) + (hit.y - from.y) * (hit.y - from.y));
        if (d >= cfg.jarak) continue;
        pm->pos.x -= f.x * (cfg.jarak - d);
        pm->pos.y -= f.y * (cfg.jarak - d);
        return true;
    }
    return moved;
}

static float meleeFired, padDown, padHeld, padFire; // waktu sinyal terakhir

static int Signals(float dt)
{
    int bits = (padFire > 0 ? 1 : 0) | (padDown > 0 ? 4 : 0) | (padHeld > 0 ? 8 : 0) | (meleeFired > 0 ? 16 : 0);
    padFire -= dt; padDown -= dt; padHeld -= dt; meleeFired -= dt;
    return bits;
}

static int weaponOffset, slotOffset = 0x178; // posisi daftar senjata di data CJ
static int SlotOf(int t)
{
    static const uint8_t slot[47] = { 0,0,1,1,1,1,1,1,1,1, 10,10,10,10,10,10, 8,8,8, 0,0,0, 2,2,2, 3,3,3,
        4,4, 5,5, 4, 6,6, 7,7,7,7, 8, 12, 9,9,9, 11,11,11 };
    return t >= 0 && t < 47 ? slot[t] : -1;
}

// Offset dipercaya hanya kalau tiap slot cocok dan minimal dua slot berisi senjata
static int Score(void* ped, int off)
{
    int armed = 0;
    for (int i = 0; i < 13; ++i)
    {
        int type = *(int*)((uintptr_t)ped + off + i * 0x1C);
        if (type < 0 || type > 46 || (type && SlotOf(type) != i)) return -1;
        if (type) ++armed;
    }
    return armed;
}

// Saat CJ menembak, game memberi alamat senjatanya: dari situ posisinya pasti
static void Calibrate(void* weapon, void* ped)
{
    int type = *(int*)weapon, slot = SlotOf(type);
    if (slot < 0 || !type) return;
    int off = (int)((uintptr_t)weapon - (uintptr_t)ped) - slot * 0x1C;
    if (off < 0x400 || off > 0x700 || off == weaponOffset) return;
    weaponOffset = off;
    uint8_t* after = (uint8_t*)ped + off + 13 * 0x1C;
    if (after[0x178 - 13 * 0x1C] != slot)
        for (int i = 0; i < 0x20; ++i)
            if (after[i] == slot) { slotOffset = 13 * 0x1C + i; break; }
    Log("kalibrasi senjata: data=0x%X slot=+0x%X jenis=%d", off, slotOffset, type);
}

static int CurrentWeapon(void* ped)
{
    if (!weaponOffset)
    {
        int best = 1;
        for (int off = 0x480; off <= 0x660; off += 4)
        {
            int score = Score(ped, off);
            if (score > best || (score == best && off == 0x5A4)) { best = score; weaponOffset = off; }
        }
        if (!weaponOffset) return -1;
        Log("data senjata di 0x%X (%d senjata)", weaponOffset, best);
    }
    int slot = *(uint8_t*)((uintptr_t)ped + weaponOffset + slotOffset);
    return slot > 12 ? -1 : *(int*)((uintptr_t)ped + weaponOffset + slot * 0x1C);
}

static void Update()
{
    timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    double now = ts.tv_sec + ts.tv_nsec * 1e-9;
    float dt = (float)(now - lastTime);
    lastTime = now;
    if (dt <= 0 || dt > 0.25f) { lastVehicle = nullptr; return; }

    UpdateCracks(dt);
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
    int bits = Signals(dt);
    int weapon = bits ? CurrentWeapon(ped) : 0;
    bool attacking = bits != 0 && weapon >= 2 && weapon <= 15; // tangan kosong dan tinju besi tidak dihitung
    static int lastWeapon = -99;
    if (bits && weapon != lastWeapon) { lastWeapon = weapon; Log("senjata dipegang=%d", weapon); }
    if (attacking && !FindPlayerVehicle(-1, false) && HoldBack(pm))
        UpdateFrame(FrameOf(ped));
    if (attacking && cfg.gergaji > 0 && sawTimer >= 1.0f / cfg.gergaji)
    {
        sawTimer = 0;
        const char* result = Melee(pm);
        static int logged;
        if (logged < 60) { ++logged; Log("serang sinyal=%d: %s", bits, result); }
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
    static float recent, dirX, dirY; // laju dan arah sesaat sebelum benturan
    if (car != lastVehicle) recent = 0;
    else
    {
        float vx = (p.x - lastCar.x) / dt, vy = (p.y - lastCar.y) / dt, v = sqrtf(vx * vx + vy * vy);
        if (v > 90) v = 0, recent = 0; // teleport
        // benturan = tadinya kencang, lalu mendadak melambat
        bool impact = recent >= cfg.kecepatan && v < recent * 0.75f;
        if (v >= recent) { recent = v; if (v > 1) dirX = vx / v, dirY = vy / v; }

        if (recent >= cfg.kecepatan && !IsBike(ModelOf(car)))
        {
            // tanpa benturan terbaca, tumbangkan hanya kalau bemper sudah menempel
            float ahead = impact ? 3.6f : 2.3f;
            for (int i = -1; i <= 1; ++i)
            {
                V3 from = { p.x - dirY * i * 0.9f, p.y + dirX * i * 0.9f, p.z };
                V3 to = { from.x + dirX * ahead, from.y + dirY * ahead, from.z };
                V3 hit; void* e = nullptr;
                if (!Ray(from, to, &hit, &e) || !IsTree(e)) continue;
                Tree* t = Get(e);
                if (t->falling || t->rest < 0) continue;
                Chips(hit, { -dirX, -dirY, 0.6f }, (int)cfg.serpihan * 4);
                Log("tabrakan laju=%.1f benturan=%d", recent, impact);
                Fall(t, dirX, dirY, 0.6f + recent * 0.05f);
                recent = 0;
                break;
            }
        }
        recent -= 25.0f * dt; // lupakan perlahan
        if (recent < v) recent = v;
    }
    lastVehicle = car;
    lastCar = p;
}

// Game menimpa sumbu tegak pohon untuk goyang angin. Pada pohon rebah itu membuatnya gepeng
DECL_HOOKv(TreeWind, void* entity)
{
    for (const Tree& t : trees)
        if (t.ent == entity && (t.falling || t.rest < 0 || t.stage > 0) && FrameOf(entity) == t.frame) return;
    TreeWind(entity);
}

DECL_HOOK(bool, WeaponFire, void* weapon, void* owner, V3* a, V3* b, void* target, V3* c, V3* d)
{
    bool result = WeaponFire(weapon, owner, a, b, target, c, d);
    int type = weapon ? *(int*)weapon : 0; // 1..15 = senjata jarak dekat, termasuk gergaji
    if (FindPlayerPed && owner && owner == FindPlayerPed(-1))
    {
        Calibrate(weapon, owner);
        if (type >= 2 && type <= 15) meleeFired = 0.3f;
    }
    return result;
}

// Game sendiri yang memanggil fungsi ini; mod hanya mencatat hasilnya
DECL_HOOK(int, PadWeapon, void* pad, void* ped, bool flag)
{
    int r = PadWeapon(pad, ped, flag);
    if ((r & 0xFF) && FindPlayerPed && ped == FindPlayerPed(-1)) padFire = 0.2f;
    return r;
}
DECL_HOOK(int, PadDown, void* pad)
{
    int r = PadDown(pad);
    if (r & 0xFF) padDown = 0.3f;
    return r;
}
DECL_HOOK(int, PadHeld, void* pad)
{
    int r = PadHeld(pad);
    if (r & 0xFF) padHeld = 0.2f;
    return r;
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
    Log("TreeFall 1.2: frame=%d kayu=%d fx=%d sinar=%d kendaraan=%d peluru=%d", !!UpdateFrame, !!AddWood, !!fx,
        !!LineOfSight, !!FindPlayerVehicle, !!aml->GetSym(game, bullet));
    if (!UpdateFrame || !LineOfSight || !FindPlayerVehicle) return;
    SETSYM_TO(FindPlayerPed, game, "_Z13FindPlayerPedi");
    Log("pemain=%d", !!FindPlayerPed);
    if (!FindPlayerPed) return;
    PhysInit();
    LoadConfig();
    const char* wind = "_ZN7CEntity25ModifyMatrixForTreeInWindEv";
    Log("angin=%d", !!aml->GetSym(game, wind));
    HOOKSYM(TreeWind, game, wind);
    SETSYM_TO(ForAllAtomics, game, "_Z20RpClumpForAllAtomicsP7RpClumpPFP8RpAtomicS2_PvES3_");
    HOOKSYM(PadWeapon, game, "_ZN4CPad9GetWeaponEP4CPedb");
    HOOKSYM(PadDown, game, "_ZN4CPad19MeleeAttackJustDownEv");
    HOOKSYM(PadHeld, game, "_ZN4CPad14GetMeleeAttackEv");
    const char* fire = "_ZN7CWeapon4FireEP7CEntityP7CVectorS3_S1_S3_S3_";
    Log("melee: fire=%d", !!aml->GetSym(game, fire));
    HOOKSYM(WeaponFire, game, fire);
    HOOKSYM(BulletImpact, game, bullet);
    HOOKSYM(GameProcess, game, "_ZN5CGame7ProcessEv");
}

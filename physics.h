#pragma once
struct V3 { float x, y, z; };
static constexpr int GRID = 9, TREES = 4;
static constexpr float STEP = 2.0f;
void PhysInit();
void PhysAdd(int slot, V3 base, float height, float radius, const float* ground, V3 dir, float speed, float lean); // lean = miring awal (rad)
void PhysRemove(int slot);
void PhysStep(float dt);
void PhysKick(int slot, V3 point, V3 impulse); // hentakan pada batang rebah
V3 PhysPoint(int slot, V3 p);   // titik dunia awal -> posisi sekarang
V3 PhysVector(int slot, V3 v);  // arah awal -> arah sekarang

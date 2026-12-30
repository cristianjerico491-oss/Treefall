#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include "physics.h"
using namespace JPH;

static PhysicsSystem* sys;
static TempAllocatorImpl* temp;
static JobSystemSingleThreaded* jobs;
struct Slot { BodyID trunk, ground; Ref<Constraint> hinge; Mat44 start, delta; };
static Slot slots[TREES];

void PhysInit()
{
    RegisterDefaultAllocator();
    Factory::sInstance = new Factory();
    RegisterTypes();
    temp = new TempAllocatorImpl(4 * 1024 * 1024);
    jobs = new JobSystemSingleThreaded(cMaxPhysicsJobs);
    auto* bp = new BroadPhaseLayerInterfaceTable(2, 2);
    bp->MapObjectToBroadPhaseLayer(0, BroadPhaseLayer(0));
    bp->MapObjectToBroadPhaseLayer(1, BroadPhaseLayer(1));
    auto* pairs = new ObjectLayerPairFilterTable(2);
    pairs->EnableCollision(0, 1);
    auto* filter = new ObjectVsBroadPhaseLayerFilterTable(*bp, 2, *pairs, 2);
    sys = new PhysicsSystem();
    sys->Init(64, 0, 64, 64, *bp, *filter, *pairs);
    sys->SetGravity(Vec3(0, 0, -9.81f));
}

void PhysRemove(int i)
{
    Slot& s = slots[i];
    BodyInterface& bi = sys->GetBodyInterface();
    if (s.hinge) { sys->RemoveConstraint(s.hinge); s.hinge = nullptr; }
    for (BodyID* id : { &s.trunk, &s.ground })
        if (!id->IsInvalid()) { bi.RemoveBody(*id); bi.DestroyBody(*id); *id = BodyID(); }
}

void PhysAdd(int i, V3 base, float height, float radius, const float* h, V3 dir, float speed, float lean)
{
    PhysRemove(i);
    Slot& s = slots[i];
    BodyInterface& bi = sys->GetBodyInterface();

    TriangleList tris;
    auto pt = [&](int x, int y) {
        return Float3(base.x + (x - GRID / 2) * STEP, base.y + (y - GRID / 2) * STEP, h[y * GRID + x]);
    };
    for (int y = 0; y < GRID - 1; ++y)
        for (int x = 0; x < GRID - 1; ++x)
        {
            tris.push_back(Triangle(pt(x, y), pt(x + 1, y), pt(x + 1, y + 1)));
            tris.push_back(Triangle(pt(x, y), pt(x + 1, y + 1), pt(x, y + 1)));
        }
    BodyCreationSettings g(MeshShapeSettings(tris).Create().Get(), RVec3::sZero(), Quat::sIdentity(),
                           EMotionType::Static, 0);
    g.mFriction = 1.0f;
    s.ground = bi.CreateAndAddBody(g, EActivation::DontActivate);

    float bottom = radius + 0.15f;
    float half = max(0.5f * (height - bottom) - radius, 0.2f);
    Vec3 foot(base.x, base.y, base.z);
    BodyCreationSettings t(new CapsuleShape(half, radius), RVec3(foot + Vec3(0, 0, bottom + radius + half)),
                           Quat::sRotation(Vec3::sAxisX(), 0.5f * JPH_PI), EMotionType::Dynamic, 1);
    t.mRestitution = 0.2f;
    t.mFriction = 0.8f;
    t.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
    t.mMassPropertiesOverride.mMass = 600.0f;
    s.trunk = bi.CreateAndAddBody(t, EActivation::Activate);

    PointConstraintSettings p; // engsel di pangkal
    Vec3 pivot = foot + Vec3(0, 0, radius); // setinggi radius supaya batang bisa rebah rata
    p.mPoint1 = p.mPoint2 = RVec3(pivot);
    s.hinge = bi.CreateConstraint(&p, BodyID(), s.trunk);
    sys->AddConstraint(s.hinge);

    Vec3 w = Vec3::sAxisZ().Cross(Vec3(dir.x, dir.y, 0)) * speed;
    bi.SetAngularVelocity(s.trunk, w);
    bi.SetLinearVelocity(s.trunk, w.Cross(Vec3(bi.GetCenterOfMassPosition(s.trunk)) - pivot));
    s.start = Mat44(bi.GetWorldTransform(s.trunk));
    // mulai dari posisi yang sudah miring, supaya tidak meloncat tegak dulu
    Vec3 axis = Vec3::sAxisZ().Cross(Vec3(dir.x, dir.y, 0));
    if (lean > 0 && axis.LengthSq() > 0.5f)
    {
        Quat q = Quat::sRotation(axis.Normalized(), lean);
        Vec3 com = Vec3(bi.GetPosition(s.trunk));
        bi.SetPositionAndRotation(s.trunk, RVec3(pivot + q * (com - pivot)),
                                  (q * bi.GetRotation(s.trunk)).Normalized(), EActivation::Activate);
    }
    s.delta = Mat44(bi.GetWorldTransform(s.trunk)) * s.start.InversedRotationTranslation();
}

void PhysKick(int i, V3 p, V3 f)
{
    if (!slots[i].trunk.IsInvalid())
        sys->GetBodyInterface().AddImpulse(slots[i].trunk, Vec3(f.x, f.y, f.z), RVec3(p.x, p.y, p.z));
}

void PhysStep(float dt)
{
    sys->Update(dt, 2, temp, jobs);
    for (Slot& s : slots)
        if (!s.trunk.IsInvalid())
            s.delta = Mat44(sys->GetBodyInterface().GetWorldTransform(s.trunk)) * s.start.InversedRotationTranslation();
}

V3 PhysPoint(int i, V3 p)
{
    Vec3 r = slots[i].delta * Vec3(p.x, p.y, p.z);
    return { r.GetX(), r.GetY(), r.GetZ() };
}

V3 PhysVector(int i, V3 v)
{
    Vec3 r = slots[i].delta.Multiply3x3(Vec3(v.x, v.y, v.z));
    return { r.GetX(), r.GetY(), r.GetZ() };
}

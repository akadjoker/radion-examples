#include "PCH.h"

#include "AI.h"
#include "Animation.h"
#include "AssetManager.h"
#include "Beam.h"
#include "Billboard.h"
#include "BoneAttachment.h"
#include "Camera.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Decals.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Log.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "NavMeshSurface.h"
#include "Octree.h"
#include "ParticleEffect.h"
#include "ParticleEffectPool.h"
#include "Scene.h"
#include "SceneSerializer.h"
#include "SelfDestroy.h"
#include "Shadows.h"
#include "VoronoiShatter.h"
#include "character/CharacterBody.h"
#include "character/Ragdoll.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RigidBody.h"
#include "softbody/SoftBody.h"

#include <cmath>
#include <deque>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;
using namespace Radion::Geometry;
using namespace Radion::Physics;

namespace
{

Material makeLit(const glm::vec3& color, f32 roughness, f32 metallic)
{
    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;
    return material;
}

// Ported from examples/zombie_encounter, which drives one of these off the
// distance to the player. Same states and the same two hand-driven blends
// (AnimationLayer only cross-fades clip to clip, never from an arbitrary
// pose), only slower: the walk and the attack read as a shamble here rather
// than a jog.
constexpr f32 kNoticeRange = 22.0f;    // player distance that wakes a zombie
constexpr f32 kNoticeHalfAngle = 60.0f; // degrees off its own facing - a rear ambush is not a "notice"
constexpr f32 kNoticeEyeHeight = 1.2f; // sight-line origin/target, so a low table does not block it
constexpr f32 kLoseGraceTime = 2.0f;   // seconds of lost sight before it gives up and heads home
constexpr f32 kChaseSpeed = 1.0f;   // metres/second, the walkers
constexpr f32 kRunSpeed = 2.6f;     // the runners - the clip is faster, so the travel is too
constexpr f32 kRunPlaybackSpeed = 1.0f;
// runtime/ai drives the chase: each zombie is an AI::SquadMemberEntity with
// a NavMeshBehavior over the level's own baked surface. Avoidance between
// them is that behavior's avoidDistance, not steering written here.
constexpr f32 kAvoidDistance = 1.1f;
constexpr f32 kPathfindTurnRate = 0.35f;
constexpr f32 kGoalRadius = 1.2f;
constexpr f32 kAttackRange = 1.3f;
constexpr f32 kAttackExitRange = 1.9f; // hysteresis, stops the state flickering at the edge
constexpr f32 kAttackPlaybackSpeed = 0.75f;
// Kept close to the travel speed: a walk clip playing slower than the body
// moves reads as skating, however right the metres/second look on their own.
// Lowering this against a fixed travel speed makes the slide worse, not
// better - a slower cycle covers more ground per stride, not less. The
// travel speed itself (kChaseSpeed/kRunSpeed, below) is the "Zombies"
// panel's live knob for the sliding actually reported; this one starts
// neutral, matching the clip's own untouched pace.
constexpr f32 kWalkPlaybackSpeed = 1.0f;
constexpr f32 kReviveBlendDuration = 0.7f; // lying pose -> standup's frame 0
constexpr f32 kWalkBlendDuration = 0.35f;  // standup's last frame -> walk's frame 0
constexpr f32 kZombieScale = 0.01f;        // raw Mixamo export - centimetres
// zombie_walk and zombie_attack sit higher than zombie_standup ends: three
// separate Mixamo exports that never agreed on a standing height (the
// AnimationManager warning about the Hips baseline on load is this exact
// thing). The clips cannot be reconciled without re-exporting them, so the
// object is dropped by the difference while either of those two is playing.
constexpr f32 kWalkHeightOffset = -0.22f;
// A killed chaser is recycled rather than left lying: after this it gets up
// again at whichever marker is currently furthest from the player, so the
// pressure keeps coming from somewhere new instead of the same corner.
constexpr f32 kRespawnDelay = 6.0f;

enum class ZombieState : u8
{
    Lying,    // held on frame 0 of "zombie_standup" - posed, not simulated
    Reviving, // blending from that held pose into the same frame 0
    StandingUp,
    BlendToWalk, // standup finished - blending its last frame into walk's frame 0
    Chasing,
    Attacking,
    Returning // lost the player - walking back to a marker to lie down again
};

struct Zombie
{
    GameObject* object = nullptr;
    Animator* animator = nullptr;
    ZombieState state = ZombieState::Lying;
    std::vector<LocalPose> blendFrom;
    std::vector<LocalPose> blendTo;
    f32 blendTimer = 0.0f;
    // The real floor height under it right now, re-sampled every step of
    // Chasing/Returning - the bistro's own floor is not flat, and a value
    // fixed at wake time is what used to bury or float the feet away from
    // the spawn marker that first set it.
    f32 groundY = 0.0f;
    // Seconds the player has been out of sight/range/cone while Chasing or
    // Attacking. Only Returning past kLoseGraceTime resets the chase - one
    // bad frame at a doorway must not send it home.
    f32 loseTimer = 0.0f;
    // Chosen once on giving up (see nearestSpawn()) and kept until it gets
    // there, so it does not retarget to a different post mid-walk.
    GameObject* returnSpawn = nullptr;
    // Walker or runner, decided once when it wakes and kept for that life -
    // a zombie that switched gait mid-chase would read as indecision, not
    // variety. Re-rolled on respawn, so the same one can come back either
    // way. The runner's own clip is faster, so its travel speed matches.
    bool runner = false;
    // A shot is a raycast against the PHYSICS world, so a zombie with no body
    // in it is not there to be hit - the bolt passes through and stops on the
    // wall behind. This capsule is what puts it in the ray's way; the hit is
    // then identified by body id rather than guessed from how near the impact
    // point landed. Kinematic: the state machine owns where it goes.
    RigidBody body;
    u32 bodyId = 0xFFFFFFFFu;
    bool dead = false;
    f32 deadTimer = 0.0f;
    // The AI side of this zombie. The Group owns it (Group::add takes
    // ownership), so this is a borrowed pointer, never deleted here.
    AI::SquadMemberEntity* entity = nullptr;
    // Its own ragdoll, spawned out of the pose it was shot in. Non-copyable,
    // which is the other reason these live in a deque.
    Ragdoll ragdoll;
};

LocalPose lerpPose(const LocalPose& from, const LocalPose& to, f32 t)
{
    LocalPose out;
    out.position = glm::mix(from.position, to.position, t);
    out.rotation = glm::normalize(glm::slerp(from.rotation, to.rotation, t));
    out.scale = glm::mix(from.scale, to.scale, t);
    return out;
}

// One simulated sheet with the mesh that draws it. The solver reads and
// writes the same positions the GPU mesh is built from, so there is no second
// copy of the topology to keep in step.
struct Sheet
{
    Physics::SoftBody body;
    MeshData mesh;
    MeshHandle handle;
    GameObject* object = nullptr;
};

void uploadSheet(AssetManager& assets, Sheet& sheet)
{
    for (u32 i = 0; i < sheet.body.particleCount(); ++i)
        sheet.mesh.positions[i] = sheet.body.particle(i).position;
    assets.computeNormals(sheet.mesh);
    assets.updateMeshVertices(sheet.handle, sheet.mesh);
    assets.computeBounds(sheet.mesh);
    assets.computeSubMeshBounds(sheet.mesh);
    for (u32 i = 0; i < sheet.mesh.submeshes.size(); ++i)
        assets.updateSubMeshBounds(sheet.handle, i, sheet.mesh.submeshes[i].bounds);
}

void drawCapsule(DebugDraw3D& debug, const glm::vec3& feet, f32 radius, f32 height, Color color)
{
    const glm::vec3 top = feet + glm::vec3(0, height, 0);
    debug.line(feet + glm::vec3(0, radius, 0), top - glm::vec3(0, radius, 0), color);
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 20;
    for (f32 cy : {feet.y + radius, top.y - radius})
    {
        for (u32 i = 0; i < segments; ++i)
        {
            const f32 a0 = static_cast<f32>(i) / segments * 2.0f * pi;
            const f32 a1 = static_cast<f32>(i + 1) / segments * 2.0f * pi;
            debug.line(
                glm::vec3(feet.x + std::cos(a0) * radius, cy, feet.z + std::sin(a0) * radius),
                glm::vec3(feet.x + std::cos(a1) * radius, cy, feet.z + std::sin(a1) * radius),
                color);
        }
    }
}

// A splash of free SoftBody particles - no constraints, buildFromMesh() is
// never called - flung from a hit and left to the same physics-particle
// system the curtain uses, collision against `world` included
// (SoftBody::setCollisionWorld(), determineContactPlanes()/applyContact
// Planes() already do the real work; see softbody/SoftBody.cpp). `decaled`
// tracks, per particle, whether its own landing has already been marked -
// SoftBody::contact() is this frame's result only, so without it the same
// resting particle would place a new decal on top of itself every step.
struct BloodSplash
{
    Physics::SoftBody body;
    std::vector<bool> decaled;
    f32 age = 0.0f;
};

// `ignoredBody` is the capsule the shot just landed on - excluded so a
// droplet does not immediately recollide with the very body it was flung
// out of before it ever gets clear of it.
void spawnBloodSplash(std::deque<BloodSplash>& splashes, const PhysicsWorld& world,
                      const glm::vec3& origin, u32 ignoredBody, u32 count)
{
    splashes.emplace_back();
    BloodSplash& splash = splashes.back();

    std::vector<glm::vec3> positions(count, origin);
    splash.body.setParticles(positions.data(), count, 0.05f); // total kg, light droplets
    splash.body.setGravity(world.gravity());
    splash.body.setDamping(0.98f);
    splash.body.setMaxLinearVelocity(20.0f);
    splash.body.setCollisionMargin(0.02f);
    splash.body.setCollisionWorld(&world);
    splash.body.setIgnoredBody(ignoredBody);
    splash.decaled.assign(count, false);

    constexpr f32 pi = 3.14159265358979323846f;
    for (u32 i = 0; i < count; ++i)
    {
        const f32 yaw = static_cast<f32>(std::rand() % 360) * (pi / 180.0f);
        const f32 pitch = 0.3f + static_cast<f32>(std::rand() % 100) / 100.0f * 0.6f;
        const f32 speed = 1.5f + static_cast<f32>(std::rand() % 100) / 100.0f * 2.5f;
        Physics::SoftBody::Particle& particle = splash.body.particle(i);
        particle.velocity = speed * glm::vec3(std::cos(yaw) * std::cos(pitch), std::sin(pitch),
                                              std::sin(yaw) * std::cos(pitch));
    }
}

// Steps every splash's own solver and reads SoftBody::contact() back per
// particle - active the first frame a callback fires, in the terms this was
// asked for - to place one Blood decal exactly where and when it actually
// landed. Disposed a few seconds later regardless of whether every particle
// found a floor.
void stepBloodSplashes(std::deque<BloodSplash>& splashes, f32 dt, DecalSystem* decals,
                       s32 decalBlood)
{
    constexpr f32 kBloodSplashLifetime = 3.0f;
    constexpr u32 kSubsteps = 4;
    for (usize i = 0; i < splashes.size();)
    {
        BloodSplash& splash = splashes[i];
        splash.age += dt;
        splash.body.step(dt, kSubsteps);

        for (u32 p = 0; p < splash.body.particleCount(); ++p)
        {
            if (splash.decaled[p])
                continue;
            const Physics::SoftBody::Contact contact = splash.body.contact(p);
            if (!contact.active)
                continue;
            splash.decaled[p] = true;
            if (!decals || decalBlood < 0)
                continue;
            const glm::vec3 point = splash.body.particle(p).position;
            const f32 size = 0.12f + static_cast<f32>(std::rand() % 100) / 100.0f * 0.18f;
            const f32 rotation = static_cast<f32>(std::rand() % 628) * 0.01f;
            decals->placeOnSurface(point, contact.normal, decalBlood, size, 0.03f, rotation);
        }

        if (splash.age > kBloodSplashLifetime)
        {
            std::swap(splashes[i], splashes.back());
            splashes.pop_back();
        }
        else
            ++i;
    }
}

// A collision index buffer is not always "every triangle in the mesh": a
// shatterable pane should never be solid to a walking character - it fences
// off a window it was never meant to seal - the same way a leaf or a light
// fixture never was to begin with. `mesh.indices` is walked one submesh at a
// time so a handful of them can be dropped; positions are untouched either
// way, only which triangles reference them changes.
std::vector<u32> collisionIndicesExcludingSubMeshes(const MeshData& mesh,
                                                    const std::vector<u32>& excludedSubMeshes)
{
    std::vector<u32> result;
    result.reserve(mesh.indices.size());
    for (u32 s = 0; s < mesh.submeshes.size(); ++s)
    {
        bool excluded = false;
        for (u32 e : excludedSubMeshes)
            if (e == s)
            {
                excluded = true;
                break;
            }
        if (excluded)
            continue;
        const SubMesh& submesh = mesh.submeshes[s];
        for (u32 i = 0; i < submesh.indexCount; ++i)
            result.push_back(mesh.indices[submesh.indexOffset + i]);
    }
    return result;
}

// A small, self-contained slice of `mesh`'s own vertex/index arrays, for a
// TrimeshShape that only ever needs one submesh's triangles. TrimeshShape's
// constructor always copies every vertex `vertexCount` claims to have (see
// CollisionShape.cpp) - handing it the level's own multi-hundred-thousand-
// vertex array a second time just for 52 triangles would double the one-
// time collision-build cost for nothing; a few dozen remapped, local-index
// vertices do not.
void extractSubMesh(const MeshData& mesh, u32 subMeshIndex, std::vector<glm::vec3>& positionsOut,
                    std::vector<u32>& indicesOut)
{
    positionsOut.clear();
    indicesOut.clear();
    if (subMeshIndex >= mesh.submeshes.size())
        return;
    const SubMesh& submesh = mesh.submeshes[subMeshIndex];
    std::vector<u32> originalOf; // parallel to positionsOut, for the linear remap below
    indicesOut.reserve(submesh.indexCount);
    for (u32 i = 0; i < submesh.indexCount; ++i)
    {
        const u32 original = mesh.indices[submesh.indexOffset + i];
        u32 local = static_cast<u32>(originalOf.size());
        for (u32 j = 0; j < originalOf.size(); ++j)
            if (originalOf[j] == original)
            {
                local = j;
                break;
            }
        if (local == originalOf.size())
        {
            originalOf.push_back(original);
            positionsOut.push_back(mesh.positions[original]);
        }
        indicesOut.push_back(local);
    }
}

struct GlassShard
{
    GameObject* object = nullptr;
    glm::vec3 velocity{0.0f};
    glm::vec3 angularVelocity{0.0f}; // radians/second, about local X/Y/Z
    f32 age = 0.0f;
};

// An oriented box fitted to the pane's own triangles: `normal` is the shot's
// hit normal (already known at the trigger, and more reliable than deriving
// one off whichever triangle happens to be first in the index buffer),
// `tangentU`/`tangentV` complete the frame, and the half-extents come from
// projecting every vertex onto it. VoronoiShatter decomposes a volume, and
// the pane in the mesh is flat - `thickness` is what turns it into one, the
// same way real glass has some.
struct PaneFrame
{
    glm::vec3 centre{0.0f};
    glm::vec3 tangentU{1.0f, 0.0f, 0.0f};
    glm::vec3 tangentV{0.0f, 1.0f, 0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    f32 halfU = 0.0f;
    f32 halfV = 0.0f;
    f32 halfThickness = 0.0f;
};

PaneFrame fitPaneFrame(const std::vector<glm::vec3>& positions, const glm::vec3& normal,
                       f32 thickness)
{
    PaneFrame frame;
    frame.normal = glm::length(normal) > 1.0e-6f ? glm::normalize(normal) : frame.normal;
    const glm::vec3 up =
        std::abs(frame.normal.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    frame.tangentU = glm::normalize(glm::cross(up, frame.normal));
    frame.tangentV = glm::cross(frame.normal, frame.tangentU);
    frame.halfThickness = thickness * 0.5f;
    if (positions.empty())
        return frame;

    glm::vec3 average(0.0f);
    for (const glm::vec3& p : positions)
        average += p;
    average /= static_cast<f32>(positions.size());

    f32 minU = std::numeric_limits<f32>::max(), maxU = -std::numeric_limits<f32>::max();
    f32 minV = minU, maxV = maxU;
    for (const glm::vec3& p : positions)
    {
        const glm::vec3 local = p - average;
        const f32 u = glm::dot(local, frame.tangentU);
        const f32 v = glm::dot(local, frame.tangentV);
        minU = glm::min(minU, u);
        maxU = glm::max(maxU, u);
        minV = glm::min(minV, v);
        maxV = glm::max(maxV, v);
    }
    frame.centre = average + frame.tangentU * ((minU + maxU) * 0.5f) +
                  frame.tangentV * ((minV + maxV) * 0.5f);
    frame.halfU = (maxU - minU) * 0.5f;
    frame.halfV = (maxV - minV) * 0.5f;
    return frame;
}

void paneFrameCorners(const PaneFrame& frame, std::vector<glm::vec3>& outCorners)
{
    outCorners.clear();
    for (f32 su : {-1.0f, 1.0f})
        for (f32 sv : {-1.0f, 1.0f})
            for (f32 sn : {-1.0f, 1.0f})
                outCorners.push_back(frame.centre + frame.tangentU * (su * frame.halfU) +
                                     frame.tangentV * (sv * frame.halfV) +
                                     frame.normal * (sn * frame.halfThickness));
}

// `count` spread uniformly across the pane, plus `extra` clustered close to
// `impactPoint` so the crack pattern reads as centred on where the shot
// actually landed - the same split voronoi_shatter_demo's
// generateImpactVoronoiPoints() makes, adapted from a box's half-extents to
// this pane's own frame.
void generatePaneVoronoiPoints(const PaneFrame& frame, u32 count, u32 extra,
                               const glm::vec3& impactPoint, std::vector<glm::vec3>& outPoints)
{
    outPoints.clear();
    outPoints.reserve(count + extra);
    for (u32 i = 0; i < count; ++i)
    {
        const f32 u = (static_cast<f32>(std::rand() % 2001) / 1000.0f - 1.0f) * frame.halfU;
        const f32 v = (static_cast<f32>(std::rand() % 2001) / 1000.0f - 1.0f) * frame.halfV;
        const f32 n = (static_cast<f32>(std::rand() % 2001) / 1000.0f - 1.0f) * frame.halfThickness;
        outPoints.push_back(frame.centre + frame.tangentU * u + frame.tangentV * v +
                            frame.normal * n);
    }
    const f32 impactU = glm::dot(impactPoint - frame.centre, frame.tangentU);
    const f32 impactV = glm::dot(impactPoint - frame.centre, frame.tangentV);
    const f32 clusterRadius = 0.25f * glm::min(frame.halfU, frame.halfV);
    for (u32 i = 0; i < extra; ++i)
    {
        const f32 jitterU = (static_cast<f32>(std::rand() % 2001) / 1000.0f - 1.0f) * clusterRadius;
        const f32 jitterV = (static_cast<f32>(std::rand() % 2001) / 1000.0f - 1.0f) * clusterRadius;
        const f32 u = glm::clamp(impactU + jitterU, -frame.halfU, frame.halfU);
        const f32 v = glm::clamp(impactV + jitterV, -frame.halfV, frame.halfV);
        outPoints.push_back(frame.centre + frame.tangentU * u + frame.tangentV * v);
    }
}

// Triangulates one shard's convex faces into a MeshData the asset manager
// can upload - the same half-edge fan walk voronoi_shatter_demo's own
// drawShard() uses for DebugDraw3D, writing into vertex/index arrays instead
// of immediate-mode triangles. Flat per-face normals: a fracture facet is
// exactly that, flat, and sharing a smoothed normal across two facets meeting
// at a hard edge would light the break like it was never there.
void buildShardMeshData(const Shard& shard, MeshData& outData)
{
    outData.clear();
    const int faceCount = static_cast<int>(shard.faces.size());
    for (int f = 0; f < faceCount; ++f)
    {
        const ConvexHullComputer::Edge* edge = &shard.edges[static_cast<usize>(shard.faces[f])];
        int v0 = edge->getSourceVertex();
        int v1 = edge->getTargetVertex();
        edge = edge->getNextEdgeOfFace();
        int v2 = edge->getTargetVertex();
        while (v2 != v0)
        {
            const glm::vec3& a = shard.vertices[static_cast<usize>(v0)];
            const glm::vec3& b = shard.vertices[static_cast<usize>(v1)];
            const glm::vec3& c = shard.vertices[static_cast<usize>(v2)];
            const glm::vec3 crossProduct = glm::cross(b - a, c - a);
            const f32 crossLength = glm::length(crossProduct);
            const glm::vec3 normal =
                crossLength > 1.0e-9f ? crossProduct / crossLength : glm::vec3(0.0f, 0.0f, 1.0f);
            const u32 base = static_cast<u32>(outData.positions.size());
            outData.positions.push_back(a);
            outData.positions.push_back(b);
            outData.positions.push_back(c);
            outData.normals.push_back(normal);
            outData.normals.push_back(normal);
            outData.normals.push_back(normal);
            outData.uvs.push_back(glm::vec2(0.0f, 0.0f));
            outData.uvs.push_back(glm::vec2(1.0f, 0.0f));
            outData.uvs.push_back(glm::vec2(0.0f, 1.0f));
            outData.indices.push_back(base);
            outData.indices.push_back(base + 1);
            outData.indices.push_back(base + 2);
            edge = edge->getNextEdgeOfFace();
            v1 = v2;
            v2 = edge->getTargetVertex();
        }
    }
    if (outData.indices.empty())
        return;
    SubMesh submesh;
    submesh.indexCount = static_cast<u32>(outData.indices.size());
    outData.submeshes.push_back(submesh);
}

// Fractures the pane's own triangles (`panePositions`/`paneNormal`, both
// world space - the submesh's real geometry, not a stand-in box) around
// `impactPoint` and spawns one GameObject per cell, each carrying the
// shard's actual convex shape rather than a uniformly scaled cube. No
// PhysicsWorld body per shard, the same reasoning as the blood droplets
// above: `world` already carries the level, the zombies and the idler, and
// every shard would be one more Trimesh narrowphase test a tick for debris
// nothing ever touches again. Ballistic, hand-integrated instead.
void spawnGlassShards(Scene& scene, AssetManager& assets, const std::vector<glm::vec3>& panePositions,
                      const glm::vec3& paneNormal, const glm::vec3& impactPoint, u32 count,
                      std::vector<GlassShard>& shards)
{
    constexpr f32 kGlassThickness = 0.02f;
    const PaneFrame frame = fitPaneFrame(panePositions, paneNormal, kGlassThickness);
    if (frame.halfU < 1.0e-4f || frame.halfV < 1.0e-4f)
        return;

    std::vector<glm::vec3> corners;
    paneFrameCorners(frame, corners);
    std::vector<glm::vec3> voronoiPoints;
    generatePaneVoronoiPoints(frame, count * 2u / 3u, count - count * 2u / 3u, impactPoint,
                              voronoiPoints);
    std::vector<Shard> cells;
    VoronoiShatter::shatter(corners, voronoiPoints, cells);

    MeshData shardData;
    for (const Shard& cell : cells)
    {
        buildShardMeshData(cell, shardData);
        if (shardData.indices.empty())
            continue;
        assets.computeBounds(shardData);
        const MeshHandle shardMesh = assets.createMesh(shardData);
        if (!shardMesh.valid())
            continue;

        GlassShard shard;
        shard.object = scene.createGameObject("GlassShard");
        shard.object->setPosition(cell.centroid);
        if (MeshRenderer* renderer = shard.object->addComponent<MeshRenderer>(shardMesh))
        {
            Material material = makeLit(glm::vec3(0.75f, 0.85f, 0.92f), 0.05f, 0.0f);
            material.blend = BlendMode::Alpha;
            material.params.baseColor.a = 0.55f;
            material.flags |= MaterialTwoSided;
            material.paramsDirty = true;
            renderer->setMaterialOverride(0, material);
        }

        // Outward from the impact, not a random direction - the shot broke
        // the pane from that point, and the shards closest to it are the
        // ones that go fastest.
        const glm::vec3 fromImpact = cell.centroid - impactPoint;
        const f32 impactDistance = glm::length(fromImpact);
        const glm::vec3 blastDirection =
            impactDistance > 1.0e-4f ? fromImpact / impactDistance : frame.normal;
        const f32 speed = 1.0f + static_cast<f32>(std::rand() % 100) / 100.0f * 2.5f;
        shard.velocity = blastDirection * speed + glm::vec3(0.0f, speed * 0.35f, 0.0f);
        shard.angularVelocity = 6.0f * glm::vec3(static_cast<f32>(std::rand() % 200) / 100.0f - 1.0f,
                                                 static_cast<f32>(std::rand() % 200) / 100.0f - 1.0f,
                                                 static_cast<f32>(std::rand() % 200) / 100.0f - 1.0f);
        shards.push_back(shard);
    }
}

// Falls, spins, and stops the frame it crosses the level - a shard does not
// need to settle believably, only to stop clipping through the floor once
// it gets there. Disposed a couple of seconds later either way, resting or
// not: owner()->dispose() (see SelfDestroy.cpp) only flags the object for
// the Scene's end-of-frame sweep, so removing it from `shards` in the same
// step never touches a pointer past that.
void stepGlassShards(std::vector<GlassShard>& shards, f32 dt, const glm::vec3& gravity,
                     const TrimeshShape& level)
{
    constexpr f32 kGlassShardLifetime = 2.5f;
    for (usize i = 0; i < shards.size();)
    {
        GlassShard& shard = shards[i];
        shard.age += dt;
        if (shard.age > kGlassShardLifetime)
        {
            shard.object->dispose();
            shards[i] = shards.back();
            shards.pop_back();
            continue;
        }

        shard.velocity += gravity * dt;
        const glm::vec3 start = shard.object->position();
        const glm::vec3 end = start + shard.velocity * dt;
        const glm::vec3 step = end - start;
        const f32 stepLength = glm::length(step);

        bool resting = false;
        if (stepLength > 1.0e-6f)
        {
            Ray sweep;
            sweep.origin = start;
            sweep.direction = step / stepLength;
            TrimeshShape::RayHit hit;
            if (level.raycast(sweep, stepLength, hit))
            {
                shard.object->setPosition(hit.point + hit.normal * 0.005f);
                shard.velocity = glm::vec3(0.0f);
                shard.angularVelocity = glm::vec3(0.0f);
                resting = true;
            }
        }
        if (!resting)
        {
            shard.object->setPosition(end);
            const glm::quat spin(shard.angularVelocity * dt);
            shard.object->setRotation(glm::normalize(spin * shard.object->rotation()));
        }
        ++i;
    }
}

// Whether `zombie` can notice the player right now: inside kNoticeRange,
// inside its own forward cone (kNoticeHalfAngle either side of where it is
// actually facing), and with a clear line of sight - a wall between them
// blocks it exactly like it would a real ambush. GameObject::forward() is
// the object's local -Z; the rig's own nose faces +Z (see the lookAt()
// comments below), so the visual facing is its negation.
bool canNoticePlayer(const GameObject& zombie, const glm::vec3& playerPosition, f32 range,
                     f32 halfAngleDegrees, const TrimeshShape& level)
{
    const glm::vec3 zombiePosition = zombie.globalPosition();
    glm::vec3 toPlayer = playerPosition - zombiePosition;
    toPlayer.y = 0.0f;
    const f32 distance = glm::length(toPlayer);
    if (distance > range || distance < 1.0e-4f)
        return false;

    glm::vec3 facing = -zombie.forward();
    facing.y = 0.0f;
    if (glm::dot(facing, facing) > 1.0e-8f)
    {
        const glm::vec3 direction = toPlayer / distance;
        if (glm::dot(glm::normalize(facing), direction) < std::cos(glm::radians(halfAngleDegrees)))
            return false;
    }

    const glm::vec3 sightOrigin = zombiePosition + glm::vec3(0.0f, kNoticeEyeHeight, 0.0f);
    const glm::vec3 toTarget =
        (playerPosition + glm::vec3(0.0f, kNoticeEyeHeight, 0.0f)) - sightOrigin;
    const f32 sightDistance = glm::length(toTarget);
    if (sightDistance < 1.0e-4f)
        return true;

    Ray sight;
    sight.origin = sightOrigin;
    sight.direction = toTarget / sightDistance;
    TrimeshShape::RayHit hit;
    return !level.raycast(sight, sightDistance - 0.1f, hit);
}

// The real floor height under `position`, probed straight down against the
// level - `fallback` (the last height actually found) covers the rare frame
// where the probe finds nothing, a gap in the mesh or a step over a ledge.
f32 sampleGroundHeight(const TrimeshShape& level, const glm::vec3& position, f32 fallback)
{
    Ray probe;
    probe.origin = position + glm::vec3(0.0f, 2.0f, 0.0f);
    probe.direction = glm::vec3(0.0f, -1.0f, 0.0f);
    TrimeshShape::RayHit hit;
    return level.raycast(probe, 6.0f, hit) ? hit.point.y : fallback;
}

// Marker closest to `position` - giving up picks the nearest post, unlike a
// kill's respawn just below (furthest from the player, so the pressure moves
// somewhere new instead of coming back to a corner just cleared).
GameObject* nearestSpawn(const std::vector<GameObject*>& spawnPoints, const glm::vec3& position)
{
    GameObject* nearest = spawnPoints[1];
    f32 bestDistance = std::numeric_limits<f32>::max();
    for (usize s = 1; s < spawnPoints.size(); ++s)
    {
        const f32 candidate = glm::length(spawnPoints[s]->globalPosition() - position);
        if (candidate < bestDistance)
        {
            bestDistance = candidate;
            nearest = spawnPoints[s];
        }
    }
    return nearest;
}

} // namespace

int main(int argc, char** argv)
{
    // A release build logs warnings and errors only, which drops every
    // per-asset timing line - exactly the ones that say which part of a load
    // this level is spending its time in.
    Log::setMode(LogMode::Verbose);

    Engine engine;
    EngineConfig config;
    config.title = "Radion Zombie Night";
    if (!engine.initialize(config))
        return 1;

    // ThirdPerson reads the mouse delta every frame, unconditionally - with
    // the cursor free-roaming it hits the edge of the screen and yaw stops
    // accumulating, which is what stopped the player turning past a certain
    // point. Relative mode hides the cursor and reports motion with no
    // travel limit, the way every mouse-look game captures it.
    engine.getWindow().setRelativeMouseMode(true);

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "assets"
#endif
    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    // The zombie's model.material names its textures from the project root
    // ("assets/models/zombie/model_textures/..."), not from the asset
    // directory, so they only resolve with the root itself on the list.
    // Without it they happen to resolve when the binary is launched from the
    // root and nowhere else.
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/..");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/shaders");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/textures");
    // The curtain hung between rope_1/rope_2 wears Sponza's fabric.
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/sponza/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/zombie");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/zombie/model_textures");

    AssetManager& assets = Assets();
    (void)argc;
    (void)argv;

    // Loaded, not re-typed: every position, rotation and bone binding below
    // (the level's placement, the weapon's grip offset, the muzzle point)
    // comes straight out of this file - the scene the level import and the
    // weapon BoneAttachment were calibrated in through the editor - instead
    // of being re-authored by hand here and risking a transcription that
    // silently drifts from what was actually tuned.
    // bistro.scene.json is the full level; plane.scene.json is the same
    // markers and player over a flat plane, for testing behaviour without
    // waiting on the mesh.
    const char* kSceneFile = "/media/projectos/projects/cpp/Radion/teste/Scenes/bistro.scene.json";
    Scene scene;
    // The level is hundreds of megabytes: loading it on this thread would
    // freeze the window for the whole import. Asking for the async path
    // makes load() return with empty-but-valid mesh handles, which the
    // loading screen below then waits on.
    scene.setAsyncMeshLoad(true);
    // Physics and the collision octree below want the level's triangles on
    // the CPU as well, so keep what the load reads instead of reading it
    // again.
    assets.setRetainFileMeshData(true);
    SceneSerializer serializer;
    SceneLoadResult loadResult;
    if (!engine.presentLoadingFrame("reading scene ..."))
        return 0;
    // Same bundle the editor's Save writes into the file - without it the
    // scene's own post-process/shadow/sky settings are read and discarded,
    // and this demo runs on Engine::initialize()'s defaults instead of
    // whatever was actually authored for this level.
    const SceneRenderSettings renderSettings = engine.sceneManager().renderSettings();
    if (!serializer.load(kSceneFile, scene, loadResult, &renderSettings) || !loadResult.success())
    {
        Log::error("ZombieNight: could not load '%s'", kSceneFile);
        return 1;
    }
    if (!engine.waitForAsyncLoads("loading level"))
        return 0;
    for (const SceneDiagnostic& diagnostic : loadResult.diagnostics)
        Log::warning("ZombieNight: %s: %s", diagnostic.jsonPath.c_str(),
                     diagnostic.message.c_str());

    GameObject* levelObject = scene.findGameObject("bistro");
    if (!levelObject)
    {
        Log::error("ZombieNight: '%s' has no 'bistro' level object", kSceneFile);
        return 1;
    }

    // The spawn markers are empty nodes placed in the editor. The player
    // takes the first; the zombies take the rest, always the one furthest
    // from the player at the time.
    std::vector<GameObject*> spawnPoints;
    for (u32 i = 0; i < 4; ++i)
        if (GameObject* spawn = scene.findGameObject("start_" + std::to_string(i)))
            spawnPoints.push_back(spawn);
    if (spawnPoints.empty())
    {
        Log::error("ZombieNight: '%s' has no start_0..start_3 spawn markers", kSceneFile);
        return 1;
    }

    // The player, its rifle and the muzzle point come from the scene, not
    // from code: every offset in that little hierarchy (the BoneAttachment
    // onto b_RightHand, the grip pivot, where the barrel ends) was tuned in
    // the editor, and re-typing it here is how it drifts.
    GameObject* playerObject = scene.findGameObject("futuristic_soldier_anim");
    GameObject* weaponSocket = scene.findGameObject("arma");
    GameObject* muzzle = scene.findGameObject("mira");
    // The sphere the weapon socket was calibrated with in the editor - a 2D
    // crosshair (drawn every frame below) replaces it as the actual aim
    // marker now, so the 3D one sitting in front of the gun goes.
    if (GameObject* muzzleMarker = scene.findGameObject("Sphere"))
        muzzleMarker->setVisible(false);

    if (!playerObject || !weaponSocket || !muzzle)
    {
        Log::error("ZombieNight: '%s' is missing futuristic_soldier_anim/arma/mira - copy that "
                   "subtree over from castel.scene.json in the editor",
                   kSceneFile);
        return 1;
    }

    MeshRenderer* levelRenderer = levelObject->getComponent<MeshRenderer>();
    Animator* playerAnimator = playerObject->getComponent<Animator>();
    if (!levelRenderer || !playerAnimator)
        return 1;

    // BoneAttachment::update() (BoneAttachment.cpp) writes the bone pose with
    // setPosition()/setRotation() - local to its own parent, not global - and
    // Skeleton::evaluate() (Skeleton.cpp) hands it that pose in the
    // skeleton's own space, never multiplied by the animated GameObject's
    // world transform. "arma" saved at scene root only reads as attached
    // while the player sits near the world origin; reparenting it under the
    // player here is what turns that local bone pose into the correct world
    // position everywhere else in the level. Harmless when the scene already
    // saved it as a child.
    if (weaponSocket->parent() != playerObject)
        scene.reparent(weaponSocket, playerObject);

    // Physics wants the level's raw world-space triangles, not the GPU mesh
    // MeshRenderer already holds - baked from that same mesh through the
    // object's own loaded transform, so collision matches what is on screen
    // without a second, hand-typed copy of the position/scale to keep in
    // sync.
    // Taken from the copy the load already produced, not imported a second
    // time: re-reading this file costs as long as the first read did, and
    // would do it after the loading screen has handed over, freezing the
    // window it was there to keep alive.
    const MeshData* loadedLevelData = assets.meshData(levelRenderer->mesh());
    if (!loadedLevelData || loadedLevelData->indices.size() < 3)
    {
        Log::error("ZombieNight: could not read the level's mesh data");
        return 1;
    }
    MeshData levelData = *loadedLevelData;
    assets.releaseMeshData(levelRenderer->mesh());
    const glm::mat4 levelTransform = levelObject->globalTransform();
    for (glm::vec3& position : levelData.positions)
        position = glm::vec3(levelTransform * glm::vec4(position, 1.0f));
    assets.computeBounds(levelData);

    // ---- the glass, submesh 90 of bistro.rmesh -----------------------------
    // "LMBR_000006e_Glass_Exterior", material slot 54, confirmed against the
    // mesh's own SubMeshes chunk (52 triangles, and the only submesh using
    // that slot). Excluded from the level's own solid collision below - a
    // shatterable pane has no business fencing off a window - and given its
    // own small TrimeshShape instead, used only for the shot's own hit test
    // (see the fire/arrival blocks below), the same way the curtain gets its
    // own instead of a body in `world`.
    constexpr u32 kGlassSubMeshIndex = 90;
    constexpr u32 kGlassMaterialSlot = 54;
    bool glassShattered = false;
    std::vector<u32> collisionExclusions;
    std::vector<glm::vec3> glassPositions;
    std::vector<u32> glassLocalIndices;
    if (kGlassSubMeshIndex < levelData.submeshes.size() &&
        levelData.submeshes[kGlassSubMeshIndex].materialSlot == kGlassMaterialSlot)
    {
        collisionExclusions.push_back(kGlassSubMeshIndex);
        extractSubMesh(levelData, kGlassSubMeshIndex, glassPositions, glassLocalIndices);
    }
    else
        Log::warning("ZombieNight: bistro mesh's submesh %u is no longer the glass pane (slot "
                     "%u expected) - the shatter trigger is disabled",
                     kGlassSubMeshIndex, kGlassMaterialSlot);
    std::vector<GlassShard> glassShards;

    // Each of these walks every triangle in the level and cannot be split
    // across frames, so the loading screen goes up in front of each one
    // rather than the window sitting frozen with no explanation.
    if (!engine.presentLoadingFrame("building collision ...", 0.55f))
        return 0;
    auto phaseBegin = std::chrono::steady_clock::now();
    const std::vector<u32> collisionIndices =
        collisionIndicesExcludingSubMeshes(levelData, collisionExclusions);
    TrimeshShape level(levelData.positions.data(), static_cast<u32>(levelData.positions.size()),
                       collisionIndices.data(), static_cast<u32>(collisionIndices.size()));
    TrimeshShape glass(glassPositions.data(), static_cast<u32>(glassPositions.size()),
                       glassLocalIndices.data(), static_cast<u32>(glassLocalIndices.size()));
    Log::info("ZombieNight: trimesh over %zu triangles in %.0f ms", collisionIndices.size() / 3,
              std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - phaseBegin)
                  .count());

    // Positions are already world-space (baked above), so the octree's own
    // transform is identity - it only exists for a level mesh that still
    // lives in local space.
    if (!engine.presentLoadingFrame("building collision octree ...", 0.75f))
        return 0;
    phaseBegin = std::chrono::steady_clock::now();
    CollisionMesh levelCollisionMesh;
    levelCollisionMesh.positions = levelData.positions;
    levelCollisionMesh.indices = collisionIndices;
    TriangleOctree levelOctree;
    levelOctree.addCollisionMesh(levelCollisionMesh, glm::mat4(1.0f));
    levelOctree.build();
    Log::info("ZombieNight: collision octree in %.0f ms",
              std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - phaseBegin)
                  .count());

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -20.0f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);

    RigidBody levelBody;
    levelBody.setBodyType(BodyType::Static);
    levelBody.setPosition(glm::vec3(0.0f));

    BodyEntry levelEntry;
    levelEntry.body = &levelBody;
    levelEntry.shape = &level;
    levelEntry.friction = 0.8f;
    world.addBody(levelEntry);

    // ---- the curtain, hung between the two rope markers -------------------
    // Built the same way examples/softbody_test builds its own: a plane's
    // vertices become the particles, and the top row is pinned. What differs
    // is where that row hangs - the two markers placed in the editor decide
    // the span, so moving them there moves the curtain with no code change.
    Sheet curtain;
    // Total kg for the whole sheet, not per particle - live-tunable below
    // through SoftBody::setTotalMass() (see the "Curtain" panel), which
    // only touches invMass, so dragging it does not reset the drape.
    f32 curtainMass = 25.0f;
    GameObject* ropeLeft = scene.findGameObject("rope_1");
    GameObject* ropeRight = scene.findGameObject("rope_2");
    if (ropeLeft && ropeRight)
    {
        // Hide the marker meshes: they exist to be positioned in the editor,
        // not to be seen in the demo.
        ropeLeft->setVisible(false);
        ropeRight->setVisible(false);

        const glm::vec3 leftAnchor = ropeLeft->globalPosition();
        const glm::vec3 rightAnchor = ropeRight->globalPosition();
        const f32 span = glm::length(rightAnchor - leftAnchor);
        constexpr u32 kCurtainSegments = 24;
        constexpr f32 kCurtainDrop = 3.0f;

        MeshData rest;
        assets.buildMeshData(MeshDesc::plane(1.0f, 1.0f, kCurtainSegments, kCurtainSegments, 1.0f),
                             rest);
        curtain.mesh.indices = rest.indices;
        curtain.mesh.submeshes = rest.submeshes;
        curtain.mesh.materials = rest.materials;
        curtain.mesh.uvs = rest.uvs;
        curtain.mesh.positions.resize(rest.positions.size());

        // The unit plane lies in XZ; it is stood up so its own X runs along
        // the line between the anchors and its Z becomes the drop.
        const glm::vec3 along =
            span > 1e-4f ? (rightAnchor - leftAnchor) / span : glm::vec3(1.0f, 0.0f, 0.0f);
        for (usize i = 0; i < rest.positions.size(); ++i)
        {
            const glm::vec3& p = rest.positions[i];
            curtain.mesh.positions[i] = leftAnchor + along * ((p.x + 0.5f) * span) +
                                        glm::vec3(0.0f, -(p.z + 0.5f) * kCurtainDrop, 0.0f);
        }

        // TOTAL mass, not per particle: at 25x25 particles the softbody
        // demo's own 2 kg works out to three grams each, which is why a
        // sheet built that way drifts like paper. Heavy fabric needs both
        // the mass AND a stiffer compliance - raising mass alone against a
        // soft constraint only makes it sag further. curtainMass is the
        // "Curtain" panel's live knob for the first half of that; the
        // second (structuralCompliance/bendCompliance below) is compile-
        // time only - buildFromMesh() bakes it into rest lengths measured
        // from whatever the sheet's current shape is, so redoing it live
        // would re-baseline a drape already in progress, not just stiffen it.
        curtain.body.setParticles(curtain.mesh.positions.data(),
                                  static_cast<u32>(curtain.mesh.positions.size()), curtainMass);
        curtain.body.buildFromMesh(curtain.mesh.indices.data(),
                                   static_cast<u32>(curtain.mesh.indices.size()), 1.0e-7f, 1.0e-5f);

        // Pinned by height, not by index: the top row is whatever ended up
        // highest, and that stays true however buildPlane orders its
        // vertices.
        f32 highest = -std::numeric_limits<f32>::max();
        for (const glm::vec3& p : curtain.mesh.positions)
            highest = glm::max(highest, p.y);
        for (u32 i = 0; i < curtain.body.particleCount(); ++i)
            if (curtain.mesh.positions[i].y > highest - 1.0e-3f)
                curtain.body.setPinned(i, true);

        curtain.body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
        // Heavy cloth settles; it does not keep swinging. Without damping the
        // sheet oscillates around its rest pose forever and reads as wind.
        curtain.body.setDamping(0.05f);
        curtain.body.setMaxLinearVelocity(20.0f);
        curtain.body.setCollisionMargin(0.02f);

        assets.computeNormals(curtain.mesh);
        assets.computeBounds(curtain.mesh);
        curtain.handle = assets.createDynamicMesh(curtain.mesh);
        if (curtain.handle.valid())
        {
            curtain.object = scene.createGameObject("Curtain");
            if (MeshRenderer* renderer = curtain.object->addComponent<MeshRenderer>(curtain.handle))
            {
                // Sponza's own red curtain fabric, the same pair
                // examples/softbody_test drapes. The normal map is what makes
                // the weave read at all - a flat colour on a sheet this size
                // looks like plastic however well it hangs.
                Material material = makeLit(glm::vec3(1.0f), 0.75f, 0.0f);
                material.flags |= MaterialTwoSided;
                const TextureHandle fabric =
                    assets.loadTexture("sponza_curtain_diff.png", ColorSpace::sRGB);
                const TextureHandle fabricNormal =
                    assets.loadTexture("sponza_curtain_ddn.tga", ColorSpace::Linear);
                if (fabric.valid())
                    material.textures[SlotAlbedo].texture = fabric;
                if (fabricNormal.valid())
                    material.textures[SlotNormal].texture = fabricNormal;
                renderer->setMaterialOverride(0, material);
            }
        }
        else
            Log::error("ZombieNight: could not upload the curtain");
    }
    else
        Log::warning("ZombieNight: no rope_1/rope_2 markers - no curtain");

    // ---- the zombies ------------------------------------------------------
    // Mesh, skeleton and clips are loaded once and shared: every zombie gets
    // its own Animator, all of them bound to the same set.
    if (!engine.presentLoadingFrame("loading zombies ...", 0.9f))
        return 0;
    const MeshHandle zombieMesh = assets.createMesh(MeshDesc::fromFile("model.rmesh"));
    const AnimationSetHandle zombieAnims = Animations().loadFromFiles(
        "model.rskel",
        {"zombie_standup.ranim", "zombie_walk.ranim", "zombie_attack.ranim", "zombie_run.ranim"});
    if (!zombieMesh.valid() || !zombieAnims.valid())
    {
        Log::error("ZombieNight: could not load the zombie mesh/skeleton/clips");
        return 1;
    }

    // Held onto directly, not just played by name: Reviving and BlendToWalk
    // sample frame 0 as a blend TARGET before the layer is asked to play it,
    // and AnimationLayer has no "blend from an arbitrary pose" of its own.
    const AnimationClip* standupClip = nullptr;
    const AnimationClip* walkClip = nullptr;
    const AnimationClip* runClip = nullptr;
    if (const AnimationSet* set = Animations().get(zombieAnims))
        for (const AnimationClip& clip : set->clips)
        {
            if (clip.name() == "zombie_standup")
                standupClip = &clip;
            else if (clip.name() == "zombie_walk")
                walkClip = &clip;
            else if (clip.name() == "zombie_run")
                runClip = &clip;
        }
    if (!standupClip || !walkClip)
    {
        Log::error("ZombieNight: zombie_standup/zombie_walk not found in the loaded set");
        return 1;
    }
    // Not fatal: without it every zombie is simply a walker.
    if (!runClip)
        Log::warning("ZombieNight: zombie_run not in the set - no runners");

    // Its own set, kept apart from the chasers' three: this clip's file name
    // carries a space and its baked-in clip name need not match it, so the
    // name to play is read back from what actually loaded rather than
    // assumed from the path.
    const AnimationSetHandle zombieIdleAnims =
        Animations().loadFromFiles("model.rskel", {"zombie idle.ranim"});
    std::string zombieIdleClipName;
    if (const AnimationSet* set = Animations().get(zombieIdleAnims))
        if (!set->clips.empty())
            zombieIdleClipName = set->clips.front().name();
    if (zombieIdleClipName.empty())
        Log::warning("ZombieNight: 'zombie idle.ranim' did not load - the wall zombie will not "
                     "animate");

    // ---- the AI world -----------------------------------------------------
    // The level's own NavMeshSurface, baked in the editor. Whatever it holds
    // is what the zombies walk: no waypoints placed by hand, no straight-line
    // chase written here.
    NavMeshSurface* navSurface = levelObject->getComponent<NavMeshSurface>();
    if (!navSurface || !navSurface->built())
    {
        Log::error("ZombieNight: '%s' has no baked NavMeshSurface - bake it in the editor and "
                  "save, or Save Baked... to a .rnav beside the scene",
                  kSceneFile);
        return 1;
    }
    Log::info("ZombieNight: navmesh ready, %zu surface triangles",
              navSurface->navMesh().debugTriangles().size() / 3);

    AI::NavMeshBehavior::Settings navSettings;
    navSettings.turnRate = kPathfindTurnRate;
    navSettings.goalRadius = kGoalRadius;
    navSettings.avoidDistance = kAvoidDistance;
    AI::NavMeshBehavior navBehavior(navSurface->navMesh(), navSettings);

    AI::World aiWorld;
    AI::Group* horde = new AI::Group(aiWorld);
    aiWorld.add(*horde);

    // One shape shared by every zombie - the world only reads it, and they
    // are all the same size. Centred on the body's middle, so the capsule
    // stands on the feet the object's own origin sits at.
    constexpr f32 kZombieCapsuleRadius = 0.35f;
    constexpr f32 kZombieCapsuleHalfHeight = 0.55f;
    constexpr f32 kZombieCapsuleCenter = kZombieCapsuleRadius + kZombieCapsuleHalfHeight;
    CapsuleShape zombieCapsule(kZombieCapsuleRadius, kZombieCapsuleHalfHeight);

    // start_0 is the player's; every other marker gets a zombie, lying there
    // until the player wanders close enough to wake it.
    // A deque, not a vector: each Zombie owns a RigidBody the physics world
    // keeps a raw pointer to, so growing the container must never move one.
    std::deque<Zombie> zombies;
    for (usize i = 1; i < spawnPoints.size(); ++i)
    {
        Zombie zombie;
        zombie.object = scene.createGameObject("Zombie " + std::to_string(i));
        zombie.object->addComponent<MeshRenderer>(zombieMesh);
        zombie.object->setScale(glm::vec3(kZombieScale));
        // The marker's own Y is authored, not measured against the mesh -
        // bistro's markers all sit at a flat, nominal height that does not
        // actually track the floor underneath every one of them. Sampling
        // against `level` here is what Lying stands on, the same probe
        // Chasing/Returning already use every step.
        const glm::vec3 markerPosition = spawnPoints[i]->globalPosition();
        const f32 floorY = sampleGroundHeight(level, markerPosition, markerPosition.y);
        zombie.object->setPosition(glm::vec3(markerPosition.x, floorY, markerPosition.z));
        // The marker's own facing, or canNoticePlayer()'s forward cone has
        // nothing to test until the first time it turns to chase.
        zombie.object->setRotation(spawnPoints[i]->globalRotation());
        zombie.groundY = floorY;
        zombie.animator = zombie.object->addComponent<Animator>();
        zombie.animator->bind(zombieAnims);
        // Frame 0 of the standup clip IS a lying pose - that clip's whole job
        // is rising out of one - so holding it paused there is the "asleep"
        // pose, no separate idle clip needed.
        zombie.animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
        zombie.animator->layer(0).setPaused(true);
        zombies.push_back(std::move(zombie));

        // Added after the move: the world stores the address of the body that
        // actually lives in the deque, not of the local that fed it.
        Zombie& placed = zombies.back();

        // The AI side. Movement scalars keep it on the ground plane, the way
        // ai_squad's own ground squad does; the walker/runner speed is set
        // when it wakes, since the gait is not chosen yet here.
        AI::Entity::Settings entitySettings;
        entitySettings.type = 1;
        entitySettings.senseRange = kNoticeRange;
        entitySettings.maxVelocityChange = 0.5f;
        entitySettings.maxSpeed = kRunSpeed;
        entitySettings.desiredSpeed = kChaseSpeed;
        entitySettings.radius = kZombieCapsuleRadius;
        entitySettings.moveXScalar = entitySettings.moveZScalar = 1.0f;
        entitySettings.moveYScalar = 0.0f;
        placed.entity = new AI::SquadMemberEntity(aiWorld, entitySettings);
        placed.entity->setPosition(placed.object->globalPosition());
        placed.entity->setGoalRadius(kGoalRadius);
        placed.entity->addBehavior(navBehavior);
        horde->add(*placed.entity);

        if (const Skeleton* skeleton = placed.animator->skeleton())
            if (!placed.ragdoll.build(*skeleton))
                Log::warning("ZombieNight: no humanoid rig - zombie %zu will not ragdoll", i);
        placed.body.setBodyType(BodyType::Kinematic);
        placed.body.setPosition(placed.object->globalPosition() +
                                glm::vec3(0.0f, kZombieCapsuleCenter, 0.0f));
        placed.body.calculateDerivedData();
        BodyEntry entry;
        entry.body = &placed.body;
        entry.shape = &zombieCapsule;
        placed.bodyId = world.addBody(entry);
    }

    // The zombie_idle marker is scenery, not a threat: one more of the same
    // mesh stood where the editor placed it, looping its idle clip and left
    // out of the chase entirely - until it is shot, when it drops into a
    // ragdoll and stays one.
    GameObject* idler = nullptr;
    Animator* idleAnimator = nullptr;
    Ragdoll idleRagdoll;
    bool idlerDead = false;
    RigidBody idlerBody;
    u32 idlerBodyId = 0xFFFFFFFFu;
    if (GameObject* idleMarker = scene.findGameObject("zombie_idle"))
    {
        idleMarker->setVisible(false);
        idler = scene.createGameObject("Zombie Idle");
        idler->addComponent<MeshRenderer>(zombieMesh);
        idler->setScale(glm::vec3(kZombieScale));
        idler->setPosition(idleMarker->globalPosition());
        idler->setRotation(idleMarker->globalRotation());
        idleAnimator = idler->addComponent<Animator>();
        idleAnimator->bind(zombieIdleAnims);
        if (!zombieIdleClipName.empty())
            idleAnimator->layer(0).play(zombieIdleClipName, PlayMode::Loop, 0.0f);
        if (const Skeleton* skeleton = idleAnimator->skeleton())
            if (!idleRagdoll.build(*skeleton))
                Log::warning("ZombieNight: no humanoid rig on the zombie - it will not ragdoll");

        idlerBody.setBodyType(BodyType::Kinematic);
        idlerBody.setPosition(idler->globalPosition() +
                              glm::vec3(0.0f, kZombieCapsuleCenter, 0.0f));
        idlerBody.calculateDerivedData();
        BodyEntry idlerEntry;
        idlerEntry.body = &idlerBody;
        idlerEntry.shape = &zombieCapsule;
        idlerBodyId = world.addBody(idlerEntry);
    }

    scene.update(0.0f);

    // The capsule stands 2*(radius + height/2) tall, so this is 1.8m of
    // character 0.6m across. The bistro's gaps between tables and its
    // doorways are what set the width: a full metre wide snagged on them.
    constexpr f32 kCharacterRadius = 0.20f;
    constexpr f32 kCharacterHeight = 1.20f;
    constexpr f32 kCharacterStepOffset = 0.35f;
    // Collide-and-slide against the level's TrimeshShape directly (see
    // castle_character), not a Dynamic body in `world`: no broadphase pair,
    // no contact manifold, no solver iteration at the physics world's fixed
    // 120 Hz step - one swept-ellipsoid move per rendered frame instead. The
    // previous CharacterRigidBody paid the full rigid-body pipeline every
    // physics tick against a level this dense, and its plain "steepest
    // manifold" ground test (CharacterRigidBody.cpp's postSimulation(), no
    // step-offset) is what let the bistro's fine detail geometry snag it.
    CharacterBody character;
    character.setShape(kCharacterRadius, kCharacterHeight);
    character.setStepOffset(kCharacterStepOffset);
    character.setSlopeLimit(45.0f);
    character.setGravity(-20.0f);
    character.setMaxFallSpeed(-50.0f);

    // start_0 is the player's, leaving the rest for the zombies. Raised a
    // few units so the fall settles it onto the real floor instead of
    // trusting the marker's own Y to already sit exactly on it.
    const glm::vec3 authoredSpawn = spawnPoints[0]->globalPosition();
    const glm::vec3 spawn = authoredSpawn + glm::vec3(0.0f, 4.0f, 0.0f);
    character.teleport(spawn);

    scene.rebuildStaticIndex();

    // The loaded scene already carries its own sun ("Sun" in castel.scene.
    // json) - only its shadow flag needs confirming, not a second light on
    // top of it.
    if (GameObject* sunObject = scene.findGameObject("Sun"))
        if (DirectionalLight* sun = sunObject->getComponent<DirectionalLight>())
            sun->setCastShadows(true);

    // bistro.scene.json's own "renderSettings.cascadeShadows.enabled" is
    // false - saved that way from an editor session with shadow preview off
    // - and SceneManager::renderSettings() binds this demo's cascades
    // directly to that scene, so loading it inherited the toggle. Forced
    // back on here rather than hand-edited in the JSON: every other tuned
    // cascade value (distance, bias, blur, split offsets) stays exactly as
    // authored.
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        shadows->enabled = true;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    const f32 worldRadius = glm::length(levelData.bounds.max - levelData.bounds.min);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, glm::max(worldRadius * 4.0f, 100.0f));
    scene.setActiveCamera(camera);

    // The follow, the mouse-look and the swept-sphere wall collision all live
    // in ThirdPerson itself now - see CameraControllers.h - so this demo only
    // has to point it at the player and hand it the same collision octree
    // the level's TrimeshShape was built alongside.
    ThirdPerson* thirdPerson = cameraObject->addComponent<ThirdPerson>();
    thirdPerson->setTarget(playerObject);
    thirdPerson->setDistance(6.0f);
    thirdPerson->setDistanceLimits(2.0f, 15.0f); // matches the "camera distance" slider's own range
    thirdPerson->setHeightOffset(1.6f);
    thirdPerson->setLookSpeed(0.06f); // default (0.15) turned the view far too fast
    thirdPerson->setCollisionOctree(&levelOctree);
    thirdPerson->setCollisionRadius(0.25f);
    thirdPerson->snap();

    // The bolt: a plain Beam, world-space start/end set fresh on every shot -
    // it does not need to live under any particular parent, only fire()'s
    // own points matter (see Beam.h).
    GameObject* boltObject = scene.createGameObject("Bolt");
    Beam* bolt = boltObject->addComponent<Beam>();
    bolt->setWidth(0.04f);
    bolt->setSegmentLength(1.5f);
    bolt->setColor(Color(140, 220, 255, 255), Color(80, 180, 255, 0));
    bolt->setTravelTime(0.12f);
    bolt->setAdditive(true);
    bolt->setDepthTest(true);

    // Muzzle flash: lives on "mira" itself, already tracking the weapon's
    // muzzle point through soldier_weapon -> arma's BoneAttachment. Two
    // frames (Flash1_1/Flash1_2), alternated per shot for a bit of variety -
    // Billboard has no atlas for two separate files, only one sheet, so this
    // just swaps the whole texture by hand instead.
    const TextureHandle muzzleFlashTextures[2] = {
        assets.loadTexture("images/Flash1_1.png", ColorSpace::sRGB, false),
        assets.loadTexture("images/Flash1_2.png", ColorSpace::sRGB, false)};
    Billboard* muzzleFlash = muzzle->addComponent<Billboard>();
    muzzleFlash->setMode(BillboardMode::Free);
    muzzleFlash->setSize(0.35f, 0.35f);
    muzzleFlash->setAdditive(true);
    muzzleFlash->setDepthTest(true);
    muzzleFlash->setActive(false);

    const MeshHandle boltMesh = assets.createSphere(0.05f, 6, 8);
    GameObject* boltVisual = scene.createGameObject("BoltVisual");
    if (MeshRenderer* boltRenderer = boltVisual->addComponent<MeshRenderer>(boltMesh))
    {
        Material boltMaterial = makeLit(glm::vec3(0.55f, 0.85f, 1.0f), 0.3f, 0.0f);
        boltMaterial.params.emissive = glm::vec4(0.4f, 0.75f, 1.0f, 1.0f);
        boltMaterial.paramsDirty = true;
        boltRenderer->setMaterialOverride(0, boltMaterial);
    }
    boltVisual->setVisible(false);

    s32 decalBulletHole = -1;
    s32 decalBlood = -1;
    if (DecalSystem* decals = engine.decals())
    {
        decalBulletHole = decals->addProcedural(DecalSystem::Procedural::BulletHole, 1u);
        decalBlood = decals->addProcedural(DecalSystem::Procedural::Blood, 2u);
    }
    std::deque<BloodSplash> bloodSplashes;

    bool showCapsule = true;
    bool showGroundNormal = true;
    bool showColliders = false;
    f32 moveSpeed = 6.0f;
    f32 runSpeed = 12.0f;
    f32 jumpSpeed = 8.0f;
    f32 maxSlopeAngle = 45.0f;
    f32 characterRadius = kCharacterRadius;
    f32 characterHeight = kCharacterHeight;
    f32 characterStepOffset = kCharacterStepOffset;
    f32 cameraDistance = thirdPerson->distance();
    f32 cameraHeight = thirdPerson->heightOffset();
    f32 cameraRadius = thirdPerson->collisionRadius();
    f32 cameraLookSpeed = thirdPerson->lookSpeed();
    bool cameraCollide = true;
    bool mouseCaptured = true;
    // AI::Entity::setDesiredSpeed()/setMaxSpeed() (Entity.h) are live setters
    // now - reapplied every Chasing/Returning step below, so these are the
    // actual travel speed and the primary knob for the reported sliding.
    f32 zombieChaseSpeed = kChaseSpeed;
    f32 zombieRunSpeed = kRunSpeed;
    // The clip's own playback rate, independent of the above - only needed
    // if the two still disagree once the travel speed is dialled in.
    f32 zombieWalkPlaybackSpeed = kWalkPlaybackSpeed;
    f32 zombieRunPlaybackSpeed = kRunPlaybackSpeed;

    u32 muzzleFlashFrame = 0;
    f32 muzzleFlashTimer = 0.0f;
    bool wasBoltFiring = false;
    bool pendingHit = false;
    glm::vec3 pendingHitPoint(0.0f);
    glm::vec3 pendingHitNormal(0.0f, 1.0f, 0.0f);
    u32 pendingHitBody = 0xFFFFFFFFu;
    // The curtain is cloth, not a body in `world` - a shot that lands on it
    // is found by raycasting its own current triangles directly (see the
    // fire block below), so it needs its own pending state.
    bool pendingHitCurtain = false;
    glm::vec3 pendingHitCurtainPoint(0.0f);
    glm::vec3 pendingHitCurtainNormal(0.0f, 1.0f, 0.0f);
    // The pane is part of the level's own Trimesh (world.raycast() already
    // stops on it), but WorldRayHit carries no triangle - identifying it as
    // glass specifically, not just wall, needs the second, direct raycast
    // below that does return one.
    bool pendingHitGlass = false;
    glm::vec3 pendingHitGlassPoint(0.0f);
    glm::vec3 pendingHitGlassNormal(0.0f, 1.0f, 0.0f);
    glm::vec3 boltStart(0.0f);
    glm::vec3 boltEnd(0.0f);
    f32 boltElapsed = 0.0f;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // TAB releases the OS cursor to tweak the ImGui panels below - while
        // captured it is hidden and locked to the window, so there is no
        // cursor to click a slider with.
        // Engine-level (Engine.h) - flip() simply skips compositing ImGui's
        // draw data this frame, everything below stays hands-off and keeps
        // calling ImGui::Begin()/SliderFloat() exactly as if it were visible.
        if (Input::isKeyPressed(KEY_F5))
            engine.setImGuiVisible(!engine.imGuiVisible());

        if (Input::isKeyPressed(KEY_TAB))
        {
            mouseCaptured = !mouseCaptured;
            engine.getWindow().setRelativeMouseMode(mouseCaptured);
            // With the cursor free, moving it to reach a slider still
            // generates the motion events getMouseDelta() reads - pausing
            // the component itself is what actually stops the look/orbit,
            // not just hiding the effect of WASD below.
            thirdPerson->setActive(mouseCaptured);
        }

        // ThirdPerson::onUpdate() (called from scene.update() below) already
        // reads the mouse delta and accumulates its own yaw - movement only
        // needs to read it back to know which way the player is facing.
        // orbitOffset(yaw, 0) (CameraControllers.cpp) is aimPoint -> camera,
        // so the camera itself looks the other way: forward is its negation,
        // not orbitOffset directly.
        const f32 yaw = glm::radians(thirdPerson->yaw());
        const glm::vec3 forward(-std::sin(yaw), 0.0f, -std::cos(yaw));
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        // `forward` is flat on purpose - it also drives WASD, and walking
        // should not tilt just because the mouse looked up. The shot itself
        // needs the camera's actual pitch too, or it fires level no matter
        // where the crosshair is aimed.
        const f32 pitch = glm::radians(thirdPerson->pitch());
        const glm::vec3 aimDirection(-std::cos(pitch) * std::sin(yaw), -std::sin(pitch),
                                     -std::cos(pitch) * std::cos(yaw));
        // With the mouse released for the panels, WASD/SPACE tweak sliders'
        // neighbouring text fields instead of the player - the character
        // holds still until the mouse is captured again.
        glm::vec3 direction(0.0f);
        if (mouseCaptured)
        {
            if (Input::isKeyDown(KEY_W))
                direction += forward;
            if (Input::isKeyDown(KEY_S))
                direction -= forward;
            if (Input::isKeyDown(KEY_D))
                direction += right;
            if (Input::isKeyDown(KEY_A))
                direction -= right;
            if (glm::dot(direction, direction) > 0.0f)
                direction = glm::normalize(direction);
        }
        const f32 speed = Input::isKeyDown(KEY_LEFT_SHIFT) ? runSpeed : moveSpeed;
        const bool jumpPressed = mouseCaptured && Input::isKeyPressed(KEY_SPACE);

        // Live, every frame, not just on fire - this is both the crosshair's
        // "where would it land" preview and, on the frame the trigger is
        // actually pulled below, the shot's own hit test. One raycast serves
        // both instead of firing it twice.
        const glm::vec3 muzzlePosition = muzzle->globalPosition();
        Ray aimRay;
        aimRay.origin = muzzlePosition;
        aimRay.direction = aimDirection;
        Physics::WorldRayHit aimHit;
        const bool aimDidHit =
            mouseCaptured && world.raycast(aimRay, 200.0f, Physics::QueryFilter(), aimHit);

        if (mouseCaptured && Input::isMousePressed(LEFT))
        {
            playerAnimator->play("stand_fire_one_shot", PlayMode::Once, 0.08f);

            // The curtain carries no body in `world` - raycasting its own
            // current triangles is the only way to tell the bolt stopped on
            // the fabric instead of passing through to whatever is behind
            // it. Capped to the level/zombie hit's own distance (or 200m
            // with none), so a curtain further away than that hit - behind
            // a wall, say - never wins the test it has no business winning.
            bool curtainDidHit = false;
            TrimeshShape::RayHit curtainHit;
            if (curtain.handle.valid() && !curtain.mesh.positions.empty())
            {
                TrimeshShape curtainShape(
                    curtain.mesh.positions.data(), static_cast<u32>(curtain.mesh.positions.size()),
                    curtain.mesh.indices.data(), static_cast<u32>(curtain.mesh.indices.size()));
                curtainDidHit = curtainShape.raycast(aimRay, aimDidHit ? aimHit.distance : 200.0f,
                                                     curtainHit);
            }

            pendingHitCurtain = curtainDidHit;
            pendingHitCurtainPoint = curtainHit.point;
            pendingHitCurtainNormal = curtainHit.normal;

            // The pane is excluded from the level's own solid collision (see
            // where `level`/`glass` are built), so world.raycast() above
            // never stops on it at all - this is its own dedicated shape,
            // the same treatment the curtain gets and for the same reason.
            bool glassDidHit = false;
            TrimeshShape::RayHit glassHit;
            if (!glassShattered)
                glassDidHit =
                    glass.raycast(aimRay, aimDidHit ? aimHit.distance : 200.0f, glassHit);

            pendingHitGlass = glassDidHit;
            pendingHitGlassPoint = glassHit.point;
            pendingHitGlassNormal = glassHit.normal;

            pendingHit = aimDidHit && !curtainDidHit && !glassDidHit;
            pendingHitPoint = aimHit.point;
            pendingHitNormal = aimHit.normal;
            pendingHitBody = aimHit.body;

            boltStart = muzzlePosition;
            if (glassDidHit)
                boltEnd = glassHit.point;
            else if (curtainDidHit)
                boltEnd = curtainHit.point;
            else
                boltEnd = aimDidHit ? aimHit.point : aimRay.at(200.0f);
            boltElapsed = 0.0f;
            bolt->setPoints(boltStart, boltEnd);
            bolt->fire();
            boltVisual->setVisible(true);
            boltVisual->setPosition(boltStart);

            muzzleFlash->setTexture(muzzleFlashTextures[muzzleFlashFrame]);
            muzzleFlashFrame = (muzzleFlashFrame + 1) % 2;
            muzzleFlash->setActive(true);
            muzzleFlashTimer = 0.06f;
        }
        if (muzzleFlashTimer > 0.0f)
        {
            muzzleFlashTimer -= dt;
            if (muzzleFlashTimer <= 0.0f)
                muzzleFlash->setActive(false);
        }
        // The decal/debris/light land the instant the bolt's head actually
        // reaches its target, not the instant the trigger was pulled -
        // isFiring() going false is that arrival (see Beam::setTravelTime()).
        const bool boltFiring = bolt->isFiring();
        if (boltFiring)
        {
            boltElapsed += dt;
            const f32 t = glm::clamp(boltElapsed / bolt->travelTime(), 0.0f, 1.0f);
            const glm::vec3 boltPosition = glm::mix(boltStart, boltEnd, t);
            boltVisual->setPosition(boltPosition);
        }
        if (wasBoltFiring && !boltFiring)
        {
            boltVisual->setVisible(false);
            if (pendingHit)
            {
                // Which body the ray actually stopped on, not how close the
                // impact happened to land: a distance test cannot tell a
                // zombie from the wall right behind him, and the ray already
                // answered that question exactly. Decided before the decal/
                // particle choice below, which needs it - flesh bleeds,
                // stone sparks.
                const bool hitIdler =
                    idler && !idlerDead && idleRagdoll.valid() && pendingHitBody == idlerBodyId;
                Zombie* hitZombie = nullptr;
                for (Zombie& zombie : zombies)
                    if (!zombie.dead && pendingHitBody == zombie.bodyId)
                    {
                        hitZombie = &zombie;
                        break;
                    }
                const bool hitFlesh = hitIdler || hitZombie != nullptr;

                if (hitFlesh)
                    spawnBloodSplash(bloodSplashes, world, pendingHitPoint, pendingHitBody, 8u);
                else if (decalBulletHole >= 0)
                    if (DecalSystem* decals = engine.decals())
                        decals->placeOnSurface(pendingHitPoint, pendingHitNormal, decalBulletHole,
                                               0.35f, 0.05f, 0.0f);
                ParticleEffectPool::getSingleton().spawn(
                    hitFlesh ? ParticleEffect::presetBlood() : ParticleEffect::presetBulletImpact(),
                    24, pendingHitPoint, pendingHitNormal);

                if (hitIdler)
                {
                    // Spawned out of whatever pose the idle clip is holding
                    // right now, so the fall starts from where he visibly
                    // stood rather than from a bind pose snap.
                    idleRagdoll.activate(world, idleAnimator->globalPose(),
                                         idleAnimator->localPose(), idler->globalTransform());
                    idleAnimator->setPoseEditMode(true);
                    idlerDead = true;
                }
                if (hitZombie)
                {
                    Zombie& zombie = *hitZombie;
                    zombie.dead = true;
                    zombie.deadTimer = 0.0f;
                    // Spawned out of whatever pose the shot caught it in -
                    // mid-stride, mid-swing - so the fall carries the motion
                    // it had instead of snapping to a bind pose.
                    if (zombie.ragdoll.valid())
                    {
                        zombie.ragdoll.activate(world, zombie.animator->globalPose(),
                                                zombie.animator->localPose(),
                                                zombie.object->globalTransform());
                        zombie.animator->setPoseEditMode(true);
                    }
                    else
                        zombie.animator->layer(0).setSpeed(0.0f);
                }

                GameObject* flash = scene.createGameObject("ImpactLight");
                flash->setPosition(pendingHitPoint + pendingHitNormal * 0.05f);
                PointLight* light = flash->addComponent<PointLight>();
                light->setColor(glm::vec3(0.5f, 0.8f, 1.0f));
                light->setIntensity(6.0f);
                light->setRange(2.5f);
                flash->addComponent<SelfDestroy>()->setLifetime(0.12f);

                pendingHit = false;
            }
            if (pendingHitCurtain)
            {
                ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 24,
                                                         pendingHitCurtainPoint,
                                                         pendingHitCurtainNormal);
                // Cut loose, not killed: the pinned top row is what was
                // holding it up - dropping every pin lets gravity take the
                // whole sheet down, the same solver still running it after.
                for (u32 i = 0; i < curtain.body.particleCount(); ++i)
                    if (curtain.body.pinned(i))
                        curtain.body.setPinned(i, false);

                GameObject* flash = scene.createGameObject("ImpactLight");
                flash->setPosition(pendingHitCurtainPoint + pendingHitCurtainNormal * 0.05f);
                PointLight* light = flash->addComponent<PointLight>();
                light->setColor(glm::vec3(0.5f, 0.8f, 1.0f));
                light->setIntensity(6.0f);
                light->setRange(2.5f);
                flash->addComponent<SelfDestroy>()->setLifetime(0.12f);

                pendingHitCurtain = false;
            }
            if (pendingHitGlass)
            {
                ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 24,
                                                         pendingHitGlassPoint,
                                                         pendingHitGlassNormal);
                // The engine's own submesh-hiding path (MeshRenderer.cpp),
                // not a transparent material standing in for it - this pulls
                // the pane out of RenderList entirely rather than asking the
                // alpha-blend pass to draw nothing every frame for it.
                levelRenderer->setHiddenSubmeshes({kGlassSubMeshIndex});
                spawnGlassShards(scene, assets, glassPositions, pendingHitGlassNormal,
                                 pendingHitGlassPoint, 22u, glassShards);
                glassShattered = true;

                GameObject* flash = scene.createGameObject("ImpactLight");
                flash->setPosition(pendingHitGlassPoint + pendingHitGlassNormal * 0.05f);
                PointLight* light = flash->addComponent<PointLight>();
                light->setColor(glm::vec3(0.5f, 0.8f, 1.0f));
                light->setIntensity(6.0f);
                light->setRange(2.5f);
                flash->addComponent<SelfDestroy>()->setLifetime(0.12f);

                pendingHitGlass = false;
            }
        }
        wasBoltFiring = boltFiring;

        if (Input::isKeyPressed(KEY_R))
        {
            character.teleport(spawn);
            thirdPerson->snap();
        }

        // CharacterBody owns gravity and jump itself (see CharacterBody.h) -
        // setMoveInput() only ever carries the horizontal target, and jump()
        // is a no-op while airborne, so no grounded check is needed here.
        character.setMoveInput(speed * direction);
        if (jumpPressed)
            character.jump(jumpSpeed);
        character.update(dt, level, glm::mat4(1.0f));

        // The zombies/idler bodies still live here, kinematic capsules the
        // shot's raycast identifies by id - the player no longer has a body
        // in `world` at all, so this is their step alone now.
        world.update(dt);

        // The cloth runs on its own fixed step, like the rigid world above -
        // a variable frame time makes a solver this stiff visibly jitter.
        if (curtain.handle.valid())
        {
            constexpr f32 kClothStep = 1.0f / 120.0f;
            constexpr u32 kClothIterations = 8;
            f32 remaining = dt;
            while (remaining > 0.0f)
            {
                curtain.body.step(glm::min(remaining, kClothStep), kClothIterations);
                remaining -= kClothStep;
            }
            uploadSheet(assets, curtain);
        }

        stepBloodSplashes(bloodSplashes, dt, engine.decals(), decalBlood);
        stepGlassShards(glassShards, dt, world.gravity(), level);

        // ---- the zombies ---------------------------------------------------
        // The port's own state machine, one instance per zombie. Everything
        // it touches - Animator::setPoseEditMode()/setBoneLocalPose(),
        // AnimationLayer::play() - is the same machinery zombie_encounter
        // exercises; this just runs several of them off the same player.
        // The dead one is driven entirely by the solver from here on: read
        // the bodies back onto the bones every frame, forever. No revive.
        if (idlerDead)
        {
            std::vector<LocalPose> pose = idleAnimator->localPose();
            idleRagdoll.writePose(pose);
            for (u32 i = 0; i < pose.size(); ++i)
                idleAnimator->setBoneLocalPose(i, pose[i]);
        }

        const glm::vec3 playerPosition = character.position();
        // Steering, routing and avoidance for the whole horde, in one call.
        aiWorld.iterate(dt);
        for (Zombie& zombie : zombies)
        {
            if (zombie.dead)
            {
                // Driven by the solver while it falls: the bodies are read
                // back onto the bones every frame until it is recycled.
                if (zombie.ragdoll.active())
                {
                    std::vector<LocalPose> pose = zombie.animator->localPose();
                    zombie.ragdoll.writePose(pose);
                    for (u32 i = 0; i < pose.size(); ++i)
                        zombie.animator->setBoneLocalPose(i, pose[i]);
                }

                zombie.deadTimer += dt;
                if (zombie.deadTimer < kRespawnDelay)
                    continue;

                if (zombie.ragdoll.active())
                    zombie.ragdoll.deactivate();

                // Furthest marker from the player, so the next one never
                // gets up in the spot just cleared.
                const GameObject* furthest = spawnPoints[0];
                f32 bestDistance = -1.0f;
                for (usize s = 1; s < spawnPoints.size(); ++s)
                {
                    const f32 candidate =
                        glm::length(spawnPoints[s]->globalPosition() - playerPosition);
                    if (candidate > bestDistance)
                    {
                        bestDistance = candidate;
                        furthest = spawnPoints[s];
                    }
                }

                // Back to Lying, which plays the standup clip - and that one
                // needs no walk offset, but still the real floor: the
                // marker's own Y is only nominal (see the spawn loop above).
                const glm::vec3 markerPosition = furthest->globalPosition();
                const f32 floorY = sampleGroundHeight(level, markerPosition, markerPosition.y);
                const glm::vec3 respawn(markerPosition.x, floorY, markerPosition.z);
                zombie.object->setPosition(respawn);
                zombie.object->setRotation(furthest->globalRotation());
                zombie.groundY = floorY;
                // The AI side has to be teleported with it, or it carries on
                // steering from where the corpse fell.
                zombie.entity->setPosition(respawn);
                zombie.entity->setVelocity(glm::vec3(0.0f));
                zombie.entity->setGoal(respawn);
                zombie.animator->setPoseEditMode(false);
                zombie.animator->layer(0).setSpeed(1.0f);
                zombie.animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
                zombie.animator->layer(0).setPaused(true);
                zombie.state = ZombieState::Lying;
                zombie.dead = false;
                zombie.deadTimer = 0.0f;
                zombie.loseTimer = 0.0f;
                zombie.returnSpawn = nullptr;
                continue;
            }

            const glm::vec3 zombiePosition = zombie.object->globalPosition();
            glm::vec3 toPlayer = playerPosition - zombiePosition;
            toPlayer.y = 0.0f;
            const f32 distance = glm::length(toPlayer);

            switch (zombie.state)
            {
            case ZombieState::Lying:
                if (canNoticePlayer(*zombie.object, playerPosition, kNoticeRange, kNoticeHalfAngle,
                                    level))
                {
                    // Pause only freezes the layer's own time, not whether it
                    // gets applied - Animator::update() would resample the
                    // held clip every frame and stomp the blend before it
                    // ever reached the screen. Pose-edit mode is what stops
                    // that.
                    // Which gait this one wakes up with, decided here and
                    // held until it dies. The AI's own desired speed follows
                    // it, so the routing moves the body at the pace the clip
                    // is playing.
                    zombie.runner = runClip != nullptr && (std::rand() % 2) == 0;
                    zombie.entity->setDesiredSpeed(zombie.runner ? zombieRunSpeed : zombieChaseSpeed);
                    zombie.entity->setMaxSpeed(zombieRunSpeed);
                    zombie.entity->setPosition(zombie.object->globalPosition());
                    zombie.animator->setPoseEditMode(true);
                    zombie.blendFrom = zombie.animator->localPose();
                    zombie.blendTo = zombie.blendFrom;
                    standupClip->sample(0.0f, zombie.blendTo);
                    zombie.blendTimer = 0.0f;
                    zombie.state = ZombieState::Reviving;
                }
                break;

            case ZombieState::Reviving:
            case ZombieState::BlendToWalk:
            {
                const f32 duration = zombie.state == ZombieState::Reviving ? kReviveBlendDuration
                                                                           : kWalkBlendDuration;
                zombie.blendTimer += dt;
                const f32 t = glm::clamp(zombie.blendTimer / duration, 0.0f, 1.0f);
                std::vector<LocalPose> pose(zombie.blendFrom.size());
                for (usize i = 0; i < pose.size(); ++i)
                    pose[i] = lerpPose(zombie.blendFrom[i], zombie.blendTo[i], t);
                for (u32 i = 0; i < pose.size(); ++i)
                    zombie.animator->setBoneLocalPose(i, pose[i]);

                if (t >= 1.0f)
                {
                    // The blend landed exactly on the target clip's frame 0,
                    // so starting it from time 0 here is seamless rather than
                    // a second snap.
                    zombie.animator->setPoseEditMode(false);
                    if (zombie.state == ZombieState::Reviving)
                    {
                        zombie.animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
                        zombie.animator->layer(0).setPaused(false);
                        zombie.state = ZombieState::StandingUp;
                    }
                    else
                    {
                        zombie.animator->layer(0).play(
                            zombie.runner ? "zombie_run" : "zombie_walk", PlayMode::Loop, 0.0f);
                        zombie.animator->layer(0).setSpeed(
                            zombie.runner ? zombieRunPlaybackSpeed : zombieWalkPlaybackSpeed);
                        zombie.state = ZombieState::Chasing;
                    }
                }
                break;
            }

            case ZombieState::StandingUp:
                if (zombie.animator->layer(0).finished())
                {
                    zombie.animator->setPoseEditMode(true);
                    zombie.blendFrom = zombie.animator->localPose();
                    zombie.blendTo = zombie.blendFrom;
                    // Whichever gait it woke up with - the blend has to land
                    // on the frame 0 of the clip that is about to play, not
                    // always the walk's.
                    (zombie.runner ? runClip : walkClip)->sample(0.0f, zombie.blendTo);
                    zombie.blendTimer = 0.0f;
                    zombie.state = ZombieState::BlendToWalk;
                }
                break;

            case ZombieState::Chasing:
                {
                    // Lost sight/range/cone for kLoseGraceTime straight -
                    // one bad frame at a doorway must not send it home, but
                    // a real break stops the chase and it heads to a post.
                    if (canNoticePlayer(*zombie.object, playerPosition, kNoticeRange,
                                        kNoticeHalfAngle, level))
                        zombie.loseTimer = 0.0f;
                    else if ((zombie.loseTimer += dt) >= kLoseGraceTime)
                    {
                        zombie.returnSpawn = nearestSpawn(spawnPoints, zombie.object->globalPosition());
                        zombie.entity->setGoal(zombie.returnSpawn->globalPosition());
                        zombie.state = ZombieState::Returning;
                        break;
                    }

                    // The AI owns where it goes: NavMeshBehavior routes it
                    // over the level's baked surface and keeps it clear of
                    // the others, and the GameObject just follows. The only
                    // thing set here is the goal.
                    zombie.entity->setGoal(playerPosition);
                    // Reapplied every frame, not just at wake, so the
                    // sliders below take effect on a zombie already mid-
                    // chase.
                    zombie.entity->setDesiredSpeed(zombie.runner ? zombieRunSpeed
                                                                 : zombieChaseSpeed);
                    glm::vec3 stepped = zombie.entity->position();
                    zombie.groundY = sampleGroundHeight(level, stepped, zombie.groundY);
                    stepped.y = zombie.groundY + kWalkHeightOffset;
                    zombie.object->setPosition(stepped);
                    // Applied every frame, not just on the walk/run clip's
                    // own play() above, so the sliders below take effect on
                    // a zombie already mid-chase instead of only the next
                    // one to wake.
                    zombie.animator->layer(0).setSpeed(
                        zombie.runner ? zombieRunPlaybackSpeed : zombieWalkPlaybackSpeed);

                    // Facing comes from where it is actually travelling, not
                    // from the player - avoidance means those differ.
                    const glm::vec3 velocity = zombie.entity->velocity();
                    const f32 speed = glm::length(glm::vec2(velocity.x, velocity.z));
                    if (speed > 1e-3f)
                    {
                        const glm::vec3 heading =
                            glm::vec3(velocity.x, 0.0f, velocity.z) / speed;
                        // The rig's nose faces +Z and lookAt() faces local
                        // -Z, so the look target sits behind it - the same
                        // correction the player above needs.
                        zombie.object->lookAt(zombie.object->globalPosition() - heading);
                    }
                    if (distance <= kAttackRange)
                    {
                        zombie.animator->layer(0).play("zombie_attack", PlayMode::Loop, 0.15f);
                        zombie.animator->layer(0).setSpeed(kAttackPlaybackSpeed);
                        zombie.state = ZombieState::Attacking;
                    }
                }
                break;

            case ZombieState::Attacking:
                if (canNoticePlayer(*zombie.object, playerPosition, kNoticeRange, kNoticeHalfAngle,
                                    level))
                    zombie.loseTimer = 0.0f;
                else if ((zombie.loseTimer += dt) >= kLoseGraceTime)
                {
                    zombie.returnSpawn = nearestSpawn(spawnPoints, zombie.object->globalPosition());
                    zombie.entity->setGoal(zombie.returnSpawn->globalPosition());
                    zombie.state = ZombieState::Returning;
                    break;
                }
                if (distance >= kAttackExitRange)
                {
                    zombie.animator->layer(0).play(zombie.runner ? "zombie_run" : "zombie_walk",
                                                   PlayMode::Loop, 0.15f);
                    zombie.animator->layer(0).setSpeed(zombie.runner ? zombieRunPlaybackSpeed
                                                                     : zombieWalkPlaybackSpeed);
                    zombie.state = ZombieState::Chasing;
                }
                break;

            case ZombieState::Returning:
                {
                    // The player came back into view before it reached a
                    // post - resume the chase from wherever it already is,
                    // still standing, no revive to replay.
                    if (canNoticePlayer(*zombie.object, playerPosition, kNoticeRange,
                                        kNoticeHalfAngle, level))
                    {
                        zombie.loseTimer = 0.0f;
                        zombie.returnSpawn = nullptr;
                        zombie.state = ZombieState::Chasing;
                        break;
                    }

                    GameObject* home = zombie.returnSpawn;
                    zombie.entity->setGoal(home->globalPosition());
                    zombie.entity->setDesiredSpeed(zombie.runner ? zombieRunSpeed
                                                                 : zombieChaseSpeed);
                    glm::vec3 stepped = zombie.entity->position();
                    zombie.groundY = sampleGroundHeight(level, stepped, zombie.groundY);
                    stepped.y = zombie.groundY + kWalkHeightOffset;
                    zombie.object->setPosition(stepped);
                    zombie.animator->layer(0).setSpeed(
                        zombie.runner ? zombieRunPlaybackSpeed : zombieWalkPlaybackSpeed);

                    const glm::vec3 velocity = zombie.entity->velocity();
                    const f32 speed = glm::length(glm::vec2(velocity.x, velocity.z));
                    if (speed > 1e-3f)
                    {
                        const glm::vec3 heading = glm::vec3(velocity.x, 0.0f, velocity.z) / speed;
                        zombie.object->lookAt(zombie.object->globalPosition() - heading);
                    }

                    glm::vec3 toHome = home->globalPosition() - zombie.object->globalPosition();
                    toHome.y = 0.0f;
                    if (glm::length(toHome) <= kGoalRadius)
                    {
                        // Back to Lying at the post - no walk offset, and the
                        // real floor under the marker, same as the spawn
                        // loop and the post-death respawn above.
                        const glm::vec3 homePosition = home->globalPosition();
                        const f32 floorY = sampleGroundHeight(level, homePosition, homePosition.y);
                        const glm::vec3 rest(homePosition.x, floorY, homePosition.z);
                        zombie.object->setPosition(rest);
                        zombie.object->setRotation(home->globalRotation());
                        zombie.groundY = floorY;
                        zombie.entity->setPosition(rest);
                        zombie.entity->setVelocity(glm::vec3(0.0f));
                        zombie.entity->setGoal(rest);
                        zombie.animator->setPoseEditMode(false);
                        zombie.animator->layer(0).setSpeed(1.0f);
                        zombie.animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
                        zombie.animator->layer(0).setPaused(true);
                        zombie.state = ZombieState::Lying;
                        zombie.loseTimer = 0.0f;
                        zombie.returnSpawn = nullptr;
                    }
                }
                break;
            }

            // The capsule is what the shot's raycast tests against, so it has
            // to follow wherever the state machine just put the body.
            zombie.body.setPosition(zombie.object->globalPosition() +
                                    glm::vec3(0.0f, kZombieCapsuleCenter, 0.0f));
            zombie.body.calculateDerivedData();
        }

        const f32 halfHeight = character.height() * 0.5f + character.radius();
        playerObject->setPosition(character.position() - glm::vec3(0.0f, halfHeight, 0.0f));
        // Third-person convention: the mouse turns the player, not just the
        // camera - WASD is always relative to where the player (and the
        // camera behind them) currently face, moving or not. lookAt() faces
        // local -Z at its target; the rig's own nose faces +Z (see
        // attachRifle()'s comment in ai_squad/main.cpp), so the look target
        // sits behind `forward`, not ahead of it.
        playerObject->lookAt(playerObject->globalPosition() - forward);

        // grounded() alone flickers false for one frame on a small step or
        // threshold in the bistro's floor - the slide's own sweep loses
        // contact for that one frame before landing right back on it. A
        // gap the character could just step over (characterStepOffset)
        // should not read as falling, so the jump/land switch below also
        // accepts "close enough to plant a foot", not only "in contact".
        const bool grounded =
            character.grounded() || character.isNearGround(level, glm::mat4(1.0f), characterStepOffset);
        const bool moving = glm::dot(direction, direction) > 0.0f;
        // Nothing switches the clip back once stand_fire_one_shot finishes -
        // play(clip, Once, ...) sets a returnTo that Skeleton.cpp's
        // AnimationLayer::playOneShot() never actually reads - so idle/run/
        // jump below stay hands-off for as long as the shot is still playing,
        // instead of the very next frame cutting it short.
        const bool firing = playerAnimator->layer(0).isPlaying("stand_fire_one_shot") &&
                            !playerAnimator->layer(0).finished();
        if (!firing && !grounded)
        {
            // The rise-to-fall switch is a full-body pose change (arms swing
            // from "reaching up" to "bracing down"), not a small blend like
            // idle/run share weight on - a short crossfade there snapped.
            if (character.velocity().y >= 0.0f)
                playerAnimator->play("stand_jump_up", PlayMode::Loop, 0.15f);
            else
                playerAnimator->play("stand_jump_land", PlayMode::Loop, 0.4f);
        }
        else if (!firing && moving)
            playerAnimator->play("stand_run_forward_aim", PlayMode::Loop, 0.15f);
        else if (!firing)
            playerAnimator->play("stand_idle_aim", PlayMode::Loop, 0.15f);

        thirdPerson->setCollisionOctree(cameraCollide ? &levelOctree : nullptr);
        scene.update(dt);

        const glm::vec3 feet = playerObject->position();

        if (showColliders)
            world.debugDraw();
        if (showCapsule)
            drawCapsule(DebugDraw(), feet, character.radius(), character.height(), Color::Cyan);
        if (showGroundNormal && character.grounded())
            DebugDraw().line(feet + glm::vec3(0.0f, 0.05f, 0.0f),
                             feet + character.groundNormal() * 0.8f, Color::Yellow);
        // Where the shot would actually land right now, not just the 2D
        // crosshair on top of whatever the camera happens to be pointed at -
        // a small cross flat against the surface, nudged off it by the
        // normal so it does not z-fight.
        if (aimDidHit)
        {
            const glm::vec3 markerCenter = aimHit.point + aimHit.normal * 0.02f;
            const glm::vec3 tangent =
                glm::abs(aimHit.normal.y) < 0.99f
                    ? glm::normalize(glm::cross(aimHit.normal, glm::vec3(0.0f, 1.0f, 0.0f)))
                    : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 bitangent = glm::cross(aimHit.normal, tangent);
            constexpr f32 kMarkerSize = 0.08f;
            // Pale yellow: it has to stay readable against the bistro's own
            // stone and dark wood, where cyan sank into the shadows.
            const Color markerColor(255, 240, 150, 255);
            DebugDraw().line(markerCenter - tangent * kMarkerSize,
                             markerCenter + tangent * kMarkerSize, markerColor);
            DebugDraw().line(markerCenter - bitangent * kMarkerSize,
                             markerCenter + bitangent * kMarkerSize, markerColor);
        }

        engine.render(scene);

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Dynamic Character");
        ImGui::TextWrapped(
            "WASD move, SHIFT run, SPACE jump, LEFT fire, mouse look, TAB release mouse, R "
            "reset, F5 hide this panel.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Character (collide and slide)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("grounded: %s   slope %.1f deg", character.grounded() ? "yes" : "no",
                        static_cast<f64>(character.slopeAngle()));
            const glm::vec3 normal = character.groundNormal();
            ImGui::Text("ground normal (%.2f, %.2f, %.2f)", static_cast<f64>(normal.x),
                        static_cast<f64>(normal.y), static_cast<f64>(normal.z));
            const glm::vec3 velocity = character.velocity();
            ImGui::Text("velocity (%.2f, %.2f, %.2f)", static_cast<f64>(velocity.x),
                        static_cast<f64>(velocity.y), static_cast<f64>(velocity.z));
            const glm::vec3 pos = character.position();
            ImGui::Text("position (%.2f, %.2f, %.2f)", static_cast<f64>(pos.x),
                        static_cast<f64>(pos.y), static_cast<f64>(pos.z));
            ImGui::Separator();

            ImGui::SliderFloat("move speed", &moveSpeed, 1.0f, 20.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Target horizontal speed while walking, world units per second.");
            ImGui::SliderFloat("run speed", &runSpeed, 1.0f, 30.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Target horizontal speed while holding SHIFT.");
            ImGui::SliderFloat("jump speed", &jumpSpeed, 1.0f, 15.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Vertical speed added on jump. jump() itself is a no-op while "
                                  "airborne.");
            if (ImGui::SliderFloat("capsule radius", &characterRadius, 0.15f, 0.80f))
                character.setShape(characterRadius, characterHeight);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Half the character's width. Everything it has to fit through - "
                                  "doorways, the gaps between tables - is what limits this; too "
                                  "wide and it snags on scenery that looks passable.");
            if (ImGui::SliderFloat("capsule height", &characterHeight, 0.40f, 2.00f))
                character.setShape(characterRadius, characterHeight);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Length of the capsule's cylinder. The whole body stands "
                                  "2*(radius + height/2) tall, so it is %.2fm now.",
                                  2.0f * (characterRadius + characterHeight * 0.5f));
            if (ImGui::SliderFloat("step offset", &characterStepOffset, 0.0f, 0.8f))
                character.setStepOffset(characterStepOffset);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How high a ledge the character climbs instead of being stopped "
                                  "by it - this is what keeps a table leg or a door sill from "
                                  "snagging the slide.");
            if (ImGui::SliderFloat("max slope angle", &maxSlopeAngle, 5.0f, 89.0f))
                character.setSlopeLimit(maxSlopeAngle);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Ground steeper than this blocks the slide like a wall instead "
                                  "of carrying the character.");
            ImGui::Separator();

            ImGui::Checkbox("draw capsule", &showCapsule);
            ImGui::SameLine();
            ImGui::Checkbox("draw ground normal", &showGroundNormal);
            ImGui::Checkbox("draw physics colliders", &showColliders);
        }

        if (ImGui::CollapsingHeader("Camera"))
        {
            // Read back every frame, not just written on drag - the mouse
            // wheel changes distance too now, and the slider would otherwise
            // show a stale value until touched.
            cameraDistance = thirdPerson->distance();
            if (ImGui::SliderFloat("camera distance", &cameraDistance, 2.0f, 15.0f))
                thirdPerson->setDistance(cameraDistance);
            if (ImGui::SliderFloat("camera height", &cameraHeight, 0.5f, 4.0f))
                thirdPerson->setHeightOffset(cameraHeight);
            if (ImGui::SliderFloat("mouse look speed", &cameraLookSpeed, 0.01f, 0.3f))
                thirdPerson->setLookSpeed(cameraLookSpeed);
            ImGui::Checkbox("camera collide", &cameraCollide);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The camera is a swept sphere from the player's eye to the "
                                  "desired position. A wall on the way pulls it back so it never "
                                  "clips through.");
            if (ImGui::SliderFloat("camera radius", &cameraRadius, 0.05f, 1.0f))
                thirdPerson->setCollisionRadius(cameraRadius);
        }

        if (ImGui::CollapsingHeader("Zombies"))
        {
            ImGui::SliderFloat("chase speed", &zombieChaseSpeed, 0.2f, 3.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Walkers' actual travel speed, metres/second - AI::Entity's own "
                                  "desiredSpeed. This is the main knob for sliding: it is the body "
                                  "moving faster than the walk cycle implies, not the clip.");
            ImGui::SliderFloat("run speed", &zombieRunSpeed, 0.2f, 6.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Runners' travel speed, and every zombie's hard speed cap "
                                  "(AI::Entity::maxSpeed) besides.");
            ImGui::Separator();
            ImGui::SliderFloat("walk clip speed", &zombieWalkPlaybackSpeed, 0.3f, 2.5f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Playback rate of zombie_walk on top of the above. Raise this "
                                  "instead of lowering it if there is still a residual slide - a "
                                  "slower cycle covers MORE ground per stride, not less.");
            ImGui::SliderFloat("run clip speed", &zombieRunPlaybackSpeed, 0.3f, 2.5f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Same, for zombie_run against run speed.");
        }

        if (curtain.handle.valid() && ImGui::CollapsingHeader("Curtain"))
        {
            if (ImGui::SliderFloat("mass (kg)", &curtainMass, 1.0f, 80.0f))
                curtain.body.setTotalMass(curtainMass);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Total mass of the sheet, shared over every unpinned particle "
                                  "(SoftBody::setTotalMass) - live, the drape in progress is not "
                                  "reset. Heavier alone can still just sag further; "
                                  "structuralCompliance/bendCompliance at the buildFromMesh() call "
                                  "is the other half, but that one bakes into rest lengths and is "
                                  "compile-time only.");
        }

        if (ImGui::CollapsingHeader("World"))
        {
            ImGui::Text("bodies %zu   contacts %zu", world.bodyCount(), world.contactCount());
            ImGui::Text("level triangles %u", level.triangleCount());
        }

        ImGui::End();

        engine.flip();
    }

    return 0;
}

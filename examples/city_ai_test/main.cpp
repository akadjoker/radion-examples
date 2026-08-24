#include "PCH.h"

#include "AI.h"
#include "Animation.h"
#include "AssetManager.h"
#include "Beam.h"
#include "Billboard.h"
#include "Camera.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Decals.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Grass.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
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
#include "TrailRender.h"
#include "character/Ragdoll.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RigidBody.h"
#include "softbody/SoftBody.h"

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;
using namespace Radion::Physics;

// city_ai_test is examples/zombie_night's own zombie state machine (Lying/
// Reviving/StandingUp/BlendToWalk/Chasing/Attacking/Returning, the notice
// cone + line-of-sight wake, the give-up-and-go-home behaviour) AND its
// shooting (Beam bolt, muzzle flash, bullet decal/impact light, ragdoll on
// a kill), ported onto a lighter scene and an objective of its own: clear
// the horde, collect every gem. Copied out of zombie_night rather than
// grown from scratch, per the project's own "demo novo e pasta nova"
// convention - the two keep the same algorithm, verified against each
// other, not by name alone.
//
// This is a spectator, not a third-person player: FreeFly on the camera
// (RIGHT mouse drag to look, WASD to fly, no target, no collision) - the
// thing that actually fights is the Soldier, an AI::SquadMemberEntity of
// its own with no player input at all (see the Soldier struct below).
// "futuristic_soldier_anim"/"arma"/"mira" are copied over from
// bistro.scene.json into city.scene.json (same mesh/skeleton/clips, same
// BoneAttachment onto b_RightHand) - the same subtree zombie_night's own
// error message asks a user to bring in by hand when it is missing, done
// once here so the soldier has a real muzzle point and a fire animation
// instead of an approximated offset.
namespace
{

constexpr f32 kNoticeRange = 22.0f;    // player distance that wakes a zombie
constexpr f32 kNoticeHalfAngle = 60.0f; // degrees off its own facing - a rear ambush is not a "notice"
// Distance-only override on top of the cone above, no facing/line-of-sight
// required: the soldier's own targeting (canSee from ITS perspective, see
// kSoldierRange below) picks any zombie it can see regardless of which way
// that zombie is looking, so a Lying zombie facing away never noticed back
// and was shot dead still lying flat. Set past kSoldierRange so a zombie is
// always already reviving by the time the soldier is close enough to fire
// on it, whatever its own facing was.
constexpr f32 kForceWakeDistance = 20.0f;
constexpr f32 kNoticeEyeHeight = 1.2f; // sight-line origin/target, so a low obstacle does not block it
constexpr f32 kLoseGraceTime = 2.0f;   // seconds of lost sight before it gives up and heads home
constexpr f32 kChaseSpeed = 1.0f;      // metres/second, the walkers
constexpr f32 kRunSpeed = 2.6f;        // the runners - the clip is faster, so the travel is too
constexpr f32 kRunPlaybackSpeed = 1.0f;
// Kinematic bodies (every zombie's own, see BodyEntry below) never get
// pushed apart by the contact solver - PhysicsWorld::ContactSolver zeroes
// out on two infinite-mass bodies (RigidBody::inverseMass(), Kinematic is
// one), so this steering repulsion is the ONLY thing keeping a crowd from
// interpenetrating. At 1.1m (barely 1.5x a 0.35m-radius capsule's own
// diameter) it only starts pushing once bodies are already close to
// touching; wide enough here gives it room to react before that, which
// matters once kForceWakeDistance below has several zombies converging on
// the same soldier at once.
constexpr f32 kAvoidDistance = 2.2f;
constexpr f32 kPathfindTurnRate = 0.35f;
constexpr f32 kGoalRadius = 1.2f;
constexpr f32 kAttackRange = 1.3f;
constexpr f32 kAttackExitRange = 1.9f; // hysteresis, stops the state flickering at the edge
constexpr f32 kAttackPlaybackSpeed = 0.75f;
// Every 3rd fresh entry into Attacking bites instead of swinging - see
// Zombie::attackBout.
constexpr u32 kBiteEveryAttacks = 3u;
constexpr f32 kWalkPlaybackSpeed = 1.0f;
constexpr f32 kReviveBlendDuration = 0.7f; // lying pose -> standup's frame 0
constexpr f32 kWalkBlendDuration = 0.35f;  // standup's last frame -> walk's frame 0
constexpr f32 kZombieScale = 0.01f;        // raw Mixamo export - centimetres
constexpr f32 kWalkHeightOffset = -0.22f;  // zombie_walk/attack sit higher than zombie_standup ends
constexpr f32 kZombieCapsuleRadius = 0.35f;
constexpr f32 kZombieCapsuleHalfHeight = 0.55f;
constexpr f32 kZombieCapsuleCenter = kZombieCapsuleRadius + kZombieCapsuleHalfHeight;
constexpr u32 kZombiesPerMarker = 8; // "more zombies" - the level is 240 triangles, this is cheap
constexpr f32 kZombieSpawnJitter = 2.5f; // metres, so a marker's own squad does not stack exactly
// Some zombies start already up and hunting instead of waiting to be
// noticed - "zombies acordados mais agressivos". Rolled once per zombie.
constexpr f32 kAggressiveChance = 0.35f;
constexpr f32 kGemPickupRadius = 2.0f;
// Hit points, not one-shot: AI::Entity already carries health()/applyDamage()
// (see Entity.h) - this just starts using it instead of killing on contact.
constexpr f32 kZombieMaxHealth = 8.0f;
constexpr f32 kShotDamage = 1.0f;
// Crossfade into "Zombie Reaction Hit" on a hit that does not kill;
// AnimationLayer::playOneShot() crossfades back to the walk/run clip on its
// own once it finishes (Animator::update(), see the layer.mReturnTo check).
constexpr f32 kReactionCrossfade = 0.08f;
// Impulse applied to the ragdoll's hips at the hit point on the killing shot,
// along the bolt's own travel direction - activate() alone leaves it exactly
// as limp as the pose it died in, with no sense of having been hit at all.
constexpr f32 kKillImpulse = 5.0f;
constexpr f32 kHealthBarWidth = 0.6f;
constexpr f32 kHealthBarHeight = 0.07f;
constexpr f32 kHealthBarHeightAboveHead = 0.35f;
// Shown on a hit, hidden this many seconds after the last one - a full-health
// bar sitting over every zombie's head all the time is noise, not feedback.
constexpr f32 kHealthBarVisibleDuration = 2.5f;
// The soldier: the thing that actually fights, autonomous - see the Soldier
// struct below. Its own version of kNoticeRange/kNoticeHalfAngle, since it
// is not a zombie and does not need to match their numbers.
constexpr f32 kSoldierRange = 18.0f;
constexpr f32 kSoldierHalfAngle = 45.0f;
// Distance-only override on top of the cone above, same idea as
// kForceWakeDistance for a zombie's own notice: a live zombie standing right
// next to the soldier is a threat whichever way he happens to be facing that
// frame (walking toward a gem faces the gem, not whatever just woke up
// behind him) - without this he could walk past one close enough to touch
// and head for the next point regardless.
constexpr f32 kSoldierDangerRadius = 6.0f;
// A candidate has to beat the current target by more than this to steal the
// lock - without it, two zombies a few centimetres apart (or one lone
// zombie's own avoidance jitter moving it a few centimetres frame to frame)
// flip which one reads as "nearest" every frame, and goal/facing follow that
// flip instantly: a soldier that looks like it is spinning is one retargeting
// 60 times a second, not one actually confused about where the threat is.
constexpr f32 kSoldierTargetSwitchMargin = 1.0f;
// Stops short of a single target instead of walking onto its exact position
// - point-blank range is also melee range for whatever else is nearby.
constexpr f32 kSoldierPreferredRange = 5.0f;
// Two or more zombies inside this and the fight is no longer "aim and hold
// ground" - back off while still firing (kiting) rather than trying to close
// distance with whichever one is nominally nearest.
constexpr u32 kSoldierSurroundedCount = 2u;
// Once retreating, a zombie has to fall back past kSoldierDangerRadius by
// this much before it stops counting as a threat - without it, one sitting
// right on the boundary flips nearbyThreatCount (and with it soldierRetreating,
// the goal direction, and the run clip) every frame it drifts a few
// centimetres either side of kSoldierDangerRadius, which reads as the
// soldier trembling in place instead of committing to back off.
constexpr f32 kSoldierRetreatExitMargin = 2.0f;
constexpr f32 kSoldierRetreatDistance = 5.0f;
// A body's width either side of the feet, and enough force that a Verlet tip
// (uStiffness=12 pulling it back) still reads as a real push rather than a
// twitch - see GrassInfluencer's own defaults in GrassRender.h, same order of
// magnitude.
constexpr f32 kSoldierGrassInfluenceRadius = 1.0f;
constexpr f32 kSoldierGrassInfluenceForce = 30.0f;
constexpr f32 kSoldierFireCooldown = 0.6f;
constexpr f32 kSoldierSpeed = 3.0f;
constexpr f32 kSoldierCapsuleRadius = 0.25f;
constexpr f32 kSoldierCapsuleHalfHeight = 0.6f;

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
    // Chasing/Returning - see sampleGroundHeight() below.
    f32 groundY = 0.0f;
    // Walker or runner, decided once when it wakes and kept for that life.
    bool runner = false;
    // Seconds the player has been out of sight/range/cone while Chasing or
    // Attacking. Only Returning past kLoseGraceTime resets the chase.
    f32 loseTimer = 0.0f;
    // Chosen once on giving up (see nearestSpawn()) and kept until it gets
    // there.
    GameObject* returnSpawn = nullptr;
    // The AI side. The Group owns it (Group::add takes ownership), so this
    // is a borrowed pointer, never deleted here.
    AI::SquadMemberEntity* entity = nullptr;
    // A shot is a raycast against the PHYSICS world, so a zombie with no body
    // in it is not there to be hit - the bolt passes through. Kinematic: the
    // state machine above owns where it goes, this only exists to be shot.
    RigidBody body;
    u32 bodyId = 0xFFFFFFFFu;
    bool dead = false;
    // Its own ragdoll, spawned out of the pose it was shot in. Non-copyable,
    // which is the other reason these live in a deque.
    Ragdoll ragdoll;
    // A hit that reaches a Lying/Reviving/StandingUp/BlendToWalk zombie skips
    // playOneShot() (its layer is mid pose-edit-mode blend, not a normal
    // playing clip - see the state machine) and sets this instead. Picked up
    // by the Lying case the same frame, so a shot always wakes it even from
    // outside kForceWakeDistance/kNoticeRange.
    bool forceWake = false;
    // Two flat Billboards - a dark background sized to kHealthBarWidth and a
    // coloured fill scaled to the health fraction - positioned over its head
    // every frame it is alive. Shown on a hit, hidden kHealthBarVisibleDuration
    // seconds after the last one (see healthBarTimer below).
    GameObject* healthBarBackground = nullptr;
    GameObject* healthBarFill = nullptr;
    Billboard* healthBarFillBillboard = nullptr;
    f32 healthBarTimer = 0.0f;
    // Counts each fresh entry into Attacking (see kBiteEveryAttacks) - every
    // few bouts plays a bite instead of the regular swing, so a zombie stuck
    // on the same target for a while does not read as one clip on a loop.
    u32 attackBout = 0;
};

// A pickup at one of the level's own markers - collected on approach, no
// button to press. The goal this whole demo is actually testing ("go to
// every point, the zombies there will notice you") needs a reason to visit
// each one; this is it.
struct Gem
{
    GameObject* object = nullptr;
    glm::vec3 position{0.0f};
    bool collected = false;
};

// The thing that actually fights - not the spectator camera (see the file's
// own header comment). Picks the nearest zombie it can see (canSee(), the
// same test a zombie itself uses) to engage; with none visible it heads for
// the nearest uncollected gem instead. No player input at all: this is
// "matar os zombies com AI", the soldier's movement AND its aim are both AI.
struct Soldier
{
    GameObject* object = nullptr;
    AI::SquadMemberEntity* entity = nullptr;
    f32 groundY = 0.0f;
    f32 fireCooldown = 0.0f;
};

// A splash of free SoftBody particles - no constraints, buildFromMesh() is
// never called - flung from a kill and left to the same physics-particle
// system the curtain (examples/zombie_night) uses, collision against
// `world` included. Ported verbatim from zombie_night's own main.cpp -
// `decaled` tracks, per particle, whether its own landing already placed a
// stain, since SoftBody::contact() is only ever this frame's result.

// The tangent-plane basis of `normal`, as a rotation: right/up (the axes a
// Fixed-mode Billboard reads its plane from) span the plane perpendicular to
// it, so cross(right, up) == normal - the quad lies flat against whatever
// surface that normal came from. Same construction as grass.vert's own
// up/t/b (an arbitrary reference, two crosses), just built as a quaternion
// instead of applied inline.
glm::quat rotationFromNormal(const glm::vec3& normal)
{
    const glm::vec3 reference =
        (glm::abs(normal.y) < 0.99f) ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 tangent = glm::normalize(glm::cross(reference, normal));
    const glm::vec3 bitangent = glm::cross(normal, tangent);
    return glm::quat_cast(glm::mat3(tangent, bitangent, normal));
}

struct BloodSplash
{
    Physics::SoftBody body;
    std::vector<bool> decaled;
    f32 age = 0.0f;
};

// A soft round falloff, `rgb` with the gradient carried entirely in alpha -
// the shadow blob bakes black in (so it darkens under normal, non-additive
// Alpha blend - src.rgb * src.a + dst * (1 - src.a), see GLDevice::applyBlend
// - without needing a tint) and the blood droplet bakes white in (so a red
// Billboard tint reads as red instead of being multiplied against black).
// `resolution` is small on purpose; neither dot has a hard edge to alias.
void buildSoftDotPixels(u32 resolution, u32 rgb, std::vector<u32>& outPixels)
{
    outPixels.assign(static_cast<usize>(resolution) * resolution, rgb);
    const f32 center = static_cast<f32>(resolution - 1) * 0.5f;
    const f32 radius = center + 0.5f;
    for (u32 y = 0; y < resolution; ++y)
        for (u32 x = 0; x < resolution; ++x)
        {
            const f32 dx = static_cast<f32>(x) - center;
            const f32 dy = static_cast<f32>(y) - center;
            const f32 distance = std::sqrt(dx * dx + dy * dy);
            const f32 t = glm::clamp(1.0f - distance / radius, 0.0f, 1.0f);
            const f32 alpha = t * t * (3.0f - 2.0f * t); // smoothstep, soft edge
            const u32 alphaByte = static_cast<u32>(alpha * 255.0f + 0.5f);
            outPixels[y * resolution + x] = rgb | (alphaByte << 24);
        }
}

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
// particle - active the first frame it lands - to leave one blood stain
// exactly where and when it actually happened. Disposed a few seconds later
// regardless of whether every particle found a floor.
void stepBloodSplashes(std::deque<BloodSplash>& splashes, f32 dt, TextureHandle dropletTexture,
                       Scene& scene)
{
    constexpr f32 kBloodSplashLifetime = 3.0f;
    constexpr u32 kSubsteps = 4;
    // Bigger than an actual droplet on purpose - at the third-person camera's
    // usual distance (ThirdPerson::setDistance, 6m+) a physically-sized 5cm
    // fleck is a couple of pixels, easy to miss against grass/pavement.
    constexpr f32 kDropletSize = 0.15f;
    const Color dropletColor(200, 6, 6);
    for (usize i = 0; i < splashes.size();)
    {
        BloodSplash& splash = splashes[i];
        splash.age += dt;
        splash.body.step(dt, kSubsteps);

        for (u32 p = 0; p < splash.body.particleCount(); ++p)
        {
            if (splash.decaled[p])
                continue;

            // The physics particle itself, drawn every frame it is still in
            // the air - this is what actually decides where the decal below
            // lands, not just a cosmetic burst timed to roughly match it.
            BillboardInstance droplet;
            droplet.position = splash.body.particle(p).position;
            droplet.size = glm::vec2(kDropletSize);
            droplet.color = dropletColor;
            droplet.mode = BillboardMode::Free;
            droplet.texture = dropletTexture;
            droplet.blend = BatchRenderer::BlendMode::Alpha;
            droplet.depthTest = true;
            TrailDraws().submit(droplet);

            const Physics::SoftBody::Contact contact = splash.body.contact(p);
            if (!contact.active)
                continue;
            splash.decaled[p] = true;
            const glm::vec3 point = splash.body.particle(p).position;

            // The debug cube proved the landing itself is real (contact.active
            // fires, at the right spot) - it was DecalSystem's own Blood decal
            // that never showed up. Stand-in stain: a Billboard, same texture
            // as the flying droplet, held flat against contact.normal with
            // rotationFromNormal() the way the shadow blob is held flat
            // against the ground - the pipeline already proven to draw.
            GameObject* stain = scene.createGameObject("BloodStain");
            stain->setPosition(point + contact.normal * 0.01f);
            stain->setRotation(rotationFromNormal(contact.normal));
            Billboard* stainBillboard = stain->addComponent<Billboard>();
            stainBillboard->setMode(BillboardMode::Fixed);
            const f32 stainSize = 0.15f + static_cast<f32>(std::rand() % 100) / 100.0f * 0.15f;
            stainBillboard->setSize(stainSize, stainSize);
            stainBillboard->setColor(Color(140, 5, 5));
            stainBillboard->setTexture(dropletTexture);
            stainBillboard->setAdditive(false);
            stainBillboard->setDepthTest(true);
            stain->addComponent<SelfDestroy>()->setLifetime(6.0f);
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

LocalPose lerpPose(const LocalPose& from, const LocalPose& to, f32 t)
{
    LocalPose out;
    out.position = glm::mix(from.position, to.position, t);
    out.rotation = glm::normalize(glm::slerp(from.rotation, to.rotation, t));
    out.scale = glm::mix(from.scale, to.scale, t);
    return out;
}

Material makeLit(const glm::vec3& color, f32 roughness, f32 metallic)
{
    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;
    return material;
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

// Marker closest to `position` - giving up picks the nearest post, not a
// kill's respawn (there is no respawn here - a dead zombie stays dead, the
// whole point is to run out of them).
GameObject* nearestSpawn(const std::vector<GameObject*>& spawnPoints, const glm::vec3& position)
{
    GameObject* nearest = spawnPoints[0];
    f32 bestDistance = std::numeric_limits<f32>::max();
    for (GameObject* spawn : spawnPoints)
    {
        const f32 candidate = glm::length(spawn->globalPosition() - position);
        if (candidate < bestDistance)
        {
            bestDistance = candidate;
            nearest = spawn;
        }
    }
    return nearest;
}

// Whether `observer` can see `targetPosition` right now: inside `range`,
// inside its own forward cone (`halfAngleDegrees` either side of where it is
// actually facing), and with a clear line of sight - a wall between them
// blocks it exactly like it would a real ambush. Symmetric: a zombie uses
// this to notice the soldier, and the soldier uses the exact same test to
// pick which zombie to engage. GameObject::forward() is the object's local
// -Z; the rig's own nose faces +Z, so the visual facing is its negation.
bool canSee(const GameObject& observer, const glm::vec3& targetPosition, f32 range,
           f32 halfAngleDegrees, const TrimeshShape& level)
{
    const glm::vec3 observerPosition = observer.globalPosition();
    glm::vec3 toTarget = targetPosition - observerPosition;
    toTarget.y = 0.0f;
    const f32 distance = glm::length(toTarget);
    if (distance > range || distance < 1.0e-4f)
        return false;

    glm::vec3 facing = -observer.forward();
    facing.y = 0.0f;
    if (glm::dot(facing, facing) > 1.0e-8f)
    {
        const glm::vec3 direction = toTarget / distance;
        if (glm::dot(glm::normalize(facing), direction) < std::cos(glm::radians(halfAngleDegrees)))
            return false;
    }

    const glm::vec3 sightOrigin = observerPosition + glm::vec3(0.0f, kNoticeEyeHeight, 0.0f);
    const glm::vec3 sightTarget = targetPosition + glm::vec3(0.0f, kNoticeEyeHeight, 0.0f);
    const glm::vec3 toSightTarget = sightTarget - sightOrigin;
    const f32 sightDistance = glm::length(toSightTarget);
    if (sightDistance < 1.0e-4f)
        return true;

    Ray sight;
    sight.origin = sightOrigin;
    sight.direction = toSightTarget / sightDistance;
    TrimeshShape::RayHit hit;
    return !level.raycast(sight, sightDistance - 0.1f, hit);
}

// `away` (from the crowd's own centroid) says which way is away from THEM,
// nothing about whether that way runs into a wall - unchecked, a soldier
// backed into a corner keeps "retreating" straight at the corner every
// frame, and the zombies chasing it pile into the same dead end behind it.
// Tries a fan of directions around `away` instead and keeps whichever one's
// clearest, falling back to `away` itself if every candidate is about
// equally blocked (an open field, nothing to steer around).
glm::vec3 chooseRetreatDirection(const glm::vec3& position, const glm::vec3& away,
                                 f32 probeDistance, const TrimeshShape& level)
{
    constexpr f32 kCandidateAngles[] = {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f};
    const glm::vec3 probeOrigin = position + glm::vec3(0.0f, kNoticeEyeHeight, 0.0f);
    glm::vec3 bestDirection = away;
    f32 bestClearance = -1.0f;
    for (f32 angleDegrees : kCandidateAngles)
    {
        const f32 angle = glm::radians(angleDegrees);
        const f32 s = std::sin(angle), c = std::cos(angle);
        const glm::vec3 candidate(away.x * c - away.z * s, 0.0f, away.x * s + away.z * c);
        Ray probe;
        probe.origin = probeOrigin;
        probe.direction = candidate;
        TrimeshShape::RayHit hit;
        const f32 clearance = level.raycast(probe, probeDistance, hit) ? hit.distance : probeDistance;
        if (clearance > bestClearance)
        {
            bestClearance = clearance;
            bestDirection = candidate;
        }
    }
    return bestDirection;
}

} // namespace

int main(int argc, char** argv)
{
    // Unseeded, std::rand() is specified to behave as srand(1) - every one
    // of its callers below (gem pick, zombie runner/aggressive roll, blood
    // spread, stain size) would run the exact same sequence on every launch,
    // same executable, same number of zombies. Seeded here, once, before any
    // of them run.
    std::srand(static_cast<u32>(std::time(nullptr)));

    Log::setMode(LogMode::Verbose);

    Engine engine;
    EngineConfig config;
    config.title = "Radion City AI Test";
    if (!engine.initialize(config))
        return 1;

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "assets"
#endif
    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    // The zombie's model.material names its textures from the project root
    // ("assets/models/zombie/model_textures/..."), not from the asset
    // directory - see zombie_night's own main.cpp for the same line. Without
    // this it only happens to resolve when the binary is launched from the
    // project root, and renders untextured everywhere else.
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/..");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/city");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/city/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/shaders");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/zombie");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/zombie/model_textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier/textures");

    AssetManager& assets = Assets();
    (void)argc;
    (void)argv;

    const char* kSceneFile = "/media/projectos/projects/cpp/Radion/teste/Scenes/city.scene.json";
    Scene scene;
    scene.setAsyncMeshLoad(true);
    assets.setRetainFileMeshData(true);
    SceneSerializer serializer;
    SceneLoadResult loadResult;
    if (!engine.presentLoadingFrame("reading scene ..."))
        return 0;
    // Same bundle the editor's Save writes into the file - without it the
    // scene's own post-process/shadow/sky settings are read and discarded.
    const SceneRenderSettings renderSettings = engine.sceneManager().renderSettings();
    if (!serializer.load(kSceneFile, scene, loadResult, &renderSettings) || !loadResult.success())
    {
        Log::error("CityAiTest: could not load '%s'", kSceneFile);
        return 1;
    }
    if (!engine.waitForAsyncLoads("loading level"))
        return 0;
    for (const SceneDiagnostic& diagnostic : loadResult.diagnostics)
        Log::warning("CityAiTest: %s: %s", diagnostic.jsonPath.c_str(), diagnostic.message.c_str());

    GameObject* levelObject = scene.findGameObject("city");
    if (!levelObject)
    {
        Log::error("CityAiTest: '%s' has no 'city' level object", kSceneFile);
        return 1;
    }
    // Not a character spawn any more, just where the spectator starts -
    // the marker's own name predates the camera becoming a spectator.
    GameObject* playerMarker = scene.findGameObject("player");
    if (!playerMarker)
    {
        Log::error("CityAiTest: '%s' has no 'player' marker", kSceneFile);
        return 1;
    }

    // The soldier's own rig, copied over from bistro.scene.json into this
    // scene (see the file's own header comment for why it was missing).
    GameObject* soldierObject = scene.findGameObject("futuristic_soldier_anim");
    GameObject* weaponSocket = scene.findGameObject("arma");
    GameObject* muzzle = scene.findGameObject("mira");

    // Not fatal if missing - a level without a grass field just never pushes
    // any grass around.
    GameObject* grassObject = scene.findGameObject("Grass");
    Grass* grass = grassObject ? grassObject->getComponent<Grass>() : nullptr;
    if (!soldierObject || !weaponSocket || !muzzle)
    {
        Log::error("CityAiTest: '%s' is missing futuristic_soldier_anim/arma/mira - copy that "
                  "subtree over from castel.scene.json or bistro.scene.json in the editor",
                  kSceneFile);
        return 1;
    }
    // BoneAttachment writes a LOCAL pose (see zombie_night's own comment on
    // this exact line) - "arma" only reads as attached to the hand once it
    // is actually parented under the rig that owns that bone.
    if (weaponSocket->parent() != soldierObject)
        scene.reparent(weaponSocket, soldierObject);
    Animator* soldierAnimator = soldierObject->getComponent<Animator>();
    if (!soldierAnimator)
        return 1;

    // The scene's own Animator carries whatever clip list it was saved
    // with - stand_run_backward_aim is not in it (it was never needed until
    // the retreat below), but sits right there on disk beside the others.
    // Read back the set actually bound (skeleton + files, via
    // AnimationManager::skeletonSourceFile()/animationSourceFiles()) rather
    // than hand-listing city.scene.json's own ten clips again here, and
    // rebind to the same set plus this one.
    {
        const AnimationSetHandle boundSet = soldierAnimator->animationSet();
        const std::string skeletonFile = Animations().skeletonSourceFile(boundSet);
        std::vector<std::string> clipFiles = Animations().animationSourceFiles(boundSet);
        constexpr const char* kBackwardRunFile =
            "models/soldier/futuristic_soldier_anim_stand_run_backward_aim.ranim";
        bool hasBackwardRun = false;
        for (const std::string& file : clipFiles)
            if (file == kBackwardRunFile)
                hasBackwardRun = true;
        if (!hasBackwardRun && !skeletonFile.empty())
        {
            clipFiles.push_back(kBackwardRunFile);
            const AnimationSetHandle extended = Animations().loadFromFiles(skeletonFile, clipFiles);
            if (extended.valid())
                soldierAnimator->bind(extended);
            else
                Log::warning("CityAiTest: could not add stand_run_backward_aim to the soldier's "
                            "animation set - retreating will play the forward run instead");
        }
    }

    // The four corner markers the level was authored with - hardcoded by
    // name rather than a "point_" + index loop, since they were not named
    // with consistent zero-padding (point_0, then point_01/02/03). Zombie
    // squad posts only now - the gems live at their own "goal" markers below.
    static const char* kPointMarkerNames[] = {"point_0", "point_01", "point_02", "point_03"};
    std::vector<GameObject*> spawnPoints;
    for (const char* name : kPointMarkerNames)
        if (GameObject* marker = scene.findGameObject(name))
            spawnPoints.push_back(marker);
    if (spawnPoints.empty())
    {
        Log::error("CityAiTest: '%s' has none of the point_0/01/02/03 markers", kSceneFile);
        return 1;
    }

    // Same zero-padding inconsistency as the point_ markers above (goal,
    // then goal_01..goal_09) - where the soldier actually goes to collect.
    static const char* kGoalMarkerNames[] = {"goal",    "goal_01", "goal_02", "goal_03", "goal_04",
                                             "goal_05", "goal_06", "goal_07", "goal_08", "goal_09"};
    std::vector<GameObject*> goalPoints;
    for (const char* name : kGoalMarkerNames)
        if (GameObject* marker = scene.findGameObject(name))
            goalPoints.push_back(marker);
    if (goalPoints.empty())
    {
        Log::error("CityAiTest: '%s' has none of the goal/goal_01.. markers", kSceneFile);
        return 1;
    }

    MeshRenderer* levelRenderer = levelObject->getComponent<MeshRenderer>();
    if (!levelRenderer)
        return 1;

    // Physics wants the level's raw world-space triangles, not the GPU mesh
    // MeshRenderer already holds - see zombie_night's own main.cpp for why.
    const MeshData* loadedLevelData = assets.meshData(levelRenderer->mesh());
    if (!loadedLevelData || loadedLevelData->indices.size() < 3)
    {
        Log::error("CityAiTest: could not read the level's mesh data");
        return 1;
    }
    MeshData levelData = *loadedLevelData;
    assets.releaseMeshData(levelRenderer->mesh());

    const glm::mat4 levelTransform = levelObject->globalTransform();
    for (glm::vec3& position : levelData.positions)
        position = glm::vec3(levelTransform * glm::vec4(position, 1.0f));
    assets.computeBounds(levelData);

    if (!engine.presentLoadingFrame("building collision ...", 0.55f))
        return 0;
    auto phaseBegin = std::chrono::steady_clock::now();
    TrimeshShape level(levelData.positions.data(), static_cast<u32>(levelData.positions.size()),
                       levelData.indices.data(), static_cast<u32>(levelData.indices.size()));
    Log::info("CityAiTest: trimesh over %zu triangles in %.0f ms", levelData.indices.size() / 3,
              std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - phaseBegin)
                  .count());

    // Feeds ThirdPerson's own swept-sphere wall collision (F1 below) - the
    // same CollisionMesh/build() pair examples/zombie_night's own camera
    // uses.
    CollisionMesh levelCollisionMesh;
    levelCollisionMesh.positions = levelData.positions;
    levelCollisionMesh.indices = levelData.indices;
    TriangleOctree levelOctree;
    levelOctree.addCollisionMesh(levelCollisionMesh, glm::mat4(1.0f));
    levelOctree.build();

    if (GameObject* sunObject = scene.findGameObject("Sun"))
        if (DirectionalLight* sun = sunObject->getComponent<DirectionalLight>())
            sun->setCastShadows(true);

    // city.scene.json's own "renderSettings.cascadeShadows" was saved
    // enabled=false and sized for bistro (distance 161.87, casterExtrusion
    // 242.8) - the same SceneManager::renderSettings() binding that carried
    // that off toggle over also carried bistro's own scale over onto this
    // level, which is not remotely bistro-sized. A soldier or zombie here is
    // a few units tall against a 161-unit shadow distance meant for a whole
    // Paris courtyard; the shadow map has resolution to spare everywhere
    // except where anything actually stands, and their own contact shadow is
    // a handful of sub-pixel texels - present, not visible. sizedForScene()
    // (CascadeShadowSettings::sizedForScene(), the same call
    // examples/voronoi_shatter_demo's own setup uses) refits distance/
    // extrusion/lambda to this level's own radius instead of hand-tuning
    // them here.
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(levelData.bounds.radius());

    // A shootable level: only zombies need to register a hit distinctly from
    // a wall, and both are read off the same world.raycast().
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

    // ---- the AI world -------------------------------------------------------
    NavMeshSurface* navSurface = levelObject->getComponent<NavMeshSurface>();
    if (!navSurface || !navSurface->built())
    {
        Log::error("CityAiTest: '%s' has no baked NavMeshSurface - bake it in the editor and "
                  "save, or Save Baked... to a .rnav beside the scene",
                  kSceneFile);
        return 1;
    }
    Log::info("CityAiTest: navmesh ready, %zu surface triangles",
              navSurface->navMesh().debugTriangles().size() / 3);

    AI::NavMeshBehavior::Settings navSettings;
    navSettings.turnRate = kPathfindTurnRate;
    navSettings.goalRadius = kGoalRadius;
    navSettings.avoidDistance = kAvoidDistance;
    AI::NavMeshBehavior navBehavior(navSurface->navMesh(), navSettings);

    AI::World aiWorld;
    AI::Group* horde = new AI::Group(aiWorld);
    aiWorld.add(*horde);

    CapsuleShape zombieCapsule(kZombieCapsuleRadius, kZombieCapsuleHalfHeight);

    // ---- the zombies ----------------------------------------------------------
    const MeshHandle zombieMesh = assets.createMesh(MeshDesc::fromFile("model.rmesh"));
    const AnimationSetHandle zombieAnims = Animations().loadFromFiles(
        "model.rskel", {"zombie_standup.ranim", "zombie_walk.ranim", "zombie_attack.ranim",
                        "zombie_run.ranim", "zombie_reaction_hit.ranim", "zombie biting.ranim",
                        "zombie biting_2.ranim"});
    if (!zombieMesh.valid() || !zombieAnims.valid())
    {
        Log::error("CityAiTest: could not load the zombie mesh/skeleton/clips");
        return 1;
    }

    const AnimationClip* standupClip = nullptr;
    const AnimationClip* walkClip = nullptr;
    const AnimationClip* runClip = nullptr;
    const AnimationClip* reactionHitClip = nullptr;
    if (const AnimationSet* set = Animations().get(zombieAnims))
        for (const AnimationClip& clip : set->clips)
        {
            if (clip.name() == "zombie_standup")
                standupClip = &clip;
            else if (clip.name() == "zombie_walk")
                walkClip = &clip;
            else if (clip.name() == "zombie_run")
                runClip = &clip;
            // Kept its raw FBX action name at export ("Zombie Reaction
            // Hit"), unlike its snake_case siblings above - the .ranim file
            // itself carries this string (see the CLIP chunk), not the
            // "zombie_reaction_hit.ranim" filename passed to loadFromFiles().
            else if (clip.name() == "Zombie Reaction Hit")
                reactionHitClip = &clip;
        }
    if (!standupClip || !walkClip)
    {
        Log::error("CityAiTest: zombie_standup/zombie_walk not found in the loaded set");
        return 1;
    }
    if (!runClip)
        Log::warning("CityAiTest: zombie_run not in the set - no runners");
    if (!reactionHitClip)
        Log::warning("CityAiTest: zombie_reaction_hit not in the set - a hit that does not kill "
                    "plays no flinch");

    // The gems: one per "goal" marker, entirely separate from the zombies'
    // own "point" posts below.
    const MeshHandle gemMesh = assets.createSphere(0.3f, 12, 12);
    std::deque<Gem> gems;
    for (usize g = 0; g < goalPoints.size(); ++g)
    {
        // The marker's own Y is whatever height it was placed at in the
        // editor, not necessarily the floor - ground-snapped the same way
        // sampleGroundHeight() grounds a zombie spawn, so this is where the
        // soldier actually walks to and how pickup distance is measured.
        // The +1m float is drawn only, kept out of `gem.position` - a
        // pickup that floats above the goal it is measuring distance to
        // would be exactly as far out of reach as the float is tall.
        const glm::vec3 markerPosition = goalPoints[g]->globalPosition();
        Gem gem;
        gem.position =
            glm::vec3(markerPosition.x, sampleGroundHeight(level, markerPosition, markerPosition.y),
                     markerPosition.z);
        gem.object = scene.createGameObject("Gem " + std::to_string(g));
        gem.object->setPosition(gem.position + glm::vec3(0.0f, 1.0f, 0.0f));
        if (MeshRenderer* renderer = gem.object->addComponent<MeshRenderer>(gemMesh))
        {
            Material material = makeLit(glm::vec3(0.3f, 0.9f, 1.0f), 0.1f, 0.0f);
            material.params.emissive = glm::vec4(0.2f, 0.8f, 1.0f, 1.0f);
            material.paramsDirty = true;
            renderer->setMaterialOverride(0, material);
        }
        gems.push_back(gem);
    }

    // Plain white, tinted by Billboard::setColor() - a health bar's two bars
    // are flat colour, not a photograph, so one shared 1x1 texture is all
    // either of them ever samples.
    TextureDesc whitePixelDesc;
    whitePixelDesc.width = 1;
    whitePixelDesc.height = 1;
    whitePixelDesc.mips = 1;
    const u32 whitePixel = 0xFFFFFFFFu;
    whitePixelDesc.data = &whitePixel;
    whitePixelDesc.debugName = "texture.city_ai_test.white";
    const TextureHandle whiteTexture =
        assets.createTexture("__city_ai_test_white__", whitePixelDesc);

    // A deque, not a vector: each Zombie owns a RigidBody the physics world
    // keeps a raw pointer to, so growing the container must never move one.
    std::deque<Zombie> zombies;
    for (usize m = 0; m < spawnPoints.size(); ++m)
    {
        const glm::vec3 markerPosition = spawnPoints[m]->globalPosition();

        for (u32 i = 0; i < kZombiesPerMarker; ++i)
        {
            Zombie zombie;
            zombie.object =
                scene.createGameObject("Zombie " + std::to_string(m) + "_" + std::to_string(i));
            zombie.object->addComponent<MeshRenderer>(zombieMesh);
            zombie.object->setScale(glm::vec3(kZombieScale));

            const f32 jitterAngle = static_cast<f32>(i) / kZombiesPerMarker * 6.2831853f;
            const glm::vec3 jitter =
                i == 0 ? glm::vec3(0.0f)
                       : glm::vec3(std::cos(jitterAngle), 0.0f, std::sin(jitterAngle)) *
                             kZombieSpawnJitter;
            const glm::vec3 spawnPosition = markerPosition + jitter;
            const f32 floorY = sampleGroundHeight(level, spawnPosition, spawnPosition.y);
            zombie.object->setPosition(glm::vec3(spawnPosition.x, floorY, spawnPosition.z));
            zombie.object->setRotation(spawnPoints[m]->globalRotation());
            zombie.groundY = floorY;

            zombie.animator = zombie.object->addComponent<Animator>();
            zombie.animator->bind(zombieAnims);
            zombie.animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
            zombie.animator->layer(0).setPaused(true);

            if (const Skeleton* skeleton = zombie.animator->skeleton())
                if (!zombie.ragdoll.build(*skeleton))
                    Log::warning("CityAiTest: no humanoid rig - a zombie will not ragdoll");

            zombies.push_back(std::move(zombie));

            // Added after the move: the world stores the address of the body
            // that actually lives in the deque, not of the local that fed it.
            Zombie& placed = zombies.back();
            placed.body.setBodyType(BodyType::Kinematic);
            placed.body.setPosition(placed.object->globalPosition() +
                                    glm::vec3(0.0f, kZombieCapsuleCenter, 0.0f));
            placed.body.calculateDerivedData();
            BodyEntry entry;
            entry.body = &placed.body;
            entry.shape = &zombieCapsule;
            placed.bodyId = world.addBody(entry);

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
            placed.entity->setHealth(kZombieMaxHealth);
            horde->add(*placed.entity);

            placed.healthBarBackground =
                scene.createGameObject("HealthBarBg " + std::to_string(m) + "_" + std::to_string(i));
            if (Billboard* background = placed.healthBarBackground->addComponent<Billboard>())
            {
                background->setMode(BillboardMode::Upright);
                background->setSize(kHealthBarWidth, kHealthBarHeight);
                background->setTexture(whiteTexture);
                background->setColor(Color(20, 20, 20, 220));
                background->setDepthTest(false);
                background->setAdditive(false);
                background->setActive(false);
            }
            placed.healthBarFill =
                scene.createGameObject("HealthBarFill " + std::to_string(m) + "_" + std::to_string(i));
            placed.healthBarFillBillboard = placed.healthBarFill->addComponent<Billboard>();
            if (placed.healthBarFillBillboard)
            {
                placed.healthBarFillBillboard->setMode(BillboardMode::Upright);
                placed.healthBarFillBillboard->setSize(kHealthBarWidth, kHealthBarHeight);
                placed.healthBarFillBillboard->setTexture(whiteTexture);
                placed.healthBarFillBillboard->setColor(Color(210, 30, 30, 255));
                placed.healthBarFillBillboard->setDepthTest(false);
                placed.healthBarFillBillboard->setAdditive(false);
                placed.healthBarFillBillboard->setActive(false);
            }

            // Some start already up and hunting instead of waiting to be
            // noticed - skips Lying/Reviving/StandingUp/BlendToWalk entirely,
            // straight into the same Chasing a woken one settles into.
            if (static_cast<f32>(std::rand() % 100) / 100.0f < kAggressiveChance)
            {
                placed.runner = runClip != nullptr && (std::rand() % 2) == 0;
                placed.entity->setDesiredSpeed(placed.runner ? kRunSpeed : kChaseSpeed);
                placed.animator->layer(0).play(placed.runner ? "zombie_run" : "zombie_walk",
                                               PlayMode::Loop, 0.0f);
                placed.animator->layer(0).setSpeed(placed.runner ? kRunPlaybackSpeed
                                                                 : kWalkPlaybackSpeed);
                placed.state = ZombieState::Chasing;
            }
        }
    }
    const u32 totalZombies = static_cast<u32>(zombies.size());
    const u32 totalGems = static_cast<u32>(gems.size());

    // ---- the soldier: the one that actually fights ---------------------------
    AI::Group* soldierGroup = new AI::Group(aiWorld);
    aiWorld.add(*soldierGroup);

    Soldier soldier;
    soldier.object = soldierObject;
    {
        const glm::vec3 markerPosition = playerMarker->globalPosition();
        soldier.groundY = sampleGroundHeight(level, markerPosition, markerPosition.y);
        soldier.object->setPosition(
            glm::vec3(markerPosition.x, soldier.groundY, markerPosition.z));
    }

    AI::Entity::Settings soldierSettings;
    soldierSettings.type = 2;
    soldierSettings.senseRange = kSoldierRange;
    soldierSettings.maxVelocityChange = 0.5f;
    soldierSettings.maxSpeed = kSoldierSpeed;
    soldierSettings.desiredSpeed = kSoldierSpeed;
    soldierSettings.radius = kSoldierCapsuleRadius;
    soldierSettings.moveXScalar = soldierSettings.moveZScalar = 1.0f;
    soldierSettings.moveYScalar = 0.0f;
    soldier.entity = new AI::SquadMemberEntity(aiWorld, soldierSettings);
    soldier.entity->setPosition(soldier.object->globalPosition());
    soldier.entity->setGoalRadius(kGoalRadius);
    soldier.entity->addBehavior(navBehavior);
    soldierGroup->add(*soldier.entity);

    scene.update(0.0f);

    scene.rebuildStaticIndex();

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    const f32 worldRadius = glm::length(levelData.bounds.max - levelData.bounds.min);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, glm::max(worldRadius * 4.0f, 100.0f));
    scene.setActiveCamera(camera);

    // A spectator, not a player: no target, no collision, RIGHT mouse drags
    // the look so the cursor stays free for the panel below the rest of the
    // time - the same convention examples/ai_squad and examples/city already
    // use FreeFly with.
    const glm::vec3 spectatorSpawn = playerMarker->globalPosition() + glm::vec3(0.0f, 20.0f, 0.0f);
    cameraObject->setPosition(spectatorSpawn);
    FreeFly* freeFly = cameraObject->addComponent<FreeFly>();
    freeFly->setMoveSpeed(8.0f);
    freeFly->setSprintMultiplier(30.0f);

    // F1 toggle (below, in the loop) between the free spectator above and
    // this - the follow, mouse-look and swept-sphere wall collision all live
    // in ThirdPerson itself (CameraControllers.h), the same component and the
    // same tuning examples/zombie_night's own camera uses, aimed at the
    // soldier instead of zombie_night's player. Both sit on the same
    // GameObject; only one is ever active; FreeFly owns RIGHT-drag while
    // third-person is off.
    ThirdPerson* thirdPerson = cameraObject->addComponent<ThirdPerson>();
    thirdPerson->setTarget(soldier.object);
    thirdPerson->setDistance(6.0f);
    thirdPerson->setDistanceLimits(2.0f, 15.0f);
    thirdPerson->setHeightOffset(1.6f);
    thirdPerson->setLookSpeed(0.06f);
    thirdPerson->setCollisionOctree(&levelOctree);
    thirdPerson->setCollisionRadius(0.25f);
    thirdPerson->setActive(false);
    bool thirdPersonActive = false;

    // ---- the weapon, without a rig or a body to hang it on -------------------
    // See the file's own header comment: no capsule, no "arma"/"mira" - the
    // shot fires from the camera itself. Everything past this point is
    // zombie_night's own Beam/Billboard/Decals/ParticleEffect setup,
    // unchanged.
    GameObject* boltObject = scene.createGameObject("Bolt");
    Beam* bolt = boltObject->addComponent<Beam>();
    bolt->setWidth(0.04f);
    bolt->setSegmentLength(1.5f);
    bolt->setColor(Color(140, 220, 255, 255), Color(80, 180, 255, 0));
    bolt->setTravelTime(0.12f);
    bolt->setAdditive(true);
    bolt->setDepthTest(true);

    // "mira" already tracks the weapon's real muzzle point through
    // soldier_weapon -> arma's BoneAttachment - see zombie_night's own
    // main.cpp for the identical setup.
    const TextureHandle muzzleFlashTextures[2] = {
        assets.loadTexture("images/Flash1_1.png", ColorSpace::sRGB, false),
        assets.loadTexture("images/Flash1_2.png", ColorSpace::sRGB, false)};
    Billboard* muzzleFlash = muzzle->addComponent<Billboard>();
    muzzleFlash->setMode(BillboardMode::Free);
    muzzleFlash->setSize(0.35f, 0.35f);
    muzzleFlash->setAdditive(true);
    muzzleFlash->setDepthTest(true);
    muzzleFlash->setActive(false);

    // ---- the soldier's fake shadow, Quake 2 style -----------------------
    // A round alpha-blended blob held flat under the feet, repositioned onto
    // whatever is directly below every frame (see the main loop, near the
    // soldier's own groundY sample) - no shadow map, no receiver material to
    // get right, works identically on the lightmapped ground the real
    // cascade cannot touch (see the shader investigation above).
    std::vector<u32> shadowBlobPixels;
    buildSoftDotPixels(32u, 0x00000000u, shadowBlobPixels);
    TextureDesc shadowBlobDesc;
    shadowBlobDesc.width = 32;
    shadowBlobDesc.height = 32;
    shadowBlobDesc.mips = 0;
    shadowBlobDesc.data = shadowBlobPixels.data();
    shadowBlobDesc.debugName = "texture.city_ai_test.shadow_blob";
    const TextureHandle shadowBlobTexture =
        assets.createTexture("__city_ai_test_shadow_blob__", shadowBlobDesc);

    // Same dot, white this time so the blood tint below multiplies through
    // instead of against black - see buildSoftDotPixels.
    std::vector<u32> bloodDropletPixels;
    buildSoftDotPixels(16u, 0x00FFFFFFu, bloodDropletPixels);
    TextureDesc bloodDropletDesc;
    bloodDropletDesc.width = 16;
    bloodDropletDesc.height = 16;
    bloodDropletDesc.mips = 0;
    bloodDropletDesc.data = bloodDropletPixels.data();
    bloodDropletDesc.debugName = "texture.city_ai_test.blood_droplet";
    const TextureHandle bloodDropletTexture =
        assets.createTexture("__city_ai_test_blood_droplet__", bloodDropletDesc);

    GameObject* soldierShadowObject = scene.createGameObject("SoldierShadowBlob");
    // Fixed mode reads its plane straight off the owner's own right()/up() -
    // no separate axis fields to set (see Billboard::onLateUpdate()). A
    // billboard at identity rotation stands upright facing -Z; pitched -90
    // degrees about X, right() stays world +X and up() becomes world -Z, so
    // their cross product - the quad's own normal - points world +Y: flat
    // on the ground, facing the sky.
    soldierShadowObject->setRotation(
        glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    Billboard* soldierShadow = soldierShadowObject->addComponent<Billboard>();
    soldierShadow->setMode(BillboardMode::Fixed);
    soldierShadow->setSize(0.7f, 0.7f);
    soldierShadow->setTexture(shadowBlobTexture);
    soldierShadow->setAdditive(false);
    soldierShadow->setDepthTest(true);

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
    if (DecalSystem* decals = engine.decals())
        decalBulletHole = decals->addProcedural(DecalSystem::Procedural::BulletHole, 1u);
    std::deque<BloodSplash> bloodSplashes;

    bool showColliders = false;
    f32 freeFlyMoveSpeed = freeFly->moveSpeed();
    f32 freeFlySprintMultiplier = freeFly->sprintMultiplier();
    f32 freeFlyLookSpeed = freeFly->lookSpeed();
    f32 noticeRange = kNoticeRange;
    f32 noticeHalfAngle = kNoticeHalfAngle;
    f32 loseGraceTime = kLoseGraceTime;
    f32 zombieChaseSpeed = kChaseSpeed;
    f32 zombieRunSpeed = kRunSpeed;
    f32 zombieWalkPlaybackSpeed = kWalkPlaybackSpeed;
    f32 zombieRunPlaybackSpeed = kRunPlaybackSpeed;

    u32 muzzleFlashFrame = 0;
    f32 muzzleFlashTimer = 0.0f;
    bool wasBoltFiring = false;
    bool pendingHit = false;
    glm::vec3 pendingHitPoint(0.0f);
    glm::vec3 pendingHitNormal(0.0f, 1.0f, 0.0f);
    u32 pendingHitBody = 0xFFFFFFFFu;
    glm::vec3 boltStart(0.0f);
    glm::vec3 boltEnd(0.0f);
    f32 boltElapsed = 0.0f;
    u32 kills = 0;
    u32 gemsCollected = 0;
    // Picked at random, not nearest - kept across frames until it is
    // collected (or shot interrupts the trip), so the soldier commits to one
    // trip instead of re-rolling a new destination every frame.
    Gem* soldierGemTarget = nullptr;
    // Same reasoning: kept across frames (kSoldierTargetSwitchMargin below
    // decides when it is actually worth abandoning) instead of recomputed
    // fresh - a recomputed-every-frame "nearest" is what was making the
    // soldier spin.
    Zombie* soldierCombatTarget = nullptr;
    // Persists across frames so the danger radius itself can widen once
    // retreating has already started - see kSoldierRetreatExitMargin.
    bool soldierIsRetreating = false;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // A spectator, not a player: FreeFly (scene.update() below) already
        // owns WASD/RIGHT-drag entirely, so there is nothing to drive here -
        // just read back where it put the camera. R still resets position;
        // FreeFly has no exposed way to reset its own accumulated pitch, so
        // the view direction is left as it was.
        if (Input::isKeyPressed(KEY_R) && !thirdPersonActive)
            cameraObject->setPosition(spectatorSpawn);

        // F1: only one of FreeFly/ThirdPerson is ever active, or both would
        // read RIGHT-drag and fight over the camera's transform every frame.
        // snap() on the way in - onUpdate() eases toward the soldier from
        // wherever FreeFly was last parked otherwise, which reads as the
        // view flying across the level for a second rather than cutting.
        if (Input::isKeyPressed(KEY_F1))
        {
            thirdPersonActive = !thirdPersonActive;
            freeFly->setActive(!thirdPersonActive);
            thirdPerson->setActive(thirdPersonActive);
            if (thirdPersonActive)
                thirdPerson->snap();
            // ThirdPerson reads the mouse delta every frame, unconditionally
            // - same comment as examples/player_demo's own camera setup:
            // with the cursor free-roaming it hits the edge of the screen
            // and yaw stops accumulating past that point. Relative mode
            // hides the cursor and reports motion with no travel limit,
            // which is the "lock" this needed. FreeFly already gates its own
            // look on a held RIGHT button, so it wants the cursor back and
            // visible - the ImGui panel underneath needs it free too.
            engine.getWindow().setRelativeMouseMode(thirdPersonActive);
        }

        // Same F5 convention as examples/zombie_night's own main.cpp.
        if (Input::isKeyPressed(KEY_F5))
            engine.setImGuiVisible(!engine.imGuiVisible());

        // F3: raw sun shadow term in greyscale (the same "Shadow factor"
        // debug mode SettingsPanel's own "Debug and lighting" section
        // exposes in the editor) - white is "nothing thinks this pixel is in
        // shadow", the direct answer to "is the cascade actually reaching
        // the ground here" without guessing from how it looks lit.
        if (Input::isKeyPressed(KEY_F3))
            if (Lighting* lighting = engine.lighting())
                lighting->debugMode = lighting->debugMode == LightingDebugMode::ShadowFactor
                                         ? LightingDebugMode::Lit
                                         : LightingDebugMode::ShadowFactor;

        // F4: which of the 4 cascades each pixel actually samples, tinted
        // per index - confirms the fitted frustum really covers where the
        // soldier/ground are (rather than everything landing past the last
        // split, where ShadowFactor's own fade-to-unshadowed kicks in).
        if (Input::isKeyPressed(KEY_F4))
            if (Lighting* lighting = engine.lighting())
                lighting->debugMode = lighting->debugMode == LightingDebugMode::CascadeIndex
                                         ? LightingDebugMode::Lit
                                         : LightingDebugMode::CascadeIndex;

        // ---- the soldier: target pick, movement, fire - all of it AI ---------
        Zombie* soldierTarget = nullptr;
        {
            // Nearest candidate this frame, and how many living zombies sit
            // inside danger radius - the second number is what decides
            // whether this is "aim and hold" or "back off and keep firing"
            // below.
            Zombie* nearestCandidate = nullptr;
            f32 nearestDistance = std::numeric_limits<f32>::max();
            f32 currentTargetDistance = std::numeric_limits<f32>::max();
            u32 nearbyThreatCount = 0;
            glm::vec3 threatCentroid(0.0f);
            // Widened once already retreating - see kSoldierRetreatExitMargin.
            const f32 nearbyThreatRadius =
                soldierIsRetreating ? kSoldierDangerRadius + kSoldierRetreatExitMargin
                                    : kSoldierDangerRadius;
            for (Zombie& zombie : zombies)
            {
                if (zombie.dead)
                    continue;
                const f32 distance =
                    glm::length(zombie.object->globalPosition() - soldier.object->globalPosition());
                if (distance <= nearbyThreatRadius)
                {
                    ++nearbyThreatCount;
                    threatCentroid += zombie.object->globalPosition();
                }
                if (distance > kSoldierDangerRadius &&
                   !canSee(*soldier.object, zombie.object->globalPosition(), kSoldierRange,
                          kSoldierHalfAngle, level))
                    continue;
                if (distance < nearestDistance)
                {
                    nearestDistance = distance;
                    nearestCandidate = &zombie;
                }
                if (&zombie == soldierCombatTarget)
                    currentTargetDistance = distance;
            }
            if (soldierCombatTarget && soldierCombatTarget->dead)
                soldierCombatTarget = nullptr;
            // A candidate has to beat the CURRENT target by a real margin to
            // take over - see kSoldierTargetSwitchMargin. No current target
            // yet just takes whatever is nearest.
            if (!soldierCombatTarget ||
               currentTargetDistance == std::numeric_limits<f32>::max() ||
               (nearestCandidate && nearestCandidate != soldierCombatTarget &&
                nearestDistance + kSoldierTargetSwitchMargin < currentTargetDistance))
                soldierCombatTarget = nearestCandidate;
            soldierTarget = soldierCombatTarget;

            // No zombie in sight - head for an uncollected gem instead, so it
            // is always going somewhere. Picked at random rather than
            // nearest (see soldierGemTarget above), and kept until it is
            // actually collected.
            glm::vec3 goal = soldier.object->globalPosition();
            // Set only in the retreat branch just below, and read where the
            // walk animation is picked further down - not re-derived from
            // velocity there. Avoidance alone (kAvoidDistance, applied to the
            // soldier's own entity the same as every zombie's) can point
            // velocity briefly away from a single target it is still
            // approaching normally whenever that target closes inside the
            // radius from its own side, well short of an actual retreat; the
            // real "am I retreating" answer already exists right here.
            bool soldierRetreating = false;
            if (soldierTarget)
            {
                const glm::vec3 targetPosition = soldierTarget->object->globalPosition();
                if (nearbyThreatCount >= kSoldierSurroundedCount)
                {
                    soldierRetreating = true;
                    // Away from the crowd, not away from any one zombie -
                    // backing straight off the nearest still walks into
                    // whichever one is behind it.
                    threatCentroid /= static_cast<f32>(nearbyThreatCount);
                    glm::vec3 away = soldier.object->globalPosition() - threatCentroid;
                    away.y = 0.0f;
                    const f32 awayLength = glm::length(away);
                    const glm::vec3 naiveDirection =
                        awayLength > 1.0e-3f
                            ? away / awayLength
                            : -glm::vec3(soldier.object->forward().x, 0.0f,
                                        soldier.object->forward().z);
                    // Away from the crowd is a direction, not a route - see
                    // chooseRetreatDirection for why this cannot just take it
                    // as given.
                    const glm::vec3 retreatDirection = chooseRetreatDirection(
                        soldier.object->globalPosition(), naiveDirection, kSoldierRetreatDistance,
                        level);
                    goal = soldier.object->globalPosition() + retreatDirection * kSoldierRetreatDistance;
                }
                else
                {
                    // Stops kSoldierPreferredRange short instead of walking
                    // onto the target's exact position - point-blank is also
                    // melee range for whatever else is nearby.
                    glm::vec3 toTarget = targetPosition - soldier.object->globalPosition();
                    toTarget.y = 0.0f;
                    const f32 approachDistance = glm::length(toTarget);
                    goal = approachDistance > kSoldierPreferredRange
                              ? soldier.object->globalPosition() +
                                    toTarget * (1.0f - kSoldierPreferredRange / approachDistance)
                              : soldier.object->globalPosition();
                }
            }
            else
            {
                if (soldierGemTarget && soldierGemTarget->collected)
                    soldierGemTarget = nullptr;
                if (!soldierGemTarget)
                {
                    std::vector<Gem*> uncollected;
                    for (Gem& gem : gems)
                        if (!gem.collected)
                            uncollected.push_back(&gem);
                    if (!uncollected.empty())
                        soldierGemTarget =
                            uncollected[static_cast<usize>(std::rand()) % uncollected.size()];
                }
                if (soldierGemTarget)
                    goal = soldierGemTarget->position;
            }
            // Feeds nearbyThreatRadius above, next frame - see
            // kSoldierRetreatExitMargin.
            soldierIsRetreating = soldierRetreating;
            soldier.entity->setGoal(goal);

            glm::vec3 stepped = soldier.entity->position();
            soldier.groundY = sampleGroundHeight(level, stepped, soldier.groundY);
            stepped.y = soldier.groundY;
            soldier.object->setPosition(stepped);
            // A hair above the floor it was just sampled on - coplanar with
            // its own receiver is exactly the depth fight a decal margin
            // exists to dodge everywhere else in this file.
            soldierShadowObject->setPosition(
                glm::vec3(stepped.x, soldier.groundY + 0.02f, stepped.z));

            // Rebuilt every frame rather than accumulated - an influencer is
            // where the soldier IS now, not everywhere he has walked (see
            // examples/vegetation's own grass panel for the same idiom).
            if (grass)
            {
                grass->clearInfluencers();
                grass->addInfluencer(stepped, kSoldierGrassInfluenceRadius,
                                     kSoldierGrassInfluenceForce);
            }

            const glm::vec3 velocity = soldier.entity->velocity();
            const f32 travelSpeed = glm::length(glm::vec2(velocity.x, velocity.z));
            if (soldierTarget)
            {
                // A target in view decides facing on its own, whatever the
                // feet are doing - closing distance, holding, or backing off
                // a crowd, the gun stays on it. Tying this to velocity
                // instead (as approaching still did before this) is what
                // read as spinning: several zombies pulling the soldier's
                // own avoidance one way and the next frame the other flips
                // the heading it derives from just as fast.
                glm::vec3 toTarget =
                    soldierTarget->object->globalPosition() - soldier.object->globalPosition();
                toTarget.y = 0.0f;
                if (glm::dot(toTarget, toTarget) > 1.0e-6f)
                    soldier.object->lookAt(soldier.object->globalPosition() -
                                           glm::normalize(toTarget));
            }
            else if (travelSpeed > 1e-3f)
            {
                const glm::vec3 heading = glm::vec3(velocity.x, 0.0f, velocity.z) / travelSpeed;
                soldier.object->lookAt(soldier.object->globalPosition() - heading);
            }

            // Facing is target-locked now (see above), not velocity-locked,
            // so travel and facing can point opposite ways - retreating from
            // a crowd while still shooting at it is exactly that.
            // soldierRetreating (set above, where the retreat goal itself is
            // decided) picks the real backward-run clip instead of the
            // forward one translated backward - a velocity/forward() dot
            // product read the same way, but caught the soldier's own
            // avoidance nudging it briefly off a target it was still
            // approaching normally too, well before kSoldierSurroundedCount
            // ever called it a retreat.

            // Nothing switches the clip back once stand_fire_one_shot
            // finishes on its own - see zombie_night's own comment on this
            // exact line - so run/idle below stay hands-off while it plays.
            const bool soldierFiring = soldierAnimator->layer(0).isPlaying("stand_fire_one_shot") &&
                                       !soldierAnimator->layer(0).finished();
            if (!soldierFiring && soldierRetreating && travelSpeed > 1e-3f)
                soldierAnimator->play("stand_run_backward_aim", PlayMode::Loop, 0.15f);
            else if (!soldierFiring && travelSpeed > 1e-3f)
                soldierAnimator->play("stand_run_forward_aim", PlayMode::Loop, 0.15f);
            else if (!soldierFiring)
                soldierAnimator->play("stand_idle_aim", PlayMode::Loop, 0.15f);

            soldier.fireCooldown = glm::max(soldier.fireCooldown - dt, 0.0f);
            if (soldierTarget && soldier.fireCooldown <= 0.0f)
            {
                soldier.fireCooldown = kSoldierFireCooldown;
                soldierAnimator->play("stand_fire_one_shot", PlayMode::Once, 0.08f);

                const glm::vec3 muzzlePosition = muzzle->globalPosition();
                const glm::vec3 targetPoint = soldierTarget->object->globalPosition() +
                                              glm::vec3(0.0f, kZombieCapsuleCenter, 0.0f);
                const glm::vec3 toTarget = targetPoint - muzzlePosition;
                const f32 aimDistance = glm::length(toTarget);
                Ray aimRay;
                aimRay.origin = muzzlePosition;
                aimRay.direction =
                    aimDistance > 1.0e-4f ? toTarget / aimDistance : glm::vec3(0.0f, 0.0f, -1.0f);
                Physics::WorldRayHit aimHit;
                const bool aimDidHit =
                    world.raycast(aimRay, 200.0f, Physics::QueryFilter(), aimHit);

                pendingHit = aimDidHit;
                pendingHitPoint = aimHit.point;
                pendingHitNormal = aimHit.normal;
                pendingHitBody = aimHit.body;

                boltStart = muzzlePosition;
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
        }
        const glm::vec3 playerPosition = soldier.object->globalPosition();

        if (muzzleFlashTimer > 0.0f)
        {
            muzzleFlashTimer -= dt;
            if (muzzleFlashTimer <= 0.0f)
                muzzleFlash->setActive(false);
        }
        const bool boltFiring = bolt->isFiring();
        if (boltFiring)
        {
            boltElapsed += dt;
            const f32 t = glm::clamp(boltElapsed / bolt->travelTime(), 0.0f, 1.0f);
            boltVisual->setPosition(glm::mix(boltStart, boltEnd, t));
        }
        if (wasBoltFiring && !boltFiring)
        {
            boltVisual->setVisible(false);
            if (pendingHit)
            {
                Zombie* hitZombie = nullptr;
                for (Zombie& zombie : zombies)
                    if (!zombie.dead && pendingHitBody == zombie.bodyId)
                    {
                        hitZombie = &zombie;
                        break;
                    }

                if (hitZombie)
                    spawnBloodSplash(bloodSplashes, world, pendingHitPoint, pendingHitBody, 8u);
                else if (decalBulletHole >= 0)
                    if (DecalSystem* decals = engine.decals())
                        decals->placeOnSurface(pendingHitPoint, pendingHitNormal, decalBulletHole,
                                               0.35f, 0.05f, 0.0f);
                ParticleEffectPool::getSingleton().spawn(
                    hitZombie ? ParticleEffect::presetBlood() : ParticleEffect::presetBulletImpact(),
                    24, pendingHitPoint, pendingHitNormal);

                if (hitZombie)
                {
                    hitZombie->entity->applyDamage(kShotDamage);
                    hitZombie->healthBarTimer = kHealthBarVisibleDuration;
                    const f32 healthFraction =
                        glm::clamp(hitZombie->entity->health() / kZombieMaxHealth, 0.0f, 1.0f);
                    if (hitZombie->healthBarBackground)
                        hitZombie->healthBarBackground->setActive(true);
                    if (hitZombie->healthBarFillBillboard)
                    {
                        hitZombie->healthBarFillBillboard->setActive(true);
                        hitZombie->healthBarFillBillboard->setSize(kHealthBarWidth * healthFraction,
                                                                    kHealthBarHeight);
                    }

                    if (!hitZombie->entity->alive())
                    {
                        hitZombie->dead = true;
                        ++kills;
                        if (hitZombie->healthBarBackground)
                            hitZombie->healthBarBackground->setActive(false);
                        if (hitZombie->healthBarFillBillboard)
                            hitZombie->healthBarFillBillboard->setActive(false);
                        if (hitZombie->ragdoll.valid())
                        {
                            hitZombie->ragdoll.activate(world, hitZombie->animator->globalPose(),
                                                        hitZombie->animator->localPose(),
                                                        hitZombie->object->globalTransform());
                            hitZombie->animator->setPoseEditMode(true);
                            // The bolt's own travel direction, muzzle to hit
                            // point - a limp ragdoll dropped straight down
                            // has no sense of having been shot at all.
                            const glm::vec3 boltPath = boltEnd - boltStart;
                            const f32 boltLength = glm::length(boltPath);
                            const glm::vec3 shotDirection =
                                boltLength > 1.0e-4f ? boltPath / boltLength : glm::vec3(0.0f, 0.0f, 1.0f);
                            if (RigidBody* hips = hitZombie->ragdoll.body(RagdollPart::Hips))
                                hips->applyImpulseAtPoint(shotDirection * kKillImpulse, pendingHitPoint);
                        }
                        else
                            hitZombie->animator->layer(0).setSpeed(0.0f);
                    }
                    else
                    {
                        // A kill still ragdolls from whatever pose it died
                        // in, reaction clip or not - only a hit that leaves
                        // it standing needs one.
                        switch (hitZombie->state)
                        {
                        case ZombieState::Chasing:
                        case ZombieState::Attacking:
                        case ZombieState::Returning:
                            // A missing clip name would leave the layer with
                            // no resolvable AnimationClip at all - unlike
                            // Once/Loop played by name elsewhere in this
                            // file, this one is never verified to exist
                            // until asked to play, so the guard is load-time
                            // (reactionHitClip above), not a silent no-op
                            // here.
                            if (reactionHitClip)
                                hitZombie->animator->layer(0).playOneShot(
                                    "Zombie Reaction Hit",
                                    hitZombie->runner ? "zombie_run" : "zombie_walk",
                                    kReactionCrossfade);
                            break;
                        case ZombieState::Lying:
                            // Its own layer is mid pose-edit-mode blend, not
                            // a normal playing clip - playOneShot() would not
                            // even show. Picked up by the Lying case below,
                            // the same frame.
                            hitZombie->forceWake = true;
                            break;
                        default:
                            break;
                        }
                    }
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
        }
        wasBoltFiring = boltFiring;

        world.update(dt);
        stepBloodSplashes(bloodSplashes, dt, bloodDropletTexture, scene);

        // ---- gems -------------------------------------------------------------
        for (Gem& gem : gems)
        {
            if (gem.collected)
                continue;
            if (glm::length(gem.position - playerPosition) > kGemPickupRadius)
                continue;
            gem.collected = true;
            ++gemsCollected;
            // Where the orb was actually floating, not gem.position - that
            // is the ground anchor the AI paths to and measures pickup
            // distance from now, a metre below where the model sits.
            const glm::vec3 gemVisualPosition = gem.object->globalPosition();
            gem.object->setVisible(false);

            // A firework burst tinted to match the gem, plus a brief bright
            // flash - the same ImpactLight technique the bullet impact below
            // uses, recoloured, for a "collected" pop instead of a hit.
            ParticleSystem::Emitter sparkle = ParticleEffect::presetFirework();
            sparkle.colorBegin = glm::vec4(0.6f, 0.9f, 1.0f, 1.0f);
            sparkle.colorEnd = glm::vec4(0.85f, 0.6f, 1.0f, 0.0f);
            ParticleEffectPool::getSingleton().spawn(sparkle, 40, gemVisualPosition,
                                                     glm::vec3(0.0f, 1.0f, 0.0f));

            GameObject* glow = scene.createGameObject("GemSparkle");
            glow->setPosition(gemVisualPosition);
            PointLight* light = glow->addComponent<PointLight>();
            light->setColor(glm::vec3(0.6f, 0.9f, 1.0f));
            light->setIntensity(10.0f);
            light->setRange(4.0f);
            glow->addComponent<SelfDestroy>()->setLifetime(0.4f);
        }

        // ---- the zombies ----------------------------------------------------
        aiWorld.iterate(dt);
        for (Zombie& zombie : zombies)
        {
            if (zombie.dead)
            {
                if (zombie.ragdoll.active())
                {
                    std::vector<LocalPose> pose = zombie.animator->localPose();
                    zombie.ragdoll.writePose(pose);
                    for (u32 i = 0; i < pose.size(); ++i)
                        zombie.animator->setBoneLocalPose(i, pose[i]);
                }
                continue;
            }

            const glm::vec3 zombiePosition = zombie.object->globalPosition();
            glm::vec3 toPlayer = playerPosition - zombiePosition;
            toPlayer.y = 0.0f;
            const f32 distance = glm::length(toPlayer);

            if (zombie.healthBarTimer > 0.0f)
            {
                zombie.healthBarTimer -= dt;
                const glm::vec3 barPosition =
                    zombiePosition + glm::vec3(0.0f, kZombieCapsuleCenter * 2.0f +
                                                        kHealthBarHeightAboveHead,
                                               0.0f);
                if (zombie.healthBarBackground)
                    zombie.healthBarBackground->setPosition(barPosition);
                if (zombie.healthBarFill)
                    zombie.healthBarFill->setPosition(barPosition);
                if (zombie.healthBarTimer <= 0.0f)
                {
                    if (zombie.healthBarBackground)
                        zombie.healthBarBackground->setActive(false);
                    if (zombie.healthBarFillBillboard)
                        zombie.healthBarFillBillboard->setActive(false);
                }
            }

            switch (zombie.state)
            {
            case ZombieState::Lying:
                if (zombie.forceWake || distance <= kForceWakeDistance ||
                   canSee(*zombie.object, playerPosition, noticeRange, noticeHalfAngle, level))
                {
                    zombie.forceWake = false;
                    zombie.runner = runClip != nullptr && (std::rand() % 2) == 0;
                    zombie.entity->setDesiredSpeed(zombie.runner ? zombieRunSpeed
                                                                 : zombieChaseSpeed);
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
                    (zombie.runner ? runClip : walkClip)->sample(0.0f, zombie.blendTo);
                    zombie.blendTimer = 0.0f;
                    zombie.state = ZombieState::BlendToWalk;
                }
                break;

            case ZombieState::Chasing:
                {
                    if (canSee(*zombie.object, playerPosition, noticeRange,
                                        noticeHalfAngle, level))
                        zombie.loseTimer = 0.0f;
                    else if ((zombie.loseTimer += dt) >= loseGraceTime)
                    {
                        zombie.returnSpawn =
                            nearestSpawn(spawnPoints, zombie.object->globalPosition());
                        zombie.entity->setGoal(zombie.returnSpawn->globalPosition());
                        zombie.state = ZombieState::Returning;
                        break;
                    }

                    zombie.entity->setGoal(playerPosition);
                    zombie.entity->setDesiredSpeed(zombie.runner ? zombieRunSpeed
                                                                 : zombieChaseSpeed);
                    glm::vec3 stepped = zombie.entity->position();
                    zombie.groundY = sampleGroundHeight(level, stepped, zombie.groundY);
                    stepped.y = zombie.groundY + kWalkHeightOffset;
                    zombie.object->setPosition(stepped);
                    zombie.animator->layer(0).setSpeed(
                        zombie.runner ? zombieRunPlaybackSpeed : zombieWalkPlaybackSpeed);

                    const glm::vec3 velocity = zombie.entity->velocity();
                    const f32 travelSpeed = glm::length(glm::vec2(velocity.x, velocity.z));
                    if (travelSpeed > 1e-3f)
                    {
                        const glm::vec3 heading =
                            glm::vec3(velocity.x, 0.0f, velocity.z) / travelSpeed;
                        zombie.object->lookAt(zombie.object->globalPosition() - heading);
                    }
                    if (distance <= kAttackRange)
                    {
                        ++zombie.attackBout;
                        const char* attackClip =
                            (zombie.attackBout % kBiteEveryAttacks == 0)
                                ? ((std::rand() % 2) == 0 ? "zombie biting" : "zombie biting_2")
                                : "zombie_attack";
                        zombie.animator->layer(0).play(attackClip, PlayMode::Loop, 0.15f);
                        zombie.animator->layer(0).setSpeed(kAttackPlaybackSpeed);
                        zombie.state = ZombieState::Attacking;
                    }
                }
                break;

            case ZombieState::Attacking:
                if (canSee(*zombie.object, playerPosition, noticeRange, noticeHalfAngle,
                                    level))
                    zombie.loseTimer = 0.0f;
                else if ((zombie.loseTimer += dt) >= loseGraceTime)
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
                    if (canSee(*zombie.object, playerPosition, noticeRange,
                                        noticeHalfAngle, level))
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
                    const f32 travelSpeed = glm::length(glm::vec2(velocity.x, velocity.z));
                    if (travelSpeed > 1e-3f)
                    {
                        const glm::vec3 heading =
                            glm::vec3(velocity.x, 0.0f, velocity.z) / travelSpeed;
                        zombie.object->lookAt(zombie.object->globalPosition() - heading);
                    }

                    glm::vec3 toHome = home->globalPosition() - zombie.object->globalPosition();
                    toHome.y = 0.0f;
                    if (glm::length(toHome) <= kGoalRadius)
                    {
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

        scene.update(dt);

        if (showColliders)
            world.debugDraw();
        for (Zombie& zombie : zombies)
        {
            if (zombie.dead)
                continue;
            Color color(120, 120, 120, 255);
            if (zombie.state == ZombieState::Chasing || zombie.state == ZombieState::Attacking)
                color = Color::Red;
            else if (zombie.state == ZombieState::Returning)
                color = Color(255, 160, 0, 255);
            drawCapsule(DebugDraw(), zombie.object->globalPosition(), kZombieCapsuleRadius,
                       2.0f * kZombieCapsuleHalfHeight, color);
        }
        if (showColliders)
            drawCapsule(DebugDraw(), soldier.object->globalPosition(), kSoldierCapsuleRadius,
                       2.0f * kSoldierCapsuleHalfHeight,
                       soldierTarget ? Color(255, 220, 60, 255) : Color(60, 200, 255, 255));

        engine.render(scene);

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("City AI Test");
        ImGui::TextWrapped("Spectator: RIGHT drag to look, WASD to fly, SHIFT sprints. The "
                           "soldier fights entirely on its own.");
        ImGui::Separator();
        ImGui::Text("kills %u / %u    gems %u / %u", kills, totalZombies, gemsCollected,
                    totalGems);
        if (kills == totalZombies && gemsCollected == totalGems)
            ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.3f, 1.0f), "Cleared.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Spectator", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const glm::vec3 pos = cameraObject->globalPosition();
            ImGui::Text("position (%.1f, %.1f, %.1f)", static_cast<f64>(pos.x),
                        static_cast<f64>(pos.y), static_cast<f64>(pos.z));
            if (ImGui::SliderFloat("move speed", &freeFlyMoveSpeed, 1.0f, 40.0f))
                freeFly->setMoveSpeed(freeFlyMoveSpeed);
            if (ImGui::SliderFloat("sprint multiplier", &freeFlySprintMultiplier, 1.0f, 6.0f))
                freeFly->setSprintMultiplier(freeFlySprintMultiplier);
            if (ImGui::SliderFloat("look speed", &freeFlyLookSpeed, 0.02f, 0.4f))
                freeFly->setLookSpeed(freeFlyLookSpeed);
            ImGui::Checkbox("draw physics colliders", &showColliders);
        }

        if (ImGui::CollapsingHeader("Soldier", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const glm::vec3 pos = soldier.object->globalPosition();
            ImGui::Text("position (%.1f, %.1f, %.1f)", static_cast<f64>(pos.x),
                        static_cast<f64>(pos.y), static_cast<f64>(pos.z));
            ImGui::Text("target: %s", soldierTarget ? "engaging" : "none - seeking a gem");
            ImGui::TextWrapped("Yellow capsule while it has a target in its cone and line of "
                               "sight, blue otherwise.");
        }

        if (ImGui::CollapsingHeader("Zombies", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::SliderFloat("notice range", &noticeRange, 2.0f, 60.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Distance a Lying zombie can wake from - still gated by the "
                                  "cone and line-of-sight below.");
            ImGui::SliderFloat("notice half-angle", &noticeHalfAngle, 10.0f, 180.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Degrees either side of its own facing. 180 disables the cone "
                                  "entirely (any direction notices).");
            ImGui::SliderFloat("lose grace time", &loseGraceTime, 0.0f, 8.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Seconds of lost sight/range/cone before a Chasing/Attacking "
                                  "zombie gives up and walks to its nearest marker.");
            ImGui::Separator();
            ImGui::SliderFloat("chase speed", &zombieChaseSpeed, 0.2f, 3.0f);
            ImGui::SliderFloat("run speed", &zombieRunSpeed, 0.2f, 6.0f);
            ImGui::SliderFloat("walk clip speed", &zombieWalkPlaybackSpeed, 0.3f, 2.5f);
            ImGui::SliderFloat("run clip speed", &zombieRunPlaybackSpeed, 0.3f, 2.5f);
            ImGui::Separator();
            for (usize i = 0; i < zombies.size(); ++i)
            {
                const char* stateName = "Dead";
                if (!zombies[i].dead)
                    switch (zombies[i].state)
                    {
                    case ZombieState::Lying: stateName = "Lying"; break;
                    case ZombieState::Reviving: stateName = "Reviving"; break;
                    case ZombieState::StandingUp: stateName = "StandingUp"; break;
                    case ZombieState::BlendToWalk: stateName = "BlendToWalk"; break;
                    case ZombieState::Chasing: stateName = "Chasing"; break;
                    case ZombieState::Attacking: stateName = "Attacking"; break;
                    case ZombieState::Returning: stateName = "Returning"; break;
                    }
                ImGui::Text("zombie %zu: %s%s", i, stateName,
                            !zombies[i].dead && zombies[i].runner ? " (runner)" : "");
            }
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

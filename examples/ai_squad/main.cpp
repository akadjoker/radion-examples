// SquadDemo - a technical port of the Game Institute AI Demo
// (docs/ai/AI_Demo) onto Radion::AI. It exercises the lib's non-trivial
// stack, all in one scene:
//   * a WaypointNetwork with A* routing (PathfindBehavior computes the route
//     on its own when the goal has no line of sight);
//   * a squad: leader + pointman + flankers, driven by the leader/member
//     state machines (SquadAI.h) and held in formation (FormationBehavior);
//   * Points of Interest the squad can be ordered to;
//   * switchable commands (patrol waypoints / POIs / rally / stand ground /
//     attack) and formation shapes, all visualised with the debug drawer.
//
// The reference demo's formation offsets are hardcoded in units of tens of
// metres, so this arena is built at that scale (waypoints ~170 units apart)
// rather than the toy scale the flocking demo uses.

#include "PCH.h"

#include "AI.h"
#include "Animation.h"
#include "AssetManager.h"
#include "Beam.h"
#include "Billboard.h"
#include "BoneAttachment.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "ParticleEffect.h"
#include "ParticleEffectPool.h"
#include "Scene.h"
#include "common.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <string>

using namespace Radion;

namespace
{

const char* kSettingsFile = RADION_ASSET_DIR "/ai_squad.settings";

constexpr f32 kSceneRadius = 220.0f;

// ---- squad tuning (mirrors the reference AI Demo) -------------------------
constexpr f32 kMaxVelocityChange = 1.0f;
constexpr f32 kMaxSpeed = 5.0f;
constexpr f32 kDesiredSpeed = 3.0f;
constexpr f32 kSenseRange = 220.0f;
constexpr f32 kGoalReachedRadius = 50.0f;
constexpr f32 kFormationRadius = 25.0f;
constexpr f32 kPathfindTurnRate = 0.2f;
constexpr f32 kAvoidDistance = 6.0f; // keep squad members from overlapping
constexpr f32 kAgitationTimeout = 25.0f;
constexpr f32 kLosInterval = 0.5f;
// Combat: a bit past goalRadius, so a squad closing in on a live target
// (AttackTarget re-targets every frame - see the per-frame loop) is already
// in range once it eases off its approach instead of needing to overshoot
// the goal radius further to start firing.
constexpr f32 kFireRange = 70.0f;
constexpr f32 kDamagePerHit = 12.0f;
constexpr f32 kFireInterval = 0.6f;
constexpr f32 kStartingHealth = 100.0f;
// The reference squad is leader + 4: the Pentagon has exactly 4 slots (ids
// 1-4). A 5th member had no formation slot, fell through to its stale goal
// and piled onto the leader.
constexpr int kMemberCount = 4; // id 1 = pointman, 2..4 flankers/rear

// Shortest-arc quaternion carrying unit `from` onto unit `to` (same helper
// the fresnel/flocking demos use) - faces an entity along its heading.
glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to)
{
    const f32 cosAngle = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    if (cosAngle > 0.9999f)
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (cosAngle < -0.9999f)
    {
        glm::vec3 axis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), from);
        if (glm::dot(axis, axis) < 1e-6f)
            axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), from);
        return glm::angleAxis(glm::pi<f32>(), glm::normalize(axis));
    }
    const glm::vec3 axis = glm::cross(from, to);
    const f32 s = glm::sqrt((1.0f + cosAngle) * 2.0f);
    return glm::quat(s * 0.5f, axis / s);
}

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

GameObject* addPrimitive(Scene& scene, const std::string& name, MeshHandle mesh,
                         const glm::vec3& position, const Material& material)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, material);
    object->setPosition(position);
    return object;
}

// A flat ring on the ground so waypoints read at a glance.
void drawRing(DebugDraw3D& debug, const glm::vec3& center, f32 radius, Color color)
{
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 48;
    glm::vec3 prev = center + glm::vec3(std::cos(0.0f) * radius, 0.0f, std::sin(0.0f) * radius);
    for (u32 i = 1; i <= segments; ++i)
    {
        const f32 a = static_cast<f32>(i) / segments * 2.0f * pi;
        const glm::vec3 next = center + glm::vec3(std::cos(a) * radius, 0.0f, std::sin(a) * radius);
        debug.line(prev, next, color);
        prev = next;
    }
}

void drawSphereWireframe(DebugDraw3D& debug, const glm::vec3& center, f32 radius, Color color)
{
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 28;
    for (u32 ring = 0; ring < 3; ++ring)
    {
        for (u32 i = 0; i < segments; ++i)
        {
            const f32 a0 = static_cast<f32>(i) / segments * 2.0f * pi;
            const f32 a1 = static_cast<f32>(i + 1) / segments * 2.0f * pi;
            glm::vec3 p0 = center, p1 = center;
            if (ring == 0)
            {
                p0 += glm::vec3(std::cos(a0) * radius, std::sin(a0) * radius, 0.0f);
                p1 += glm::vec3(std::cos(a1) * radius, std::sin(a1) * radius, 0.0f);
            }
            else if (ring == 1)
            {
                p0 += glm::vec3(std::cos(a0) * radius, 0.0f, std::sin(a0) * radius);
                p1 += glm::vec3(std::cos(a1) * radius, 0.0f, std::sin(a1) * radius);
            }
            else
            {
                p0 += glm::vec3(0.0f, std::cos(a0) * radius, std::sin(a0) * radius);
                p1 += glm::vec3(0.0f, std::cos(a1) * radius, std::sin(a1) * radius);
            }
            debug.line(p0, p1, color);
        }
    }
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion AI Squad";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");
    files.addSearchPath(assetDirectory + "/models/soldier");
    files.addSearchPath(assetDirectory + "/models/soldier/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 0.7f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.45f, kSceneRadius * 1.25f));
    cameraObject->lookAt(glm::vec3(0.0f, 0.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 25.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 45.0f;
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    MaterialManager& materials = MaterialManager::getSingleton();

    // Ground.
    const MeshHandle groundMesh =
        assets.createPlane(kSceneRadius * 2.2f, kSceneRadius * 2.2f, 32, 32, 24.0f);
    if (!groundMesh.valid())
    {
        Log::error("SquadDemo: ground failed to upload");
        return 1;
    }
    addPrimitive(scene, "Ground", groundMesh, glm::vec3(0.0f),
                 makeLit(glm::vec3(0.42f, 0.47f, 0.40f), 0.92f))
        ->setStatic(true);

    // ---- waypoint network: square loop (corners + midpoints) + centre ----
    AI::WaypointNetwork network;
    const f32 r = 170.0f;
    const glm::vec3 loop[8] = {
        {-r, 0.0f, -r},   {r, 0.0f, -r},   {r, 0.0f, r},    {-r, 0.0f, r},
        {0.0f, 0.0f, -r}, {r, 0.0f, 0.0f}, {0.0f, 0.0f, r}, {-r, 0.0f, 0.0f},
    };
    AI::Waypoint* centre =
        new AI::Waypoint(glm::vec3(0.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), 20.0f);
    network.addWaypoint(centre);
    AI::Waypoint* ring[8];
    for (u32 i = 0; i < 8; ++i)
    {
        ring[i] = new AI::Waypoint(loop[i], glm::quat(1.0f, 0.0f, 0.0f, 0.0f), 20.0f);
        network.addWaypoint(ring[i]);
    }
    for (u32 i = 0; i < 8; ++i)
    {
        ring[i]->addEdge(AI::NetworkEdge{ring[(i + 1) % 8]->id()});
        ring[(i + 1) % 8]->addEdge(AI::NetworkEdge{ring[i]->id()});
        ring[i]->addEdge(AI::NetworkEdge{centre->id()});
        centre->addEdge(AI::NetworkEdge{ring[i]->id()});
    }
    // The order the squad cruises the network when told to patrol it.
    std::vector<AI::Waypoint*> patrolWps = {centre, ring[0], ring[2], ring[4], ring[6]};

    // ---- points of interest -------------------------------------------------
    AI::PointsOfInterest pois;
    AI::PointOfInterest* poiList[4] = {
        new AI::PointOfInterest(glm::vec3(-140.0f, 0.0f, 120.0f), 35.0f),
        new AI::PointOfInterest(glm::vec3(150.0f, 0.0f, 130.0f), 35.0f),
        new AI::PointOfInterest(glm::vec3(120.0f, 0.0f, -140.0f), 35.0f),
        new AI::PointOfInterest(glm::vec3(-130.0f, 0.0f, -120.0f), 35.0f),
    };
    std::vector<AI::PointOfInterest*> patrolPois;
    for (AI::PointOfInterest* poi : poiList)
    {
        pois.add(poi);
        patrolPois.push_back(poi);
    }

    // ---- the AI world + squad ----------------------------------------------
    // Behaviors are non-owning and shared; they must outlive the entities, so
    // they are declared before the world (destroyed after it).
    AI::PathfindBehavior pathfind(AI::PathfindBehavior::Settings{
        kPathfindTurnRate, kGoalReachedRadius, kAvoidDistance, kAgitationTimeout, kLosInterval,
        glm::vec3(0.0f, 1.0f, 0.0f), &network, nullptr});
    AI::FormationBehavior formation(kGoalReachedRadius, kFormationRadius);
    AI::CombatBehavior combat(kFireRange, kDamagePerHit, kFireInterval);

    AI::World world;
    AI::Group* squad = new AI::Group(world);
    world.add(*squad);

    AI::Entity::Settings es;
    es.type = 1;
    es.senseRange = kSenseRange;
    es.maxVelocityChange = kMaxVelocityChange;
    es.maxSpeed = kMaxSpeed;
    es.desiredSpeed = kDesiredSpeed;
    es.radius = 2.0f;
    es.moveXScalar = es.moveZScalar = 1.0f;
    es.moveYScalar = 0.0f; // ground squad, XZ only

    AI::SquadLeaderEntity* leader = new AI::SquadLeaderEntity(world, es);
    leader->setWaypointNetwork(&network);
    leader->setSquadId(0);
    leader->setGoalRadius(kGoalReachedRadius);
    leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Pentagon));
    leader->setPointsOfInterest(&pois);
    leader->setPosition(glm::vec3(0.0f, 0.0f, 0.0f));
    leader->setHealth(kStartingHealth);
    leader->addBehavior(pathfind);
    leader->addBehavior(combat);
    squad->add(*leader);
    AI::StateMachine* leaderMachine = AI::buildLeaderStateMachine(*leader);
    leader->setStateMachine(leaderMachine);

    std::vector<AI::SquadMemberEntity*> members;
    std::vector<AI::StateMachine*> memberMachines;
    for (int i = 1; i <= kMemberCount; ++i)
    {
        AI::SquadMemberEntity* member = new AI::SquadMemberEntity(world, es);
        member->setWaypointNetwork(&network);
        member->setSquadId(i);
        member->setGoalRadius(kGoalReachedRadius);
        member->setSquadFormation(static_cast<int>(AI::SquadFormation::Pentagon));
        member->setPosition(leader->position() + glm::vec3(12.0f * i, 0.0f, 0.0f));
        member->setHealth(kStartingHealth);
        member->addBehavior(pathfind);
        member->addBehavior(formation);
        member->addBehavior(combat);
        squad->add(*member);
        leader->addSquadMember(member);
        AI::StateMachine* machine = AI::buildMemberStateMachine(*member);
        member->setStateMachine(machine);
        memberMachines.push_back(machine);
        members.push_back(member);
    }

    // ---- second squad: hostile to the first, same behaviors/state machines,
    // separated only by Entity::type() (bit 1 instead of bit 0) so each
    // squad's updateEnemyVisibility() reports the other through
    // visibleEnemies() instead of a hand-rolled distance check against a
    // decorative dummy.
    constexpr int kEnemyMemberCount = 3;
    AI::Entity::Settings esEnemy = es;
    esEnemy.type = 2;

    AI::Group* enemySquad = new AI::Group(world);
    world.add(*enemySquad);

    AI::SquadLeaderEntity* enemyLeader = new AI::SquadLeaderEntity(world, esEnemy);
    enemyLeader->setWaypointNetwork(&network);
    enemyLeader->setSquadId(0);
    enemyLeader->setGoalRadius(kGoalReachedRadius);
    enemyLeader->setSquadFormation(static_cast<int>(AI::SquadFormation::Pentagon));
    enemyLeader->setPointsOfInterest(&pois);
    enemyLeader->setPosition(ring[2]->position()); // far corner - the two squads close in on each other
    enemyLeader->setHealth(kStartingHealth);
    enemyLeader->addBehavior(pathfind);
    enemyLeader->addBehavior(combat);
    enemySquad->add(*enemyLeader);
    AI::StateMachine* enemyLeaderMachine = AI::buildLeaderStateMachine(*enemyLeader);
    enemyLeader->setStateMachine(enemyLeaderMachine);

    std::vector<AI::SquadMemberEntity*> enemyMembers;
    std::vector<AI::StateMachine*> enemyMemberMachines;
    for (int i = 1; i <= kEnemyMemberCount; ++i)
    {
        AI::SquadMemberEntity* member = new AI::SquadMemberEntity(world, esEnemy);
        member->setWaypointNetwork(&network);
        member->setSquadId(i);
        member->setGoalRadius(kGoalReachedRadius);
        member->setSquadFormation(static_cast<int>(AI::SquadFormation::Pentagon));
        member->setPosition(enemyLeader->position() + glm::vec3(12.0f * i, 0.0f, 0.0f));
        member->setHealth(kStartingHealth);
        member->addBehavior(pathfind);
        member->addBehavior(formation);
        member->addBehavior(combat);
        enemySquad->add(*member);
        enemyLeader->addSquadMember(member);
        AI::StateMachine* machine = AI::buildMemberStateMachine(*member);
        member->setStateMachine(machine);
        enemyMemberMachines.push_back(machine);
        enemyMembers.push_back(member);
    }

    // ---- the soldier: shared mesh/skeleton/animations for the whole squad --
    // (regenerated with tools/convert_ogre.py from the Ogre source in
    // assets/soldier, so the .rmesh/.rskel/.ranim match the runtime format).
    MeshData soldierData;
    if (!assets.importMesh("futuristic_soldier_anim.rmesh", soldierData))
        return 1;
    materials.load("futuristic_soldier_anim.material", soldierData.materials);
    assets.computeBounds(soldierData);
    assets.computeSubMeshBounds(soldierData);
    const MeshHandle soldierMesh = assets.createMesh(soldierData);
    if (!soldierMesh.valid())
        return 1;

    Skeleton soldierSkeleton;
    if (!RadionSkeletonIO::loadSkeleton("futuristic_soldier_anim.rskel", soldierSkeleton))
        return 1;
    AnimationClip runClip;
    AnimationClip idleClip;
    AnimationClip fireClip;
    if (!RadionSkeletonIO::loadAnimation("futuristic_soldier_anim_stand_run_forward_weapon.ranim",
                                         soldierSkeleton, runClip))
        return 1;
    if (!RadionSkeletonIO::loadAnimation("futuristic_soldier_anim_stand_idle_aim.ranim",
                                         soldierSkeleton, idleClip))
        return 1;
    if (!RadionSkeletonIO::loadAnimation("futuristic_soldier_anim_stand_fire_one_shot.ranim",
                                         soldierSkeleton, fireClip))
        return 1;
    const std::string runClipName = runClip.name();
    const std::string idleClipName = idleClip.name();
    const std::string fireClipName = fireClip.name();
    std::vector<AnimationClip> soldierClips;
    soldierClips.push_back(std::move(runClip));
    soldierClips.push_back(std::move(idleClip));
    soldierClips.push_back(std::move(fireClip));
    const AnimationSetHandle soldierAnims = Animations().create(soldierSkeleton, soldierClips);
    if (!soldierAnims.valid())
        return 1;

    // ---- the rifle: a separate skinned asset, one Animator per soldier -----
    // soldier_weapon shares the soldier's bind scale, so as a descendant of the
    // soldier GameObject it inherits the same world scale; the BoneAttachment
    // on an intermediate node keeps the rifle pinned to the right-hand bone
    // while the rifle's own skeleton plays its idle clip.
    MeshData weaponData;
    if (!assets.importMesh("soldier_weapon.rmesh", weaponData))
        return 1;
    materials.load("soldier_weapon.material", weaponData.materials);
    assets.computeBounds(weaponData);
    assets.computeSubMeshBounds(weaponData);
    const MeshHandle weaponMesh = assets.createMesh(weaponData);
    if (!weaponMesh.valid())
        return 1;

    Skeleton weaponSkeleton;
    if (!RadionSkeletonIO::loadSkeleton("soldier_weapon.rskel", weaponSkeleton))
        return 1;
    AnimationClip weaponIdleClip;
    if (!RadionSkeletonIO::loadAnimation("soldier_weapon_smg_idle.ranim", weaponSkeleton,
                                         weaponIdleClip))
        return 1;
    const std::string weaponIdleName = weaponIdleClip.name();
    std::vector<AnimationClip> weaponClips;
    weaponClips.push_back(std::move(weaponIdleClip));
    const AnimationSetHandle weaponAnims = Animations().create(weaponSkeleton, weaponClips);
    if (!weaponAnims.valid())
        return 1;

    // Scale the soldier to a visible height in this arena. It is a skinned
    // mesh, so every squad member gets its own Animator but shares the set.
    constexpr f32 kSoldierHeight = 7.0f;
    const Mesh* soldierBounds = assets.getMesh(soldierMesh);
    const glm::vec3 soldierExtents =
        soldierBounds ? soldierBounds->bounds.extents() : glm::vec3(1.0f);
    const f32 soldierScale = kSoldierHeight / glm::max(soldierExtents.y, 0.001f);
    // The soldier's bind pose faces +Z: the weapon grip (hand local Z) points
    // at world +Z and the rifle muzzle (weapon b_muzzle, Z=+0.6) extends along
    // that same axis. Rotating with a -Z nose would make him walk backwards.
    const glm::vec3 soldierNose(0.0f, 0.0f, 1.0f);

    GameObject* leaderObject = scene.createGameObject("Leader");
    leaderObject->addComponent<MeshRenderer>(soldierMesh);
    Animator* leaderAnim = leaderObject->addComponent<Animator>();
    leaderAnim->bind(soldierAnims);
    leaderAnim->play(idleClipName, PlayMode::Loop, 0.0f);
    leaderObject->setScale(glm::vec3(soldierScale * 1.15f));
    leaderObject->setPosition(leader->position());

    std::vector<GameObject*> memberObjects;
    std::vector<Animator*> memberAnims;
    for (int i = 0; i < kMemberCount; ++i)
    {
        GameObject* obj = scene.createGameObject("Member " + std::to_string(i + 1));
        obj->addComponent<MeshRenderer>(soldierMesh);
        Animator* anim = obj->addComponent<Animator>();
        anim->bind(soldierAnims);
        anim->play(idleClipName, PlayMode::Loop, 0.0f);
        obj->setScale(glm::vec3(soldierScale));
        obj->setPosition(members[i]->position());
        memberObjects.push_back(obj);
        memberAnims.push_back(anim);
    }

    // Enemy squad: reuse the same mesh, skeleton and animation set, with a
    // dark red material tint so it reads as hostile at a glance.
    auto makeEnemyMaterials = [&](MeshRenderer* renderer)
    {
        for (u32 slot = 0; slot < static_cast<u32>(soldierData.materials.size()); ++slot)
        {
            Material darkMaterial = soldierData.materials[slot];
            darkMaterial.params.baseColor *= glm::vec4(0.55f, 0.14f, 0.12f, 1.0f);
            darkMaterial.paramsDirty = true;
            renderer->setMaterialOverride(slot, darkMaterial);
        }
    };

    GameObject* enemyLeaderObject = scene.createGameObject("Enemy Leader");
    makeEnemyMaterials(enemyLeaderObject->addComponent<MeshRenderer>(soldierMesh));
    Animator* enemyLeaderAnim = enemyLeaderObject->addComponent<Animator>();
    enemyLeaderAnim->bind(soldierAnims);
    enemyLeaderAnim->play(idleClipName, PlayMode::Loop, 0.0f);
    enemyLeaderObject->setScale(glm::vec3(soldierScale * 1.15f));
    enemyLeaderObject->setPosition(enemyLeader->position());

    std::vector<GameObject*> enemyMemberObjects;
    std::vector<Animator*> enemyMemberAnims;
    for (int i = 0; i < kEnemyMemberCount; ++i)
    {
        GameObject* obj = scene.createGameObject("Enemy Member " + std::to_string(i + 1));
        makeEnemyMaterials(obj->addComponent<MeshRenderer>(soldierMesh));
        Animator* anim = obj->addComponent<Animator>();
        anim->bind(soldierAnims);
        anim->play(idleClipName, PlayMode::Loop, 0.0f);
        obj->setScale(glm::vec3(soldierScale));
        obj->setPosition(enemyMembers[i]->position());
        enemyMemberObjects.push_back(obj);
        enemyMemberAnims.push_back(anim);
    }

    // Attach the rifle to a soldier's right hand. The rifle has its own skeleton
    // and rides the hand bone through a BoneAttachment on an intermediate node
    // (so the local grip offset is not overwritten every frame); the offset
    // pulls the trigger/grip into the palm. Tune kWeaponGripOffset to taste.
    // Also carries the muzzle flash - a Billboard riding the same rifle
    // object, same idea as player_demo's "mira"-mounted flash - so it tracks
    // the barrel through every animation without any extra bone lookup.
    const glm::vec3 kWeaponGripOffset(-0.006f, -0.031f, -0.074f);
    const TextureHandle muzzleFlashTextures[2] = {
        assets.loadTexture("images/Flash1_1.png", ColorSpace::sRGB, false),
        assets.loadTexture("images/Flash1_2.png", ColorSpace::sRGB, false)};
    auto attachRifle =
        [&](GameObject* soldierObject, Animator* soldierAnimator, const std::string& name) -> GameObject*
    {
        GameObject* hand = scene.createGameObject(name + " hand", soldierObject);
        BoneAttachment* attachment = hand->addComponent<BoneAttachment>();
        if (!attachment->bind(soldierAnimator, "b_RightHand"))
            return nullptr;
        // Keep the bind-axis correction on a non-skinned pivot. Applying it
        // directly to the animated weapon object lets the weapon pose obscure
        // the attachment rotation.
        GameObject* pivot = scene.createGameObject(name + " pivot", hand);
        // Yaw correction plus the missing pitch that brings the barrel down
        // from the asset's vertical bind axis into the hand's forward axis.
        pivot->setRotationDegrees(glm::vec3(90.0f, 0.0f, 110.0f));
        pivot->setPosition(glm::vec3(0.095f, 0.010f, 0.0f));
        GameObject* rifle = scene.createGameObject(name, pivot);
        rifle->addComponent<MeshRenderer>(weaponMesh);
        Animator* weaponAnimator = rifle->addComponent<Animator>();
        weaponAnimator->bind(weaponAnims);
        weaponAnimator->play(weaponIdleName, PlayMode::Loop, 0.0f);
        rifle->setPosition(kWeaponGripOffset);

        Billboard* muzzleFlash = rifle->addComponent<Billboard>();
        muzzleFlash->setMode(BillboardMode::Free);
        muzzleFlash->setSize(0.35f, 0.35f);
        muzzleFlash->setAdditive(true);
        muzzleFlash->setDepthTest(true);
        muzzleFlash->setTexture(muzzleFlashTextures[0]);
        muzzleFlash->setActive(false);

        return rifle;
    };
    // One entry per shooter (leader, its members, enemy leader, its members -
    // the same 1+kMemberCount+1+kEnemyMemberCount order everywhere else in
    // this file) - the flat list the per-frame fire reaction below walks,
    // instead of four separate parallel vectors.
    struct Shooter
    {
        AI::Entity* entity = nullptr;
        Animator* anim = nullptr;
        GameObject* rifle = nullptr;
        f32 flashTimer = 0.0f;
    };
    std::vector<Shooter> shooters;
    shooters.push_back({leader, leaderAnim, attachRifle(leaderObject, leaderAnim, "LeaderRifle")});
    for (int i = 0; i < kMemberCount; ++i)
        shooters.push_back(
            {members[i], memberAnims[i],
             attachRifle(memberObjects[i], memberAnims[i], "MemberRifle" + std::to_string(i + 1))});
    shooters.push_back({enemyLeader, enemyLeaderAnim,
                        attachRifle(enemyLeaderObject, enemyLeaderAnim, "EnemyLeaderRifle")});
    for (int i = 0; i < kEnemyMemberCount; ++i)
        shooters.push_back({enemyMembers[i], enemyMemberAnims[i],
                            attachRifle(enemyMemberObjects[i], enemyMemberAnims[i],
                                       "EnemyMemberRifle" + std::to_string(i + 1))});

    // Tracer pool: up to this many shots visibly in flight at once (8
    // shooters, ~0.1s travel time each, comfortably under this even with
    // every soldier firing the same frame). Reused round-robin rather than
    // created/destroyed per shot, the same idea ParticleEffectPool applies
    // to impact bursts.
    constexpr u32 kTracerCount = 16;
    constexpr f32 kTracerSpeed = 90.0f; // world units/second the bolt crosses
    struct Tracer
    {
        Beam* beam = nullptr;
        GameObject* visual = nullptr;
        glm::vec3 start = glm::vec3(0.0f);
        glm::vec3 end = glm::vec3(0.0f);
        f32 travelTime = 0.0f;
        f32 elapsed = 0.0f;
        bool active = false;
    };
    const MeshHandle tracerMesh = assets.createSphere(0.06f, 6, 8);
    std::vector<Tracer> tracers(kTracerCount);
    for (u32 i = 0; i < kTracerCount; ++i)
    {
        GameObject* beamObject = scene.createGameObject("Tracer " + std::to_string(i));
        Beam* beam = beamObject->addComponent<Beam>();
        beam->setWidth(0.05f);
        beam->setSegmentLength(2.0f);
        beam->setColor(Color(255, 220, 140, 255), Color(255, 140, 40, 0));
        beam->setAdditive(true);
        beam->setDepthTest(true);

        GameObject* visual = scene.createGameObject("TracerVisual " + std::to_string(i));
        if (MeshRenderer* renderer = visual->addComponent<MeshRenderer>(tracerMesh))
        {
            Material tracerMaterial = makeLit(glm::vec3(1.0f, 0.75f, 0.3f), 0.2f);
            tracerMaterial.params.emissive = glm::vec4(1.0f, 0.7f, 0.25f, 1.0f);
            tracerMaterial.paramsDirty = true;
            renderer->setMaterialOverride(0, tracerMaterial);
        }
        visual->setVisible(false);

        tracers[i].beam = beam;
        tracers[i].visual = visual;
    }
    constexpr f32 kMuzzleFlashDuration = 0.06f;
    u32 nextTracer = 0;
    // One shooter's reaction to having fired this frame: flash, tracer,
    // animation. Runs once per Shooter, right after world.iterate() so
    // Entity::firedThisFrame() still holds this frame's shot.
    auto fireVisuals = [&](Shooter& shooter, f32 dt)
    {
        if (shooter.flashTimer > 0.0f)
        {
            shooter.flashTimer -= dt;
            if (shooter.flashTimer <= 0.0f)
                if (Billboard* flash = shooter.rifle ? shooter.rifle->getComponent<Billboard>() : nullptr)
                    flash->setActive(false);
        }
        if (!shooter.rifle || !shooter.entity->firedThisFrame())
            return;

        shooter.anim->layer(0).playOneShot(fireClipName, idleClipName, 0.08f);

        if (Billboard* flash = shooter.rifle->getComponent<Billboard>())
        {
            flash->setTexture(muzzleFlashTextures[nextTracer % 2]);
            flash->setActive(true);
        }
        shooter.flashTimer = kMuzzleFlashDuration;

        if (const AI::Entity* target = shooter.entity->lastFireTarget())
        {
            Tracer& tracer = tracers[nextTracer % kTracerCount];
            ++nextTracer;
            tracer.start = shooter.rifle->globalPosition();
            tracer.end = target->position() + glm::vec3(0.0f, 3.0f, 0.0f); // chest height, not feet
            tracer.travelTime =
                glm::max(glm::length(tracer.end - tracer.start) / kTracerSpeed, 0.02f);
            tracer.elapsed = 0.0f;
            tracer.active = true;
            tracer.beam->setPoints(tracer.start, tracer.end);
            tracer.beam->setTravelTime(tracer.travelTime);
            tracer.beam->fire();
            tracer.visual->setVisible(true);
            tracer.visual->setPosition(tracer.start);
        }
    };

    scene.rebuildStaticIndex();

    // ---- state --------------------------------------------------------------
    // The demo drives the leader's goal directly; the squad state machines are
    // attached and shown in the panel but the (random) auto-dispatch on
    // squadArrivedAtGoal would fight the formation, so member goals come from
    // here + FormationBehavior instead.
    const char* kCommandNames[13] = {"Patrol waypoints", "Patrol POIs", "Rally", "Stand ground",
                                     "Attack target", "Flank target", "Suppress target", "Regroup",
                                     "Retreat", "Defend position", "Move to point", "Search area",
                                     "Escort target"};
    AI::SquadCommand command = AI::SquadCommand::RallyToLeaderPosition;
    int commandIdx = 2;
    leader->setCommand(command);
    for (AI::SquadMemberEntity* m : members)
        m->setCommand(command);

    size_t targetIdx = 0;
    glm::vec3 leaderTarget = patrolWps[0]->position();

    // Enemy squad runs a stripped-down version of the same command loop -
    // patrol the waypoint loop from the opposite direction, engage on sight,
    // fall back to searching once the target is lost. No UI needed for it;
    // "automatic tactics" below drives both squads.
    AI::SquadCommand enemyCommand = AI::SquadCommand::RallyToLeaderPosition;
    enemyLeader->setCommand(enemyCommand);
    for (AI::SquadMemberEntity* m : enemyMembers)
        m->setCommand(enemyCommand);
    size_t enemyTargetIdx = patrolWps.size() / 2; // starts on the far side of the loop
    glm::vec3 enemyLeaderTarget = patrolWps[enemyTargetIdx]->position();

    bool showNetwork = true;
    bool showPois = true;
    bool showPaths = true;
    bool showFormation = true;
    bool cullingEnabled = true;
    bool showLightGizmos = false;
    f32 simSpeed = 1.0f;
    bool leaderMoving = false;
    std::array<bool, kMemberCount> memberMoving{};
    bool enemyLeaderMoving = false;
    std::array<bool, kEnemyMemberCount> enemyMemberMoving{};
    bool automaticTactics = true;
    bool enemyDetected = false;
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        // Perception/decision layer: each squad's own updateEnemyVisibility()
        // (Entity::type()/enemyMask(), refreshed every world.iterate()) is
        // what actually senses the other squad - this just reads the result
        // and promotes the squad to AttackTarget.
        const AI::Entity* nearestEnemy =
            leader->visibleEnemies().empty() ? nullptr : leader->visibleEnemies().front().entity;
        enemyDetected = automaticTactics && nearestEnemy != nullptr;
        if (enemyDetected && command != AI::SquadCommand::AttackTarget &&
            command != AI::SquadCommand::StandGround)
        {
            command = AI::SquadCommand::AttackTarget;
            commandIdx = static_cast<int>(command);
            leaderTarget = nearestEnemy->position();
            leader->setCommand(command);
            for (AI::SquadMemberEntity* m : members)
                m->setCommand(command);
        }

        const AI::Entity* nearestFriendlyToEnemy = enemyLeader->visibleEnemies().empty()
                                                       ? nullptr
                                                       : enemyLeader->visibleEnemies().front().entity;
        const bool enemySquadDetected = automaticTactics && nearestFriendlyToEnemy != nullptr;
        if (enemySquadDetected && enemyCommand != AI::SquadCommand::AttackTarget &&
            enemyCommand != AI::SquadCommand::StandGround)
        {
            enemyCommand = AI::SquadCommand::AttackTarget;
            enemyLeaderTarget = nearestFriendlyToEnemy->position();
            enemyLeader->setCommand(enemyCommand);
            for (AI::SquadMemberEntity* m : enemyMembers)
                m->setCommand(enemyCommand);
        }
        switch (enemyCommand)
        {
        case AI::SquadCommand::RallyToLeaderPosition:
            if (enemyLeader->goalReached())
            {
                enemyTargetIdx = (enemyTargetIdx + 1) % patrolWps.size();
                enemyLeaderTarget = patrolWps[enemyTargetIdx]->position();
            }
            break;
        case AI::SquadCommand::AttackTarget:
            if (nearestFriendlyToEnemy)
                enemyLeaderTarget = nearestFriendlyToEnemy->position();
            else if (enemyLeader->goalReached())
            {
                enemyCommand = AI::SquadCommand::SearchArea;
                enemyLeader->setCommand(enemyCommand);
                for (AI::SquadMemberEntity* m : enemyMembers)
                    m->setCommand(enemyCommand);
                enemyLeaderTarget = enemyLeader->position();
            }
            break;
        case AI::SquadCommand::SearchArea:
            if (!patrolPois.empty() && enemyLeader->goalReached())
            {
                enemyTargetIdx = (enemyTargetIdx + 1) % patrolPois.size();
                enemyLeaderTarget = patrolPois[enemyTargetIdx]->position();
                enemyLeader->setSelectedPointOfInterest(patrolPois[enemyTargetIdx]);
            }
            enemyLeader->setSquadFormation(static_cast<int>(AI::SquadFormation::Abreast));
            break;
        default:
            break;
        }
        enemyLeader->setGoal(enemyLeaderTarget);

        // ---- choose the leader's target for this command --------------------
        switch (command)
        {
        case AI::SquadCommand::PatrolWaypointNetwork:
            if (leader->goalReached())
            {
                targetIdx = (targetIdx + 1) % patrolWps.size();
                leaderTarget = patrolWps[targetIdx]->position();
                leader->setSelectedWaypoint(patrolWps[targetIdx]);
            }
            break;
        case AI::SquadCommand::PatrolPointsOfInterest:
            if (leader->goalReached())
            {
                targetIdx = (targetIdx + 1) % patrolPois.size();
                leaderTarget = patrolPois[targetIdx]->position();
                leader->setSelectedPointOfInterest(patrolPois[targetIdx]);
            }
            break;
        case AI::SquadCommand::RallyToLeaderPosition:
            // The leader cruises the waypoint loop; the squad holds formation.
            if (leader->goalReached())
            {
                targetIdx = (targetIdx + 1) % patrolWps.size();
                leaderTarget = patrolWps[targetIdx]->position();
            }
            break;
        case AI::SquadCommand::StandGround:
            leaderTarget = leader->position();
            for (AI::SquadMemberEntity* m : members)
                m->setGoal(m->position());
            break;
        case AI::SquadCommand::AttackTarget:
            // Keep tracking the enemy while it stays visible - a fixed
            // snapshot target would let it walk out from under the attack.
            if (nearestEnemy)
                leaderTarget = nearestEnemy->position();
            else if (leader->goalReached())
            {
                // Do not leave the squad permanently frozen after reaching
                // the target. Search the area until a new tactical decision
                // is made or the user issues another command.
                command = AI::SquadCommand::SearchArea;
                commandIdx = static_cast<int>(command);
                leader->setCommand(command);
                for (AI::SquadMemberEntity* m : members)
                    m->setCommand(command);
                leaderTarget = leader->position();
            }
            break;
        case AI::SquadCommand::FlankTarget:
        {
            if (patrolPois.empty())
                break;
            AI::PointOfInterest* target = patrolPois[targetIdx % patrolPois.size()];
            leader->setSelectedPointOfInterest(target);
            glm::vec3 toTarget = target->position() - leader->position();
            toTarget.y = 0.0f;
            const float length = glm::length(toTarget);
            if (length > 0.001f)
            {
                glm::vec3 side(-toTarget.z / length, 0.0f, toTarget.x / length);
                leaderTarget = target->position() + side * 18.0f;
            }
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::V));
            break;
        }
        case AI::SquadCommand::SuppressTarget:
            if (!patrolPois.empty())
            {
                AI::PointOfInterest* target = patrolPois[targetIdx % patrolPois.size()];
                leader->setSelectedPointOfInterest(target);
                leaderTarget = target->position();
                leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Abreast));
            }
            break;
        case AI::SquadCommand::Regroup:
            leaderTarget = leader->position();
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Pentagon));
            for (AI::SquadMemberEntity* m : members)
                m->setGoal(leader->position());
            break;
        case AI::SquadCommand::Retreat:
            if (!patrolWps.empty())
            {
                // The last waypoint acts as the squad's fallback position.
                targetIdx = (patrolWps.size() - 1) % patrolWps.size();
                leaderTarget = patrolWps[targetIdx]->position();
                leader->setSelectedWaypoint(patrolWps[targetIdx]);
                leader->setSquadFormation(static_cast<int>(AI::SquadFormation::SingleFile));
            }
            break;
        case AI::SquadCommand::DefendPosition:
            // Keep the current objective and let the formation hold it.
            leaderTarget = leader->position();
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Circle));
            for (AI::SquadMemberEntity* m : members)
                m->setGoal(m->position());
            break;
        case AI::SquadCommand::MoveToPoint:
            // The selected waypoint/POI is used as the manually chosen point.
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Wedge));
            break;
        case AI::SquadCommand::SearchArea:
            if (!patrolPois.empty() && leader->goalReached())
            {
                targetIdx = (targetIdx + 1) % patrolPois.size();
                leaderTarget = patrolPois[targetIdx]->position();
                leader->setSelectedPointOfInterest(patrolPois[targetIdx]);
            }
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Abreast));
            break;
        case AI::SquadCommand::EscortTarget:
            // Escort the selected POI while keeping a compact formation.
            if (!patrolPois.empty())
            {
                AI::PointOfInterest* target = patrolPois[targetIdx % patrolPois.size()];
                leader->setSelectedPointOfInterest(target);
                leaderTarget = target->position();
            }
            leader->setSquadFormation(static_cast<int>(AI::SquadFormation::Diamond));
            break;
        default:
            break;
        }
        leader->setGoal(leaderTarget);
        // Members only get goals from FormationBehavior - pinning the pointman
        // to the leader's target made leader + pointman converge on the same
        // waypoint and stand face-to-face, looking like they were fighting.

        world.iterate(deltaTime * simSpeed);
        // The reference demo takes the leader's facing from the player; here the
        // leader is AI-driven, so keep its orientation aligned with its travel.
        // FormationBehavior reads that facing to lay out the squad - without it
        // the formation stays stuck pointing +Z no matter where the squad goes.
        leader->alignWithVelocity();
        enemyLeader->alignWithVelocity();

        // ---- combat visuals: flash/tracer/fire-anim for whoever just shot,
        // then advance every tracer already in flight -------------------------
        for (Shooter& shooter : shooters)
            fireVisuals(shooter, deltaTime);
        for (Tracer& tracer : tracers)
        {
            if (!tracer.active)
                continue;
            tracer.elapsed += deltaTime;
            const f32 t = glm::clamp(tracer.elapsed / tracer.travelTime, 0.0f, 1.0f);
            tracer.visual->setPosition(glm::mix(tracer.start, tracer.end, t));
            if (t >= 1.0f)
            {
                tracer.active = false;
                tracer.visual->setVisible(false);
                ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 16,
                                                         tracer.end, glm::vec3(0.0f, 1.0f, 0.0f));
            }
        }

        // ---- copy entities onto their GameObjects (run while moving) -------
        // Dead is a one-way trip here - no death pose/ragdoll, just hidden,
        // the same simplification examples/zombie_encounter's ragdoll avoids
        // by existing at all: that demo studies the death transition itself,
        // this one studies squad-vs-squad decision making.
        auto updateActor = [&](GameObject* obj, Animator* anim, bool& moving, const AI::Entity* entity)
        {
            obj->setVisible(entity->alive());
            if (!entity->alive())
                return;
            const glm::vec3 pos = entity->position();
            const glm::vec3 vel = entity->velocity();
            obj->setPosition(pos);
            const f32 speed = glm::length(vel);
            // Entity::iterate() already snaps any velocity below its own dead
            // zone to exactly zero, so "moving at all" is the only test needed
            // here. A second, higher threshold on top of that one is what made
            // soldiers slide: velocities inside the gap between the two moved
            // the object every frame while never starting the run clip.
            const bool shouldMove = speed > 0.0f;
            if (shouldMove)
            {
                if (speed > 1e-6f)
                    obj->setRotation(rotationBetween(soldierNose, vel / speed));
                if (!moving)
                {
                    anim->play(runClipName, PlayMode::Loop, 0.25f);
                    moving = true;
                }
            }
            else
            {
                if (moving)
                {
                    anim->play(idleClipName, PlayMode::Loop, 0.25f);
                    moving = false;
                }
                // Not moving does not mean nothing to do: CombatBehavior
                // fires at whatever an entity's own visibleEnemies() names,
                // independent of where it happens to be facing - without
                // this a soldier that closed the distance stays turned
                // toward wherever its last stride pointed, aiming at empty
                // air instead of the enemy its shots are actually landing on.
                const std::vector<AI::EntityDist>& enemies = entity->visibleEnemies();
                if (!enemies.empty())
                {
                    glm::vec3 toEnemy = enemies.front().entity->position() - pos;
                    toEnemy.y = 0.0f;
                    const f32 toEnemyLength = glm::length(toEnemy);
                    if (toEnemyLength > 1e-6f)
                        obj->setRotation(rotationBetween(soldierNose, toEnemy / toEnemyLength));
                }
            }
        };
        updateActor(leaderObject, leaderAnim, leaderMoving, leader);
        for (int i = 0; i < kMemberCount; ++i)
            updateActor(memberObjects[i], memberAnims[i], memberMoving[i], members[i]);
        updateActor(enemyLeaderObject, enemyLeaderAnim, enemyLeaderMoving, enemyLeader);
        for (int i = 0; i < kEnemyMemberCount; ++i)
            updateActor(enemyMemberObjects[i], enemyMemberAnims[i], enemyMemberMoving[i],
                        enemyMembers[i]);

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        DebugDraw3D& debug = DebugDraw();
        if (showNetwork)
        {
            for (u32 i = 0; i < 8; ++i)
            {
                drawRing(debug, ring[i]->position(), ring[i]->radius(), Color::Green);
                debug.line(ring[i]->position(), ring[(i + 1) % 8]->position(),
                           Color(40, 90, 55, 160));
                debug.line(ring[i]->position(), centre->position(), Color(30, 60, 50, 140));
            }
            drawRing(debug, centre->position(), centre->radius(), Color::Green);
        }
        if (showPois)
        {
            for (AI::PointOfInterest* poi : patrolPois)
                drawSphereWireframe(debug, poi->position() + glm::vec3(0.0f, 6.0f, 0.0f),
                                    poi->radius(), Color::Red);
        }
        if (showPaths)
        {
            auto drawPath = [&](const AI::SquadEntity* e)
            {
                const glm::vec3 up = glm::vec3(0.0f, 3.0f, 0.0f);
                if (e->hasValidWaypoint())
                {
                    if (const AI::Waypoint* wp = network.findWaypoint(e->nextWaypoint()))
                        // Path guides are an overlay. Depth testing a 1-pixel
                        // segment while it is nearly camera-aligned causes
                        // raster/depth flicker that looks like AI jitter.
                        debug.line(e->position() + up, wp->position() + up, Color::White,
                                   false);
                }
                else if (glm::dot(e->goal() - e->position(), e->goal() - e->position()) > 1.0f)
                {
                    debug.line(e->position() + up, e->goal() + up, Color(200, 200, 200, 180),
                               false);
                }
            };
            drawPath(leader);
            for (const AI::SquadMemberEntity* m : members)
                drawPath(m);
            drawPath(enemyLeader);
            for (const AI::SquadMemberEntity* m : enemyMembers)
                drawPath(m);
        }
        if (showFormation)
        {
            const glm::vec3 up = glm::vec3(0.0f, 3.0f, 0.0f);
            for (const AI::SquadMemberEntity* m : members)
                debug.line(leader->position() + up, m->position() + up, Color::Yellow);
            for (const AI::SquadMemberEntity* m : enemyMembers)
                debug.line(enemyLeader->position() + up, m->position() + up, Color(220, 120, 60, 255));
        }
        const Color perceptionColor = enemyDetected ? Color(Color::Red) : Color(120, 120, 120, 120);
        debug.line(leader->position() + glm::vec3(0.0f, 5.0f, 0.0f),
                   enemyLeader->position() + glm::vec3(0.0f, 5.0f, 0.0f), perceptionColor, false);

        engine.render(scene);

        // ----------------------------------------------------------------- panel
        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(360, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("AI Squad");
        ImGui::TextWrapped("Waypoint A* + formation squad (port of the Game "
                           "Institute AI Demo).");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Command", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (int i = 0; i < 13; ++i)
            {
                if (ImGui::RadioButton(kCommandNames[i], &commandIdx, i))
                {
                    command = static_cast<AI::SquadCommand>(i);
                    if (command == AI::SquadCommand::AttackTarget ||
                        command == AI::SquadCommand::FlankTarget ||
                        command == AI::SquadCommand::SuppressTarget)
                    {
                        AI::PointOfInterest* target = patrolPois[targetIdx % patrolPois.size()];
                        leader->setSelectedPointOfInterest(target);
                        leaderTarget = target->position();
                    }
                    // AttackTarget needs its selected POI before setCommand:
                    // setCommand dispatches the squad immediately.
                    leader->setCommand(command);
                    for (AI::SquadMemberEntity* m : members)
                        m->setCommand(command);
                }
            }
            ImGui::SliderFloat("sim speed", &simSpeed, 0.1f, 3.0f);
        }

        if (ImGui::CollapsingHeader("Formation"))
        {
            const char* kFormationNames[] = {"Pentagon", "Diamond", "Abreast", "Single file",
                                             "Wedge", "V", "Circle"};
            int formationIdx = leader->squadFormation();
            if (ImGui::Combo("formation", &formationIdx, kFormationNames, 7))
            {
                leader->setSquadFormation(formationIdx);
                for (AI::SquadMemberEntity* m : members)
                    m->setSquadFormation(formationIdx);
            }
            ImGui::Checkbox("draw formation links", &showFormation);
        }

        if (ImGui::CollapsingHeader("Squad", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("F10 GIF: %s (%d frames)", engine.isGifRecording() ? "REC" : "stopped",
                        engine.gifRecordingFrameCount());
            ImGui::Checkbox("automatic tactics", &automaticTactics);
            ImGui::Text("enemy squad: %s  distance %.0f", enemyDetected ? "spotted" : "hidden",
                        nearestEnemy ? glm::length(nearestEnemy->position() - leader->position())
                                    : -1.0f);
            ImGui::Text("leader: %s  hp %.0f%s", leaderMachine->currentState()->name().c_str(),
                        leader->health(), leader->alive() ? "" : " (DEAD)");
            for (int i = 0; i < kMemberCount; ++i)
            {
                ImGui::Text("  member %d: %s  hp %.0f%s  goalDist %.0f", i + 1,
                            memberMachines[i]->currentState()->name().c_str(),
                            members[i]->health(), members[i]->alive() ? "" : " (DEAD)",
                            glm::length(members[i]->goal() - members[i]->position()));
            }
            ImGui::Checkbox("waypoint network", &showNetwork);
            ImGui::Checkbox("points of interest", &showPois);
            ImGui::Checkbox("paths", &showPaths);
        }

        if (ImGui::CollapsingHeader("Enemy squad", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("squad: %s  spotted us: %s", kCommandNames[static_cast<int>(enemyCommand)],
                        enemySquadDetected ? "yes" : "no");
            ImGui::Text("leader: %s  hp %.0f%s", enemyLeaderMachine->currentState()->name().c_str(),
                        enemyLeader->health(), enemyLeader->alive() ? "" : " (DEAD)");
            for (int i = 0; i < kEnemyMemberCount; ++i)
            {
                ImGui::Text("  member %d: %s  hp %.0f%s  goalDist %.0f", i + 1,
                            enemyMemberMachines[i]->currentState()->name().c_str(),
                            enemyMembers[i]->health(), enemyMembers[i]->alive() ? "" : " (DEAD)",
                            glm::length(enemyMembers[i]->goal() - enemyMembers[i]->position()));
            }
        }

        ImGui::End();

        if (Lighting* lighting = engine.lighting())
            demo::drawLightsPanel(engine, *lighting, kSettingsFile, scene, *cameraObject,
                                  kSceneRadius);
        demo::drawCsmPanel(engine, kSettingsFile, kSceneRadius, cullingEnabled, showLightGizmos,
                           sun);

        engine.flip();
    }

    engine.stopGifRecording();

    // The state machines are not owned by the entities (their callbacks capture
    // the entities by reference) - delete them before the world goes away.
    for (AI::StateMachine* machine : memberMachines)
        delete machine;
    delete leaderMachine;
    for (AI::StateMachine* machine : enemyMemberMachines)
        delete machine;
    delete enemyLeaderMachine;

    return 0;
}

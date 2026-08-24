#include "PCH.h"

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
#include "Octree.h"
#include "ParticleEffect.h"
#include "ParticleEffectPool.h"
#include "Scene.h"
#include "SceneSerializer.h"
#include "SelfDestroy.h"
#include "character/CharacterRigidBody.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RigidBody.h"

#include <cmath>
#include <deque>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;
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

const char* groundStateName(CharacterRigidBody::GroundState state)
{
    switch (state)
    {
    case CharacterRigidBody::GroundState::OnGround:      return "OnGround";
    case CharacterRigidBody::GroundState::OnSteepGround: return "OnSteepGround";
    case CharacterRigidBody::GroundState::NotSupported:  return "NotSupported";
    case CharacterRigidBody::GroundState::InAir:         return "InAir";
    }
    return "Unknown";
}

struct DynamicBox
{
    RigidBody body;
    GameObject* object = nullptr;
};

void spawnDynamicBox(PhysicsWorld& world, Scene& scene, MeshHandle mesh,
                     const glm::vec3& halfExtents, const glm::vec3& position, f32 mass,
                     const glm::vec3& color, std::deque<BoxShape>& shapes,
                     std::deque<DynamicBox>& boxes)
{
    shapes.emplace_back(halfExtents);
    BoxShape& shape = shapes.back();

    boxes.emplace_back();
    DynamicBox& box = boxes.back();
    box.body.setMass(mass);
    box.body.setInertiaTensor(shape.inertia(mass));
    box.body.setPosition(position);
    box.body.setDamping(0.999f, 0.999f);

    BodyEntry entry;
    entry.body = &box.body;
    entry.shape = &shape;
    entry.friction = 0.6f;
    entry.restitution = 0.05f;
    world.addBody(entry);

    box.object = scene.createGameObject("Box");
    if (MeshRenderer* renderer = box.object->addComponent<MeshRenderer>(mesh))
        renderer->setMaterialOverride(0, makeLit(color, 0.6f, 0.0f));
}

}

int main(int argc, char** argv)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Player Demo";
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
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/soldier/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/shaders");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/textures");

    AssetManager& assets = Assets();
    (void)argc;
    (void)argv;

    // Loaded, not re-typed: every position, rotation and bone binding below
    // (the level's placement, the weapon's grip offset, the muzzle point)
    // comes straight out of this file - the scene the level import and the
    // weapon BoneAttachment were calibrated in through the editor - instead
    // of being re-authored by hand here and risking a transcription that
    // silently drifts from what was actually tuned.
    const char* kSceneFile = "/media/projectos/projects/cpp/Radion/teste/Scenes/castel.scene.json";
    Scene scene;
    SceneSerializer serializer;
    SceneLoadResult loadResult;
    // Same bundle the editor's Save writes into the file - without it the
    // scene's own post-process/shadow/sky settings are read and discarded.
    const SceneRenderSettings renderSettings = engine.sceneManager().renderSettings();
    if (!serializer.load(kSceneFile, scene, loadResult, &renderSettings) || !loadResult.success())
    {
        Log::error("PlayerDemo: could not load '%s'", kSceneFile);
        return 1;
    }
    for (const SceneDiagnostic& diagnostic : loadResult.diagnostics)
        Log::warning("PlayerDemo: %s: %s", diagnostic.jsonPath.c_str(), diagnostic.message.c_str());

    GameObject* levelObject = scene.findGameObject("castel");
    GameObject* playerObject = scene.findGameObject("futuristic_soldier_anim");
    GameObject* weaponSocket = scene.findGameObject("arma");
    GameObject* muzzle = scene.findGameObject("mira");
    // The sphere the weapon socket was calibrated with in the editor - a 2D
    // crosshair (drawn every frame below) replaces it as the actual aim
    // marker now, so the 3D one sitting in front of the gun goes.
    if (GameObject* muzzleMarker = scene.findGameObject("Sphere"))
        muzzleMarker->setVisible(false);

    if (!levelObject || !playerObject || !weaponSocket || !muzzle)
    {
        Log::error("PlayerDemo: '%s' is missing castel/futuristic_soldier_anim/arma/mira",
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
    // world transform. "arma" is saved at scene root in castel.scene.json
    // (parent: null), which only reads as attached while the player sits
    // near the world origin; reparenting it under the player here is what
    // turns that local bone pose into the correct world position everywhere
    // else in the level.
    scene.reparent(weaponSocket, playerObject);

    // Physics wants the level's raw world-space triangles, not the GPU mesh
    // MeshRenderer already holds - baked from that same mesh through the
    // object's own loaded transform, so collision matches what is on screen
    // without a second, hand-typed copy of the position/scale to keep in
    // sync.
    MeshData levelData;
    if (!assets.buildMeshData(assets.meshDesc(levelRenderer->mesh()), levelData) ||
        levelData.indices.size() < 3)
    {
        Log::error("PlayerDemo: could not read castel's mesh data");
        return 1;
    }
    const glm::mat4 levelTransform = levelObject->globalTransform();
    for (glm::vec3& position : levelData.positions)
        position = glm::vec3(levelTransform * glm::vec4(position, 1.0f));
    assets.computeBounds(levelData);

    TrimeshShape level(levelData.positions.data(), static_cast<u32>(levelData.positions.size()),
                       levelData.indices.data(), static_cast<u32>(levelData.indices.size()));

    // Positions are already world-space (baked above), so the octree's own
    // transform is identity - it only exists for a level mesh that still
    // lives in local space.
    CollisionMesh levelCollisionMesh;
    levelCollisionMesh.positions = levelData.positions;
    levelCollisionMesh.indices = levelData.indices;
    TriangleOctree levelOctree;
    levelOctree.addCollisionMesh(levelCollisionMesh, glm::mat4(1.0f));
    levelOctree.build();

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

    CharacterRigidBody character;
    character.setShape(0.5f, 1.0f);
    character.setMaxSlopeAngle(45.0f);
    character.setFriction(0.5f);
    character.setMass(80.0f);

    // The soldier's own authored spot in the calibrated scene, raised a few
    // units so the physics drop settles it onto the real floor instead of
    // trusting that saved Y to already sit exactly on it.
    const glm::vec3 authoredSpawn = playerObject->globalPosition();
    const glm::vec3 spawn = authoredSpawn + glm::vec3(0.0f, 4.0f, 0.0f);
    character.addToWorld(world, spawn);

    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    std::deque<BoxShape> boxShapes;
    std::deque<DynamicBox> boxes;
    const glm::vec3 boxPalette[6] = {
        glm::vec3(0.85f, 0.32f, 0.24f), glm::vec3(0.30f, 0.58f, 0.85f),
        glm::vec3(0.42f, 0.78f, 0.35f), glm::vec3(0.95f, 0.72f, 0.22f),
        glm::vec3(0.70f, 0.45f, 0.82f), glm::vec3(0.35f, 0.80f, 0.78f)};
    const glm::vec3 boxOffsets[6] = {
        glm::vec3(2.0f, 0.0f, 0.0f),  glm::vec3(3.0f, 0.2f, 1.5f),  glm::vec3(3.0f, 0.4f, -1.5f),
        glm::vec3(4.5f, 0.6f, 0.0f),  glm::vec3(1.0f, 0.8f, 3.0f),  glm::vec3(1.0f, 1.0f, -3.0f)};
    for (u32 i = 0; i < 6; ++i)
        spawnDynamicBox(world, scene, boxMesh, glm::vec3(0.4f), spawn + boxOffsets[i], 4.0f,
                        boxPalette[i], boxShapes, boxes);

    scene.rebuildStaticIndex();

    // The loaded scene already carries its own sun ("Sun" in castel.scene.
    // json) - only its shadow flag needs confirming, not a second light on
    // top of it.
    if (GameObject* sunObject = scene.findGameObject("Sun"))
        if (DirectionalLight* sun = sunObject->getComponent<DirectionalLight>())
            sun->setCastShadows(true);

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

    // A small Kinematic body riding the same start/end the Beam animates -
    // Kinematic so it carries real collision presence (it can push a dynamic
    // box it grazes) without gravity pulling it off the aimed line the
    // raycast above already computed. Position is driven by hand each frame
    // from the same elapsed/travelTime fraction the Beam uses internally, so
    // the physical body and the visual head never disagree.
    SphereShape boltShape(0.05f);
    RigidBody boltBody;
    boltBody.setBodyType(BodyType::Kinematic);
    BodyEntry boltEntry;
    boltEntry.body = &boltBody;
    boltEntry.shape = &boltShape;
    world.addBody(boltEntry);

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

    bool showCapsule = true;
    bool showGroundNormal = true;
    bool showColliders = false;
    f32 moveSpeed = 6.0f;
    f32 runSpeed = 12.0f;
    f32 jumpSpeed = 8.0f;
    f32 characterMass = 80.0f;
    f32 characterFriction = 0.5f;
    f32 maxSlopeAngle = 45.0f;
    f32 maxSeparation = 0.05f;
    f32 boltImpactStrength = 45.0f;
    f32 boltImpactRadius = 1.5f;
    f32 cameraDistance = thirdPerson->distance();
    f32 cameraHeight = thirdPerson->heightOffset();
    f32 cameraRadius = thirdPerson->collisionRadius();
    f32 cameraLookSpeed = thirdPerson->lookSpeed();
    bool cameraCollide = true;
    bool mouseCaptured = true;

    u32 muzzleFlashFrame = 0;
    f32 muzzleFlashTimer = 0.0f;
    bool wasBoltFiring = false;
    bool pendingHit = false;
    glm::vec3 pendingHitPoint(0.0f);
    glm::vec3 pendingHitNormal(0.0f, 1.0f, 0.0f);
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

            pendingHit = aimDidHit;
            pendingHitPoint = aimHit.point;
            pendingHitNormal = aimHit.normal;

            boltStart = muzzlePosition;
            boltEnd = aimDidHit ? aimHit.point : aimRay.at(200.0f);
            boltElapsed = 0.0f;
            bolt->setPoints(boltStart, boltEnd);
            bolt->fire();
            boltVisual->setVisible(true);
            boltVisual->setPosition(boltStart);
            boltBody.setPosition(boltStart);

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
            boltBody.setPosition(boltPosition);
        }
        if (wasBoltFiring && !boltFiring)
        {
            boltVisual->setVisible(false);
            if (pendingHit)
            {
                if (decalBulletHole >= 0)
                    if (DecalSystem* decals = engine.decals())
                        decals->placeOnSurface(pendingHitPoint, pendingHitNormal, decalBulletHole,
                                              0.35f, 0.05f, 0.0f);
                ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 24,
                                                         pendingHitPoint, pendingHitNormal);
                // The level itself is Static (infinite mass, per
                // dynamics/RigidBody.h) and never moves from this regardless
                // of strength - only the dynamic boxes nearby actually jump.
                world.applyRadialImpulse(pendingHitPoint, boltImpactRadius, boltImpactStrength);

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

        if (Input::isKeyPressed(KEY_R))
        {
            character.removeFromWorld();
            character.addToWorld(world, spawn);
            character.setMaxSlopeAngle(maxSlopeAngle);
            character.setFriction(characterFriction);
            character.setMass(characterMass);
            character.setLinearVelocity(glm::vec3(0.0f));
            thirdPerson->snap();
        }

        glm::vec3 desiredVelocity = speed * direction;
        const glm::vec3 currentVelocity = character.linearVelocity();
        if (glm::dot(desiredVelocity, desiredVelocity) < 1.0e-8f || currentVelocity.y < 0.0f ||
            !character.isSupported())
            desiredVelocity.y = currentVelocity.y;
        glm::vec3 newVelocity = 0.75f * currentVelocity + 0.25f * desiredVelocity;
        if (jumpPressed && character.groundState() == CharacterRigidBody::GroundState::OnGround)
            newVelocity.y += jumpSpeed;
        character.setLinearVelocity(newVelocity);

        world.update(dt);
        character.postSimulation(maxSeparation);

        const f32 halfHeight = character.height() * 0.5f + character.radius();
        playerObject->setPosition(character.position() - glm::vec3(0.0f, halfHeight, 0.0f));
        // Third-person convention: the mouse turns the player, not just the
        // camera - WASD is always relative to where the player (and the
        // camera behind them) currently face, moving or not. lookAt() faces
        // local -Z at its target; the rig's own nose faces +Z (see
        // attachRifle()'s comment in ai_squad/main.cpp), so the look target
        // sits behind `forward`, not ahead of it.
        playerObject->lookAt(playerObject->globalPosition() - forward);

        const bool grounded = character.groundState() == CharacterRigidBody::GroundState::OnGround ||
                              character.groundState() ==
                                  CharacterRigidBody::GroundState::OnSteepGround;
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
            if (character.linearVelocity().y >= 0.0f)
                playerAnimator->play("stand_jump_up", PlayMode::Loop, 0.15f);
            else
                playerAnimator->play("stand_jump_land", PlayMode::Loop, 0.4f);
        }
        else if (!firing && moving)
            playerAnimator->play("stand_run_forward_aim", PlayMode::Loop, 0.15f);
        else if (!firing)
            playerAnimator->play("stand_idle_aim", PlayMode::Loop, 0.15f);

        for (DynamicBox& box : boxes)
        {
            box.object->setPosition(box.body.position());
            box.object->setRotation(box.body.orientation());
        }

        thirdPerson->setCollisionOctree(cameraCollide ? &levelOctree : nullptr);
        scene.update(dt);

        const glm::vec3 feet = playerObject->position();

        if (showColliders)
            world.debugDraw();
        if (showCapsule)
            drawCapsule(DebugDraw(), feet, character.radius(), character.height(), Color::Cyan);
        if (showGroundNormal && character.isSupported())
            DebugDraw().line(feet + glm::vec3(0.0f, 0.05f, 0.0f),
                             feet + character.groundNormal() * 0.8f, Color::Yellow);
        // Where the shot would actually land right now, not just the 2D
        // crosshair on top of whatever the camera happens to be pointed at -
        // a small cross flat against the surface, nudged off it by the
        // normal so it does not z-fight.
        if (aimDidHit)
        {
            const glm::vec3 markerCenter = aimHit.point + aimHit.normal * 0.02f;
            const glm::vec3 tangent = glm::abs(aimHit.normal.y) < 0.99f
                                          ? glm::normalize(glm::cross(aimHit.normal,
                                                                      glm::vec3(0.0f, 1.0f, 0.0f)))
                                          : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 bitangent = glm::cross(aimHit.normal, tangent);
            constexpr f32 kMarkerSize = 0.08f;
            DebugDraw().line(markerCenter - tangent * kMarkerSize, markerCenter + tangent * kMarkerSize,
                             Color::Cyan);
            DebugDraw().line(markerCenter - bitangent * kMarkerSize,
                             markerCenter + bitangent * kMarkerSize, Color::Cyan);
        }

        engine.render(scene);

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Dynamic Character");
        ImGui::TextWrapped(
            "WASD move, SHIFT run, SPACE jump, LEFT fire, mouse look, TAB release mouse, R "
            "reset.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Character (rigid body)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("ground state: %s", groundStateName(character.groundState()));
            const glm::vec3 normal = character.groundNormal();
            ImGui::Text("ground normal (%.2f, %.2f, %.2f)", static_cast<f64>(normal.x),
                        static_cast<f64>(normal.y), static_cast<f64>(normal.z));
            const glm::vec3 velocity = character.linearVelocity();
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
                ImGui::SetTooltip("Vertical speed added on jump. Only applies while OnGround.");
            if (ImGui::SliderFloat("mass", &characterMass, 10.0f, 200.0f))
                character.setMass(characterMass);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Mass of the character's rigid body. A heavier character pushes "
                                  "light boxes further and is harder for them to push back.");
            if (ImGui::SliderFloat("friction", &characterFriction, 0.0f, 1.0f))
                character.setFriction(characterFriction);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Friction of the character's capsule against everything it "
                                  "touches.");
            if (ImGui::SliderFloat("max slope angle", &maxSlopeAngle, 5.0f, 89.0f))
                character.setMaxSlopeAngle(maxSlopeAngle);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Ground steeper than this reports OnSteepGround instead of "
                                  "OnGround.");
            ImGui::SliderFloat("max separation", &maxSeparation, 0.0f, 0.5f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How far postSimulation() reaches past the capsule surface to "
                                  "still count a contact as ground.");
            ImGui::Separator();

            ImGui::SliderFloat("bolt impact strength", &boltImpactStrength, 0.0f, 200.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Radial impulse applied at the bolt's impact point. The level is "
                                  "Static and never moves; only the dynamic boxes nearby do.");
            ImGui::SliderFloat("bolt impact radius", &boltImpactRadius, 0.2f, 5.0f);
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

        if (ImGui::CollapsingHeader("World"))
        {
            ImGui::Text("bodies %zu   contacts %zu", world.bodyCount(), world.contactCount());
            ImGui::Text("level triangles %u", level.triangleCount());
        }

        ImGui::End();

        engine.flip();
    }

    character.removeFromWorld();

    return 0;
}

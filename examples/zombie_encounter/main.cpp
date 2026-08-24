#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Skeleton.h"
#include "character/Ragdoll.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"

#include <deque>
#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 20.0f;
constexpr f32 kNoticeRange = 15.0f;    // player distance that wakes the zombie up
constexpr f32 kChaseSpeed = 1.1f;      // metres/second, roughly the walk clip's own pace
constexpr f32 kAttackRange = 1.1f;
constexpr f32 kAttackExitRange = 1.6f; // hysteresis - stops the state flickering right at the edge
constexpr f32 kReviveDuration = 4.0f;  // how long a killed zombie simulates before getting back up
constexpr f32 kReviveBlendDuration = 0.7f; // ragdoll's last pose -> standup's frame 0
constexpr f32 kWalkBlendDuration = 0.35f;  // standup's last frame -> walk's frame 0
constexpr f32 kThrowSpeed = 14.0f;
constexpr f32 kBallRadius = 0.12f;
constexpr f32 kHitRadius = 0.6f; // generous - this is a ball fight, not a hitbox review

// One thrown ball, kept forever once it lands (there is no despawn logic -
// a few dozen scattered balls after a long play session is a feature here,
// not a leak worth the bookkeeping). A std::deque, not a std::vector: the
// physics world keeps a raw RigidBody* per body, so growing the container
// must never move an existing ball's address in memory.
struct Ball
{
    RigidBody body;
    SphereShape shape{kBallRadius};
    GameObject* object = nullptr;
    bool hasHit = false; // true once it has killed a zombie - never re-triggers
};

LocalPose lerpPose(const LocalPose& from, const LocalPose& to, f32 t)
{
    LocalPose out;
    out.position = glm::mix(from.position, to.position, t);
    out.rotation = glm::normalize(glm::slerp(from.rotation, to.rotation, t));
    out.scale = glm::mix(from.scale, to.scale, t);
    return out;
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

// The whole point of the demo: not a state some UI button drives, but one a
// distance to the player (and the K key) drives by itself.
enum class ZombieState : u8
{
    Lying,     // held on frame 0 of "zombie_standup" - not simulated, just posed
    Reviving,  // blending from wherever the ragdoll settled into that same frame 0
    StandingUp,
    BlendToWalk, // standup finished - blending its last frame into walk's frame 0
    Chasing,
    Attacking,
    Dead // killed mid-encounter - ragdoll, simulating, stays this way for good
};

const char* stateName(ZombieState state)
{
    switch (state)
    {
    case ZombieState::Lying: return "deitado";
    case ZombieState::Reviving: return "a reagir";
    case ZombieState::StandingUp: return "a levantar-se";
    case ZombieState::BlendToWalk: return "a comecar a andar";
    case ZombieState::Chasing: return "a perseguir";
    case ZombieState::Attacking: return "a atacar";
    case ZombieState::Dead: return "morto";
    }
    return "?";
}

} // namespace

// A zombie that starts lying on the ground, gets up once the player wanders
// close enough, then a plain distance check to the camera drives the rest:
// walk towards the player, attack once close, back to walking the moment
// they retreat past the same threshold with a little slack. K kills it at
// any point past "lying there" - it drops into a ragdoll and stays one.
// Everything the state machine touches - Ragdoll,
// Animator::setPoseEditMode()/setBoneLocalPose(), AnimationLayer::play() -
// is the same machinery examples/ragdoll_zombie exercises by hand off a
// button; this just drives it off state instead.
int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Zombie Encounter - lying to standup to chase to attack, K kills it";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/zombie");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();

    const MeshHandle zombieMesh = assets.createMesh(MeshDesc::fromFile("model.rmesh"));
    if (!zombieMesh.valid())
    {
        Log::error("ZombieEncounter: model.rmesh failed to load");
        return 1;
    }

    const AnimationSetHandle animationSet = Animations().loadFromFiles(
        "model.rskel", {"zombie_standup.ranim", "zombie_walk.ranim", "zombie_attack.ranim"});
    if (!animationSet.valid())
    {
        Log::error("ZombieEncounter: model.rskel/clips failed to load");
        return 1;
    }

    // Held onto directly (not just played by name) so Reviving can sample
    // its frame 0 as a blend TARGET before the layer is even asked to play
    // it - AnimationLayer has no "blend from an arbitrary pose" of its own,
    // only clip-to-clip, so that blend is done by hand here instead.
    const AnimationClip* standupClip = nullptr;
    const AnimationClip* walkClip = nullptr;
    if (const AnimationSet* set = Animations().get(animationSet))
        for (const AnimationClip& clip : set->clips)
        {
            if (clip.name() == "zombie_standup")
                standupClip = &clip;
            else if (clip.name() == "zombie_walk")
                walkClip = &clip;
        }
    if (!standupClip || !walkClip)
    {
        Log::error("ZombieEncounter: zombie_standup/zombie_walk clip not found in the loaded set");
        return 1;
    }

    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(3.0f);
    controller->setLookButton(RIGHT);
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);
    cameraObject->setPosition(glm::vec3(0.0f, 1.6f, 5.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 55.0f;

    const MeshHandle groundMesh = assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 8, 8, 4.0f);
    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.40f, 0.42f, 0.45f), 0.9f));
    groundObject->setStatic(true);

    GameObject* doll = scene.createGameObject("Zombie");
    doll->addComponent<MeshRenderer>(zombieMesh);
    doll->setScale(glm::vec3(0.01f)); // raw Mixamo export - centimetres
    doll->setPosition(glm::vec3(0.0f, 0.0f, -6.0f));
    Animator* animator = doll->addComponent<Animator>();
    animator->bind(animationSet);

    Ragdoll ragdoll;
    const Skeleton* skeleton = animator->skeleton();
    if (!skeleton || !ragdoll.build(*skeleton))
    {
        Log::error("ZombieEncounter: could not resolve a humanoid rig on model.rskel");
        return 1;
    }
    // zombie_standup ends its arc lower than zombie_walk/zombie_attack sit at
    // their own in-place baseline (two separate Mixamo clips, not a shared
    // idle height) - BlendToWalk reanchors the Hips height the same way
    // beginRevive() reanchors X/Z coming off the ragdoll, so the character
    // keeps standing where it finished getting up instead of popping onto
    // the walk clip's own baseline.
    const s32 hipsBone = skeleton->findBone("mixamorig:Hips");

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 16;
    solverSettings.positionIterations = 6;
    world.setSolverSettings(solverSettings);

    RigidBody groundBody;
    groundBody.setBodyType(BodyType::Static);
    groundBody.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    {
        BodyEntry entry;
        entry.body = &groundBody;
        entry.shape = &groundShape;
        entry.friction = 0.8f;
        world.addBody(entry);
    }

    const MeshHandle ballMesh = assets.createSphere(kBallRadius, 16, 12);
    std::deque<Ball> balls;
    auto throwBall = [&]()
    {
        Ball& ball = balls.emplace_back();
        ball.body.setBodyType(BodyType::Dynamic);
        ball.body.setMass(0.6f);
        ball.body.setInertiaTensor(ball.shape.inertia(0.6f));
        ball.body.setPosition(cameraObject->globalPosition() + cameraObject->forward() * 0.4f);
        ball.body.setOrientation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        ball.body.setVelocity(cameraObject->forward() * kThrowSpeed);
        ball.body.setDamping(0.999f, 0.995f);
        ball.body.calculateDerivedData();
        ball.body.setAwake(true);

        BodyEntry entry;
        entry.body = &ball.body;
        entry.shape = &ball.shape;
        entry.friction = 0.6f;
        entry.restitution = 0.5f;
        world.addBody(entry);

        ball.object = scene.createGameObject("Ball");
        if (MeshRenderer* renderer = ball.object->addComponent<MeshRenderer>(ballMesh))
            renderer->setMaterialOverride(0, makeLit(glm::vec3(0.75f, 0.15f, 0.12f), 0.35f));
    };

    // Held on frame 0 of "zombie_standup" (a lying-down pose already, that
    // clip's whole job is rising out of one) - not simulated, just posed,
    // the same trick a scrub bar uses (AnimationLayer::setPaused()) to hold
    // one frame still. Reused for the initial spawn and for "reiniciar
    // encontro" alike.
    auto lieDown = [&]()
    {
        doll->setPosition(glm::vec3(0.0f, 0.0f, -6.0f));
        animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
        animator->layer(0).setPaused(true);
        scene.update(0.0f);
    };
    // Spawns the ragdoll out of whatever pose animator->localPose() holds
    // right now - Lying's frame-0 pose at the start of an encounter, or
    // wherever Chasing/Attacking left it when the K key catches it mid-step.
    auto collapse = [&]()
    {
        ragdoll.activate(world, animator->globalPose(), animator->localPose(),
                         doll->globalTransform());
        animator->setPoseEditMode(true);
    };

    ZombieState state = ZombieState::Lying;
    f32 deadTimer = 0.0f;
    std::vector<LocalPose> reviveFrom;
    std::vector<LocalPose> reviveTo;
    f32 reviveTimer = 0.0f;
    // Starts the manual pose-to-pose blend: wherever the corpse (or the
    // still-frame the Lying pose holds) settled, into standupClip's own
    // frame 0 - a hard cut there reads as a snap, this is what makes the
    // "wake up" moment look like a real reaction instead of a swap.
    auto beginRevive = [&]()
    {
        // Lying holds its frame by looping a paused clip, not pose-edit
        // mode - Animator::update() would resample that clip fresh every
        // frame otherwise (pause only freezes its own time, not whether it
        // gets applied) and stomp every pose this blend writes before it
        // ever reaches the screen. Coming from Dead this is already true
        // (collapse() set it), setting it again here is a no-op there.
        animator->setPoseEditMode(true);
        if (ragdoll.active())
        {
            // The ragdoll only ever moved bone LOCAL poses - the object's
            // own root sits wherever it was placed, so the Hips ended up
            // somewhere else in world space entirely. Re-anchoring X/Z here,
            // before reading localPose() for the blend, keeps the standup
            // clip's own in-place horizontal pin (see FbxImporter.cpp) from
            // sliding everything back towards spawn once it takes over.
            if (const RigidBody* hips = ragdoll.body(RagdollPart::Hips))
            {
                glm::vec3 restPosition = doll->globalPosition();
                restPosition.x = hips->position().x;
                restPosition.z = hips->position().z;
                doll->setPosition(restPosition);
            }
            ragdoll.deactivate();
        }
        reviveFrom = animator->localPose();
        reviveTo = reviveFrom;
        standupClip->sample(0.0f, reviveTo);
        reviveTimer = 0.0f;
        state = ZombieState::Reviving;
    };
    lieDown();

    scene.rebuildStaticIndex();

    bool paused = false;
    bool showSkeleton = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        const bool killRequested = Input::isKeyPressed(KEY_K);
        if (Input::isMousePressed(LEFT))
            throwBall();

        if (!paused)
        {
            world.update(deltaTime);
            for (Ball& ball : balls)
            {
                ball.object->setPosition(ball.body.position());
                ball.object->setRotation(ball.body.orientation());

                if (ball.hasHit)
                    continue;
                const bool zombieIsUp = state == ZombieState::StandingUp ||
                                       state == ZombieState::BlendToWalk ||
                                       state == ZombieState::Chasing ||
                                       state == ZombieState::Attacking;
                if (!zombieIsUp)
                    continue;
                // Chest height, not the object's own feet-level origin - a
                // ball at ankle height should not count as a hit.
                const glm::vec3 chest = doll->globalPosition() + glm::vec3(0.0f, 1.0f, 0.0f);
                if (glm::length(ball.body.position() - chest) <= kHitRadius)
                {
                    ball.hasHit = true;
                    collapse();
                    state = ZombieState::Dead;
                    deadTimer = 0.0f;
                }
            }

            // The kill switch: works from any state the zombie is actually
            // up and moving in, not while it is still lying there (nothing
            // to kill yet) and not twice on an already-dead one.
            if (killRequested &&
                (state == ZombieState::StandingUp || state == ZombieState::BlendToWalk ||
                 state == ZombieState::Chasing || state == ZombieState::Attacking))
            {
                collapse();
                state = ZombieState::Dead;
                deadTimer = 0.0f;
            }
            else if (state == ZombieState::Lying)
            {
                glm::vec3 toPlayer = cameraObject->globalPosition() - doll->globalPosition();
                toPlayer.y = 0.0f;
                if (glm::length(toPlayer) <= kNoticeRange)
                    beginRevive();
            }
            else if (state == ZombieState::Reviving)
            {
                reviveTimer += deltaTime;
                const f32 t = glm::clamp(reviveTimer / kReviveBlendDuration, 0.0f, 1.0f);
                std::vector<LocalPose> pose(reviveFrom.size());
                for (usize i = 0; i < pose.size(); ++i)
                    pose[i] = lerpPose(reviveFrom[i], reviveTo[i], t);
                for (u32 i = 0; i < pose.size(); ++i)
                    animator->setBoneLocalPose(i, pose[i]);

                if (t >= 1.0f)
                {
                    // The blend just landed exactly on standupClip's own
                    // frame 0 - starting the real clip from time 0 here is
                    // seamless, not a second snap, because that IS what it
                    // was blending towards. Plain play(), no playOneShot():
                    // AnimationLayer's own mReturnTo auto-transition ignores
                    // whatever blend time is asked of it and hardcodes 0.2s
                    // (Animation.cpp, the `layer.finished()` branch) - the
                    // walk entry gets its own hand-driven blend below
                    // instead, same idea as this one.
                    animator->setPoseEditMode(false);
                    animator->layer(0).play("zombie_standup", PlayMode::Once, 0.0f);
                    animator->layer(0).setPaused(false);
                    state = ZombieState::StandingUp;
                }
            }
            else if (state == ZombieState::StandingUp)
            {
                if (animator->layer(0).finished())
                {
                    // Same trick as beginRevive(), targeting walkClip's
                    // frame 0 instead - reuses reviveFrom/reviveTo/
                    // reviveTimer, Reviving and BlendToWalk never run at
                    // the same time.
                    animator->setPoseEditMode(true);
                    reviveFrom = animator->localPose();
                    reviveTo = reviveFrom;
                    walkClip->sample(0.0f, reviveTo);
                    if (hipsBone >= 0 && hipsBone < static_cast<s32>(reviveTo.size()))
                        reviveTo[static_cast<usize>(hipsBone)].position.y =
                            reviveFrom[static_cast<usize>(hipsBone)].position.y;
                    reviveTimer = 0.0f;
                    state = ZombieState::BlendToWalk;
                }
            }
            else if (state == ZombieState::BlendToWalk)
            {
                reviveTimer += deltaTime;
                const f32 t = glm::clamp(reviveTimer / kWalkBlendDuration, 0.0f, 1.0f);
                std::vector<LocalPose> pose(reviveFrom.size());
                for (usize i = 0; i < pose.size(); ++i)
                    pose[i] = lerpPose(reviveFrom[i], reviveTo[i], t);
                for (u32 i = 0; i < pose.size(); ++i)
                    animator->setBoneLocalPose(i, pose[i]);

                if (t >= 1.0f)
                {
                    animator->setPoseEditMode(false);
                    animator->layer(0).play("zombie_walk", PlayMode::Loop, 0.0f);
                    state = ZombieState::Chasing;
                }
            }
            else if (state == ZombieState::Chasing || state == ZombieState::Attacking)
            {
                const glm::vec3 dollPosition = doll->globalPosition();
                const glm::vec3 playerPosition = cameraObject->globalPosition();
                glm::vec3 toPlayer = playerPosition - dollPosition;
                toPlayer.y = 0.0f;
                const f32 distance = glm::length(toPlayer);

                if (state == ZombieState::Chasing)
                {
                    if (distance > 0.05f)
                    {
                        const glm::vec3 direction = toPlayer / distance;
                        doll->setPosition(dollPosition + direction * kChaseSpeed * deltaTime);
                        doll->lookAt(doll->globalPosition() - direction);
                    }
                    if (distance <= kAttackRange)
                    {
                        animator->layer(0).play("zombie_attack", PlayMode::Loop, 0.15f);
                        state = ZombieState::Attacking;
                    }
                }
                else if (distance >= kAttackExitRange)
                {
                    animator->layer(0).play("zombie_walk", PlayMode::Loop, 0.15f);
                    state = ZombieState::Chasing;
                }
            }
            else if (state == ZombieState::Dead)
            {
                std::vector<LocalPose> pose = animator->localPose();
                ragdoll.writePose(pose);
                for (u32 i = 0; i < pose.size(); ++i)
                    animator->setBoneLocalPose(i, pose[i]);

                deadTimer += deltaTime;
                if (deadTimer >= kReviveDuration)
                    beginRevive();
            }

            scene.update(deltaTime);
        }

        doll->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        engine.render(scene);

        ImGui::Begin("Zombie Encounter");
        ImGui::Text("estado: %s", stateName(state));
        if (state != ZombieState::Lying)
        {
            const glm::vec3 flat = [&]()
            {
                glm::vec3 d = cameraObject->globalPosition() - doll->globalPosition();
                d.y = 0.0f;
                return d;
            }();
            ImGui::Text("distancia ao jogador: %.2f m", static_cast<double>(glm::length(flat)));
        }
        if (state == ZombieState::StandingUp || state == ZombieState::BlendToWalk ||
            state == ZombieState::Chasing || state == ZombieState::Attacking)
            ImGui::TextUnformatted("K mata-o (fica ragdoll) - ou clique esquerdo atira uma bola");
        else if (state == ZombieState::Dead)
            ImGui::Text("levanta-se de novo em %.1fs", static_cast<double>(glm::max(kReviveDuration - deadTimer, 0.0f)));
        ImGui::Text("bolas atiradas: %zu", balls.size());
        if (ImGui::Button("reiniciar encontro"))
        {
            if (ragdoll.active())
                ragdoll.deactivate();
            animator->setPoseEditMode(false);
            animator->layer(0).stop();
            lieDown();
            state = ZombieState::Lying;
            deadTimer = 0.0f;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Volta ao inicio: deitado, a espera que te aproximes.");
        ImGui::Checkbox("paused (space)", &paused);
        ImGui::Checkbox("skeleton", &showSkeleton);
        ImGui::End();

        engine.flip();
    }

    if (ragdoll.active())
        ragdoll.deactivate();
    engine.shutdown();
    return 0;
}

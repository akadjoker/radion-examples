#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Skeleton.h"
#include "character/Ragdoll.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"

#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 12.0f;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

} // namespace

// Same idea as examples/ragdoll_character, but without a separate set of
// capsule/box/sphere proxy meshes standing in for the character: the
// skinned zombie mesh itself goes limp, driven bone by bone off Ragdoll -
// see runtime/physics/include/character/Ragdoll.h for how a RigidBody's
// transform turns back into that bone's LocalPose.
int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Ragdoll Zombie - the skinned mesh itself goes limp";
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
        Log::error("RagdollZombie: model.rmesh failed to load");
        return 1;
    }

    const AnimationSetHandle animationSet =
        Animations().loadFromFiles("model.rskel", {"zombie_walk.ranim"});
    if (!animationSet.valid())
    {
        Log::error("RagdollZombie: model.rskel/zombie_walk.ranim failed to load");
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
    cameraObject->setPosition(glm::vec3(0.0f, 1.4f, 3.2f));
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

    // Raw Mixamo export - centimetres, like every other Mixamo-sourced demo
    // in this codebase (examples/ragdoll_character, examples/character).
    GameObject* doll = scene.createGameObject("Zombie");
    doll->addComponent<MeshRenderer>(zombieMesh);
    doll->setScale(glm::vec3(0.01f));
    Animator* animator = doll->addComponent<Animator>();
    animator->bind(animationSet);
    animator->play("mixamo.com", PlayMode::Loop, 0.0f);

    Ragdoll ragdoll;
    scene.update(0.0f); // first pose, so build() sees a real skeleton
    const Skeleton* skeleton = animator->skeleton();
    if (!skeleton || !ragdoll.build(*skeleton))
    {
        Log::error("RagdollZombie: could not resolve a humanoid rig on model.rskel");
        return 1;
    }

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

    scene.rebuildStaticIndex();

    bool ragdollActive = false;
    bool paused = false;
    bool showSkeleton = false;
    // Set by the ImGui button below, consumed at the top of the *next*
    // frame - has to survive across the frame boundary, unlike a plain local
    // reset from Input::isKeyPressed() every frame, or a click during
    // rendering (after this frame's activation check already ran) would
    // just get thrown away.
    bool toggleRequested = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        if (Input::isKeyPressed(KEY_R))
            toggleRequested = true;

        if (!paused)
        {
            if (ragdollActive)
            {
                world.update(deltaTime);
                std::vector<LocalPose> pose = animator->localPose();
                ragdoll.writePose(pose);
                for (u32 i = 0; i < pose.size(); ++i)
                    animator->setBoneLocalPose(i, pose[i]);
            }
            scene.update(deltaTime);
        }

        if (toggleRequested)
        {
            toggleRequested = false;
            if (!ragdollActive)
            {
                ragdoll.activate(world, animator->globalPose(), animator->localPose(),
                                 doll->globalTransform());
                animator->setPoseEditMode(true);
                ragdollActive = ragdoll.active();
            }
            else
            {
                ragdoll.deactivate();
                animator->setPoseEditMode(false);
                ragdollActive = false;
            }
        }

        doll->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        engine.render(scene);

        ImGui::Begin("Ragdoll Zombie");
        ImGui::TextUnformatted(ragdollActive ? "estado: ragdoll" : "estado: animado");
        if (ImGui::Button(ragdollActive ? "volta a animar (R)" : "vira ragdoll (R)"))
            toggleRequested = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A animacao morre e o esqueleto herda a pose que tinha nesse "
                              "instante - o mesh de skin continua a deformar, agora pela fisica.");
        if (ragdollActive)
        {
            ImGui::SameLine();
            if (ImGui::Button("empurrao"))
            {
                const f32 x = (static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) - 0.5f) * 2.0f;
                const f32 z = (static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) - 0.5f) * 2.0f;
                if (RigidBody* hips = ragdoll.body(RagdollPart::Hips))
                    hips->setVelocity(hips->velocity() + glm::vec3(x, 1.0f, z) * 2.0f);
            }
        }
        ImGui::Checkbox("paused (space)", &paused);
        ImGui::Checkbox("skeleton", &showSkeleton);
        ImGui::End();

        engine.flip();
    }

    ragdoll.deactivate();
    engine.shutdown();
    return 0;
}

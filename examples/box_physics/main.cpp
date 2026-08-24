#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/PointJoint.h"
#include "dynamics/RigidBody.h"

#include <deque>
#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 25.0f;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = 0.0f;
    material.paramsDirty = true;
    return material;
}

// One rendered object riding on one physics body. The physics does not know
// the scene exists and the scene does not know the physics exists; this is
// the whole of the join, and it is what a RigidBody component will replace.
struct Instance
{
    RigidBody* body = nullptr;
    CollisionShape* shape = nullptr;
    GameObject* object = nullptr;
    // Not every primitive mesh is built around its own centre - a capsule
    // from AssetManager has its BASE at y=0, while a collision shape is
    // always centred on the body. Without this the drawn capsule floats a
    // whole half-height above the collider it is meant to be.
    glm::vec3 meshOffset{0.0f};
};

// Counted per frame so the panel can show that enter/stay/exit are firing
// without printing a line per contact per step.
struct EventCounts
{
    u32 enters = 0;
    u32 stays = 0;
    u32 exits = 0;
};

void onContact(const ContactEventInfo& info, void* userData)
{
    EventCounts& counts = *static_cast<EventCounts*>(userData);
    if (info.event == ContactEvent::Enter)
        ++counts.enters;
    else if (info.event == ContactEvent::Stay)
        ++counts.stays;
    else
        ++counts.exits;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Physics - stacking, shapes and contacts";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 0.5f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, -14.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 2.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    const MeshHandle groundMesh =
        assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 32, 32, 8.0f);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    const MeshHandle sphereMesh = assets.createSphere(0.5f, 24, 16);
    const MeshHandle capsuleMesh = assets.createCapsule(0.4f, 1.6f, 20, 12);
    const MeshHandle carBodyMesh = assets.createBox(glm::vec3(2.4f, 0.7f, 4.0f));
    const MeshHandle wheelMesh = assets.createTorus(0.4f, 0.15f, 24, 12);
    if (!groundMesh.valid() || !boxMesh.valid() || !sphereMesh.valid())
    {
        Log::error("BoxPhysics: meshes failed to upload");
        return 1;
    }

    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* groundRenderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        groundRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.35f, 0.38f, 0.42f), 0.85f));
    groundObject->setStatic(true);

    const glm::vec3 palette[] = {glm::vec3(0.85f, 0.32f, 0.24f), glm::vec3(0.30f, 0.58f, 0.85f),
                                 glm::vec3(0.42f, 0.78f, 0.35f), glm::vec3(0.95f, 0.72f, 0.22f),
                                 glm::vec3(0.70f, 0.45f, 0.82f), glm::vec3(0.35f, 0.80f, 0.78f),
                                 glm::vec3(0.90f, 0.55f, 0.40f), glm::vec3(0.55f, 0.60f, 0.65f)};

    // Shapes carry no transform and no body, so one of each serves every
    // instance that has those dimensions - that is the point of keeping them
    // stateless, and it is why there is no shape per box here.
    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    BoxShape boxShape(glm::vec3(0.5f));
    SphereShape sphereShape(0.5f);
    CapsuleShape capsuleShape(0.4f, 0.8f);
    BoxShape carBodyShape(glm::vec3(1.2f, 0.35f, 2.0f));
    SphereShape wheelShape(0.55f);

    // A deque, not a vector: PhysicsWorld holds raw pointers to these, and a
    // vector that reallocates on the next spawn would leave every one of them
    // dangling. Nothing here owns anything through a smart pointer.
    std::deque<RigidBody> bodies;
    std::deque<PointJoint> joints;
    std::vector<Instance> instances;

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);

    EventCounts counts;
    world.setEventCallback(&onContact, &counts);

    RigidBody ground;
    ground.setBodyType(BodyType::Static);
    ground.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
    {
        BodyEntry entry;
        entry.body = &ground;
        entry.shape = &groundShape;
        entry.friction = 0.8f;
        world.addBody(entry);
    }

    // Every dynamic body in one place, so the scene object and the physics
    // body are created together and can never drift apart.
    auto spawn = [&](CollisionShape& shape, MeshHandle mesh, const glm::vec3& position, f32 mass,
                     const glm::vec3& color, const glm::vec3& meshOffset, f32 restitution,
                     const CollisionFilter& filter = CollisionFilter())
    {
        bodies.emplace_back();
        RigidBody& body = bodies.back();
        body.setMass(mass);
        body.setInertiaTensor(shape.inertia(mass));
        body.setPosition(position);
        body.setDamping(0.999f, 0.999f);

        BodyEntry entry;
        entry.body = &body;
        entry.shape = &shape;
        entry.friction = 0.6f;
        entry.restitution = restitution;
        entry.filter = filter;
        world.addBody(entry);

        Instance instance;
        instance.body = &body;
        instance.shape = &shape;
        instance.meshOffset = meshOffset;
        instance.object = scene.createGameObject("Body");
        if (MeshRenderer* renderer = instance.object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(color, 0.55f));
        instances.push_back(instance);
        return &body;
    };

    f32 restitution = 0.05f;
    RigidBody* carBody = nullptr;
    RigidBody* carWheels[4] = {nullptr, nullptr, nullptr, nullptr};
    PointJoint* wheelJoints[4] = {nullptr, nullptr, nullptr, nullptr};

    auto buildScene = [&]()
    {
        // A tower of six, which is the case that exposes everything: a
        // missed pair, a manifold with too few points, or a solver that
        // forgets its impulses all end with it sunk or on the floor.
        for (u32 i = 0; i < 6; ++i)
            spawn(boxShape, boxMesh, glm::vec3(0.0f, 0.5f + static_cast<f32>(i) * 1.005f, 0.0f),
                  1.0f, palette[i % 8], glm::vec3(0.0f), restitution);

        // A second tower, offset, so there is something for a thrown body to
        // knock into sideways.
        for (u32 i = 0; i < 4; ++i)
            spawn(boxShape, boxMesh,
                  glm::vec3(3.0f, 0.5f + static_cast<f32>(i) * 1.005f, 0.0f), 1.0f,
                  palette[(i + 3) % 8], glm::vec3(0.0f), restitution);

        // One of each other shape, resting, so the debug draw shows all three
        // and the capsule can be seen to lie still rather than roll away.
        spawn(sphereShape, sphereMesh, glm::vec3(-3.0f, 3.0f, 0.0f), 1.0f,
              glm::vec3(0.9f, 0.9f, 0.3f), glm::vec3(0.0f), restitution);
        // createCapsule builds it with the base at y=0; the collider is
        // centred, so the mesh comes down by half its total height.
        const f32 capsuleMeshDrop = -(capsuleShape.halfHeight() + capsuleShape.radius());
        RigidBody* capsule =
            spawn(capsuleShape, capsuleMesh, glm::vec3(-3.0f, 3.0f, 3.0f), 1.5f,
                  glm::vec3(0.4f, 0.9f, 0.9f), glm::vec3(0.0f, capsuleMeshDrop, 0.0f),
                  restitution);
        // Laid on its side, which is the pose that needs two contact points.
        capsule->setOrientation(glm::angleAxis(glm::half_pi<f32>(), glm::vec3(0, 0, 1)));
    };

    buildScene();

    CollisionFilter carFilter;
    carFilter.group = 2;
    carFilter.mask = 1;
    carBody = spawn(carBodyShape, carBodyMesh, glm::vec3(-7.0f, 1.2f, 5.0f), 8.0f,
                    glm::vec3(0.85f, 0.2f, 0.12f), glm::vec3(0.0f), 0.0f, carFilter);
    carBody->setCanSleep(false);
    const glm::vec3 wheelOffsets[4] = {
        glm::vec3(-1.25f, -0.45f, -1.35f), glm::vec3(1.25f, -0.45f, -1.35f),
        glm::vec3(-1.25f, -0.45f, 1.35f), glm::vec3(1.25f, -0.45f, 1.35f)};
    for (u32 i = 0; i < 4; ++i)
    {
        const glm::vec3 position = carBody->position() + wheelOffsets[i];
        carWheels[i] = spawn(wheelShape, wheelMesh, position, 1.0f,
                             glm::vec3(0.08f, 0.08f, 0.09f), glm::vec3(0.0f), 0.0f, carFilter);
        carWheels[i]->setOrientation(
            glm::angleAxis(glm::half_pi<f32>(), glm::vec3(0.0f, 0.0f, 1.0f)));
        carWheels[i]->setCanSleep(false);
        joints.emplace_back(*carBody, position, *carWheels[i], position);
        wheelJoints[i] = &joints.back();
        wheelJoints[i]->setMotor(glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, 25.0f);
        world.addJoint(wheelJoints[i]);
    }
    scene.rebuildStaticIndex();

    bool paused = true;
    bool showColliders = true;
    bool showContacts = true;
    f32 gravity = -9.81f;
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 16;
    solverSettings.positionIterations = 6;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);

        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        world.setGravity(glm::vec3(0.0f, gravity, 0.0f));
        world.setSolverSettings(solverSettings);

        f32 driveSpeed = 0.0f;
        if (Input::isKeyDown(KEY_UP))
            driveSpeed += 14.0f;
        if (Input::isKeyDown(KEY_DOWN))
            driveSpeed -= 14.0f;
        f32 turnSpeed = 0.0f;
        if (Input::isKeyDown(KEY_LEFT))
            turnSpeed += 5.0f;
        if (Input::isKeyDown(KEY_RIGHT))
            turnSpeed -= 5.0f;
        for (u32 i = 0; i < 4; ++i)
        {
            const f32 side = wheelOffsets[i].x < 0.0f ? -1.0f : 1.0f;
            wheelJoints[i]->setMotor(glm::vec3(1.0f, 0.0f, 0.0f),
                                     driveSpeed + turnSpeed * side, 25.0f);
        }
        if (driveSpeed != 0.0f || turnSpeed != 0.0f)
            paused = false;

        counts = EventCounts();
        if (!paused)
            world.update(deltaTime);

        for (Instance& instance : instances)
        {
            // The offset is in the body's own space, so it has to turn with
            // it - a capsule on its side needs the correction sideways, not
            // downwards.
            instance.object->setPosition(instance.body->position() +
                                         instance.body->directionToWorld(instance.meshOffset));
            instance.object->setRotation(instance.body->orientation());
        }

        // Emitted before the render: DebugDraw3D's list is cleared at the top
        // of the frame, so anything queued afterwards is silently dropped.
        if (showColliders || showContacts)
            world.debugDraw();

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);
        engine.render(scene);

        ImGui::Begin("Physics");
        ImGui::TextUnformatted("Space starts and stops the simulation.");
        ImGui::Checkbox("Paused", &paused);
        ImGui::Separator();

        ImGui::TextDisabled("Grey static, green awake, blue asleep.");
        ImGui::TextDisabled("Red lines are contact normals, scaled by impulse.");
        ImGui::Checkbox("Draw colliders", &showColliders);
        ImGui::SameLine();
        ImGui::Checkbox("Draw contacts", &showContacts);
        ImGui::Separator();

        ImGui::SliderFloat("Gravity", &gravity, -30.0f, 0.0f);
        int velocityIterations = static_cast<int>(solverSettings.velocityIterations);
        if (ImGui::SliderInt("Velocity iterations", &velocityIterations, 1, 32))
            solverSettings.velocityIterations = static_cast<u32>(velocityIterations);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How many times the solver revisits every contact. Too few and a "
                              "tall stack sags, because a later contact undoes part of an "
                              "earlier one and there is no pass left to fix it.");
        int positionIterations = static_cast<int>(solverSettings.positionIterations);
        if (ImGui::SliderInt("Position iterations", &positionIterations, 0, 16))
            solverSettings.positionIterations = static_cast<u32>(positionIterations);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A separate pass that moves bodies apart directly. Zero leaves "
                              "them sunk into each other.");
        ImGui::SliderFloat("Baumgarte", &solverSettings.baumgarte, 0.0f, 1.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Fraction of the remaining overlap removed per position "
                              "iteration. At 1 bodies jump apart.");
        ImGui::SliderFloat("Slop", &solverSettings.slop, 0.0f, 0.05f, "%.4f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Overlap left alone. At zero, resting bodies chatter forever "
                              "trying to reach exactly nothing.");
        ImGui::SliderFloat("Restitution threshold", &solverSettings.restitutionThreshold, 0.0f,
                           4.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Approach speed below which a contact is treated as resting "
                              "rather than an impact. Bouncing a settled stack keeps it awake "
                              "forever.");
        ImGui::Separator();

        ImGui::Text("Bodies %zu   contacts %zu   joints %zu", world.bodyCount(),
                    world.contactCount(), world.jointCount());
        ImGui::TextUnformatted("Car: arrows drive and steer.");
        ImGui::Text("Events this frame: %u enter, %u stay, %u exit", counts.enters, counts.stays,
                    counts.exits);
        u32 asleep = 0;
        for (const Instance& instance : instances)
            if (!instance.body->awake())
                ++asleep;
        ImGui::Text("Asleep %u of %zu", asleep, instances.size());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A settled stack should end up entirely asleep. One that never "
                              "does is one that never converged.");
        ImGui::Separator();

        if (ImGui::Button("Throw a box"))
        {
            RigidBody* thrown =
                spawn(boxShape, boxMesh, glm::vec3(-8.0f, 4.0f, 0.0f), 3.0f,
                      glm::vec3(1.0f, 1.0f, 1.0f), glm::vec3(0.0f), restitution);
            thrown->setVelocity(glm::vec3(14.0f, 1.0f, 0.0f));
            paused = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Drop a sphere"))
        {
            spawn(sphereShape, sphereMesh, glm::vec3(0.2f, 12.0f, 0.1f), 2.0f,
                  glm::vec3(1.0f, 0.6f, 0.2f), glm::vec3(0.0f), restitution);
            paused = false;
        }
        if (ImGui::Button("Explosion"))
        {
            world.applyRadialImpulse(glm::vec3(0.0f, 1.0f, 0.0f), 8.0f, 12.0f);
            paused = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Attract"))
        {
            world.addRadialForce(glm::vec3(0.0f, 2.0f, 0.0f), 10.0f, -80.0f);
            paused = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Wind gust"))
        {
            world.addDirectionalForce(glm::vec3(0.0f, 2.0f, 0.0f), 10.0f,
                                      glm::vec3(80.0f, 0.0f, 0.0f));
            paused = false;
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

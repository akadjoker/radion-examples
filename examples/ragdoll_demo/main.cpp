#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "collision/CollisionShape.h"
#include "dynamics/HingeJoint.h"
#include "dynamics/MouseJoint.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/PointJoint.h"

#include <deque>
#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 30.0f;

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

struct Instance
{
    RigidBody* body = nullptr;
    GameObject* object = nullptr;
    glm::vec3 meshOffset{0.0f};
};

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Ragdoll - point and hinge joints with limits";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 0.4f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 3.5f, -8.0f));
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
        assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 16, 16, 8.0f);
    const MeshHandle pelvisMesh = assets.createBox(glm::vec3(0.36f, 0.24f, 0.22f));
    const MeshHandle torsoMesh = assets.createBox(glm::vec3(0.40f, 0.50f, 0.24f));
    const MeshHandle headMesh = assets.createSphere(0.14f, 20, 14);
    const MeshHandle limbMesh = assets.createCapsule(0.07f, 0.30f, 14, 10);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    if (!groundMesh.valid() || !torsoMesh.valid() || !limbMesh.valid())
    {
        Log::error("RagdollDemo: meshes failed to upload");
        return 1;
    }

    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.35f, 0.38f, 0.42f), 0.85f));
    groundObject->setStatic(true);

    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    BoxShape pelvisShape(glm::vec3(0.18f, 0.12f, 0.11f));
    BoxShape torsoShape(glm::vec3(0.20f, 0.25f, 0.12f));
    SphereShape headShape(0.14f);
    CapsuleShape limbShape(0.07f, 0.15f);
    BoxShape boxShape(glm::vec3(0.5f));

    std::deque<RigidBody> bodies;
    std::deque<PointJoint> pointJoints;
    std::deque<HingeJoint> hingeJoints;
    std::vector<Instance> instances;

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 16;
    solverSettings.positionIterations = 6;
    world.setSolverSettings(solverSettings);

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

    auto spawn = [&](CollisionShape& shape, MeshHandle mesh, const glm::vec3& position, f32 mass,
                     const glm::vec3& color, const CollisionFilter& filter = CollisionFilter(),
                     const glm::vec3& meshOffset = glm::vec3(0.0f))
    {
        bodies.emplace_back();
        RigidBody& body = bodies.back();
        body.setMass(mass);
        body.setInertiaTensor(shape.inertia(mass));
        body.setPosition(position);
        body.setDamping(0.995f, 0.99f);

        BodyEntry entry;
        entry.body = &body;
        entry.shape = &shape;
        entry.friction = 0.7f;
        entry.restitution = 0.05f;
        entry.filter = filter;
        world.addBody(entry);

        Instance instance;
        instance.body = &body;
        instance.object = scene.createGameObject("Body");
        instance.meshOffset = meshOffset;
        if (MeshRenderer* renderer = instance.object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(color, 0.6f));
        instances.push_back(instance);
        return &body;
    };

    // A few crates for the ragdoll to fall over.
    for (u32 i = 0; i < 3; ++i)
        spawn(boxShape, boxMesh, glm::vec3(0.6f - 0.6f * static_cast<f32>(i),
                                           0.5f + static_cast<f32>(i) * 1.002f, 0.6f),
              1.5f, glm::vec3(0.5f, 0.6f, 0.45f));

    // ----------------------------------------------------------- the ragdoll
    // Eleven bodies: pelvis, torso, head, and two-segment arms and legs. The
    // neck, shoulders, hips and spine are ball joints; elbows and knees are
    // hinges with the human range - the elbow only folds one way, and that
    // asymmetry is exactly what the hinge limits express. Body parts share a
    // filter group that collides with the world but not with each other, or
    // the overlapping capsules at every joint would fight the constraints.
    u32 nextRagdollGroup = 2;
    const f32 capsuleMeshDrop = -(limbShape.halfHeight() + limbShape.radius());

    auto buildRagdoll = [&](const glm::vec3& origin, const glm::vec3& tint)
    {
        CollisionFilter filter;
        filter.group = nextRagdollGroup;
        filter.mask = ~(nextRagdollGroup);
        nextRagdollGroup <<= 1;

        RigidBody* pelvis = spawn(pelvisShape, pelvisMesh, origin + glm::vec3(0.0f, 1.0f, 0.0f),
                                  3.0f, tint, filter);
        RigidBody* torso = spawn(torsoShape, torsoMesh, origin + glm::vec3(0.0f, 1.48f, 0.0f),
                                 5.0f, tint, filter);
        RigidBody* head = spawn(headShape, headMesh, origin + glm::vec3(0.0f, 1.95f, 0.0f), 1.2f,
                                tint * 1.15f, filter);

        pointJoints.emplace_back(*pelvis, *torso, origin + glm::vec3(0.0f, 1.2f, 0.0f));
        world.addJoint(&pointJoints.back());
        pointJoints.emplace_back(*torso, *head, origin + glm::vec3(0.0f, 1.78f, 0.0f));
        world.addJoint(&pointJoints.back());

        // Limbs hang along -y; the capsule mesh is built base-up from y=0,
        // so its render offset drops it to be centred on the collider.
        auto limb = [&](const glm::vec3& top, RigidBody* parent, bool isKnee, f32 mass)
        {
            RigidBody* upper = spawn(limbShape, limbMesh, top + glm::vec3(0.0f, -0.22f, 0.0f),
                                     mass, tint * 0.9f, filter,
                                     glm::vec3(0.0f, capsuleMeshDrop, 0.0f));
            pointJoints.emplace_back(*parent, *upper, top);
            world.addJoint(&pointJoints.back());

            const glm::vec3 middle = top + glm::vec3(0.0f, -0.44f, 0.0f);
            RigidBody* lower = spawn(limbShape, limbMesh, middle + glm::vec3(0.0f, -0.22f, 0.0f),
                                     mass * 0.8f, tint * 0.8f, filter,
                                     glm::vec3(0.0f, capsuleMeshDrop, 0.0f));
            hingeJoints.emplace_back(*upper, *lower, middle, glm::vec3(1.0f, 0.0f, 0.0f));
            HingeJoint& joint = hingeJoints.back();
            if (isKnee)
                joint.setLimits(-2.4f, 0.0f);
            else
                joint.setLimits(0.0f, 2.4f);
            world.addJoint(&joint);
            return upper;
        };

        limb(origin + glm::vec3(-0.30f, 1.70f, 0.0f), torso, false, 1.0f);
        limb(origin + glm::vec3(0.30f, 1.70f, 0.0f), torso, false, 1.0f);
        limb(origin + glm::vec3(-0.12f, 0.90f, 0.0f), pelvis, true, 1.6f);
        limb(origin + glm::vec3(0.12f, 0.90f, 0.0f), pelvis, true, 1.6f);

        // Dropped with a shove, so it crumples instead of standing.
        torso->applyLinearImpulse(glm::vec3(6.0f, 0.0f, 4.0f));
        return torso;
    };

    const glm::vec3 tints[] = {glm::vec3(0.80f, 0.45f, 0.25f), glm::vec3(0.35f, 0.55f, 0.80f),
                               glm::vec3(0.45f, 0.75f, 0.40f), glm::vec3(0.75f, 0.40f, 0.70f)};
    u32 spawned = 0;
    buildRagdoll(glm::vec3(-1.0f, 1.2f, -1.0f), tints[spawned++ % 4]);

    scene.rebuildStaticIndex();

    bool paused = false;
    bool showColliders = false;

    // Left button grabs whatever dynamic body is under the cursor through a
    // MouseJoint and drags it on the plane at the grab depth; the right
    // button still looks around. One drag at a time.
    std::deque<MouseJoint> mouseJoints;
    MouseJoint* dragJoint = nullptr;
    f32 dragDepth = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        const glm::vec2 mouse = Input::getMousePosition();
        const FloatRect viewport(0.0f, 0.0f,
                                 static_cast<f32>(engine.getWindow().getWidth()),
                                 static_cast<f32>(engine.getWindow().getHeight()));
        if (Input::isMousePressed(LEFT) && !dragJoint && !ImGui::GetIO().WantCaptureMouse)
        {
            const Ray ray = camera->rayFromMouse(mouse.x, mouse.y, viewport);
            WorldRayHit hit;
            if (world.raycast(ray, 200.0f, QueryFilter(), hit))
                if (BodyEntry* entry = world.body(hit.body))
                    if (entry->body && entry->body->isDynamic())
                    {
                        mouseJoints.emplace_back(*entry->body, hit.point);
                        dragJoint = &mouseJoints.back();
                        dragJoint->setMaxForce(1000.0f * entry->body->mass());
                        dragJoint->tuneSpring(5.0f, 0.7f);
                        world.addJoint(dragJoint);
                        dragDepth = hit.distance;
                    }
        }
        if (dragJoint)
        {
            if (Input::isMouseDown(LEFT))
            {
                const Ray ray = camera->rayFromMouse(mouse.x, mouse.y, viewport);
                dragJoint->setTarget(ray.origin + ray.direction * dragDepth);
            }
            else
            {
                world.removeJoint(dragJoint);
                dragJoint = nullptr;
                mouseJoints.clear();
            }
        }
        if (Input::isKeyPressed(KEY_R) && nextRagdollGroup < (1u << 24))
        {
            RigidBody* torso = buildRagdoll(glm::vec3(-1.0f + static_cast<f32>(spawned % 3),
                                                      1.5f, -1.0f - static_cast<f32>(spawned % 2)),
                                            tints[spawned % 4]);
            torso->applyLinearImpulse(glm::vec3(0.0f, 2.0f, 6.0f));
            ++spawned;
        }

        if (!paused)
            world.update(deltaTime);

        for (Instance& instance : instances)
        {
            instance.object->setPosition(instance.body->position() +
                                         instance.body->directionToWorld(instance.meshOffset));
            instance.object->setRotation(instance.body->orientation());
        }

        if (showColliders)
            world.debugDraw();

        scene.update(deltaTime);
        engine.render(scene);

        ImGui::Begin("Ragdoll");
        ImGui::TextUnformatted("Space pausa. R atira mais um ragdoll.");
        ImGui::TextUnformatted("Botao esquerdo agarra e arrasta um corpo.");
        ImGui::Checkbox("paused", &paused);
        ImGui::Checkbox("draw colliders", &showColliders);
        ImGui::Separator();
        ImGui::Text("%u ragdoll(s), %u corpos, %u joints", spawned,
                    static_cast<unsigned>(bodies.size()),
                    static_cast<unsigned>(pointJoints.size() + hingeJoints.size()));
        int velocityIterations = static_cast<int>(solverSettings.velocityIterations);
        if (ImGui::SliderInt("velocity iterations", &velocityIterations, 4, 32))
        {
            solverSettings.velocityIterations = static_cast<u32>(velocityIterations);
            world.setSolverSettings(solverSettings);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Um ragdoll e uma corrente de 10 joints; iteracoes a menos\n"
                              "e os membros esticam-se ao bater no chao.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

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

struct Instance
{
    RigidBody* body = nullptr;
    GameObject* object = nullptr;
    glm::vec3 meshOffset{0.0f};
};

// A static piece of world geometry: the same triangles are uploaded for
// drawing and handed to the collider, so what is on screen and what is
// collided against cannot drift apart.
struct StaticMesh
{
    MeshData data;
    TrimeshShape* shape = nullptr;
    RigidBody body;
};

u32 countSharedEdges(const TrimeshShape& mesh)
{
    u32 shared = 0;
    for (u32 i = 0; i < mesh.triangleCount(); ++i)
    {
        const TriangleShape triangle = mesh.triangle(i);
        for (u32 edge = 0; edge < 3; ++edge)
            if (triangle.edgeIsShared(edge))
                ++shared;
    }
    return shared;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Physics - trimesh colliders";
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
    cameraObject->setPosition(glm::vec3(0.0f, 9.0f, -16.0f));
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

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);

    // A deque for the same reason the bodies use one: the world keeps raw
    // pointers to these shapes and a vector would move them on the next push.
    std::deque<TrimeshShape> meshShapes;
    std::deque<StaticMesh> statics;

    auto addStatic = [&](const MeshDesc& desc, const glm::vec3& position, const glm::vec3& color,
                         const char* name) -> StaticMesh*
    {
        MeshData data;
        if (!assets.buildMeshData(desc, data) || data.indices.empty())
        {
            Log::error("TrimeshPhysics: could not build %s", name);
            return nullptr;
        }

        meshShapes.emplace_back(data.positions.data(), static_cast<u32>(data.positions.size()),
                                data.indices.data(), static_cast<u32>(data.indices.size()));

        statics.emplace_back();
        StaticMesh& entry = statics.back();
        entry.shape = &meshShapes.back();
        entry.body.setBodyType(BodyType::Static);
        entry.body.setPosition(position);

        BodyEntry bodyEntry;
        bodyEntry.body = &entry.body;
        bodyEntry.shape = entry.shape;
        bodyEntry.friction = 0.7f;
        world.addBody(bodyEntry);

        const MeshHandle mesh = assets.createMesh(data);
        GameObject* object = scene.createGameObject(name);
        if (MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(color, 0.8f));
        object->setPosition(position);
        object->setStatic(true);
        return &entry;
    };

    // Segmented rather than a single quad: every interior edge is a seam, and
    // a seam is exactly what a body walking over it used to catch on.
    const StaticMesh* ground =
        addStatic(MeshDesc::plane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 24, 24, 8.0f),
                  glm::vec3(0.0f), glm::vec3(0.35f, 0.38f, 0.42f), "Ground");
    // The torus is the real test: it is concave, so no convex hull stands in
    // for it - a body has to fall through the hole and settle in the groove.
    const StaticMesh* torus =
        addStatic(MeshDesc::torus(3.5f, 1.2f, 32, 16), glm::vec3(0.0f, 3.0f, 0.0f),
                  glm::vec3(0.75f, 0.45f, 0.25f), "Torus");
    // The cone has an apex and a rim: one point nothing should balance on,
    // and one edge everything should slide off.
    const StaticMesh* cone = addStatic(MeshDesc::cone(3.0f, 4.0f, 28), glm::vec3(10.0f, 0.0f, 0.0f),
                                       glm::vec3(0.30f, 0.55f, 0.70f), "Cone");
    if (!ground || !torus || !cone)
        return 1;

    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    const MeshHandle sphereMesh = assets.createSphere(0.5f, 24, 16);
    const MeshHandle capsuleMesh = assets.createCapsule(0.4f, 1.6f, 20, 12);

    BoxShape boxShape(glm::vec3(0.5f));
    SphereShape sphereShape(0.5f);
    CapsuleShape capsuleShape(0.4f, 0.8f);

    std::deque<RigidBody> bodies;
    std::vector<Instance> instances;

    const glm::vec3 palette[] = {glm::vec3(0.85f, 0.32f, 0.24f), glm::vec3(0.30f, 0.58f, 0.85f),
                                 glm::vec3(0.42f, 0.78f, 0.35f), glm::vec3(0.95f, 0.72f, 0.22f),
                                 glm::vec3(0.70f, 0.45f, 0.82f), glm::vec3(0.35f, 0.80f, 0.78f)};
    u32 spawnIndex = 0;

    auto spawn = [&](CollisionShape& shape, MeshHandle mesh, const glm::vec3& position, f32 mass,
                     const glm::vec3& meshOffset)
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
        entry.restitution = 0.05f;
        world.addBody(entry);

        Instance instance;
        instance.body = &body;
        instance.meshOffset = meshOffset;
        instance.object = scene.createGameObject("Body");
        if (MeshRenderer* renderer = instance.object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(palette[spawnIndex++ % 6], 0.55f));
        instances.push_back(instance);
        return &body;
    };

    const f32 capsuleMeshDrop = -(capsuleShape.halfHeight() + capsuleShape.radius());

    auto dropOverTorus = [&]()
    {
        for (u32 i = 0; i < 6; ++i)
        {
            const f32 angle = static_cast<f32>(i) * glm::two_pi<f32>() / 6.0f;
            spawn(sphereShape, sphereMesh,
                  glm::vec3(std::cos(angle) * 3.5f, 9.0f, std::sin(angle) * 3.5f), 1.0f,
                  glm::vec3(0.0f));
        }
    };

    auto dropOverCone = [&]()
    {
        for (u32 i = 0; i < 4; ++i)
            spawn(boxShape, boxMesh,
                  glm::vec3(10.0f + static_cast<f32>(i) * 0.3f - 0.45f, 8.0f + static_cast<f32>(i),
                            static_cast<f32>(i) * 0.3f - 0.45f),
                  1.0f, glm::vec3(0.0f));
    };

    scene.rebuildStaticIndex();

    bool paused = true;
    bool showColliders = true;
    bool showMeshTriangles = false;
    f32 gravity = -9.81f;
    ContactSolverSettings solverSettings;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);

        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        world.setGravity(glm::vec3(0.0f, gravity, 0.0f));
        world.setSolverSettings(solverSettings);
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
        if (showMeshTriangles)
        {
            torus->shape->debugDraw(torus->body.transform(), Color::Yellow);
            cone->shape->debugDraw(cone->body.transform(), Color::Cyan);
        }

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);
        engine.render(scene);

        ImGui::Begin("Trimesh physics");
        ImGui::TextUnformatted("Space starts and stops the simulation.");
        ImGui::Checkbox("Paused", &paused);
        ImGui::Separator();

        ImGui::Text("Ground %u tris, torus %u, cone %u", ground->shape->triangleCount(),
                    torus->shape->triangleCount(), cone->shape->triangleCount());
        ImGui::Text("Shared edges: ground %u, torus %u, cone %u", countSharedEdges(*ground->shape),
                    countSharedEdges(*torus->shape), countSharedEdges(*cone->shape));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("An edge two triangles share is inside the surface. A contact "
                              "landing there is pushed along the face instead of along the "
                              "edge, which is what stops a body catching on a seam. A closed "
                              "mesh like the torus shares every edge; the ground plane and the "
                              "cone have a rim, and those edges stay sharp.");
        ImGui::Separator();

        ImGui::Checkbox("Draw colliders", &showColliders);
        ImGui::SameLine();
        ImGui::Checkbox("Draw mesh triangles", &showMeshTriangles);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every triangle of the torus and the cone. Confirms the collider "
                              "really is the drawn surface and not a box around it.");
        ImGui::Separator();

        ImGui::SliderFloat("Gravity", &gravity, -30.0f, 0.0f);
        int velocityIterations = static_cast<int>(solverSettings.velocityIterations);
        if (ImGui::SliderInt("Velocity iterations", &velocityIterations, 1, 32))
            solverSettings.velocityIterations = static_cast<u32>(velocityIterations);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How many times the solver revisits every contact. A body resting "
                              "on several triangles at once needs more of these than one on a "
                              "single flat box.");
        int positionIterations = static_cast<int>(solverSettings.positionIterations);
        if (ImGui::SliderInt("Position iterations", &positionIterations, 0, 16))
            solverSettings.positionIterations = static_cast<u32>(positionIterations);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A separate pass that moves bodies apart directly. Zero leaves "
                              "them sunk into the mesh.");
        ImGui::SliderFloat("Baumgarte", &solverSettings.baumgarte, 0.0f, 1.0f);
        ImGui::SliderFloat("Slop", &solverSettings.slop, 0.0f, 0.05f, "%.4f");
        ImGui::Separator();

        ImGui::Text("Bodies %zu   contacts %zu", world.bodyCount(), world.contactCount());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A trimesh pair reports one contact per triangle touched, so this "
                              "climbs faster than the body count suggests.");
        u32 asleep = 0;
        for (const Instance& instance : instances)
            if (!instance.body->awake())
                ++asleep;
        ImGui::Text("Asleep %u of %zu", asleep, instances.size());
        ImGui::Separator();

        if (ImGui::Button("Spheres over the torus"))
        {
            dropOverTorus();
            paused = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("They should fall through the hole, roll down the inside of the "
                              "groove and settle - not stop dead on a seam between triangles.");
        ImGui::SameLine();
        if (ImGui::Button("Boxes onto the cone"))
        {
            dropOverCone();
            paused = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Nothing should balance on the apex, and they should slide off "
                              "the slope rather than stick to it.");

        if (ImGui::Button("Roll a capsule across the ground"))
        {
            RigidBody* rolled = spawn(capsuleShape, capsuleMesh, glm::vec3(-12.0f, 1.2f, 6.0f),
                                      1.5f, glm::vec3(0.0f, capsuleMeshDrop, 0.0f));
            rolled->setOrientation(glm::angleAxis(glm::half_pi<f32>(), glm::vec3(0, 0, 1)));
            rolled->setVelocity(glm::vec3(9.0f, 0.0f, 0.0f));
            paused = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Crosses two dozen triangle seams. It has to keep going: a capsule "
                              "that stops or hops on flat ground is the internal-edge bug.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

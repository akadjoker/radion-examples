#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "LensFlarePass.h"
#include "LightmapBakePass.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "Scene.h"
#include "collision/CollisionShape.h"
#include "dynamics/MouseJoint.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RaycastVehicle.h"
#include "dynamics/RigidBody.h"

#include <chrono>
#include <deque>
#include <imgui.h>
#include <vector>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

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
    glm::vec3 restPosition{0.0f};
    glm::quat restOrientation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct Tracer
{
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
    f32 timeLeft = 0.0f;
};

struct StepVehicle
{
    RaycastVehicle* vehicle = nullptr;
};

void stepRaycastVehicle(f32 step, void* userData)
{
    StepVehicle* vehicles = static_cast<StepVehicle*>(userData);
    vehicles->vehicle->update(step);
}

// Probes for the floor under a world XZ location by raycasting straight down
// from above the whole scene's vertical extent - the only way to place
// anything on the bistro's ground without assuming it sits at y=0.
bool probeGround(const PhysicsWorld& world, const glm::vec2& xz, f32 topY, f32 maxDistance,
                 glm::vec3& outPoint)
{
    Ray ray;
    ray.origin = glm::vec3(xz.x, topY, xz.y);
    ray.direction = glm::vec3(0.0f, -1.0f, 0.0f);
    WorldRayHit hit;
    if (!world.raycast(ray, maxDistance, QueryFilter(), hit))
        return false;
    outPoint = hit.point;
    return true;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Bistro Physics";
    if (!engine.initialize(config))
        return 1;

    Log::setMode(LogMode::Verbose);

    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    files.addSearchPath(RADION_ASSET_DIR "/shaders");
    files.addSearchPath(RADION_ASSET_DIR "/textures");
    files.addSearchPath(BISTRO_ASSET_DIR);
    files.addSearchPath(BISTRO_ASSET_DIR "/textures");
    files.addSearchPath(BISTRO_ASSET_DIR "/bistro_lightmap");

    AssetManager& assets = Assets();

    // Scene and camera exist before any heavy loading so the window can show
    // a loading stage right away; each heavy phase leaves its label on
    // screen for as long as it blocks, and the pumped frame keeps the window
    // responsive to the OS between phases.
    Scene scene;
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setLookButton(RIGHT);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 500.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 45.0f;
    engine.sky().updateSun();
    sunObject->lookAt(-engine.sky().sunDirection);

    auto showLoading = [&](const char* stage)
    {
        if (!engine.update())
            return;
        const f32 width = static_cast<f32>(engine.getWindow().getWidth());
        const f32 height = static_cast<f32>(engine.getWindow().getHeight());
        engine.render(scene);
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const ImVec2 textSize = ImGui::CalcTextSize(stage);
        draw->AddText(ImVec2(width * 0.5f - textSize.x * 0.5f, height * 0.5f - textSize.y),
                      IM_COL32(255, 255, 255, 255), stage);
        engine.flip();
    };

    MeshData bistroData;
    const char* meshFile = "bistro.rmesh";
    const char* materialFile = "bistro.material";
    showLoading("loading bistro.rmesh ...");
    auto phaseBegin = std::chrono::steady_clock::now();
    if (!assets.importMesh(meshFile, bistroData))
    {
        Log::error("BistroPhysics: could not load %s", meshFile);
        return 1;
    }
    auto phaseEnd = std::chrono::steady_clock::now();
    Log::info("BistroPhysics: importMesh %.0f ms",
             std::chrono::duration<f64, std::milli>(phaseEnd - phaseBegin).count());

    // MaterialManager::load() replaces the material list POSITIONALLY, by the
    // order materials appear in the file - bistro.material sits next to
    // bistro.rmesh and was exported from the same run, so the order agrees.
    // A .material from anywhere else would silently swap materials onto the
    // wrong submeshes.
    MaterialManager::getSingleton().load(materialFile, bistroData.materials);

    showLoading("preparing submeshes ...");
    phaseBegin = std::chrono::steady_clock::now();
    assets.computeBounds(bistroData);
    assets.splitSubMeshes(bistroData);
    phaseEnd = std::chrono::steady_clock::now();
    Log::info("BistroPhysics: bounds+split %.0f ms",
             std::chrono::duration<f64, std::milli>(phaseEnd - phaseBegin).count());

    showLoading("uploading to GPU ...");
    phaseBegin = std::chrono::steady_clock::now();
    MeshHandle bistroMesh = assets.createMesh(bistroData);
    phaseEnd = std::chrono::steady_clock::now();
    Log::info("BistroPhysics: createMesh (GPU upload) %.0f ms",
             std::chrono::duration<f64, std::milli>(phaseEnd - phaseBegin).count());
    if (!bistroMesh.valid())
    {
        Log::error("BistroPhysics: GPU upload failed for bistro.rmesh");
        return 1;
    }

    GameObject* bistroObject = scene.createGameObject("Bistro");
    MeshRenderer* bistroRenderer = bistroObject->addComponent<MeshRenderer>(bistroMesh);
    bistroObject->setStatic(true);

    const glm::vec3 sceneCenter = bistroData.bounds.center();
    const f32 sceneRadius = glm::max(bistroData.bounds.radius(), 1.0f);
    Log::info("BistroPhysics: bounds min(%.1f,%.1f,%.1f) max(%.1f,%.1f,%.1f) center(%.1f,%.1f,%.1f) "
             "radius %.1f",
             static_cast<double>(bistroData.bounds.min.x),
             static_cast<double>(bistroData.bounds.min.y),
             static_cast<double>(bistroData.bounds.min.z),
             static_cast<double>(bistroData.bounds.max.x),
             static_cast<double>(bistroData.bounds.max.y),
             static_cast<double>(bistroData.bounds.max.z), static_cast<double>(sceneCenter.x),
             static_cast<double>(sceneCenter.y), static_cast<double>(sceneCenter.z),
             static_cast<double>(sceneRadius));
    Log::info("BistroPhysics: %zu vertices, %zu triangles, %zu materials, %zu submeshes",
             bistroData.positions.size(), bistroData.triangleCount(), bistroData.materials.size(),
             bistroData.submeshes.size());

    // ------------------------------------------------------------ lightmap
    // Only wired if the import actually carried a second UV set - the
    // lightmap texture is a single shared bake, one texel per unique
    // surface point, and without uvs2 there is nowhere on the material to
    // put it.
    const bool hasLightmapUVs =
        !bistroData.uvs2.empty() && bistroData.uvs2.size() == bistroData.positions.size();
    bool lightmapApplied = false;
    if (hasLightmapUVs && files.exists("bistro_lightmap.png"))
    {
        TextureHandle lightmapTexture =
            assets.loadTexture("bistro_lightmap.png", ColorSpace::Linear, true);
        if (lightmapTexture.valid())
        {
            if (const Mesh* uploadedMesh = assets.getMesh(bistroMesh))
            {
                LightmapBakePass::applyToMaterials(bistroData.materials, uploadedMesh->colorLayout,
                                                   lightmapTexture, "bistro_lightmap.png");
                for (u32 slot = 0; slot < bistroData.materials.size(); ++slot)
                    bistroRenderer->setMaterialOverride(slot, bistroData.materials[slot]);
                lightmapApplied = true;
            }
        }
        else
            Log::warning("BistroPhysics: bistro_lightmap.png found but failed to load");
    }
    Log::info("BistroPhysics: lightmap %s (uv2 %s)", lightmapApplied ? "applied" : "not applied",
             hasLightmapUVs ? "present" : "absent");

    scene.rebuildStaticIndex();

    // --------------------------------------------------------------- physics
    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 12;
    solverSettings.positionIterations = 4;
    world.setSolverSettings(solverSettings);

    showLoading("building collision (4M triangles) ...");
    const auto trimeshBuildStart = std::chrono::steady_clock::now();
    TrimeshShape bistroShape(bistroData.positions.data(),
                             static_cast<u32>(bistroData.positions.size()),
                             bistroData.indices.data(), static_cast<u32>(bistroData.indices.size()));
    const auto trimeshBuildEnd = std::chrono::steady_clock::now();
    const f64 trimeshBuildMs =
        std::chrono::duration<f64, std::milli>(trimeshBuildEnd - trimeshBuildStart).count();
    Log::info("BistroPhysics: TrimeshShape built from %u triangles in %.2f ms",
             bistroShape.triangleCount(), trimeshBuildMs);

    RigidBody bistroBody;
    bistroBody.setBodyType(BodyType::Static);
    {
        BodyEntry entry;
        entry.body = &bistroBody;
        entry.shape = &bistroShape;
        entry.friction = 0.8f;
        world.addBody(entry);
    }

    // Camera limits sized now that the real scene bounds are known.
    controller->setMoveSpeed(sceneRadius * 0.15f);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, sceneRadius * 8.0f);

    engine.postProcess().setEnabled(PostEffect::Bloom, true);
    if (LensFlarePass* flare = engine.lensFlare())
        flare->enabled = true;
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
    {
        *shadows = CascadeShadowSettings::sizedForScene(sceneRadius);
        shadows->distance = glm::clamp(sceneRadius * 1.2f, 40.0f, sceneRadius * 2.0f);
        shadows->casterExtrusion = shadows->distance * 1.5f;
    }

    // ---------------------------------------------------------- ground probes
    // A single ray at the bounds centre lands on whatever roof or awning
    // happens to be there. A grid of rays over the middle of the map instead,
    // keeping the LOWEST hits: in a street scene the lowest walkable surface
    // is the road, and the two probe points furthest apart on it become the
    // spawn area and the crash runway.
    const f32 probeTop = bistroData.bounds.max.y + sceneRadius * 0.1f;
    const f32 probeDistance = (bistroData.bounds.max.y - bistroData.bounds.min.y) + sceneRadius;

    std::vector<glm::vec3> streetPoints;
    f32 lowestHit = bistroData.bounds.max.y;
    constexpr u32 kProbeGrid = 13;
    for (u32 pz = 0; pz < kProbeGrid; ++pz)
        for (u32 px = 0; px < kProbeGrid; ++px)
        {
            const f32 u = (static_cast<f32>(px) + 0.5f) / static_cast<f32>(kProbeGrid) - 0.5f;
            const f32 v = (static_cast<f32>(pz) + 0.5f) / static_cast<f32>(kProbeGrid) - 0.5f;
            const glm::vec2 xz(sceneCenter.x + u * sceneRadius * 1.2f,
                               sceneCenter.z + v * sceneRadius * 1.2f);
            glm::vec3 point;
            if (probeGround(world, xz, probeTop, probeDistance, point))
            {
                streetPoints.push_back(point);
                lowestHit = glm::min(lowestHit, point.y);
            }
        }

    // Street level: everything within a step's height of the lowest hit.
    std::vector<glm::vec3> street;
    for (const glm::vec3& point : streetPoints)
        if (point.y < lowestHit + 1.5f)
            street.push_back(point);

    glm::vec3 spawnGround(sceneCenter.x, bistroData.bounds.min.y, sceneCenter.z);
    glm::vec3 crashGround = spawnGround;
    if (!street.empty())
    {
        // Spawn where the street is, crash test at the street point furthest
        // from it - the longest run-up the map offers.
        spawnGround = street[street.size() / 2];
        f32 furthest = 0.0f;
        for (const glm::vec3& point : street)
        {
            const f32 distance = glm::length(point - spawnGround);
            if (distance > furthest)
            {
                furthest = distance;
                crashGround = point;
            }
        }
        Log::info("BistroPhysics: %u street probes of %u hits, street level y %.2f",
                 static_cast<unsigned>(street.size()),
                 static_cast<unsigned>(streetPoints.size()), static_cast<double>(lowestHit));
    }
    else
        Log::warning("BistroPhysics: no ground hits at all, using bounds min.y");
    Log::info("BistroPhysics: spawn ground (%.1f,%.1f,%.1f)  crash ground (%.1f,%.1f,%.1f)",
             static_cast<double>(spawnGround.x), static_cast<double>(spawnGround.y),
             static_cast<double>(spawnGround.z), static_cast<double>(crashGround.x),
             static_cast<double>(crashGround.y), static_cast<double>(crashGround.z));

    cameraObject->setPosition(spawnGround + glm::vec3(0.0f, 1.7f, -3.0f));
    cameraObject->lookAt(spawnGround + glm::vec3(0.0f, 1.2f, 0.0f));

    // -------------------------------------------------------------- shapes
    BoxShape boxShapeSmall(glm::vec3(0.35f));
    BoxShape boxShapeMedium(glm::vec3(0.5f));
    BoxShape boxShapeLarge(glm::vec3(0.7f));
    SphereShape sphereShape(0.45f);
    const MeshHandle boxMeshSmall = assets.createBox(glm::vec3(0.7f));
    const MeshHandle boxMeshMedium = assets.createBox(glm::vec3(1.0f));
    const MeshHandle boxMeshLarge = assets.createBox(glm::vec3(1.4f));
    const MeshHandle sphereMesh = assets.createSphere(0.45f, 24, 16);

    const glm::vec3 palette[] = {glm::vec3(0.85f, 0.32f, 0.24f), glm::vec3(0.30f, 0.58f, 0.85f),
                                 glm::vec3(0.42f, 0.78f, 0.35f), glm::vec3(0.95f, 0.72f, 0.22f),
                                 glm::vec3(0.70f, 0.45f, 0.82f), glm::vec3(0.35f, 0.80f, 0.78f),
                                 glm::vec3(0.90f, 0.55f, 0.40f), glm::vec3(0.55f, 0.60f, 0.65f)};

    std::deque<RigidBody> bodies;
    std::vector<Instance> instances;
    std::vector<usize> resettableIndices;
    u32 paletteIndex = 0;

    auto spawnBody = [&](CollisionShape& shape, MeshHandle mesh, const glm::vec3& position,
                         f32 mass, bool track) -> RigidBody*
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

        GameObject* object = scene.createGameObject("Crate");
        if (MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(palette[paletteIndex++ % 8], 0.55f));

        Instance instance;
        instance.body = &body;
        instance.object = object;
        instance.restPosition = position;
        instances.push_back(instance);
        // Only the initial scatter is reset by the panel button - crates
        // fired later or the crash stack stay where they land.
        if (track)
            resettableIndices.push_back(instances.size() - 1);
        return &body;
    };

    auto scatterInitialObjects = [&]()
    {
        constexpr u32 columns = 6;
        constexpr u32 rows = 5;
        constexpr f32 spacing = 1.3f;
        u32 index = 0;
        for (u32 row = 0; row < rows; ++row)
        {
            for (u32 column = 0; column < columns; ++column)
            {
                const f32 x = (static_cast<f32>(column) - static_cast<f32>(columns - 1) * 0.5f) *
                             spacing;
                const f32 z = (static_cast<f32>(row) - static_cast<f32>(rows - 1) * 0.5f) * spacing;
                const glm::vec3 position =
                    spawnGround + glm::vec3(x, 0.6f + static_cast<f32>(index % 3) * 0.02f, z);

                const u32 pick = index % 4;
                if (pick == 0)
                    spawnBody(boxShapeSmall, boxMeshSmall, position, 0.6f, true);
                else if (pick == 1)
                    spawnBody(boxShapeMedium, boxMeshMedium, position, 1.0f, true);
                else if (pick == 2)
                    spawnBody(boxShapeLarge, boxMeshLarge, position, 1.6f, true);
                else
                    spawnBody(sphereShape, sphereMesh, position, 0.8f, true);
                ++index;
            }
        }
    };
    scatterInitialObjects();

    // ---------------------------------------------------------- crash test
    // A wall six crates wide-by-tall (2 wide, 3 tall) facing down +Z, with
    // the raycast car parked 15 metres back along -Z so it drives straight
    // into it without any rotation to reason about.
    std::deque<RigidBody> crashBodies;
    std::vector<Instance> crashInstances;
    auto buildCrashStack = [&]()
    {
        for (u32 tier = 0; tier < 3; ++tier)
            for (u32 column = 0; column < 2; ++column)
            {
                const glm::vec3 position =
                    crashGround + glm::vec3((static_cast<f32>(column) - 0.5f) * 1.05f,
                                            0.5f + static_cast<f32>(tier) * 1.02f, 0.0f);
                spawnBody(boxShapeMedium, boxMeshMedium, position, 1.0f, false);
            }
    };
    buildCrashStack();

    // -------------------------------------------------------------- car
    BoxShape chassisShape(glm::vec3(0.8f, 0.32f, 1.6f));
    SphereShape wheelShape(0.45f);
    const MeshHandle chassisMesh = assets.createBox(glm::vec3(1.6f, 0.64f, 3.2f));
    const MeshHandle wheelMesh = assets.createSphere(0.36f, 24, 16);

    CollisionFilter carFilter;
    carFilter.group = 2;
    carFilter.mask = 1;

    // The run-up starts on the street, back along the line towards the spawn
    // area rather than a fixed offset that may leave the map, and re-probed
    // for its own ground height. The car is turned to face the stack.
    glm::vec3 runupDirection = spawnGround - crashGround;
    runupDirection.y = 0.0f;
    const f32 runupLength = glm::length(runupDirection);
    runupDirection = runupLength > 1.0f ? runupDirection / runupLength
                                        : glm::vec3(0.0f, 0.0f, -1.0f);

    // Walk out from the stack along the run-up line, keeping the FURTHEST
    // point that still probes at street level - the straight line between
    // two street probes is free to pass through a building, and a car born
    // inside one is ejected through the roof.
    glm::vec3 carStart = crashGround + runupDirection * 4.0f;
    const f32 maxRunup = glm::min(15.0f, glm::max(runupLength - 3.0f, 4.0f));
    for (f32 along = 4.0f; along <= maxRunup; along += 1.5f)
    {
        const glm::vec3 candidate = crashGround + runupDirection * along;
        glm::vec3 candidateGround;
        if (!probeGround(world, glm::vec2(candidate.x, candidate.z), probeTop, probeDistance,
                         candidateGround))
            break;
        if (std::abs(candidateGround.y - crashGround.y) > 0.75f)
            break;
        carStart = candidateGround;
    }
    carStart.y += 0.9f;
    const glm::vec3 carFacing = glm::normalize(glm::vec3(crashGround.x - carStart.x, 0.0f,
                                                         crashGround.z - carStart.z));
    glm::quat carStartOrientation =
        glm::angleAxis(std::atan2(carFacing.x, carFacing.z), glm::vec3(0.0f, 1.0f, 0.0f));

    RigidBody chassisBody;
    chassisBody.setMass(800.0f);
    chassisBody.setInertiaTensor(Inertia::box(800.0f, glm::vec3(0.8f, 0.32f, 1.6f)));
    chassisBody.setPosition(carStart);
    chassisBody.setOrientation(carStartOrientation);
    chassisBody.setDamping(0.999f, 0.999f);
    chassisBody.setCanSleep(false);

    BodyEntry chassisEntry;
    chassisEntry.body = &chassisBody;
    chassisEntry.shape = &chassisShape;
    chassisEntry.friction = 0.7f;
    chassisEntry.filter = carFilter;
    const u32 chassisId = world.addBody(chassisEntry);

    GameObject* chassisObject = scene.createGameObject("CarChassis");
    if (MeshRenderer* renderer = chassisObject->addComponent<MeshRenderer>(chassisMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.35f, 0.05f, 0.05f), 0.5f));

    RaycastVehicle vehicle(chassisBody, &world, chassisId);
    RaycastVehicle::Tuning tuning;
    // The reference defaults carry a light chassis; an 800 kg one bottoms
    // the suspension out (5.88 * 0.3 * mass < weight/4 per wheel), the box
    // drags on the ground and the car cannot move. Stiff enough to hold the
    // weight with matching damping.
    tuning.suspensionStiffness = 20.0f;
    tuning.suspensionCompression = 2.0f;
    tuning.suspensionDamping = 2.3f;
    const glm::vec3 wheelDirection(0.0f, -1.0f, 0.0f);
    const glm::vec3 wheelAxle(-1.0f, 0.0f, 0.0f);
    constexpr f32 restLength = 0.30f;
    constexpr f32 wheelRadius = 0.36f;
    const glm::vec3 wheelOffsets[4] = {
        glm::vec3(-0.76f, -0.28f, 1.15f), glm::vec3(0.76f, -0.28f, 1.15f),
        glm::vec3(-0.76f, -0.28f, -1.15f), glm::vec3(0.76f, -0.28f, -1.15f)};
    const bool isFront[4] = {true, true, false, false};
    for (u32 i = 0; i < 4; ++i)
        vehicle.addWheel(wheelOffsets[i], wheelDirection, wheelAxle, restLength, wheelRadius,
                         tuning, isFront[i]);

    GameObject* wheelObjects[4] = {nullptr, nullptr, nullptr, nullptr};
    for (u32 i = 0; i < 4; ++i)
    {
        wheelObjects[i] = scene.createGameObject("CarWheel");
        if (MeshRenderer* renderer = wheelObjects[i]->addComponent<MeshRenderer>(wheelMesh))
            renderer->setMaterialOverride(0, makeLit(glm::vec3(0.08f, 0.08f, 0.09f), 0.5f));
    }

    StepVehicle stepVehicle;
    stepVehicle.vehicle = &vehicle;
    world.setStepCallback(&stepRaycastVehicle, &stepVehicle);

    scene.rebuildStaticIndex();

    // --------------------------------------------------------------- state
    bool paused = false;
    int mode = 0; // 0 = on foot, 1 = car
    bool followCamera = true;
    f32 shotImpulse = 40.0f;
    f32 physicsMs = 0.0f;

    f32 engineForce = 3000.0f;
    f32 brakeForce = 4000.0f;
    f32 maxSteering = 0.35f;
    f32 steerCurrent = 0.0f;
    f32 suspensionStiffness = tuning.suspensionStiffness;
    f32 suspensionDamping = tuning.suspensionDamping;
    f32 suspensionCompression = tuning.suspensionCompression;
    f32 frictionSlip = tuning.frictionSlip;
    f32 rollInfluence = 0.1f;

    std::deque<MouseJoint> mouseJoints;
    MouseJoint* grabJoint = nullptr;
    f32 grabDistance = 0.0f;
    std::vector<Tracer> tracers;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        Platform::Window& window = engine.getWindow();

        if (Input::isKeyPressed(KEY_SPACE) && !ImGui::GetIO().WantTextInput)
            paused = !paused;

        controller->setActive(mode == 0);

        if (mode == 0)
        {
            const f32 centerX = static_cast<f32>(window.getWidth()) * 0.5f;
            const f32 centerY = static_cast<f32>(window.getHeight()) * 0.5f;
            const FloatRect viewport(0.0f, 0.0f, static_cast<f32>(window.getWidth()),
                                     static_cast<f32>(window.getHeight()));
            const Ray centerRay = camera->rayFromMouse(centerX, centerY, viewport);

            // The mouse gate only guards the trigger - clicking a panel
            // slider must not fire the gun, but the grab key is keyboard and
            // must keep working with the cursor anywhere.
            if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
            {
                WorldRayHit hit;
                if (world.raycast(centerRay, 200.0f, QueryFilter(), hit))
                {
                    if (BodyEntry* entry = world.body(hit.body))
                    {
                        if (entry->body && entry->body->isDynamic())
                            entry->body->applyImpulseAtPoint(centerRay.direction * shotImpulse,
                                                             hit.point);
                    }
                    Tracer tracer;
                    tracer.from = centerRay.origin;
                    tracer.to = hit.point;
                    tracer.timeLeft = 0.12f;
                    tracers.push_back(tracer);
                }
            }

            const bool grabKeyDown =
                Input::isKeyDown(KEY_G) && !ImGui::GetIO().WantTextInput;
            if (grabKeyDown && !grabJoint)
            {
                WorldRayHit hit;
                if (world.raycast(centerRay, 200.0f, QueryFilter(), hit))
                {
                    if (BodyEntry* entry = world.body(hit.body))
                    {
                        if (entry->body && entry->body->isDynamic())
                        {
                            mouseJoints.emplace_back(*entry->body, hit.point);
                            grabJoint = &mouseJoints.back();
                            grabJoint->setMaxForce(1000.0f * entry->body->mass());
                            grabJoint->tuneSpring(5.0f, 0.7f);
                            world.addJoint(grabJoint);
                            grabDistance = hit.distance;
                        }
                    }
                }
            }
            if (grabJoint)
            {
                if (grabKeyDown)
                {
                    const glm::vec3 target =
                        cameraObject->globalPosition() + cameraObject->forward() * grabDistance;
                    grabJoint->setTarget(target);
                }
                else
                {
                    world.removeJoint(grabJoint);
                    grabJoint = nullptr;
                    mouseJoints.clear();
                }
            }
        }
        else if (grabJoint)
        {
            world.removeJoint(grabJoint);
            grabJoint = nullptr;
            mouseJoints.clear();
        }

        f32 throttle = 0.0f;
        f32 steerInput = 0.0f;
        if (mode == 1 && !ImGui::GetIO().WantTextInput)
        {
            if (Input::isKeyDown(KEY_W) || Input::isKeyDown(KEY_UP))
                throttle += 1.0f;
            if (Input::isKeyDown(KEY_S) || Input::isKeyDown(KEY_DOWN))
                throttle -= 1.0f;
            if (Input::isKeyDown(KEY_A) || Input::isKeyDown(KEY_LEFT))
                steerInput += 1.0f;
            if (Input::isKeyDown(KEY_D) || Input::isKeyDown(KEY_RIGHT))
                steerInput -= 1.0f;
        }

        {
            f32 engine_ = 0.0f;
            f32 brake_ = 0.0f;
            const f32 forwardSpeed = glm::dot(chassisBody.directionToWorld(glm::vec3(0, 0, 1)),
                                              chassisBody.velocity());
            if (throttle > 0.0f)
                engine_ = engineForce;
            else if (throttle < 0.0f)
            {
                if (forwardSpeed > 0.5f)
                    brake_ = brakeForce;
                else
                    engine_ = -engineForce * 0.6f;
            }
            const f32 wantedSteer = steerInput * maxSteering;
            steerCurrent = glm::mix(steerCurrent, wantedSteer, glm::min(deltaTime * 6.0f, 1.0f));

            for (u32 i = 0; i < vehicle.wheelCount(); ++i)
            {
                RaycastVehicle::Wheel& wheel = vehicle.wheel(i);
                wheel.stiffness = suspensionStiffness;
                wheel.dampingRelaxation = suspensionDamping;
                wheel.dampingCompression = suspensionCompression;
                wheel.frictionSlip = frictionSlip;
                wheel.rollInfluence = rollInfluence;

                vehicle.setEngineForce(engine_, i);
                vehicle.setBrake(brake_, i);
                vehicle.setSteering(wheel.isFrontWheel ? steerCurrent : 0.0f, i);
            }
        }

        if (!paused)
        {
            const auto physicsStart = std::chrono::steady_clock::now();
            world.update(deltaTime);
            const auto physicsEnd = std::chrono::steady_clock::now();
            physicsMs =
                static_cast<f32>(std::chrono::duration<f64, std::milli>(physicsEnd - physicsStart)
                                     .count());
        }

        for (Instance& instance : instances)
        {
            instance.object->setPosition(instance.body->position() +
                                         instance.body->directionToWorld(instance.meshOffset));
            instance.object->setRotation(instance.body->orientation());
        }

        chassisObject->setPosition(chassisBody.position());
        chassisObject->setRotation(chassisBody.orientation());
        for (u32 i = 0; i < vehicle.wheelCount(); ++i)
        {
            const glm::mat4& wheelTransform = vehicle.wheel(i).worldTransform;
            wheelObjects[i]->setPosition(glm::vec3(wheelTransform[3]));
            wheelObjects[i]->setRotation(glm::quat_cast(glm::mat3(wheelTransform)));
        }

        if (mode == 1 && followCamera)
        {
            const glm::vec3 forward = chassisBody.directionToWorld(glm::vec3(0.0f, 0.0f, 1.0f));
            const glm::vec3 flatForward = glm::normalize(glm::vec3(forward.x, 0.0f, forward.z));
            const glm::vec3 wanted =
                chassisBody.position() - flatForward * 9.0f + glm::vec3(0.0f, 4.0f, 0.0f);
            cameraObject->setPosition(
                glm::mix(cameraObject->position(), wanted, glm::min(deltaTime * 4.0f, 1.0f)));
            cameraObject->lookAt(chassisBody.position() + glm::vec3(0.0f, 1.0f, 0.0f));
        }

        for (usize i = 0; i < tracers.size();)
        {
            tracers[i].timeLeft -= deltaTime;
            if (tracers[i].timeLeft <= 0.0f)
            {
                tracers[i] = tracers.back();
                tracers.pop_back();
            }
            else
                ++i;
        }
        // Emitted before render() - DebugDraw3D's list is cleared at the top
        // of engine.update() and drawn inside render(); emitting after
        // render() misses this frame's pass silently.
        for (const Tracer& tracer : tracers)
            DebugDraw().line(tracer.from, tracer.to, Color::Yellow);

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(-engine.sky().sunDirection);
        engine.render(scene);

        if (mode == 0)
        {
            ImDrawList* draw = ImGui::GetForegroundDrawList();
            const ImVec2 center(static_cast<f32>(window.getWidth()) * 0.5f,
                                static_cast<f32>(window.getHeight()) * 0.5f);
            draw->AddCircle(center, 6.0f, IM_COL32(255, 255, 255, 220), 0, 2.0f);
            draw->AddLine(ImVec2(center.x - 10.0f, center.y), ImVec2(center.x - 4.0f, center.y),
                         IM_COL32(255, 255, 255, 220), 2.0f);
            draw->AddLine(ImVec2(center.x + 4.0f, center.y), ImVec2(center.x + 10.0f, center.y),
                         IM_COL32(255, 255, 255, 220), 2.0f);
            draw->AddLine(ImVec2(center.x, center.y - 10.0f), ImVec2(center.x, center.y - 4.0f),
                         IM_COL32(255, 255, 255, 220), 2.0f);
            draw->AddLine(ImVec2(center.x, center.y + 4.0f), ImVec2(center.x, center.y + 10.0f),
                         IM_COL32(255, 255, 255, 220), 2.0f);
        }

        auto resetCarAt = [&](const glm::vec3& position, const glm::quat& orientation)
        {
            chassisBody.setPosition(position);
            chassisBody.setOrientation(orientation);
            chassisBody.setVelocity(glm::vec3(0.0f));
            chassisBody.setAngularVelocity(glm::vec3(0.0f));
            steerCurrent = 0.0f;
            for (u32 i = 0; i < vehicle.wheelCount(); ++i)
            {
                RaycastVehicle::Wheel& wheel = vehicle.wheel(i);
                wheel.rotation = 0.0f;
                wheel.deltaRotation = 0.0f;
                wheel.engineForce = 0.0f;
                wheel.brake = 0.0f;
                wheel.steering = 0.0f;
            }
            vehicle.resetSuspension();
        };

        ImGui::Begin("Bistro Physics");
        ImGui::Text("%d FPS   physics: %.2f ms", window.getFPS(), static_cast<double>(physicsMs));
        ImGui::Text("%zu submeshes, %zu materiais, %zu triangulos", bistroData.submeshes.size(),
                    bistroData.materials.size(), bistroData.triangleCount());
        ImGui::Text("trimesh: %u triangulos, build %.2f ms", bistroShape.triangleCount(),
                    static_cast<double>(trimeshBuildMs));
        ImGui::Text("lightmap: %s", lightmapApplied ? "aplicado" : "nao aplicado");
        if (lightmapApplied)
        {
            SkySettings& sky = engine.sky();
            ImGui::SliderFloat("lightmap intensity", &sky.lightmapIntensity, 0.0f, 4.0f);
            ImGui::SetItemTooltip("Multiplica a amostra do lightmap antes de a combinar com o albedo.");
            ImGui::SliderFloat("lightmap shadow lift", &sky.lightmapShadowLift, 0.0f, 1.0f);
            ImGui::SetItemTooltip("Levanta as zonas escuras do bake somando o ambiente da cena, escalado por este valor, antes do albedo.");
        }
        ImGui::Checkbox("paused", &paused);
        ImGui::Separator();

        ImGui::TextUnformatted("modo:");
        ImGui::RadioButton("on foot", &mode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("car", &mode, 1);

        if (mode == 0)
        {
            ImGui::TextDisabled("RIGHT olha, WASD move. Esquerdo dispara, G agarra e arrasta.");
            {
                const f32 debugCenterX = static_cast<f32>(window.getWidth()) * 0.5f;
                const f32 debugCenterY = static_cast<f32>(window.getHeight()) * 0.5f;
                const FloatRect debugViewport(0.0f, 0.0f,
                                              static_cast<f32>(window.getWidth()),
                                              static_cast<f32>(window.getHeight()));
                const Ray debugRay =
                    camera->rayFromMouse(debugCenterX, debugCenterY, debugViewport);
                WorldRayHit debugHit;
                if (world.raycast(debugRay, 200.0f, QueryFilter(), debugHit))
                {
                    const BodyEntry* debugEntry = world.body(debugHit.body);
                    const bool debugDynamic =
                        debugEntry && debugEntry->body && debugEntry->body->isDynamic();
                    ImGui::Text("mira: corpo %u %s a %.1f m", debugHit.body,
                                debugDynamic ? "DINAMICO" : "estatico",
                                static_cast<double>(debugHit.distance));
                }
                else
                    ImGui::TextUnformatted("mira: nada");
                ImGui::Text("tecla G: %s   grab: %s",
                            Input::isKeyDown(KEY_G) ? "PREMIDA" : "solta",
                            grabJoint ? "ACTIVO" : "nenhum");
            }
            ImGui::SliderFloat("shot impulse", &shotImpulse, 5.0f, 200.0f);
            ImGui::SetItemTooltip("Forca do impulso aplicado no corpo dinamico atingido pelo tiro.");
            if (ImGui::Button("colocar carro aqui"))
            {
                const glm::vec3 cameraPosition = cameraObject->globalPosition();
                glm::vec3 flatForward = cameraObject->forward();
                flatForward.y = 0.0f;
                flatForward = glm::length(flatForward) > 1.0e-4f
                                  ? glm::normalize(flatForward)
                                  : glm::vec3(0.0f, 0.0f, -1.0f);
                glm::vec3 place = cameraPosition + flatForward * 5.0f;
                glm::vec3 placeGround = place;
                if (probeGround(world, glm::vec2(place.x, place.z), probeTop, probeDistance,
                                placeGround))
                    place = placeGround + glm::vec3(0.0f, 0.9f, 0.0f);
                else
                    place = glm::vec3(place.x, cameraPosition.y, place.z);
                carStart = place;
                carStartOrientation = glm::angleAxis(std::atan2(flatForward.x, flatForward.z),
                                                     glm::vec3(0.0f, 1.0f, 0.0f));
                resetCarAt(carStart, carStartOrientation);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Larga o carro 5 m a frente da camara, no chao, virado\n"
                                  "para onde estas a olhar.");
        }
        else
        {
            ImGui::TextDisabled("WASD conduz o carro raycast.");
            ImGui::Checkbox("follow camera", &followCamera);
            ImGui::SliderFloat("engine force", &engineForce, 500.0f, 8000.0f);
            ImGui::SetItemTooltip("Forca aplicada a cada roda quando acelera.");
            ImGui::SliderFloat("brake force", &brakeForce, 500.0f, 8000.0f);
            ImGui::SetItemTooltip("Impulso maximo do travao por roda.");
            ImGui::SliderFloat("max steering", &maxSteering, 0.05f, 0.6f);
            ImGui::SetItemTooltip("Angulo maximo de viragem das rodas da frente (rad).");
            ImGui::SliderFloat("suspension stiffness", &suspensionStiffness, 1.0f, 50.0f);
            ImGui::SliderFloat("suspension damping", &suspensionDamping, 0.0f, 2.0f);
            ImGui::SliderFloat("suspension compression", &suspensionCompression, 0.0f, 2.0f);
            ImGui::SliderFloat("friction slip", &frictionSlip, 1.0f, 20.0f);
            ImGui::SetItemTooltip("Limite de aderencia; mais alto agarra melhor ao chao.");
            ImGui::SliderFloat("roll influence", &rollInfluence, 0.0f, 1.0f);
            ImGui::Text("speed: %.1f km/h", static_cast<double>(vehicle.currentSpeedKmHour()));
            ImGui::Separator();
            ImGui::Text("input: W=%d S=%d A=%d D=%d  throttle %.1f",
                        Input::isKeyDown(KEY_W) ? 1 : 0, Input::isKeyDown(KEY_S) ? 1 : 0,
                        Input::isKeyDown(KEY_A) ? 1 : 0, Input::isKeyDown(KEY_D) ? 1 : 0,
                        static_cast<double>(throttle));
            const glm::vec3 chassisPosition = chassisBody.position();
            ImGui::Text("chassis: %.1f %.1f %.1f  vel %.2f m/s  %s",
                        static_cast<double>(chassisPosition.x),
                        static_cast<double>(chassisPosition.y),
                        static_cast<double>(chassisPosition.z),
                        static_cast<double>(glm::length(chassisBody.velocity())),
                        chassisBody.awake() ? "acordado" : "ADORMECIDO");
            for (u32 i = 0; i < vehicle.wheelCount(); ++i)
            {
                const RaycastVehicle::Wheel& wheel = vehicle.wheel(i);
                ImGui::Text("roda %u: %s  susp %.2f  forca %.0f  motor %.0f", i,
                            wheel.inContact ? "chao" : "NO AR",
                            static_cast<double>(wheel.suspensionLength),
                            static_cast<double>(wheel.suspensionForce),
                            static_cast<double>(wheel.engineForce));
            }
            for (u32 i = 0; i < vehicle.wheelCount(); ++i)
            {
                const RaycastVehicle::Wheel& wheel = vehicle.wheel(i);
                DebugDraw().line(wheel.hardPointWorld,
                                 wheel.hardPointWorld +
                                     wheel.directionWorld * (wheel.restLength + wheel.radius),
                                 wheel.inContact ? Color::Green : Color::Red);
            }
        }
        ImGui::Separator();
        {
            const glm::vec3 cameraPosition = cameraObject->globalPosition();
            ImGui::Text("camara: %.1f  %.1f  %.1f", static_cast<double>(cameraPosition.x),
                        static_cast<double>(cameraPosition.y),
                        static_cast<double>(cameraPosition.z));
            if (ImGui::Button("Reset car"))
                resetCarAt(carStart, carStartOrientation);
        }

        ImGui::Text("corpos %zu   contactos %zu", world.bodyCount(), world.contactCount());
        u32 asleep = 0;
        for (const Instance& instance : instances)
            if (!instance.body->awake())
                ++asleep;
        ImGui::Text("adormecidos %u de %zu", asleep, instances.size());

        if (ImGui::Button("spawn 10 crates"))
        {
            const glm::vec3 origin = cameraObject->globalPosition() +
                                     cameraObject->forward() * 4.0f + glm::vec3(0.0f, 1.0f, 0.0f);
            for (u32 i = 0; i < 10; ++i)
            {
                const glm::vec3 offset(static_cast<f32>((i % 5)) * 0.6f - 1.2f,
                                       static_cast<f32>(i / 5) * 0.6f, 0.0f);
                const u32 pick = i % 4;
                if (pick == 0)
                    spawnBody(boxShapeSmall, boxMeshSmall, origin + offset, 0.6f, true);
                else if (pick == 1)
                    spawnBody(boxShapeMedium, boxMeshMedium, origin + offset, 1.0f, true);
                else if (pick == 2)
                    spawnBody(boxShapeLarge, boxMeshLarge, origin + offset, 1.6f, true);
                else
                    spawnBody(sphereShape, sphereMesh, origin + offset, 0.8f, true);
            }
            paused = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("reset objectos"))
        {
            for (usize index : resettableIndices)
            {
                Instance& instance = instances[index];
                instance.body->setPosition(instance.restPosition);
                instance.body->setOrientation(instance.restOrientation);
                instance.body->setVelocity(glm::vec3(0.0f));
                instance.body->setAngularVelocity(glm::vec3(0.0f));
                instance.body->setAwake(true);
            }
        }
        ImGui::SetItemTooltip("Repoe apenas os objectos espalhados no arranque; crates atiradas\n"
                              "e a pilha do crash test ficam onde estao.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

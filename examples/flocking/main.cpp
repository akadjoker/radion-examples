// FlockingDemo - a school of fish driven by the Radion::AI library.
//
// The fish come from two places, both exercising a different asset path:
//   * three "species" are the DirectX .x models from the original flocking
//     demo (docs/ai/FlockingDemo/Data/Models), copied into assets/models/
//     flocking and converted with tools/exporter to static .rstm (+ .mat) -
//     this is what tests the exporter's output.
//   * one group uses the animated steelhead that the Fresnel demo already
//     swims (assets/models/fish: fish.rmesh + fish.rskel + fish_swim.ranim),
//     so you can see a school that actually swims, not just steers.
//
// The AI world is pure Radion::AI (runtime/ai): a World owns Groups which own
// Entities, each with the classic flocking behaviors (separation, alignment,
// cohesion) plus a StayWithinSphere to keep the school in the arena. Every
// frame the AI world steps and we copy each entity's position/orientation onto
// its GameObject. The fish are dynamic render objects, so the dynamic BVH
// dynamic-culling toggle in the panel culls them by frustum (the animated ones
// stay on the linear fallback because they are skinned).

#include "PCH.h"

#include "AI.h"
#include "Animation.h"
#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "Log.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "common.h"

#include <glm/gtc/quaternion.hpp>
#include <random>
#include <string>
#include <vector>

using namespace Radion;

namespace
{

const char* kSettingsFile = RADION_ASSET_DIR "/flocking.settings";
constexpr f32 kArenaRadius = 40.0f;
constexpr f32 kTargetFishLength = 2.0f; // each fish scaled so its longest axis is this
constexpr u32 kRigidPerSpecies = 25;    // per exported species (Bluegill/Bass/Pike)
constexpr u32 kAnimatedCount = 12;      // the Fresnel steelhead, animated
// How fast a fish banks toward its velocity. The steering can flip direction
// abruptly (separation/cohesion fight), so we slerp instead of snapping - this
// is what keeps the school from looking "crazy".
constexpr f32 kTurnRate = 10.0f;
// The "player" is a predator fish (type bit 2) that lives at the camera. The
// school senses it as an enemy and flees (AvoidanceBehavior) - the original
// demo's camera IS the player fish.
constexpr AI::EntityType kPlayerType = 2;

// Shortest-arc rotation carrying unit `from` onto unit `to` - faces a fish
// along its direction of travel (same helper the Fresnel demo uses).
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

f32 frand(std::mt19937& rng)
{
    return std::uniform_real_distribution<f32>(0.0f, 1.0f)(rng);
}

// One fish in the render world, paired with the AI entity that steers it.
struct Fish
{
    AI::Entity* entity = nullptr;
    GameObject* object = nullptr;
    f32 baseScale = 1.0f; // so a global scale slider can be applied per fish
    // The fish's nose axis in model space. rotationBetween(modelNose, v) faces
    // it along its velocity; the nose differs per species (+Z for the DirectX
    // .x exports, -X for the Fresnel steelhead).
    glm::vec3 modelNose = glm::vec3(0.0f, 0.0f, 1.0f);
    glm::quat smoothed = glm::quat(1.0f, 0.0f, 0.0f, 0.0f); // slerped toward target
};

// A flock's shared behaviors, owned by the demo (entities hold non-owning
// pointers, so the instances must outlive the World).
struct SpeciesBehaviors
{
    AI::SeparationBehavior separation;
    AI::CohesionBehavior cohesion;
    AI::AlignmentBehavior alignment;
    AI::CruisingBehavior cruising;
    AI::AvoidanceBehavior avoidance;
    AI::StayWithinSphereBehavior stayInSphere;

    SpeciesBehaviors(f32 separationDist, f32 cohesionTurn, f32 alignmentTurn,
                     const glm::vec3& center, f32 radius)
        : separation(separationDist, 0.2f, 1.0f), cohesion(cohesionTurn), alignment(alignmentTurn),
          cruising(0.45f, 0.2f, 1.0f, 1.0f, 0.5f, 0.2f), avoidance(6.0f, 4.0f),
          stayInSphere(center, radius)
    {
    }
};

// Loads name.rstm + name.mat and uploads it (invalid handle on failure).
MeshHandle loadMesh(AssetManager& assets, MaterialManager& materials, const std::string& name)
{
    MeshData data;
    if (!assets.importMesh(name + ".rstm", data))
        return MeshHandle();
    materials.load(name + ".mat", data.materials);
    assets.computeBounds(data);
    assets.computeSubMeshBounds(data);
    return assets.createMesh(data);
}

// Wireframe sphere (three rings) so the arena's bounds are visible.
void drawSphereWireframe(DebugDraw3D& debug, const glm::vec3& center, f32 radius, Color color)
{
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 40;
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
    config.title = "Radion Flocking";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/fish"); // the animated steelhead
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kArenaRadius * 0.6f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(
        glm::vec3(kArenaRadius * 1.4f, kArenaRadius * 0.9f, kArenaRadius * 1.4f));
    cameraObject->lookAt(glm::vec3(0.0f, 0.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kArenaRadius * 25.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kArenaRadius);

    // A large dark "sea floor" so the school has a reference plane.
    {
        const MeshHandle floor =
            assets.createPlane(kArenaRadius * 6.0f, kArenaRadius * 6.0f, 8, 8, 60.0f);
        Material material;
        material.flags |= MaterialLit | MaterialReceiveShadow;
        material.params.baseColor = glm::vec4(0.05f, 0.07f, 0.09f, 1.0f);
        material.params.surface.x = 0.9f;
        material.paramsDirty = true;
        GameObject* object = scene.createGameObject("Sea floor");
        MeshRenderer* renderer = object->addComponent<MeshRenderer>(floor);
        renderer->setMaterialOverride(0, material);
        object->setPosition(glm::vec3(0.0f, -kArenaRadius * 0.8f, 0.0f));
        object->setStatic(true);
    }
    scene.rebuildStaticIndex();

    // ---- meshes: the three exported .x fish (rigid) + the animated steelhead.
    const MeshHandle bluegill = loadMesh(assets, materials, "models/flocking/bluegill");
    const MeshHandle blackbass = loadMesh(assets, materials, "models/flocking/Blackbass");
    const MeshHandle northernpike = loadMesh(assets, materials, "models/flocking/northernpike");
    if (!bluegill.valid() || !blackbass.valid() || !northernpike.valid())
    {
        Log::error("FlockingDemo: exported fish meshes failed to load");
        return 1;
    }

    MeshData fishData;
    if (!assets.importMesh("fish.rmesh", fishData))
        return 1;
    materials.load("fish.material", fishData.materials);
    assets.computeBounds(fishData);
    assets.computeSubMeshBounds(fishData);
    const MeshHandle steelhead = assets.createMesh(fishData);
    if (!steelhead.valid())
        return 1;
    Skeleton fishSkeleton;
    if (!RadionSkeletonIO::loadSkeleton("fish.rskel", fishSkeleton))
        return 1;
    AnimationClip swimClip;
    if (!RadionSkeletonIO::loadAnimation("fish_swim.ranim", fishSkeleton, swimClip))
        return 1;
    std::vector<AnimationClip> fishClips{std::move(swimClip)};
    const AnimationSetHandle fishAnimations = Animations().create(fishSkeleton, fishClips);
    if (!fishAnimations.valid())
        return 1;

    // ---- the AI world: one group per species, everyone is friends so the
    // whole arena forms a single mixed school.
    AI::World world;
    std::vector<Fish> fishes;
    std::vector<SpeciesBehaviors*> behaviorSets;
    std::mt19937 rng(20260816u);

    auto makeFlock = [&](AI::EntityType type, MeshHandle mesh, bool animated, const char* label,
                         const glm::vec3& modelNose, u32 count)
    {
        SpeciesBehaviors* behaviors =
            new SpeciesBehaviors(3.0f, 2.5f, 1.5f, glm::vec3(0.0f), kArenaRadius * 0.85f);
        behaviorSets.push_back(behaviors);

        // The exported .x fish come in their own units (and the steelhead in
        // its own), so each species is scaled to the target body length from
        // the imported bounds instead of a hand-tuned constant.
        const Mesh* meshData = assets.getMesh(mesh);
        const glm::vec3 extents = meshData ? meshData->bounds.extents() : glm::vec3(1.0f);
        const f32 baseScale = kTargetFishLength /
                              glm::max(glm::max(extents.x, extents.y), glm::max(extents.z, 0.001f));

        // Map the fish's model-space nose axis onto the AI lib's forward (+Z)
        // so entity->orientation() aligns the GameObject nose-first. Dominant
        // axis is logged so a wrong convention is easy to spot.
        Log::info("FlockingDemo: '%s' extents %.2f x %.2f x %.2f (nose %.0f %.0f %.0f)", label,
                  extents.x, extents.y, extents.z, modelNose.x, modelNose.y, modelNose.z);

        AI::Group* group = new AI::Group(world);
        world.add(*group);

        AI::Entity::Settings settings;
        settings.type = type;
        settings.senseRange = 14.0f;
        settings.maxVelocityChange = 1.2f;
        settings.maxSpeed = 5.0f;
        settings.desiredSpeed = 2.0f;
        settings.radius = 1.2f;
        settings.moveXScalar = settings.moveZScalar = 1.0f;
        settings.moveYScalar = 0.3f; // fish-like: mostly horizontal (as the original)

        for (u32 i = 0; i < count; ++i)
        {
            AI::Entity* entity = new AI::Entity(world, settings);
            entity->setFriendMask(~kPlayerType); // friends except the player
            entity->addBehavior(behaviors->separation);
            entity->addBehavior(behaviors->cohesion);
            entity->addBehavior(behaviors->alignment);
            entity->addBehavior(behaviors->cruising);
            entity->addBehavior(behaviors->avoidance);
            entity->addBehavior(behaviors->stayInSphere);
            // Random start inside the arena (cube-root so it fills the volume).
            const f32 ang1 = frand(rng) * 6.2831853f;
            const f32 ang2 = frand(rng) * 6.2831853f;
            const f32 rad = kArenaRadius * 0.5f * std::cbrt(frand(rng));
            entity->setPosition(glm::vec3(std::cos(ang1) * std::cos(ang2) * rad,
                                          std::sin(ang2) * rad,
                                          std::sin(ang1) * std::cos(ang2) * rad));
            group->add(*entity);

            GameObject* object = scene.createGameObject(std::string(label) + std::to_string(i));
            object->setScale(glm::vec3(baseScale));
            object->addComponent<MeshRenderer>(mesh);
            if (animated)
            {
                Animator* animator = object->addComponent<Animator>();
                animator->bind(fishAnimations);
                animator->play("swim", PlayMode::Loop, 0.0f);
                animator->layer(0).setSpeed(1.5f);
            }
            fishes.push_back({entity, object, baseScale, modelNose,
                              rotationBetween(modelNose, glm::vec3(0.0f, 0.0f, 1.0f))});
        }
    };

    // Nose axis in model space. The exported DirectX .x species point +Z (the
    // original demo orients fish with yaw = atan2f(vx, vz), i.e. nose = +Z);
    // the Fresnel steelhead points -X (verified in the fresnel demo).
    makeFlock(1, bluegill, false, "Bluegill ", glm::vec3(0.0f, 0.0f, 1.0f), kRigidPerSpecies);
    makeFlock(2, blackbass, false, "Blackbass ", glm::vec3(0.0f, 0.0f, 1.0f), kRigidPerSpecies);
    makeFlock(3, northernpike, false, "NorthernPike ", glm::vec3(0.0f, 0.0f, 1.0f),
              kRigidPerSpecies);
    makeFlock(4, steelhead, true, "Steelhead ", glm::vec3(-1.0f, 0.0f, 0.0f), kAnimatedCount);

    // ---- the player: a predator that lives at the camera. The school senses
    // it as an enemy and scatters when it gets close. Its own group (a fish
    // only flees enemies in the world, friends are same-group members only).
    AI::Group* playerGroup = new AI::Group(world);
    world.add(*playerGroup);
    AI::Entity::Settings playerSettings;
    playerSettings.type = kPlayerType;
    playerSettings.senseRange = kArenaRadius;
    AI::Entity* playerEntity = new AI::Entity(world, playerSettings);
    playerGroup->add(*playerEntity);

    // Visible predator: the northernpike - the original demo's player model -
    // shown a little ahead of the camera so the player can see what they are.
    const Mesh* pikeMesh = assets.getMesh(northernpike);
    const glm::vec3 pikeExtents = pikeMesh ? pikeMesh->bounds.extents() : glm::vec3(1.0f);
    const f32 playerScale =
        kTargetFishLength * 1.6f /
        glm::max(glm::max(pikeExtents.x, pikeExtents.y), glm::max(pikeExtents.z, 0.001f));
    GameObject* playerObject = scene.createGameObject("Player Pike");
    playerObject->setScale(glm::vec3(playerScale));
    playerObject->addComponent<MeshRenderer>(northernpike);

    bool showLightGizmos = false;
    bool cullingEnabled = true;
    bool showArena = true;
    bool showDynamicOctree = false;
    bool dynamicLeavesOnly = false;
    bool dynamicCulling = false;
    f32 fishScale = 1.0f;   // global multiplier over each species' auto scale
    f32 simSpeed = 0.5f;    // AI world time scale (the steering is tuned for a
                            // small delta, so the school reads better slowed down)
    f32 avoidRadius = 6.0f; // how close the player gets before the school flees
    bool showPlayer = true; // draw the predator pike ahead of the camera

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isKeyPressed(KEY_G))
            showLightGizmos = !showLightGizmos;
        if (Input::isKeyPressed(KEY_A))
            showArena = !showArena;

        // ---- drive the AI world, then copy every entity onto its GameObject.
        world.iterate(deltaTime * simSpeed);
        for (Fish& fish : fishes)
        {
            fish.object->setScale(glm::vec3(fish.baseScale * fishScale));
            fish.object->setPosition(fish.entity->position());

            // Face the fish along its velocity by rotating its model-space
            // nose onto the velocity direction (same helper the fresnel demo
            // uses, proven to look right). Slerp toward the target - taking the
            // shortest arc (quats are double-cover: a sign flip would make
            // slerp spin the long way) - so jittery steering reads as smooth
            // banking instead of "crazy spinning".
            const glm::vec3 v = fish.entity->velocity();
            if (glm::dot(v, v) > 1e-8f)
            {
                const glm::quat target = rotationBetween(fish.modelNose, glm::normalize(v));
                glm::quat shortArc = target;
                if (glm::dot(fish.smoothed, shortArc) < 0.0f)
                    shortArc = -shortArc;
                const f32 t = 1.0f - std::exp(-kTurnRate * deltaTime);
                fish.smoothed = glm::slerp(fish.smoothed, shortArc, t);
                fish.object->setRotation(fish.smoothed);
            }
        }

        // ---- the player pike lives at the camera; the school flees from it.
        for (SpeciesBehaviors* behaviors : behaviorSets)
            behaviors->avoidance.setAvoidanceDistance(avoidRadius);
        const glm::vec3 camPos = cameraObject->position();
        const glm::vec3 camFwd = cameraObject->forward();
        playerEntity->setPosition(camPos);
        if (showPlayer)
        {
            playerObject->setScale(glm::vec3(playerScale));
            // Marker ahead of the camera (nose +Z, the DirectX pike) pointing
            // where the camera looks (engine forward is -Z).
            playerObject->setPosition(camPos + camFwd * (kTargetFishLength * 2.5f));
            playerObject->setRotation(rotationBetween(glm::vec3(0.0f, 0.0f, 1.0f), camFwd));
        }
        else
        {
            playerObject->setScale(glm::vec3(0.0f));
        }

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        if (showLightGizmos)
            demo::drawLightGizmos(sunObject, sun, kArenaRadius);
        if (showArena)
            drawSphereWireframe(DebugDraw(), glm::vec3(0.0f), kArenaRadius * 0.85f, Color::Green);
        if (showDynamicOctree)
            scene.debugDrawDynamicIndex(dynamicLeavesOnly, true);

        engine.render(scene);

        // ----------------------------------------------------------------- panel
        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(360, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Flocking");
        ImGui::TextWrapped("G light gizmos, A arena wireframe.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Flock", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("%zu fish total", fishes.size());
            ImGui::Text("  3 species (exported .rstm) + 1 animated (fresnel fish)");
            ImGui::SliderFloat("fish scale", &fishScale, 0.2f, 3.0f);
            ImGui::SliderFloat("sim speed", &simSpeed, 0.05f, 2.0f);
            ImGui::Checkbox("draw arena sphere", &showArena);
        }

        if (ImGui::CollapsingHeader("Player (predator)"))
        {
            ImGui::TextWrapped("Camera is the player: a northernpike marker flies "
                               "ahead of you and the school flees from it.");
            ImGui::Checkbox("draw player pike", &showPlayer);
            ImGui::SliderFloat("avoid radius", &avoidRadius, 2.0f, 20.0f);
        }

        if (ImGui::CollapsingHeader("Dynamic culling (BVH)"))
        {
            if (ImGui::Checkbox("use octree instead of the scan", &dynamicCulling))
                scene.setDynamicCullingEnabled(dynamicCulling);
            const Scene::DynamicIndexStats stats = scene.dynamicIndexStats();
            ImGui::Text("entries %u  nodes %u  depth %u", stats.entryCount, stats.nodeCount,
                        stats.depth);
            ImGui::Text("last query: %u nodes visited, %u accepted", stats.nodesVisited,
                        stats.entriesAccepted);
            ImGui::Checkbox("draw octree", &showDynamicOctree);
            ImGui::Checkbox("leaves only", &dynamicLeavesOnly);
        }

        ImGui::End();

        if (Lighting* lighting = engine.lighting())
            demo::drawLightsPanel(engine, *lighting, kSettingsFile, scene, *cameraObject,
                                  kArenaRadius);
        demo::drawCsmPanel(engine, kSettingsFile, kArenaRadius, cullingEnabled, showLightGizmos,
                           sun);

        engine.flip();
    }

    // The shared behavior sets are owned here - entities hold non-owning
    // pointers, so this must come after the last use of them. The world's
    // groups still own the entities and destroy them when `world` goes out of
    // scope at the end of main; entity destruction never dereferences the
    // behaviors again, so freeing them first is safe.
    for (SpeciesBehaviors* behaviors : behaviorSets)
        delete behaviors;
    behaviorSets.clear();

    engine.shutdown();
    return 0;
}

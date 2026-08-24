// Stress harness for the Scene's dynamic index - a BVH that is refitted every
// frame and rebuilt in the background. Object count and moving percentage are
// independent so idle scalability (0-1% dirty) can be measured separately from
// the 100%-moving worst case, which is what the octree this replaced was
// measured against.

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
#include "common.h"

#include <cmath>
#include <cstdlib>

using namespace Radion;

namespace
{

const char* kSettingsFile = RADION_ASSET_DIR "/octree.settings";
constexpr f32 kSceneRadius = 40.0f;
constexpr u32 kInitialProps = 1000;

 
u32 gSeed = 0x9E3779B9u;

bool gKillProps = false;
f32 gPropHeight = kSceneRadius;

f32 frand()
{
    gSeed ^= gSeed << 13;
    gSeed ^= gSeed >> 17;
    gSeed ^= gSeed << 5;
    return (gSeed & 0xFFFFFFu) / 16777216.0f;
}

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

GameObject* addPrimitive(Scene& scene, const char* name, MeshHandle mesh, const glm::vec3& position,
                         const Material& material)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, material);
    object->setPosition(position);
    return object;
}
 
class PropMover final : public Component
{
public:
    static constexpr ComponentType Type = ComponentType::Script;

    void setup(const glm::vec3& base, f32 orbitRadius, f32 speed, f32 phase, f32 bob, bool moving)
    {
        mBase = base;
        mOrbitRadius = orbitRadius;
        mSpeed = speed;
        mPhase = phase;
        mBob = bob;
        mMoving = moving;
    }

private:
   
    friend class Radion::GameObject;

    PropMover() : Component(ComponentType::Script, ComponentEventUpdate)
    {
    }
    void onUpdate(f32 deltaTime) override
    {
        GameObject* owner = this->owner();
        if (!owner)
            return;
        if (gKillProps)
        {
            owner->dispose();
            return;
        }
        if (!mMoving)
            return;
        mTime += deltaTime;
        const f32 t = mTime * mSpeed + mPhase;
        owner->setPosition(mBase + glm::vec3(std::cos(t) * mOrbitRadius,
                                             std::sin(t * 1.3f) * mBob,
                                             std::sin(t) * mOrbitRadius));
    }

    glm::vec3 mBase = glm::vec3(0.0f);
    f32 mOrbitRadius = 0.0f;
    f32 mSpeed = 1.0f;
    f32 mPhase = 0.0f;
    f32 mBob = 0.0f;
    f32 mTime = 0.0f;
    bool mMoving = false;
};

// Spawns one prop as a scene GameObject tagged "prop" - the tag is what lets
// the panel and the add/remove actions find the crowd without any parallel
// bookkeeping of our own.
GameObject* spawnProp(Scene& scene, MeshHandle boxMesh, MeshHandle sphereMesh, bool moving)
{
    const bool sphere = frand() < 0.4f;
    const f32 r = kSceneRadius * 0.45f;
    const f32 angle = frand() * 6.2831853f;
    const glm::vec3 base(std::cos(angle) * r * std::sqrt(frand()),
                         gPropHeight * (0.05f + 0.9f * frand()),
                         std::sin(angle) * r * std::sqrt(frand()));

    GameObject* object = scene.createGameObject(sphere ? "Sphere" : "Cube");
    object->setTag("prop");
    // Keep the generated mesh's shared material: per-object overrides would
    // turn this into a material/draw-call benchmark and hide the octree cost.
    object->addComponent<MeshRenderer>(sphere ? sphereMesh : boxMesh);
    object->addComponent<PropMover>()->setup(base, 0.5f + frand() * 2.5f, 0.3f + frand() * 0.9f,
                                             frand() * 6.2831853f, 0.3f + frand() * 1.2f, moving);
    object->setPosition(base);
    return object;
}
 
void spawnProps(Scene& scene, MeshHandle boxMesh, MeshHandle sphereMesh, int count,
                int movingPercent)
{
    for (int i = 0; i < count; ++i)
        spawnProp(scene, boxMesh, sphereMesh, i < count * movingPercent / 100);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion dynamic BVH";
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
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.5f, kSceneRadius * 1.3f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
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
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.6f));
    const MeshHandle sphereMesh = assets.createSphere(1.0f);
    if (!groundMesh.valid() || !boxMesh.valid() || !sphereMesh.valid())
    {
        Log::error("OctreeDemo: primitives failed to upload");
        return 1;
    }

    assets.getMesh(boxMesh)->materials[0] = makeLit(glm::vec3(0.85f, 0.42f, 0.24f), 0.55f);
    assets.getMesh(sphereMesh)->materials[0] = makeLit(glm::vec3(0.30f, 0.58f, 0.85f), 0.25f);

    addPrimitive(scene, "Ground", groundMesh, glm::vec3(0.0f),
                 makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f))
        ->setStatic(true);
    scene.rebuildStaticIndex();

    // The crowd of dynamic props. Only movingPercent receive a PropMover, so
    // the octree update scope measures the dirty set rather than the total.
    int stressCount = static_cast<int>(kInitialProps);
    int movingPercent = 1;
    int spawnBatch = 100;
    int pendingSpawn = 0;
    bool pickWithOctree = true;
    u32 pickNodesVisited = 0;
    int leafCapacity = static_cast<int>(scene.dynamicIndex().leafCapacity());
    spawnProps(scene, boxMesh, sphereMesh, stressCount, movingPercent);

    bool cullingEnabled = true;
    bool showLightGizmos = true;
    bool showDynamicOctree = false;
    bool dynamicLeavesOnly = false;
    bool dynamicCulling = true;
    scene.setDynamicCullingEnabled(true);

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

  
        if (Input::isKeyPressed(KEY_Q))
            spawnProps(scene, boxMesh, sphereMesh, spawnBatch, movingPercent);

        if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const FloatRect viewport{0.0f, 0.0f,
                                     static_cast<f32>(engine.getWindow().getWidth()),
                                     static_cast<f32>(engine.getWindow().getHeight())};
            const Ray ray = camera->rayFromMouse(static_cast<f32>(Input::getMouseX()),
                                                 static_cast<f32>(Input::getMouseY()), viewport);
            GameObject* hit = nullptr;
            if (pickWithOctree)
            {
                hit = scene.pickDynamicObject(ray);
                pickNodesVisited = scene.dynamicIndex().lastQueryStats().nodesVisited;
            }
            else
            {
                hit = scene.pickObject(ray);
                pickNodesVisited = 0;
            }
            if (hit && hit->tag() == "prop")
                hit->dispose();
        }

        if (Input::isKeyPressed(KEY_C))
            gKillProps = true;
        if (Input::isKeyPressed(KEY_R))
        {
            gKillProps = true;
            pendingSpawn = stressCount;
        }
        if (Input::isKeyPressed(KEY_G))
            showLightGizmos = !showLightGizmos;

        scene.update(deltaTime);
   
        gKillProps = false;
        if (pendingSpawn > 0)
        {
            spawnProps(scene, boxMesh, sphereMesh, pendingSpawn, movingPercent);
            pendingSpawn = 0;
        }
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        if (showLightGizmos)
            demo::drawLightGizmos(sunObject, sun, kSceneRadius);
        if (showDynamicOctree)
            scene.debugDrawDynamicIndex(dynamicLeavesOnly, true);

        engine.render(scene);

        // ----------------------------------------------------------------- panel
        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(360, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Dynamic BVH");
        ImGui::TextWrapped("Left click kills a prop. Q spawn batch, C kill all, R respawn, "
                           "G light gizmos.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("GameObjects", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("%zu dynamic GameObjects (tagged \"prop\")", scene.countByTag("prop"));
            ImGui::SliderInt("Batch", &spawnBatch, 1, 5000);
            if (ImGui::SmallButton("1"))
                spawnBatch = 1;
            ImGui::SameLine();
            if (ImGui::SmallButton("100"))
                spawnBatch = 100;
            ImGui::SameLine();
            if (ImGui::SmallButton("1000"))
                spawnBatch = 1000;
            ImGui::SameLine();
            if (ImGui::SmallButton("5000"))
                spawnBatch = 5000;

            if (ImGui::Button("+ batch"))
                spawnProps(scene, boxMesh, sphereMesh, spawnBatch, movingPercent);
            ImGui::SameLine();
            if (ImGui::Button("Kill all"))
                gKillProps = true;
            ImGui::SliderInt("Stress objects", &stressCount, 100, 20000);
            ImGui::SliderInt("Moving %", &movingPercent, 0, 100);
            ImGui::SliderFloat("Spread Y", &gPropHeight, 0.0f, kSceneRadius * 2.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Altura da nuvem de props. Perto de 0 a cena e um tapete e\n"
                                  "o octree para de subdividir ao primeiro corte: o eixo Y\n"
                                  "fica menor que um prop e _isTwiceSize() recusa descer.\n"
                                  "Muda e carrega em Apply stress setup para ver a depth.");
            if (ImGui::Button("Apply stress setup"))
            {
                gKillProps = true;
                pendingSpawn = stressCount;
            }
        }

        if (ImGui::CollapsingHeader("Dynamic culling (BVH with refit)",
                                    ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (ImGui::Checkbox("use the tree instead of the scan", &dynamicCulling))
                scene.setDynamicCullingEnabled(dynamicCulling);
            const Scene::DynamicIndexStats stats = scene.dynamicIndexStats();
            ImGui::Text("entries %u  nodes %u  depth %u  (%.1f per node)", stats.entryCount,
                        stats.nodeCount, stats.depth,
                        stats.nodeCount ? static_cast<double>(stats.entryCount) / stats.nodeCount
                                        : 0.0);
            ImGui::Text("last query: %u nodes visited, %u accepted", stats.nodesVisited,
                        stats.entriesAccepted);
            ImGui::Text("quality %.1f%s", static_cast<double>(stats.quality),
                        stats.rebuildPending ? "   (rebuilding in the background)" : "");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Total node surface area over the root's. It climbs while the\n"
                                  "tree is only refitted and drops when the rebuild running on\n"
                                  "the job pool is swapped in - which happens every frame it\n"
                                  "manages to finish, so it should hover rather than grow.");

            ImGui::Checkbox("pick through the tree", &pickWithOctree);
            if (pickWithOctree)
                ImGui::Text("last pick: %u nodes visited (%zu objects in the scene)",
                            pickNodesVisited, scene.gameObjectCount());
            else
                ImGui::Text("last pick: linear scan over %zu objects", scene.gameObjectCount());

            if (ImGui::SliderInt("Leaf capacity", &leafCapacity, 1, 64))
                scene.setDynamicLeafCapacity(static_cast<u32>(leafCapacity));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Items a leaf holds before it splits. Low means a deep tree\n"
                                  "with many small nodes to walk; high means fewer nodes but\n"
                                  "more items to test at each one.");
            ImGui::Checkbox("draw the tree", &showDynamicOctree);
            ImGui::Checkbox("leaves only", &dynamicLeavesOnly);
        }

        ImGui::End();

        if (Lighting* lighting = engine.lighting())
            demo::drawLightsPanel(engine, *lighting, kSettingsFile, scene, *cameraObject,
                                  kSceneRadius);
        demo::drawCsmPanel(engine, kSettingsFile, kSceneRadius, cullingEnabled, showLightGizmos,
                           sun);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

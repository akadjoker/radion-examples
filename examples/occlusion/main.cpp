#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Shadows.h"

#include <cmath>
#include <imgui.h>
#include <vector>

using namespace Radion;

namespace
{

constexpr f32 kSceneRadius = 20.0f;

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

GameObject* addPrimitive(Scene& scene, const char* name, MeshHandle mesh,
                         const glm::vec3& position, const Material& material)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, material);
    object->setPosition(position);
    object->setStatic(true);
    return object;
}

} // namespace

 
int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Occlusion Test";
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
    controller->setMoveSpeed(kSceneRadius * 0.5f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 3.0f, 14.0f));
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
        assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 8, 8, 8.0f);
    // Wide and tall enough to cover the whole crowd behind it - a wall the
    // crowd spills around measures nothing, because most of what is being
    // queried was never hidden in the first place.
    const MeshHandle wallMesh = assets.createBox(glm::vec3(30.0f, 14.0f, 0.5f));
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    if (!groundMesh.valid() || !wallMesh.valid() || !boxMesh.valid())
    {
        Log::error("OcclusionDemo: primitives failed to upload");
        return 1;
    }

    addPrimitive(scene, "Ground", groundMesh, glm::vec3(0.0f),
                 makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f));
    addPrimitive(scene, "Wall", wallMesh, glm::vec3(0.0f, 7.0f, 4.0f),
                 makeLit(glm::vec3(0.85f, 0.42f, 0.24f), 0.55f));

    // Two mirrors behind the wall. A MaterialMirror surface makes the whole
    // scene render a second time from a mirrored camera, so this is the most
    // expensive thing an occlusion verdict can switch off - and the panel
    // below names which surface asked for that pass, so the chain from
    // "hidden" to "pass did not run" can be read rather than assumed.
    {
        Material mirror = makeLit(glm::vec3(0.75f, 0.78f, 0.85f), 0.05f);
        mirror.flags |= MaterialMirror;
        const MeshHandle mirrorMesh = assets.createPlane(6.0f, 6.0f, 1, 1, 1.0f);
        addPrimitive(scene, "Mirror A", mirrorMesh, glm::vec3(-8.0f, 0.05f, 10.0f), mirror);
        addPrimitive(scene, "Mirror B", mirrorMesh, glm::vec3(8.0f, 0.05f, 10.0f), mirror);
    }
    // A crowd of static boxes behind the wall. Static on purpose: occlusion
    // only ever runs over the static index, so a dynamic prop would never be
    // queried at all. The count is what makes the stagger measurable - with a
    // handful of objects the difference between measuring all of them and
    // half of them is lost in the noise.
    int hiddenCount = 4000;
    int spawnedCount = 0;
    std::vector<GameObject*> hidden;
    auto respawn = [&](int count)
    {
        for (GameObject* object : hidden)
            object->dispose();
        hidden.clear();
        scene.update(0.0f);

        const Material material = makeLit(glm::vec3(0.30f, 0.58f, 0.85f), 0.25f);
        // Narrow and deep rather than square: the width has to stay inside
        // the wall's shadow, and depth is free - nothing behind the first row
        // is visible either way.
        constexpr int perRow = 20;
        for (int i = 0; i < count; ++i)
        {
            const int x = i % perRow;
            const int z = i / perRow;
            GameObject* object = addPrimitive(
                scene, "HiddenBox", boxMesh,
                glm::vec3((static_cast<f32>(x) - static_cast<f32>(perRow) * 0.5f) * 1.2f, 0.5f,
                          -2.0f - static_cast<f32>(z) * 1.2f),
                material);
            hidden.push_back(object);
        }
        scene.update(0.0f);
        scene.rebuildStaticIndex();
        spawnedCount = count;
    };
    respawn(hiddenCount);
    scene.setOcclusionQueryEnabled(true);

    bool showBoxes = false;
    int stagger = static_cast<int>(scene.occlusionStagger());
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        if (Input::isKeyPressed(KEY_O))
            scene.setOcclusionQueryEnabled(!scene.occlusionQueryEnabled());
        if (Input::isKeyPressed(KEY_B))
            showBoxes = !showBoxes;

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        if (showBoxes)
            scene.debugDrawOcclusion();

        engine.render(scene);

        ImGui::Begin("Occlusion test");
        ImGui::TextUnformatted("Right mouse: look, WASD: move, O: toggle queries, B: boxes");
        ImGui::Text("occlusion queries: %s", scene.occlusionQueryEnabled() ? "ON" : "OFF");
        ImGui::Text("static hits (in frustum): %zu", scene.lastStaticHitCount());
        ImGui::Text("query candidates: %zu", scene.lastOcclusionCandidateCount());
        ImGui::Text("hidden by occlusion: %zu", scene.lastOcclusionHiddenCount());
        ImGui::Text("queries issued last frame: %u", scene.lastOcclusionQueryCount());
        ImGui::TextWrapped("Expected: boxes behind the wall turn red and 'hidden' goes up "
                           "after a few frames. Strafe sideways and they recover. With "
                           "queries OFF everything stays green and 'hidden' reads 0.");
        ImGui::Separator();

        ImGui::Text("planar reflection pass: %s", engine.reflectionSource());
        ImGui::TextWrapped("Two mirrors sit behind the wall. Walk so the wall covers them and "
                           "this has to fall to 'none' - the mirrors leave the render list, "
                           "nothing asks for the pass, and a whole second render of the scene "
                           "stops happening. Step out and it reads 'mirror' again. With queries "
                           "OFF it stays 'mirror' whatever the wall hides.");
        ImGui::Separator();

        ImGui::SliderInt("hidden boxes", &hiddenCount, 100, 20000);
        if (ImGui::Button("Respawn"))
            respawn(hiddenCount);
        ImGui::SameLine();
        ImGui::Text("(%d spawned)", spawnedCount);
        ImGui::Separator();

        if (ImGui::SliderInt("query stagger (frames)", &stagger, 1, 8))
            scene.setOcclusionStagger(static_cast<u32>(stagger));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Frames the queries are spread over. 1 measures everything every\n"
                              "frame, which is what the reference does. Higher divides the cost\n"
                              "in 'Occlusion draw' and multiplies how long a wrong verdict can\n"
                              "stand: an entry measured every N frames, plus the two the result\n"
                              "takes to come back, can stay hidden for N+2 frames after whatever\n"
                              "covered it moved away.\n\n"
                              "Watch 'Occlusion draw' in the profiler against the pop-in when\n"
                              "you strafe out from behind the wall. If the milliseconds do not\n"
                              "move, the stagger is buying nothing and 1 is the better setting.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

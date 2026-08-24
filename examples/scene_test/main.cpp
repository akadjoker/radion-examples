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
#include "SceneSerializer.h"

#include "common.h"

using namespace Radion;

namespace
{

const char* kSettingsFile = RADION_ASSET_DIR "/scene_test.settings";
const char* kSceneFile = RADION_ASSET_DIR "/scene_test.scene.json";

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
    return object;
}

// Everything Grupo A's SceneSerializer knows how to write: a camera, a
// directional and a point light, three MeshRenderers built through
// AssetManager::createMesh(MeshDesc) (so they carry an identity to save), two
// with a Lit material override. FreeFly and the sky are left out on purpose -
// neither is part of the scene format yet (FreeFly is Grupo B, sky is moving
// from Engine into Scene later), so the loaded copy sets them up by hand
// exactly like this function does, not from the file.
void buildScene(Scene& scene, AssetManager& assets)
{
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.4f, kSceneRadius * 1.2f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    GameObject* pointObject = scene.createGameObject("Point");
    pointObject->setPosition(glm::vec3(-3.0f, 4.0f, 0.0f));
    PointLight* point = pointObject->addComponent<PointLight>();
    point->setColor(glm::vec3(0.3f, 0.6f, 1.0f));
    point->setIntensity(6.0f);
    point->setRange(10.0f);

    const MeshHandle groundMesh = assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f,
                                                      16, 16, 8.0f);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(2.0f));
    const MeshHandle sphereMesh = assets.createSphere(1.2f);

    addPrimitive(scene, "Ground", groundMesh, glm::vec3(0.0f),
                makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f))
        ->setStatic(true);
    addPrimitive(scene, "Box", boxMesh, glm::vec3(-3.0f, 1.0f, 0.0f),
                makeLit(glm::vec3(0.85f, 0.42f, 0.24f), 0.55f));
    addPrimitive(scene, "Sphere", sphereMesh, glm::vec3(3.0f, 1.2f, 0.0f),
                makeLit(glm::vec3(0.30f, 0.58f, 0.85f), 0.25f));
}

void logDiagnostics(const SceneLoadResult& result)
{
    for (const SceneDiagnostic& diagnostic : result.diagnostics)
        Log::info("  [%s] %s: %s",
                 diagnostic.severity == SceneDiagnosticSeverity::Error ? "error" : "warning",
                 diagnostic.jsonPath.c_str(), diagnostic.message.c_str());
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Scene Serializer Test";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    SceneSerializer serializer;

    // Built, saved and thrown away in this block - nothing from it survives
    // past the closing brace, so anything the render loop below shows has to
    // have come back out of kSceneFile, not out of leftover live objects.
    {
        Scene source;
        buildScene(source, assets);
        source.update(0.0f);
        if (!serializer.save(source, kSceneFile))
        {
            Log::error("SceneTest: could not save '%s'", kSceneFile);
            return 1;
        }
        Log::info("SceneTest: saved to '%s'", kSceneFile);
    }

    Scene scene;
    SceneLoadResult result;
    if (!serializer.load(kSceneFile, scene, result))
    {
        Log::error("SceneTest: load failed:");
        logDiagnostics(result);
        return 1;
    }
    Log::info("SceneTest: loaded '%s' (%zu diagnostic(s)):", kSceneFile, result.diagnostics.size());
    logDiagnostics(result);

    GameObject* cameraObject = scene.findGameObject(1); // Camera is always the first object created
    Camera* camera = cameraObject ? cameraObject->getComponent<Camera>() : nullptr;
    if (!camera)
    {
        Log::error("SceneTest: loaded scene has no camera");
        return 1;
    }
    // Not part of the file (see buildScene()'s comment) - added back here so
    // the demo is still flyable, exactly the same call buildScene() would
    // have made.
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 0.5f);
    controller->setLookButton(RIGHT);

    // Sky/sun direction is not part of the scene format yet either (it is
    // Engine's today, moving into Scene later - see
    // docs/PLANO_SERIALIZACAO_CENA.md). Set up the same way buildScene()'s
    // caller would, not read from the file.
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    // Derived, not serialized: has to be rebuilt after any load, same as
    // buildScene()'s caller would after first placing static geometry.
    scene.rebuildStaticIndex();

    DirectionalLight* sun = nullptr;
    GameObject* sunObject = nullptr;
    for (usize i = 0; i < scene.root().childCount(); ++i)
    {
        GameObject* child = scene.root().child(i);
        if (DirectionalLight* found = child->findComponent<DirectionalLight>())
        {
            sun = found;
            sunObject = child;
            break;
        }
    }

    bool showLightGizmos = true;
    bool cullingEnabled = true;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isKeyPressed(KEY_G))
            showLightGizmos = !showLightGizmos;

        scene.update(deltaTime);
        engine.sky().updateSun();
        if (sunObject)
            sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        if (showLightGizmos && sunObject && sun)
            demo::drawLightGizmos(sunObject, sun, kSceneRadius);

        engine.render(scene);

        if (Lighting* lighting = engine.lighting())
            demo::drawLightsPanel(engine, *lighting, kSettingsFile, scene, *cameraObject,
                                  kSceneRadius);
        demo::drawCsmPanel(engine, kSettingsFile, kSceneRadius, cullingEnabled, showLightGizmos, sun);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

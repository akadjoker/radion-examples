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

using namespace Radion;

namespace
{

// Where the "Guardar settings" button in the shared panels writes to. One file
// per demo, next to the assets, so tweaking this one never moves another's.
const char* kSettingsFile = RADION_ASSET_DIR "/template.settings";

// Everything in this scene is placed relative to this, so changing it rescales
// the camera speed, the light presets and the cascade split distances together
// instead of leaving them tuned for a size the scene no longer has.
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

// A primitive mesh carries no material of its own, so the renderer gets an
// override for slot 0 - the same call an imported mesh uses to replace what
// came out of its .mat file.
GameObject* addPrimitive(Scene& scene, const char* name, MeshHandle mesh,
                         const glm::vec3& position, const Material& material)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, material);
    object->setPosition(position);
    return object;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Template";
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
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.4f, kSceneRadius * 1.2f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    // The sun's direction comes from the sky, not from the object's own
    // rotation: the engine's "Sky" panel drives azimuth/elevation every frame,
    // and the light object follows it in the loop below.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    const MeshHandle groundMesh = assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f,
                                                     16, 16, 8.0f);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(2.0f));
    const MeshHandle sphereMesh = assets.createSphere(1.2f);
    if (!groundMesh.valid() || !boxMesh.valid() || !sphereMesh.valid())
    {
        Log::error("TemplateDemo: primitives failed to upload");
        return 1;
    }

    addPrimitive(scene, "Ground", groundMesh, glm::vec3(0.0f),
                 makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f))
        ->setStatic(true);
    addPrimitive(scene, "Box", boxMesh, glm::vec3(-3.0f, 1.0f, 0.0f),
                 makeLit(glm::vec3(0.85f, 0.42f, 0.24f), 0.55f));
    GameObject* sphereObject = addPrimitive(scene, "Sphere", sphereMesh,
                                            glm::vec3(3.0f, 1.2f, 0.0f),
                                            makeLit(glm::vec3(0.30f, 0.58f, 0.85f), 0.25f));

    // Static geometry is indexed once here; anything that moves stays out of
    // it, so this has to happen after the static objects exist and before the
    // first render.
    scene.rebuildStaticIndex();

    bool cullingEnabled = true;
    bool showLightGizmos = true;
    f32 orbit = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isKeyPressed(KEY_G))
            showLightGizmos = !showLightGizmos;

        orbit += deltaTime;
        sphereObject->setPosition(glm::vec3(std::cos(orbit) * 3.0f, 1.2f, std::sin(orbit) * 3.0f));

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        // Before render(), never after: Engine::update() clears the debug draw
        // list at the top of the frame, so anything emitted after the render
        // is silently dropped.
        if (showLightGizmos)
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

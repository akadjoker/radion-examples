#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "SceneSerializer.h"
#include "Skeleton.h"

#include "common.h"

using namespace Radion;

namespace
{

const char* kSceneFile = RADION_ASSET_DIR "/scene_animation_test.scene.json";
constexpr f32 kSceneRadius = 20.0f;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

GameObject* spawnSinbad(Scene& scene, MeshHandle mesh, GameObject* parent, const char* name,
                        const glm::vec3& position, const char* clip)
{
    GameObject* object = scene.createGameObject(name, parent);
    object->setPosition(position);
    object->addComponent<MeshRenderer>(mesh);

    const AnimationSetHandle animationSet =
        Animations().loadFromFiles("sinbad.rskel", {clip});
    if (!animationSet.valid())
    {
        Log::error("SceneAnimationTest: sinbad.rskel/%s failed to load", clip);
        return object;
    }
    Animator* animator = object->addComponent<Animator>();
    animator->bind(animationSet);
    // The clip name .ranim files use inside the skeleton is the filename
    // stem after the "sinbad_" prefix - "sinbad_RunBase.ranim" plays back as
    // "RunBase".
    const std::string file = clip;
    const usize underscore = file.find('_');
    const usize dot = file.find_last_of('.');
    const std::string clipName = file.substr(underscore + 1, dot - underscore - 1);
    animator->play(clipName, PlayMode::Loop, 0.0f);
    return object;
}

// Everything SceneSerializer covers so far in one scene: hierarchy (a parent
// node holding four Sinbads), Camera, all three lights that have a working
// round-trip (Directional/Point/Spot), MeshRenderer with material overrides
// on the ground, and Animator bound through
// AnimationManager::loadFromFiles(). FreeFly is left out - it is not part of
// the format yet, added back by hand after reload exactly like
// examples/scene_test does.
void buildScene(Scene& scene, AssetManager& assets)
{
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.4f, kSceneRadius * 1.1f));
    cameraObject->lookAt(glm::vec3(0.0f, 4.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    GameObject* pointObject = scene.createGameObject("Point");
    pointObject->setPosition(glm::vec3(-6.0f, 5.0f, 0.0f));
    PointLight* point = pointObject->addComponent<PointLight>();
    point->setColor(glm::vec3(0.3f, 0.6f, 1.0f));
    point->setIntensity(8.0f);
    point->setRange(14.0f);

    GameObject* spotObject = scene.createGameObject("Spot");
    spotObject->setPosition(glm::vec3(6.0f, 8.0f, 4.0f));
    spotObject->lookAt(glm::vec3(6.0f, 0.0f, 0.0f));
    SpotLight* spot = spotObject->addComponent<SpotLight>();
    spot->setColor(glm::vec3(1.0f, 0.5f, 0.3f));
    spot->setIntensity(10.0f);
    spot->setRange(20.0f);
    spot->setAngles(15.0f, 25.0f);

    const MeshHandle groundMesh =
        assets.createMesh(MeshDesc::plane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 16, 16, 8.0f));
    GameObject* ground = scene.createGameObject("Ground");
    MeshRenderer* groundRenderer = ground->addComponent<MeshRenderer>(groundMesh);
    groundRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.5f, 0.52f, 0.55f), 0.9f));
    ground->setStatic(true);

    // One of every MeshSource primitive - exercises the whole MeshDesc
    // switch (buildFromDesc() in AssetMesh.cpp) through a single scene
    // round-trip, not just Plane/File.
    struct PrimitiveSpec
    {
        const char* name;
        MeshHandle mesh;
        glm::vec3 color;
    };
    const PrimitiveSpec primitives[] = {
        {"Box", assets.createMesh(MeshDesc::box(glm::vec3(1.6f))), glm::vec3(0.85f, 0.42f, 0.24f)},
        {"Sphere", assets.createMesh(MeshDesc::sphere(1.0f, 16, 24)), glm::vec3(0.30f, 0.58f, 0.85f)},
        {"Cylinder", assets.createMesh(MeshDesc::cylinder(0.7f, 1.8f, 20)),
         glm::vec3(0.55f, 0.80f, 0.35f)},
        {"Cone", assets.createMesh(MeshDesc::cone(0.8f, 1.8f, 20)), glm::vec3(0.85f, 0.75f, 0.25f)},
        {"Capsule", assets.createMesh(MeshDesc::capsule(0.5f, 1.4f, 8, 20)),
         glm::vec3(0.65f, 0.35f, 0.80f)},
        {"Torus", assets.createMesh(MeshDesc::torus(0.9f, 0.3f, 24, 12)),
         glm::vec3(0.90f, 0.55f, 0.70f)},
    };
    for (usize i = 0; i < sizeof(primitives) / sizeof(primitives[0]); ++i)
    {
        const PrimitiveSpec& spec = primitives[i];
        if (!spec.mesh.valid())
        {
            Log::error("SceneAnimationTest: primitive '%s' failed to build", spec.name);
            continue;
        }
        GameObject* object = scene.createGameObject(spec.name);
        object->setPosition(glm::vec3((static_cast<f32>(i) - 2.5f) * 3.0f, 1.2f, 4.0f));
        MeshRenderer* renderer = object->addComponent<MeshRenderer>(spec.mesh);
        renderer->setMaterialOverride(0, makeLit(spec.color, 0.5f));
    }

    // sinbad.rmesh sits next to sinbad.material - MeshDesc::fromFile() now
    // loads a same-named .material file automatically (see AssetMesh.cpp),
    // so Sinbad gets his real skin/textures without a per-object override.
    const MeshHandle sinbadMesh = assets.createMesh(MeshDesc::fromFile("sinbad.rmesh"));
    if (!sinbadMesh.valid())
    {
        Log::error("SceneAnimationTest: sinbad.rmesh failed to load");
        return;
    }

    GameObject* cast = scene.createGameObject("SinbadCast");
    spawnSinbad(scene, sinbadMesh, cast, "Idle", glm::vec3(-6.0f, 0.0f, -4.0f),
               "sinbad_IdleBase.ranim");
    spawnSinbad(scene, sinbadMesh, cast, "Run", glm::vec3(-2.0f, 0.0f, -4.0f),
               "sinbad_RunBase.ranim");
    spawnSinbad(scene, sinbadMesh, cast, "Dance", glm::vec3(2.0f, 0.0f, -4.0f), "sinbad_Dance.ranim");
    spawnSinbad(scene, sinbadMesh, cast, "Slice", glm::vec3(6.0f, 0.0f, -4.0f),
               "sinbad_SliceHorizontal.ranim");
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Scene Serializer - Animation Test";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sinbad");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    SceneSerializer serializer;

    {
        Scene source;
        buildScene(source, assets);
        source.update(0.0f);
        if (!serializer.save(source, kSceneFile))
        {
            Log::error("SceneAnimationTest: could not save '%s'", kSceneFile);
            return 1;
        }
    }

    Scene scene;
    SceneLoadResult result;
    if (!serializer.load(kSceneFile, scene, result))
    {
        Log::error("SceneAnimationTest: load failed:");
        for (const SceneDiagnostic& diagnostic : result.diagnostics)
            Log::error("  [%s] %s: %s",
                      diagnostic.severity == SceneDiagnosticSeverity::Error ? "error" : "warning",
                      diagnostic.jsonPath.c_str(), diagnostic.message.c_str());
        return 1;
    }
    for (const SceneDiagnostic& diagnostic : result.diagnostics)
        Log::info("SceneAnimationTest: [%s] %s: %s",
                 diagnostic.severity == SceneDiagnosticSeverity::Error ? "error" : "warning",
                 diagnostic.jsonPath.c_str(), diagnostic.message.c_str());

    GameObject* cameraObject = scene.findGameObject(1); // Camera is always created first
    Camera* camera = cameraObject ? cameraObject->getComponent<Camera>() : nullptr;
    if (!camera)
    {
        Log::error("SceneAnimationTest: loaded scene has no camera");
        return 1;
    }
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 2.0f);
    controller->setLookButton(RIGHT);

    // Derived, not serialized: rebuilt after every load, same as any other
    // demo does once after placing its static geometry.
    scene.rebuildStaticIndex();

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        scene.update(deltaTime);
        engine.render(scene);
        engine.flip();
    }

    engine.shutdown();
    return 0;
}

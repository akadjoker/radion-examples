#include "PCH.h"

#include "AssetManager.h"
#include "Billboard.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "Text3D.h"

using namespace Radion;

namespace
{

constexpr f32 kGroundHalfSize = 20.0f;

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

// A pole to hang a billboard from, so its facing is visible against
// something that does not itself rotate toward the camera.
GameObject* addPole(Scene& scene, const char* name, const glm::vec3& base, MeshHandle mesh)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, makeLit(glm::vec3(0.5f, 0.52f, 0.55f), 0.8f));
    object->setPosition(base);
    return object;
}

void buildScene(Scene& scene, AssetManager& assets)
{
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, 18.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 3.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 200.0f);
    scene.setActiveCamera(camera);
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(8.0f);
    controller->setLookButton(RIGHT);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sunObject->lookAt(glm::vec3(-0.4f, -1.0f, -0.3f));
    scene.setSunLight(sun);

    const MeshHandle groundMesh =
        assets.createPlane(kGroundHalfSize * 2.0f, kGroundHalfSize * 2.0f, 16, 16, 8.0f);
    GameObject* ground = scene.createGameObject("Ground");
    MeshRenderer* groundRenderer = ground->addComponent<MeshRenderer>(groundMesh);
    groundRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.6f, 0.61f, 0.64f), 0.9f));
    ground->setStatic(true);

    const MeshHandle poleMesh = assets.createBox(glm::vec3(0.6f, 3.0f, 0.6f));
    const TextureHandle glow = assets.loadTexture("aureola.png", ColorSpace::sRGB, false);
    const TextureHandle boom = assets.loadTexture("boom.jpg", ColorSpace::sRGB, false);

    // Free: fully camera-facing, rotates on every axis toward the viewer.
    addPole(scene, "PoleFree", glm::vec3(-9.0f, 1.5f, 0.0f), poleMesh);
    GameObject* billboardFree = scene.createGameObject("BillboardFree");
    billboardFree->setPosition(glm::vec3(-9.0f, 3.4f, 0.0f));
    Billboard* free = billboardFree->addComponent<Billboard>();
    free->setSize(2.0f, 2.0f);
    free->setTexture(glow);
    free->setMode(BillboardMode::Free);

    // Upright: yaw-only, does not tilt as the camera looks up/down.
    addPole(scene, "PoleUpright", glm::vec3(-3.0f, 1.5f, 0.0f), poleMesh);
    GameObject* billboardUpright = scene.createGameObject("BillboardUpright");
    billboardUpright->setPosition(glm::vec3(-3.0f, 3.4f, 0.0f));
    Billboard* upright = billboardUpright->addComponent<Billboard>();
    upright->setSize(2.0f, 2.0f);
    upright->setTexture(glow);
    upright->setMode(BillboardMode::Upright);

    // Fixed: no auto-facing, renders flat in its own world orientation -
    // rotated 45 degrees so it visibly does not track the camera.
    addPole(scene, "PoleFixed", glm::vec3(3.0f, 1.5f, 0.0f), poleMesh);
    GameObject* billboardFixed = scene.createGameObject("BillboardFixed");
    billboardFixed->setPosition(glm::vec3(3.0f, 3.4f, 0.0f));
    billboardFixed->setRotationDegrees(glm::vec3(0.0f, 45.0f, 0.0f));
    Billboard* fixed = billboardFixed->addComponent<Billboard>();
    fixed->setSize(2.0f, 2.0f);
    fixed->setTexture(glow);
    fixed->setMode(BillboardMode::Fixed);

    // Free again, but flip-book animated - a 4x4, 16-frame explosion sheet.
    addPole(scene, "PoleAnimated", glm::vec3(9.0f, 1.5f, 0.0f), poleMesh);
    GameObject* billboardAnimated = scene.createGameObject("BillboardAnimated");
    billboardAnimated->setPosition(glm::vec3(9.0f, 3.4f, 0.0f));
    Billboard* animated = billboardAnimated->addComponent<Billboard>();
    animated->setSize(2.5f, 2.5f);
    animated->setTexture(boom);
    animated->setMode(BillboardMode::Free);
    animated->setAnimatedAtlas(4, 4, 10.0f);

    // A world-space label floating above the scene, upright so it stays
    // readable without tilting, centered on its own position.
    GameObject* label = scene.createGameObject("Label");
    label->setPosition(glm::vec3(0.0f, 6.5f, 0.0f));
    Text3D* text = label->addComponent<Text3D>();
    text->setText("RADION\nBillboard + Text3D");
    text->setCharacterSize(0.5f);
    text->setColor(Color::White);
    text->setMode(BillboardMode::Upright);
    text->setAlignment(TextAlign::Center);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Billboard + Text3D";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    Scene scene;
    buildScene(scene, Assets());
    scene.rebuildStaticIndex();

    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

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

// ============================================================================
// tutorial10.cpp — Decals
//
// O engine tem um sistema de decals (DecalSystem) via engine.decals().
// Aqui: dois decals procedurais (marca de bala + queimadura) que são colados
// com o clique esquerdo em qualquer superfície. O pick lê a profundidade do
// último frame (Scene::pickSurface) e o decal é projetado nesse ponto.
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Decals.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "Scene.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "/media/projectos/projects/cpp/Radion/assets"
#endif

using namespace Radion;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 10 - Decals";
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
    controller->setMoveSpeed(10.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, 14.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 300.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 50.0f;

    // Geometria para colar decals.
    const MeshHandle groundMesh = assets.createPlane(40.0f, 40.0f, 10, 10, 4.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.6f, 0.6f, 0.6f), 0.9f));
    ground->setStatic(true);

    const MeshHandle boxMesh = assets.createBox(glm::vec3(2.0f));
    GameObject* box = scene.createGameObject("Box");
    box->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.3f, 0.55f, 0.85f), 0.4f));
    box->setPosition(glm::vec3(2.0f, 1.0f, 0.0f));
    scene.rebuildStaticIndex();

    // --- decal system ------------------------------------------------------------
    DecalSystem* decals = engine.decals();
    if (!decals)
        return 1;
    // Layers procedurais (não há arte de decals nos assets ainda).
    const s32 layerBullet = decals->addProcedural(DecalSystem::Procedural::BulletHole, 1u);
    const s32 layerScorch = decals->addProcedural(DecalSystem::Procedural::ScorchMark, 2u);

    int decalKind = 0; // 0 = bala, 1 = queimadura
    f32 decalSize = 1.2f;
    f32 decalThickness = 1.0f;

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Clique esquerdo: cola um decal na superfície sob o rato.
        if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const s32 layer = decalKind == 0 ? layerBullet : layerScorch;
            const glm::vec2 mouse = Input::getMousePosition();
            glm::vec3 hit;
            glm::vec3 hitNormal;
            if (layer >= 0 &&
                Scene::pickSurface(engine.postProcess().sceneDepth(),
                                   engine.postProcess().sceneWidth(),
                                   engine.postProcess().sceneHeight(), mouse.x, mouse.y,
                                   static_cast<u32>(glm::max(1, engine.getWindow().getWidth())),
                                   static_cast<u32>(glm::max(1, engine.getWindow().getHeight())),
                                   glm::inverse(camera->projectionMatrix()),
                                   glm::inverse(camera->viewMatrix()), hit, hitNormal))
            {
                const f32 spin =
                    static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) * glm::two_pi<f32>();
                decals->placeOnSurface(hit, hitNormal, layer, decalSize, decalThickness, spin);
            }
        }

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 10 - Decals");
        ImGui::TextWrapped(
            "Clique esquerdo cola um decal na superficie (a partir da profundidade).");
        ImGui::Combo("tipo", &decalKind, "Bala\0Queimadura\0");
        ImGui::SliderFloat("tamanho", &decalSize, 0.2f, 4.0f);
        ImGui::SliderFloat("espessura", &decalThickness, 0.2f, 3.0f);
        ImGui::Text("decals: %u  camadas: %u", decals->count(), decals->layerCount());
        if (ImGui::Button("limpar"))
            decals->clear();
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

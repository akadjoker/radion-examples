// ============================================================================
// tutorial8.cpp — Árvores (ProcTree: createTree + presets + random)
//
// O AssetManager gera árvores procedurais. A mesh tem 2 submeshes:
//   0 = tronco (bark), 1 = folhas (cards alpha-tested).
// createTree() devolve uma MeshHandle normal -> usa-se num MeshRenderer com
// material override por submesh (slot 0 e 1).
//
// Há presets (`treePreset(i)`) e um gerador aleatório (`randomTreeParams`).
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "ProcTree.h"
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

// Gera uma árvore e coloca-a num GameObject. Os dois submeshes recebem
// materiais próprios: tronco opaco + folhas alpha-tested (e two-sided, porque
// os cards das folhas são planos e um card a olhar de costas ficaria preto).
GameObject* placeTree(Scene& scene, AssetManager& assets, const TreeParams& params,
                      const glm::vec3& bark, const glm::vec3& leaf, const glm::vec3& position,
                      f32 scale)
{
    const MeshHandle tree = assets.createTree(params);
    if (!tree.valid())
        return nullptr;

    GameObject* object = scene.createGameObject("Tree");
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(tree);
    renderer->setMaterialOverride(0, makeLit(bark, 0.85f)); // submesh 0 = tronco

    Material leafMaterial = makeLit(leaf, 0.6f);
    leafMaterial.flags |= MaterialAlphaTest | MaterialTwoSided;
    leafMaterial.params.surface.z = 0.4f;           // cutoff do alpha test
    renderer->setMaterialOverride(1, leafMaterial); // submesh 1 = folhas

    object->setPosition(position);
    object->setScale(glm::vec3(scale));
    return object;
}

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 8 - Arvores (ProcTree)";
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
    cameraObject->setPosition(glm::vec3(0.0f, 8.0f, 18.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 3.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 45.0f;

    const MeshHandle groundMesh = assets.createPlane(60.0f, 60.0f, 12, 12, 6.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.45f, 0.5f, 0.38f), 0.9f));
    ground->setStatic(true);

    // --- árvores ----------------------------------------------------------------
    // Dois presets (carvalho, salgueiro) + uma aleatória gerada por semente.
    const TreePreset& oak = assets.treePreset(0);
    const TreePreset& willow = assets.treePreset(1);

    placeTree(scene, assets, oak.params, glm::vec3(0.32f, 0.22f, 0.14f),
              glm::vec3(0.20f, 0.42f, 0.16f), glm::vec3(-5.0f, 0.0f, 0.0f), 1.2f);
    placeTree(scene, assets, willow.params, glm::vec3(0.30f, 0.24f, 0.18f),
              glm::vec3(0.28f, 0.48f, 0.22f), glm::vec3(5.0f, 0.0f, 0.0f), 1.2f);

    u32 randomState = 20260816u;
    const TreeParams random = assets.randomTreeParams(randomState);
    placeTree(scene, assets, random, glm::vec3(0.35f, 0.26f, 0.16f), glm::vec3(0.30f, 0.50f, 0.25f),
              glm::vec3(0.0f, 0.0f, 5.0f), 1.0f);

    scene.rebuildStaticIndex();

    f32 spin = 0.0f;
    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 8");
        ImGui::TextWrapped("Arvores procedurais (ProcTree).");
        ImGui::Text("presets disponiveis: %u", assets.treePresetCount());
        ImGui::Text("submesh 0 = tronco, submesh 1 = folhas (alpha test)");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

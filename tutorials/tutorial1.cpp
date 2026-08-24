// ============================================================================
// tutorial1.cpp — Meshes: importar + materiais + texturas
//
// Mostra a diferença entre dois caminhos para ter geometria:
//   * importar uma mesh de ficheiro (.rstm exportado) + o seu material (.mat)
//     com textura (o peixe bluegill, exportado do .x original do flocking);
//   * criar primitivas procedurais (cubo) e dar-lhes um material à mão.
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
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <string>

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

// Carrega "<name>.rstm" + "<name>.mat" e devolve a mesh pronta a usar
// (mesmo padrão do demo flocking). O .mat define os materiais e as texturas
// (aqui, a BluegiT.bmp do peixe) que o createMesh() trata de carregar.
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

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 1 - Meshes e materiais";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();
    Scene scene;

    // Câmara (igual ao tutorial0).
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(10.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 8.0f, 20.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 500.0f);
    scene.setActiveCamera(camera);

    // Sol.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    // Chão.
    const MeshHandle groundMesh = assets.createPlane(80.0f, 80.0f, 16, 16, 8.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.5f, 0.52f, 0.55f), 0.9f));
    ground->setStatic(true);

    // --- 1) Mesh importada + material do ficheiro (com textura). ------------
    const MeshHandle fish = loadMesh(assets, materials, "models/flocking/bluegill");
    if (!fish.valid())
    {
        ImGui::Text("falhou a carregar models/flocking/bluegill");
        return 1;
    }

    // Usa o material que veio no .mat (a textura BluegiT.bmp).
    GameObject* fishA = scene.createGameObject("Bluegill (material importado)");
    fishA->addComponent<MeshRenderer>(fish);
    fishA->setPosition(glm::vec3(-4.0f, 1.0f, 0.0f));
    fishA->setScale(glm::vec3(2.0f));

    // Segunda cópia da MESMA mesh, mas com override: o material do ficheiro é
    // substituído por um material procedimental (tinta vermelha).
    GameObject* fishB = scene.createGameObject("Bluegill (override)");
    fishB->addComponent<MeshRenderer>(fish)->setMaterialOverride(
        0, makeLit(glm::vec3(0.85f, 0.2f, 0.2f), 0.4f));
    fishB->setPosition(glm::vec3(-4.0f, 1.0f, 3.0f));
    fishB->setScale(glm::vec3(2.0f));

    // --- 2) Primitiva procedural com material feito à mão. -------------------
    const MeshHandle boxMesh = assets.createBox(glm::vec3(2.0f));
    GameObject* box = scene.createGameObject("Box procedimental");
    box->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.25f, 0.55f, 0.85f), 0.3f));
    box->setPosition(glm::vec3(3.0f, 1.0f, 0.0f));

    scene.rebuildStaticIndex();

    f32 spin = 0.0f;
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        spin += deltaTime;
        fishA->setRotation(glm::angleAxis(spin, glm::vec3(0.0f, 1.0f, 0.0f)));
        fishB->setRotation(glm::angleAxis(-spin, glm::vec3(0.0f, 1.0f, 0.0f)));
        box->setRotation(glm::angleAxis(spin * 0.5f, glm::vec3(1.0f, 0.0f, 0.0f)));

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 1");
        ImGui::TextWrapped("Peixe da esquerda: material importado do .mat (com textura).");
        ImGui::TextWrapped("Peixe do meio: a MESMA mesh com setMaterialOverride() a tintar.");
        ImGui::TextWrapped("Cubo: primitiva procedural + material manual.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

// ============================================================================
// tutorial2.cpp — GameObjects: transformações e pais/filhos
//
// Cada GameObject tem posição/rotação/escala locais e um transform global
// (composto pelos ancestrais). Quando um objeto é filho de outro, os seus
// transform locais são relativos ao pai — rodar o pai arrasta os filhos.
//
// Este tutorial mostra: setPosition/setRotation/setScale, addChild, e a
// diferença entre local (setPosition) e global (setGlobalPosition).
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
    config.title = "Tutorial 2 - Transforms e pais/filhos";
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
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, 16.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 50.0f;

    const MeshHandle groundMesh = assets.createPlane(60.0f, 60.0f, 12, 12, 6.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.5f, 0.52f, 0.55f), 0.9f));
    ground->setStatic(true);

    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));

    // --- Pai + 3 filhos -------------------------------------------------------
    // O pai fica no centro. Os filhos têm posição LOCAL relativas ao pai.
    GameObject* parent = scene.createGameObject("Parent");
    parent->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.85f, 0.6f, 0.2f), 0.4f));
    parent->setPosition(glm::vec3(0.0f, 1.5f, 0.0f));
    parent->setScale(glm::vec3(1.2f));

    // Filho: braço a +X. setPosition é SEMPRE local ao pai depois de addChild.
    GameObject* armX = scene.createGameObject("Braco +X");
    armX->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.3f, 0.7f, 0.85f), 0.4f));
    armX->setScale(glm::vec3(0.8f));
    parent->addChild(armX);
    armX->setPosition(glm::vec3(2.0f, 0.0f, 0.0f)); // local: 2 unidades à direita do pai

    GameObject* armZ = scene.createGameObject("Braco +Z");
    armZ->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.6f, 0.8f, 0.35f), 0.4f));
    armZ->setScale(glm::vec3(0.8f));
    parent->addChild(armZ);
    armZ->setPosition(glm::vec3(0.0f, 0.0f, 2.0f)); // local: 2 unidades à frente

    // Filho com um neto: o neto herda pai+avô (transform global composto).
    GameObject* grandChild = scene.createGameObject("Neto");
    grandChild->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.9f, 0.4f, 0.8f), 0.4f));
    grandChild->setScale(glm::vec3(0.5f));
    armZ->addChild(grandChild);
    grandChild->setPosition(glm::vec3(0.0f, 1.5f, 0.0f)); // em cima do braço +Z

    scene.rebuildStaticIndex();

    bool globalMode = false; // false: setPosition (local) | true: setGlobalPosition
    f32 parentSpin = 0.0f;
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Rodar o pai arrasta automaticamente os filhos (e o neto).
        parentSpin += deltaTime * 0.8f;
        parent->setRotation(glm::angleAxis(parentSpin, glm::vec3(0.0f, 1.0f, 0.0f)));

        // Demonstra a diferença local vs global: sem globalMode o braço +X
        // gira em volta do pai; com globalMode fixa-se no mundo e o pai roda
        // à volta dele.
        if (globalMode)
            armX->setGlobalPosition(glm::vec3(2.5f, 1.5f, 0.0f));
        else
            armX->setPosition(glm::vec3(2.0f, 0.0f, 0.0f));

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 2");
        ImGui::TextWrapped("Rodar o Parent arrasta os filhos (transform local).");
        ImGui::Checkbox("Braco +X em modo GLOBAL", &globalMode);
        ImGui::Text("global do neto: (%.2f, %.2f, %.2f)", grandChild->globalPosition().x,
                    grandChild->globalPosition().y, grandChild->globalPosition().z);
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

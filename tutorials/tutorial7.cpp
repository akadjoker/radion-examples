// ============================================================================
// tutorial7.cpp — ImGui: o UI imediato do engine
//
// O ImGui é incluído pelo PCH (imgui.h). Este tutorial mostra os widgets mais
// comuns a controlar coisas reais da cena:
//   Text / TextWrapped / Separator / CollapsingHeader
//   SliderFloat / SliderFloat3 / Checkbox / RadioButton / Combo / Button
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
    config.title = "Tutorial 7 - ImGui";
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

    const MeshHandle groundMesh = assets.createPlane(40.0f, 40.0f, 10, 10, 4.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.55f, 0.55f, 0.55f), 0.9f));
    ground->setStatic(true);

    // Três primitivas para trocar/escalar/colorir com o painel.
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    const MeshHandle sphereMesh = assets.createSphere(0.8f);
    const MeshHandle coneMesh = assets.createCone(0.8f, 2.0f, 16);

    GameObject* subject = scene.createGameObject("Subject");
    subject->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.8f, 0.3f, 0.3f), 0.4f));
    subject->setPosition(glm::vec3(0.0f, 1.0f, 0.0f));
    scene.rebuildStaticIndex();

    // --- estado controlado pelo painel ----------------------------------------
    bool spin = true;                  // Checkbox
    f32 spinSpeed = 1.5f;              // SliderFloat
    f32 objectScale = 1.0f;            // SliderFloat
    glm::vec3 color(0.8f, 0.3f, 0.3f); // SliderFloat3
    int shape = 0;                     // Combo: 0 box, 1 esfera, 2 cone
    int mode = 0;                      // RadioButton: 0 orbitar, 1 parado, 2 saltar
    f32 angle = 0.0f;

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Aplica o que o painel pediu.
        if (spin)
            angle += dt * spinSpeed;

        // Modo (RadioButton): 0 orbita à volta da origem, 1 parado, 2 "salta".
        if (mode == 0)
            subject->setPosition(glm::vec3(std::cos(angle) * 3.0f, 1.0f, std::sin(angle) * 3.0f));
        else if (mode == 2)
            subject->setPosition(
                glm::vec3(0.0f, 1.0f + std::abs(std::sin(angle * 2.0f)) * 2.0f, 0.0f));
        else
            subject->setPosition(glm::vec3(0.0f, 1.0f, 0.0f));
        subject->setRotation(glm::angleAxis(angle * 0.5f, glm::vec3(0.0f, 1.0f, 0.0f)));
        subject->setScale(glm::vec3(objectScale));

        // Forma (Combo) + cor (SliderFloat3) aplicados ao material.
        MeshRenderer* renderer = subject->getComponent<MeshRenderer>();
        MeshHandle newMesh = shape == 1 ? sphereMesh : (shape == 2 ? coneMesh : boxMesh);
        if (renderer->mesh() != newMesh)
            renderer->setMesh(newMesh);
        renderer->setMaterialOverride(0, makeLit(color, 0.4f));

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        // --- o painel ------------------------------------------------------------
        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(320, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Tutorial 7 - ImGui");
        ImGui::TextWrapped("Widgets do ImGui a controlar a cena em tempo real.");

        ImGui::Separator();
        if (ImGui::CollapsingHeader("Objeto", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("rodar", &spin);
            ImGui::SliderFloat("velocidade", &spinSpeed, 0.0f, 5.0f);
            ImGui::SliderFloat("escala", &objectScale, 0.2f, 3.0f);
            ImGui::SliderFloat3("cor", &color.x, 0.0f, 1.0f);
            ImGui::Combo("forma", &shape, "Cubo\0Esfera\0Cone\0");
            ImGui::RadioButton("orbitar", &mode, 0);
            ImGui::RadioButton("parado", &mode, 1);
            ImGui::RadioButton("saltar", &mode, 2);
            if (ImGui::Button("reset"))
            {
                spinSpeed = 1.5f;
                objectScale = 1.0f;
                color = glm::vec3(0.8f, 0.3f, 0.3f);
                mode = 0;
            }
        }

        ImGui::Separator();
        ImGui::Text("frame: deltaTime %.4f s", dt);
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

// ============================================================================
// tutorial6.cpp — Luzes: direcional (sol) + ponto + spot, e o céu
//
// Mostra os três tipos de luz:
//   * DirectionalLight (o sol) - a direção vem do céu (engine.sky()).
//   * PointLight - omni, com raio e intensidade.
//   * SpotLight - em cone, com ângulos interno/externo e volumétrica.
// Os sliders do painel mexem no céu (azimute/elevação) e na luz de ponto.
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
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

Material makeLit(const glm::vec3& color, f32 roughness, f32 metallic)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.paramsDirty = true;
    return material;
}

// Esfera wireframe para marcar a posição das luzes locais no debug.
void drawSphereWireframe(DebugDraw3D& debug, const glm::vec3& center, f32 radius, Color color)
{
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 24;
    for (u32 ring = 0; ring < 3; ++ring)
        for (u32 i = 0; i < segments; ++i)
        {
            const f32 a0 = static_cast<f32>(i) / segments * 2.0f * pi;
            const f32 a1 = static_cast<f32>(i + 1) / segments * 2.0f * pi;
            glm::vec3 p0 = center, p1 = center;
            if (ring == 0)
            {
                p0 += glm::vec3(std::cos(a0) * radius, std::sin(a0) * radius, 0.0f);
                p1 += glm::vec3(std::cos(a1) * radius, std::sin(a1) * radius, 0.0f);
            }
            else if (ring == 1)
            {
                p0 += glm::vec3(std::cos(a0) * radius, 0.0f, std::sin(a0) * radius);
                p1 += glm::vec3(std::cos(a1) * radius, 0.0f, std::sin(a1) * radius);
            }
            else
            {
                p0 += glm::vec3(0.0f, std::cos(a0) * radius, std::sin(a0) * radius);
                p1 += glm::vec3(0.0f, std::cos(a1) * radius, std::sin(a1) * radius);
            }
            debug.line(p0, p1, color);
        }
}

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 6 - Luzes e ceu";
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
    cameraObject->lookAt(glm::vec3(0.0f, 2.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    // --- 1) Sol (direcional). ---------------------------------------------------
    // automaticSun=false -> somos nós que controlamos azimute/elevação.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;  // graus
    engine.sky().sunElevation = 50.0f; // graus

    // --- 2) Luz de ponto (omni). -------------------------------------------------
    GameObject* pointObject = scene.createGameObject("Point light");
    PointLight* point = pointObject->addComponent<PointLight>();
    point->setColor(glm::vec3(1.0f, 0.6f, 0.3f));
    point->setIntensity(8.0f);
    point->setRange(10.0f);
    point->setCastShadows(true);
    pointObject->setPosition(glm::vec3(-4.0f, 4.0f, 2.0f));

    // --- 3) Spot (em cone). --------------------------------------------------------
    GameObject* spotObject = scene.createGameObject("Spot light");
    SpotLight* spot = spotObject->addComponent<SpotLight>();
    spot->setColor(glm::vec3(0.5f, 0.8f, 1.0f));
    spot->setIntensity(15.0f);
    spot->setRange(14.0f);
    spot->setAngles(15.0f, 28.0f); // cone interno / externo (graus)
    spot->setCastShadows(true);
    spot->setVolumetric(true); // god rays / cone visível
    spotObject->setPosition(glm::vec3(5.0f, 6.0f, 0.0f));
    // lookAt toma um PONTO no mundo; passamos posição + direção.
    spotObject->lookAt(spotObject->position() + glm::vec3(0.0f, -1.0f, 0.0f));

    // --- geometria para receber luz -----------------------------------------------
    const MeshHandle groundMesh = assets.createPlane(40.0f, 40.0f, 10, 10, 4.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.55f, 0.55f, 0.55f), 0.9f, 0.0f));
    ground->setStatic(true);

    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.5f));
    for (int i = 0; i < 6; ++i)
    {
        const f32 a = static_cast<f32>(i) / 6.0f * 6.2832f;
        GameObject* box = scene.createGameObject("Box " + std::to_string(i));
        box->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
            0, makeLit(glm::vec3(0.8f, 0.3f, 0.3f), 0.4f, 0.3f));
        box->setPosition(glm::vec3(std::cos(a) * 6.0f, 0.75f, std::sin(a) * 6.0f));
    }
    scene.rebuildStaticIndex();

    bool showLightGizmos = true;
    // A luz de ponto é controlada por variáveis (intensity()/range() são
    // getters por valor, por isso os sliders mexem nestas e aplicam com set).
    f32 pointIntensity = 8.0f;
    f32 pointRange = 10.0f;
    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        point->setIntensity(pointIntensity);
        point->setRange(pointRange);

        // O céu dá a direção do sol a partir de azimute/elevação.
        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        if (showLightGizmos)
        {
            drawSphereWireframe(DebugDraw(), pointObject->position(), 0.5f, Color::Orange);
            drawSphereWireframe(DebugDraw(), spotObject->position(), 0.5f, Color::Cyan);
        }

        engine.render(scene);

        ImGui::Begin("Tutorial 6");
        ImGui::TextWrapped("Azimute/elevacao mexem no sol; o resto mexe na luz de ponto.");
        ImGui::SliderFloat("azimute", &engine.sky().sunAzimuth, 0.0f, 360.0f);
        ImGui::SliderFloat("elevacao", &engine.sky().sunElevation, 0.0f, 90.0f);
        ImGui::SliderFloat("ponto - intensidade", &pointIntensity, 0.0f, 30.0f);
        ImGui::SliderFloat("ponto - raio", &pointRange, 1.0f, 20.0f);
        ImGui::Checkbox("gizmos das luzes", &showLightGizmos);
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

// ============================================================================
// tutorial9.cpp — Erva (Grass + VegetationGrid)
//
// A erva é um componente que desenha tufos instanciados a partir de um atlas
// de partículas (grassparticle.png). Usa uma VegetationGrid para decidir ONDE
// há erva (e depois árvores, sem sobreposição):
//   1. grid.create(w, d) define a área do mundo.
//   2. grid.paintGrassAt(x, z, escala) marca células com erva.
//   3. grass->setGrid(&grid) + grass->paintFromGrid() constrói os tufos.
// O atlas: addRegion(x, y, w, h, densidade, escala) recorta uma zona do PNG.
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Grass.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "VegetationGrid.h"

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
    config.title = "Tutorial 9 - Erva";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures"); // grassparticle.png

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(12.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 8.0f, 18.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 0.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 55.0f;

    // Chão (a erva fica por cima).
    const MeshHandle groundMesh = assets.createPlane(80.0f, 80.0f, 12, 12, 6.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.4f, 0.45f, 0.3f), 0.95f));
    ground->setStatic(true);
    scene.rebuildStaticIndex();

    // --- a grid ---------------------------------------------------------------
    // Cobre [-worldSize/2, worldSize/2] em X e Z (quadrada aqui).
    VegetationGrid grid;
    grid.create(128, 80.0f);

    // --- o componente de erva ----------------------------------------------------
    GameObject* grassObject = scene.createGameObject("Grass");
    Grass* grass = grassObject->addComponent<Grass>();
    if (!grass->loadAtlas("grassparticle.png"))
        return 1;

    // Duas regiões do atlas (coordenadas em pixéis no PNG) para variar o aspeto.
    grass->addRegion(368, 64, 432, 416, 0.8f, 4.0f);
    grass->addRegion(800, 64, 448, 416, 0.8f, 4.0f);
    grass->setDrawDistance(60.0f); // até onde se desenha
    grass->setSoftFringe(false);

    // A grid usa o transform do objeto da erva para pintar de forma consistente.
    grid.setTransform(grassObject->localTransform());

    // Pinta um disco de erva à volta da origem (1 tufo por célula ocupada).
    const f32 radius = 30.0f;
    const f32 radiusSq = radius * radius;
    for (u32 z = 0; z < grid.depth(); ++z)
        for (u32 x = 0; x < grid.width(); ++x)
        {
            const VegetationGrid::Cell* cell = grid.cell(x, z);
            if (!cell)
                continue;
            const f32 distSq =
                cell->position.x * cell->position.x + cell->position.z * cell->position.z;
            if (distSq <= radiusSq)
                grid.paintGrassAt(x, z, 0.85f + 0.3f * (rand() / static_cast<f32>(RAND_MAX)));
        }

    grass->setGrid(&grid);
    grass->paintFromGrid();

    f32 grassHeight = grass->height();
    f32 grassWind = grass->wind();
    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Sliders do painel aplicados à erva (getters devolvem por valor).
        if (grass->height() != grassHeight)
            grass->setHeight(grassHeight);
        if (grass->wind() != grassWind)
            grass->setWind(grassWind);

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 9");
        ImGui::Text("tufos: %u  regioes: %u", grass->count(), grass->regionCount());
        ImGui::SliderFloat("altura", &grassHeight, 0.5f, 3.0f);
        ImGui::SliderFloat("vento", &grassWind, 0.0f, 2.0f);
        ImGui::TextWrapped("Pinta a grid (VegetationGrid) e o Grass constroi os tufos.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

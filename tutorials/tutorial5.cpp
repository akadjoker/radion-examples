// ============================================================================
// tutorial5.cpp — AI: um cardume com a biblioteca Radion::AI (flocking)
//
// Usa a lib AI (runtime/ai), desacoplada do render:
//   1. AI::World -> dona dos grupos
//   2. AI::Group -> dono das entidades
//   3. AI::Entity com comportamentos (Separation/Cohesion/Alignment/
//      StayWithinSphere), todos partilhados (não-owning)
//   4. world.iterate(dt) avança a simulação; depois copiamos as posições
//      das entidades para GameObjects só para os ver.
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AI.h"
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
#include <random>
#include <vector>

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
    config.title = "Tutorial 5 - AI flocking";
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
    controller->setMoveSpeed(20.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 14.0f, 30.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 0.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 500.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 50.0f;

    const MeshHandle groundMesh = assets.createPlane(60.0f, 60.0f, 12, 12, 6.0f);
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.2f, 0.25f, 0.4f), 0.9f));
    ground->setStatic(true);

    // Uma esfera por peixe (mesh partilhada).
    const MeshHandle fishMesh = assets.createSphere(0.4f);
    const Material fishMaterial = makeLit(glm::vec3(0.9f, 0.5f, 0.2f), 0.4f);
    scene.rebuildStaticIndex();

    // --- o mundo AI -------------------------------------------------------------
    // Os comportamentos são partilhados e NÃO-owning: têm de viver mais do que
    // as entidades, por isso são declarados antes do world (morrem depois).
    AI::SeparationBehavior separation(3.0f, 0.2f, 1.0f);
    AI::CohesionBehavior cohesion(2.5f);
    AI::AlignmentBehavior alignment(1.5f);
    AI::StayWithinSphereBehavior stayInSphere(glm::vec3(0.0f), 20.0f);

    AI::World world; // dono dos grupos
    AI::Group* group = new AI::Group(world);
    world.add(*group);

    AI::Entity::Settings settings;
    settings.type = 1;
    settings.senseRange = 10.0f;
    settings.maxVelocityChange = 1.2f;
    settings.maxSpeed = 5.0f;
    settings.desiredSpeed = 2.0f;
    settings.radius = 0.5f;
    settings.moveXScalar = settings.moveZScalar = 1.0f;
    settings.moveYScalar = 0.2f; // cardume "na horizontal"

    constexpr int kFishCount = 30;
    struct Fish
    {
        AI::Entity* entity;
        GameObject* object;
    };
    std::vector<Fish> fishes;
    std::mt19937 rng(20260816u);
    for (int i = 0; i < kFishCount; ++i)
    {
        AI::Entity* entity = new AI::Entity(world, settings);
        entity->setFriendMask(~0u); // todos são amigos
        entity->addBehavior(separation);
        entity->addBehavior(cohesion);
        entity->addBehavior(alignment);
        entity->addBehavior(stayInSphere);
        // Posição inicial aleatória dentro da arena.
        const f32 a = std::uniform_real_distribution<f32>(0.0f, 6.2832f)(rng);
        const f32 r = std::uniform_real_distribution<f32>(0.0f, 10.0f)(rng);
        entity->setPosition(glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r));
        group->add(*entity);

        GameObject* object = scene.createGameObject("Fish " + std::to_string(i));
        object->addComponent<MeshRenderer>(fishMesh)->setMaterialOverride(0, fishMaterial);
        fishes.push_back({entity, object});
    }

    f32 simSpeed = 1.0f;
    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Avança a simulação AI e copia as posições para o render.
        world.iterate(dt * simSpeed);
        for (Fish& fish : fishes)
            fish.object->setPosition(fish.entity->position());

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 5");
        ImGui::Text("%d peixes (1 grupo, 4 comportamentos)", kFishCount);
        ImGui::SliderFloat("velocidade da simulacao", &simSpeed, 0.1f, 3.0f);
        ImGui::TextWrapped("Separation + Cohesion + Alignment + StayWithinSphere.");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

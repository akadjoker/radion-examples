// ============================================================================
// tutorial3.cpp — Animação esquelética (.rmesh + .rskel + .ranim + Animator)
//
// Carrega o soldier (US Ranger) e quatro cópias a correr/idle consoante o
// movimento:
//   1. importMesh(".rmesh") -> a mesh com skin
//   2. RadionSkeletonIO::loadSkeleton(".rskel") -> o esqueleto
//   3. RadionSkeletonIO::loadAnimation(".ranim", ...) -> cada clip
//   4. Animations().create(skeleton, clips) -> o AnimationSet partilhado
//   5. componente Animator por GameObject: bind() + play(nome do clip)
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "Animation.h"
#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <string>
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

// Rotação de arco curto que leva `from` até `to` - para virar o soldier
// (nariz em -Z, convenção Ogre) na direção do movimento.
glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to)
{
    const f32 cosAngle = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    if (cosAngle > 0.9999f)
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (cosAngle < -0.9999f)
    {
        glm::vec3 axis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), from);
        if (glm::dot(axis, axis) < 1e-6f)
            axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), from);
        return glm::angleAxis(glm::pi<f32>(), glm::normalize(axis));
    }
    const glm::vec3 axis = glm::cross(from, to);
    const f32 s = glm::sqrt((1.0f + cosAngle) * 2.0f);
    return glm::quat(s * 0.5f, axis / s);
}

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 3 - Animacao esqueletica";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/soldier"); // rmesh/rskel/ranim
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(10.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 8.0f, 18.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 2.0f, 0.0f));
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

    // --- 1) A mesh com skin ---------------------------------------------------
    MeshData soldierData;
    if (!assets.importMesh("futuristic_soldier_anim.rmesh", soldierData))
        return 1;
    materials.load("futuristic_soldier_anim.material", soldierData.materials);
    assets.computeBounds(soldierData);
    assets.computeSubMeshBounds(soldierData);
    const MeshHandle soldierMesh = assets.createMesh(soldierData);
    if (!soldierMesh.valid())
        return 1;

    // --- 2) O esqueleto + 3) os clips ------------------------------------------
    Skeleton soldierSkeleton;
    if (!RadionSkeletonIO::loadSkeleton("futuristic_soldier_anim.rskel", soldierSkeleton))
        return 1;
    AnimationClip runClip;
    AnimationClip idleClip;
    if (!RadionSkeletonIO::loadAnimation("futuristic_soldier_anim_stand_run_forward_weapon.ranim",
                                         soldierSkeleton, runClip))
        return 1;
    if (!RadionSkeletonIO::loadAnimation("futuristic_soldier_anim_stand_idle_aim.ranim",
                                         soldierSkeleton, idleClip))
        return 1;
    // O nome dos clips vem de dentro do .ranim - guardamo-lo antes do move().
    const std::string runClipName = runClip.name();
    const std::string idleClipName = idleClip.name();
    std::vector<AnimationClip> clips;
    clips.push_back(std::move(runClip));
    clips.push_back(std::move(idleClip));

    // --- 4) O AnimationSet (partilhado por todos os soldiers) ------------------
    const AnimationSetHandle anims = Animations().create(soldierSkeleton, clips);
    if (!anims.valid())
        return 1;

    // Escala o soldier para ~4 unidades de altura (era ~7 no demo do squad).
    const Mesh* bounds = assets.getMesh(soldierMesh);
    const glm::vec3 extents = bounds ? bounds->bounds.extents() : glm::vec3(1.0f);
    const f32 soldierScale = 4.0f / glm::max(extents.y, 0.001f);

    // --- 5) Quatro soldiers, cada um com o seu Animator ------------------------
    struct Soldier
    {
        GameObject* object;
        Animator* animator;
        f32 angle;
        f32 radius;
        bool moving;
    };
    std::vector<Soldier> soldiers;
    for (int i = 0; i < 4; ++i)
    {
        GameObject* obj = scene.createGameObject("Soldier " + std::to_string(i));
        obj->addComponent<MeshRenderer>(soldierMesh);
        Animator* animator = obj->addComponent<Animator>();
        animator->bind(anims);
        animator->play(idleClipName, PlayMode::Loop, 0.0f);
        obj->setScale(glm::vec3(soldierScale));
        soldiers.push_back({obj, animator, static_cast<f32>(i) * 1.5708f, 5.0f + i, false});
    }

    scene.rebuildStaticIndex();

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Movem-se em círculos de raios diferentes; correm quando têm velocidade.
        for (Soldier& s : soldiers)
        {
            s.angle += dt * 0.6f;
            const glm::vec3 pos(std::cos(s.angle) * s.radius, 0.0f, std::sin(s.angle) * s.radius);
            const glm::vec3 vel =
                glm::normalize(glm::vec3(-std::sin(s.angle), 0.0f, std::cos(s.angle)));
            s.object->setPosition(pos);
            // Soldier bind pose faces +Z (weapon grip forward = +Z), so the
            // nose used for rotationBetween must be +Z or he walks backwards.
            s.object->setRotation(rotationBetween(glm::vec3(0.0f, 0.0f, 1.0f), vel));

            const bool moving = true; // estão sempre a andar; troca em baixo
            if (moving && !s.moving)
            {
                s.animator->play(runClipName, PlayMode::Loop, 0.25f);
                s.moving = true;
            }
            else if (!moving && s.moving)
            {
                s.animator->play(idleClipName, PlayMode::Loop, 0.25f);
                s.moving = false;
            }
        }

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        engine.render(scene);

        ImGui::Begin("Tutorial 3");
        ImGui::TextWrapped("Soldiers a correr (stand_run_forward_weapon).");
        ImGui::Text("clips: '%s' / '%s'", runClipName.c_str(), idleClipName.c_str());
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

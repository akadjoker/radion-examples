#include "PCH.h"

#include "AssetManager.h"
#include "Camera.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Hair.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

constexpr f32 kSphereRadius = 1.5f;

Material litMaterial(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = 0.0f;
    material.paramsDirty = true;
    return material;
}

GameObject* addMesh(Scene& scene, const char* name, MeshHandle mesh,
                    const glm::vec3& position, const Material& material)
{
    GameObject* object = scene.createGameObject(name);
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);
    renderer->setMaterialOverride(0, material);
    object->setPosition(position);
    return object;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Hair - esfera com cabelo";
    config.width = 1280;
    config.height = 720;
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetsPath = RADION_ASSET_DIR;
    files.addSearchPath(assetsPath);
    files.addSearchPath(assetsPath + "/shaders");
    files.addSearchPath(assetsPath + "/textures");

    Scene scene;
    AssetManager& assets = Assets();

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    cameraObject->setPosition(glm::vec3(0.0f, 2.6f, 8.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 2.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.05f, 100.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.94f, 0.86f));
    sun->setIntensity(1.1f);
    sun->setCastShadows(true);
    sunObject->setRotationDegrees(glm::vec3(-48.0f, -32.0f, 0.0f));
    scene.setSunLight(sun);

    const MeshHandle sphereMesh = assets.createSphere(kSphereRadius, 32, 48);
    const MeshHandle groundMesh = assets.createPlane(18.0f, 18.0f, 8, 8, 4.0f);
    if (!sphereMesh.valid() || !groundMesh.valid())
    {
        Log::error("HairDemo: nao foi possivel criar as meshes procedurais");
        engine.shutdown();
        return 1;
    }

    glm::vec3 spherePosition(0.0f, 2.25f, 0.0f);
    GameObject* sphere = addMesh(scene, "Hair sphere", sphereMesh, spherePosition,
                                 litMaterial(glm::vec3(0.34f, 0.19f, 0.12f), 0.8f));
    Hair* hair = sphere->addComponent<Hair>();
    hair->setStrandCount(6500);
    // A primitive sphere has no authored scalp submesh or vertex-alpha mask.
    // Keep only upward-facing triangles so it reads as head hair, not fur.
    hair->setMinimumGrowthNormalY(0.0f);
    hair->setSegments(7);
    hair->setFollowers(2);
    hair->setLengthRange(0.45f, 0.95f);
    hair->setWidth(0.012f);
    hair->setColor(glm::vec3(0.105f, 0.032f, 0.012f));
    hair->setStiffness(14.0f);
    hair->setDrag(0.10f);
    hair->setGravity(5.5f);
    hair->setWind(0.35f);
    hair->setDrawDistance(40.0f);
    if (!hair->generate())
        Log::error("HairDemo: falhou a geracao inicial do cabelo");

    // RMB rotates around the moving sphere and the wheel controls distance.
    // Targeting the object rather than a fixed point keeps the camera useful
    // while the position sliders or automatic motion are active.
    Orbit* orbit = cameraObject->addComponent<Orbit>();
    orbit->setTarget(sphere);
    orbit->setDistance(7.0f);
    orbit->setDistanceLimits(2.4f, 18.0f);
    orbit->setYawPitch(0.0f, 8.0f);
    orbit->setOrbitButton(RIGHT);
    orbit->setRequireOrbitButton(true);
    orbit->setOrbitSpeed(0.28f);
    orbit->setZoomSpeed(0.65f);

    GameObject* ground = addMesh(scene, "Ground", groundMesh, glm::vec3(0.0f),
                                 litMaterial(glm::vec3(0.22f, 0.24f, 0.28f), 0.9f));
    ground->setStatic(true);
    scene.rebuildStaticIndex();

    bool automaticMotion = false;
    f32 motionSpeed = 1.4f;
    f32 motionRadius = 1.8f;
    f32 elapsed = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        elapsed += deltaTime;
        if (automaticMotion)
        {
            spherePosition.x = std::sin(elapsed * motionSpeed) * motionRadius;
            spherePosition.y = 2.25f + std::sin(elapsed * motionSpeed * 1.7f) * 0.45f;
        }

        sphere->setPosition(spherePosition);

        // Hair colliders use world coordinates. Rebuilding this one every
        // frame makes the collision volume follow the moving scalp exactly.
        hair->clearColliders();
        hair->addSphereCollider(spherePosition, kSphereRadius * 0.97f);

        scene.update(deltaTime);
        engine.render(scene);

        ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Hair demo");
        ImGui::Text("Roots GPU: %u", hair->rootCount());
        ImGui::TextColored(ImVec4(0.55f, 0.82f, 1.0f, 1.0f),
                           "Camara: RMB + rato | zoom: roda");
        ImGui::TextDisabled("Move a esfera depressa para testar a inercia.");
        ImGui::SliderFloat3("Posicao da esfera", &spherePosition.x, -4.0f, 4.0f, "%.2f");
        ImGui::Checkbox("Movimento automatico", &automaticMotion);
        if (automaticMotion)
        {
            ImGui::SliderFloat("Velocidade", &motionSpeed, 0.1f, 5.0f);
            ImGui::SliderFloat("Raio do movimento", &motionRadius, 0.0f, 3.5f);
        }

        f32 value = hair->wind();
        if (ImGui::SliderFloat("Vento", &value, 0.0f, 5.0f)) hair->setWind(value);
        value = hair->gravity();
        if (ImGui::SliderFloat("Gravidade", &value, 0.0f, 15.0f)) hair->setGravity(value);
        value = hair->stiffness();
        if (ImGui::SliderFloat("Rigidez", &value, 0.0f, 50.0f)) hair->setStiffness(value);
        value = hair->drag();
        if (ImGui::SliderFloat("Drag", &value, 0.0f, 0.95f)) hair->setDrag(value);

        ImGui::SeparatorText("Material do cabelo");
        value = hair->roughness();
        if (ImGui::SliderFloat("Rugosidade", &value, 0.04f, 1.0f))
            hair->setRoughness(value);
        value = hair->specularStrength();
        if (ImGui::SliderFloat("Intensidade do brilho", &value, 0.0f, 1.0f))
            hair->setSpecularStrength(value);
        value = hair->specularTint();
        if (ImGui::SliderFloat("Cor no brilho", &value, 0.0f, 1.0f))
            hair->setSpecularTint(value);
        value = hair->transmission();
        if (ImGui::SliderFloat("Transmissao", &value, 0.0f, 1.0f))
            hair->setTransmission(value);

        u32 strands = hair->strandCount();
        const u32 minimumStrands = 1000;
        const u32 maximumStrands = 30000;
        if (ImGui::SliderScalar("Fios", ImGuiDataType_U32, &strands,
                                &minimumStrands, &maximumStrands))
            hair->setStrandCount(strands);
        f32 minimumLength = hair->minimumLength();
        f32 maximumLength = hair->maximumLength();
        if (ImGui::DragFloatRange2("Comprimento", &minimumLength, &maximumLength,
                                   0.01f, 0.05f, 2.5f))
            hair->setLengthRange(minimumLength, maximumLength);
        f32 growthNormal = hair->minimumGrowthNormalY();
        if (ImGui::SliderFloat("Limite do couro cabeludo", &growthNormal, -0.5f, 0.9f))
            hair->setMinimumGrowthNormalY(growthNormal);
        ImGui::TextDisabled("Regenera para aplicar fios/comprimento/limite.");
        if (ImGui::Button("Regenerar cabelo", ImVec2(-FLT_MIN, 0.0f)))
            hair->generate();
        if (ImGui::Button("Repor posicao", ImVec2(-FLT_MIN, 0.0f)))
        {
            automaticMotion = false;
            spherePosition = glm::vec3(0.0f, 2.25f, 0.0f);
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

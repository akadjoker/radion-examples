 
#include "AssetManager.h"
#include "Camera.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "FileSystem.h"
#include "GameObject.h"
#include "Log.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Hash.h"
#include "Scene.h"
#include "WaterPass.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <cmath>
#include <random>
#include <vector>

using namespace Radion;

namespace
{

constexpr f32 kWaterLevel = 0.0f;
constexpr u32 kFishCount = 30;
constexpr u32 kFishWaypoints = 10;
constexpr f32 kFishPathLength = 200.0f;
constexpr f32 kFishScale = 2.0f;

// Shortest-arc rotation that carries unit vector `from` onto unit vector
// `to`. Used to face a fish along its own direction of travel.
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

// A closed Catmull-Rom loop through `points`: index 0 follows the last one
// around, so a fish swims a continuous circuit with no seam. `t` is a
// segment-local parameter in [0,1); `segment` picks which pair of points it
// interpolates between.
glm::vec3 catmullRomLoop(const std::vector<glm::vec3>& points, u32 segment, f32 t)
{
    const u32 n = static_cast<u32>(points.size());
    const glm::vec3& p0 = points[(segment + n - 1) % n];
    const glm::vec3& p1 = points[segment % n];
    const glm::vec3& p2 = points[(segment + 1) % n];
    const glm::vec3& p3 = points[(segment + 2) % n];

    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                  (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

struct FishPath
{
    std::vector<glm::vec3> waypoints;
};

FishPath randomFishPath(std::mt19937& rng)
{
    std::uniform_real_distribution<f32> symmetric(-1.0f, 1.0f);
    FishPath path;
    path.waypoints.reserve(kFishWaypoints);
    for (u32 j = 0; j < kFishWaypoints; ++j)
    {
        glm::vec3 pos(symmetric(rng) * 270.0f, -10.0f, symmetric(rng) * 700.0f);
        if (j > 0)
        {
            const glm::vec3 delta = pos - path.waypoints[j - 1];
            const f32 len = glm::length(delta);
            if (len > 750.0f)
                pos = path.waypoints[j - 1] + delta / len * 750.0f;
        }
        path.waypoints.push_back(pos);
    }
    return path;
}

glm::vec3 pointOnPath(const FishPath& path, f32 phase)
{
    const f32 scaled = glm::clamp(phase, 0.0f, 0.9999f) * static_cast<f32>(path.waypoints.size());
    const u32 segment = static_cast<u32>(scaled);
    const f32 t = scaled - static_cast<f32>(segment);
    return catmullRomLoop(path.waypoints, segment, t);
}

void drawPanel(Engine& engine, bool& showWater, f32& camSpeed, Material& waterMaterial,
               bool& showReflectionDebug, bool& showRefractionDebug)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360, 420), ImGuiCond_FirstUseEver);
    ImGui::Begin("Fresnel");
    ImGui::Text("%d fps", engine.getWindow().getFPS());
    ImGui::SliderFloat("Velocidade da camera", &camSpeed, 40.0f, 600.0f);
    ImGui::Separator();

    MaterialParams& p = waterMaterial.params;
    bool dirty = false;
    const auto slider = [&](const char* label, f32* value, f32 lo, f32 hi, const char* help)
    {
        dirty |= ImGui::SliderFloat(label, value, lo, hi);
        if (help && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", help);
    };
    const auto toggle = [&](const char* label, f32* value, const char* help)
    {
        bool on = *value > 0.5f;
        if (ImGui::Checkbox(label, &on))
        {
            *value = on ? 1.0f : 0.0f;
            dirty = true;
        }
        if (help && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", help);
    };

    if (ImGui::CollapsingHeader("Agua", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Desenhar a agua", &showWater);
        dirty |= ImGui::ColorEdit3("Cor rasa", &p.baseColor.x);
        dirty |= ImGui::ColorEdit3("Cor funda", &p.emissive.x);
        slider("Distancia de absorcao", &p.surface.x, 1.0f, 600.0f,
               "Profundidade a que a cor chega ao tom fundo. Menor = agua mais opaca.");
    }

    if (ImGui::CollapsingHeader("Fresnel", ImGuiTreeNodeFlags_DefaultOpen))
    {
        slider("Bias", &p.custom0.x, 0.0f, 1.0f,
               "Reflexo minimo, a olhar a pique para baixo.");
        slider("Escala", &p.custom0.y, 0.0f, 2.0f, "Quanto o reflexo cresce ate ao rasante.");
        slider("Expoente", &p.custom0.z, 0.5f, 8.0f,
               "Quao depressa a transicao acontece. Maior = so mesmo no rasante.");
    }

    if (ImGui::CollapsingHeader("Ondulacao", ImGuiTreeNodeFlags_DefaultOpen))
    {
        slider("Forca do ruido", &p.custom0.w, 0.0f, 0.3f,
               "Amplitude da distorcao aplicada as UVs de reflexo e refracao.");
        slider("Escala da textura", &p.custom1.z, 0.5f, 16.0f,
               "Quantas vezes o noise map cobre a superficie.");
        slider("Velocidade", &p.custom1.x, 0.0f, 0.3f, "Multiplicador do tempo.");
        slider("Scroll", &p.custom1.y, 0.0f, 4.0f, "Direccao/quantidade do arrastamento.");
        slider("Shore fade", &p.custom1.w, 1.0f, 300.0f,
               "Distancia em que a borda desvanece e a distorcao acalma junto as paredes.");
    }

    if (ImGui::CollapsingHeader("Glint do sol", ImGuiTreeNodeFlags_DefaultOpen))
    {
        slider("Forca", &p.surface.y, 0.0f, 8.0f, "Intensidade do brilho especular directo.");
        slider("Expoente", &p.surface.z, 1.0f, 400.0f, "Maior = ponto de luz mais apertado.");
    }

    if (ImGui::CollapsingHeader("Isolar tecnicas", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextDisabled("desligar uma de cada vez para ver quem parte o resultado");
        toggle("Distorcao", &p.sequence.x, "UVs de reflexo/refracao perturbadas pelo noise.");
        toggle("Absorcao", &p.sequence.y, "Mistura da cena com a cor da agua conforme a profundidade.");
        toggle("Rejeicao por profundidade", &p.sequence.z,
               "Descarta a amostra distorcida quando ela cai em geometria a FRENTE da agua.");
        toggle("Glint", &p.sequence.w, "Especular directo do sol na superficie.");
        toggle("Shore fade (alpha na borda)", &p.uvAnim.x,
               "Desvanece a superficie onde a coluna de agua acaba. Certo para agua\n"
               "que morre numa praia, errado num tanque de paredes construidas -\n"
               "ai o esbatido contra a pedra le-se como espuma. Desligado por omissao.");
    }

    if (dirty)
        waterMaterial.paramsDirty = true;

    if (ImGui::CollapsingHeader("Render targets (debug)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static f32 previewGain = 0.25f;
        ImGui::SliderFloat("Ganho HDR do preview", &previewGain, 0.02f, 1.0f, "%.2f");
        ImGui::TextDisabled("RGBA16F cru: o ganho evita clipping branco no ImGui.");

        auto drawTarget = [&](const char* label, bool& open, const char* targetName)
        {
            ImGui::Checkbox(label, &open);
            if (!open)
                return;
            const TextureHandle texture =
                Assets().resolveRenderTarget(hashName(targetName));
            const u32 native = GPU::getSingleton().nativeTextureId(texture);
            if (native == 0)
            {
                ImGui::TextDisabled("indisponivel neste frame");
                return;
            }
            ImGui::ImageWithBg(static_cast<ImTextureID>(static_cast<uintptr_t>(native)),
                               ImVec2(320.0f, 180.0f), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                               ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                               ImVec4(previewGain, previewGain, previewGain, 1.0f));
        };

        drawTarget("Reflexo planar", showReflectionDebug, kReflectionTargetName);
        drawTarget("Cena copiada para refracao", showRefractionDebug,
                   kWaterRefractionDebugTargetName);
    }

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Fresnel";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/fresnel");
    files.addSearchPath(assetDirectory + "/models/fish");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    MaterialManager& materials = MaterialManager::getSingleton();

    const std::string settingsFile = files.prefPath("Radion", "Fresnel") + "fresnel.settings.json";
    EngineSettings::load(engine, settingsFile);

    engine.sky().mode = SkyMode::Cubemap;
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 90.0f;
    engine.sky().ambient = glm::vec3(0.5f, 0.5f, 0.5f);
    engine.sky().ambientStrength = 1.0f;
    engine.setSkyCubemap("skys/cloudy_noon");

    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(280.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(-50.0f, 125.0f, 760.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 20.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 1.0f, 4000.0f);
    scene.setActiveCamera(camera);

    // ---- Roman bath architecture: three static meshes, all attached at the
    // scene origin with no offset - the meshes already carry their own
    // absolute placement. Upper bath and columns are the surface geometry
    // (they show up in the water's mirror); the lower bath sits underwater
    // and only ever shows through refraction.
    auto importProp = [&](const char* meshFile, const char* materialFile,
                          const char* name) -> GameObject*
    {
        MeshData data;
        if (!assets.importMesh(meshFile, data))
        {
            Log::error("FresnelDemo: failed to import %s", meshFile);
            return nullptr;
        }
        materials.load(materialFile, data.materials);
        assets.recalculateTangents(data);
        assets.computeBounds(data);
        assets.computeSubMeshBounds(data);
        const MeshHandle mesh = assets.createMesh(data);
        if (!mesh.valid())
        {
            Log::error("FresnelDemo: failed to upload %s", meshFile);
            return nullptr;
        }
        GameObject* object = scene.createGameObject(name);
        object->addComponent<MeshRenderer>(mesh);
        return object;
    };

    importProp("RomanBathUpper.rmesh", "RomanBathUpper.material", "Upper Bath");
    importProp("Columns.rmesh", "Columns.material", "Columns");
    importProp("RomanBathLower.rmesh", "RomanBathLower.material", "Lower Bath");

    // ---- fish: shared mesh/skeleton/animation, one GameObject + Animator
    // each, following its own random closed spline path underwater ----
    MeshData fishData;
    if (!assets.importMesh("fish.rmesh", fishData))
        return 1;
    materials.load("fish.material", fishData.materials);
    assets.computeBounds(fishData);
    assets.computeSubMeshBounds(fishData);
    const MeshHandle fishMesh = assets.createMesh(fishData);
    if (!fishMesh.valid())
        return 1;

    Skeleton fishSkeleton;
    if (!RadionSkeletonIO::loadSkeleton("fish.rskel", fishSkeleton))
        return 1;
    AnimationClip swimClip;
    if (!RadionSkeletonIO::loadAnimation("fish_swim.ranim", fishSkeleton, swimClip))
        return 1;
    std::vector<AnimationClip> fishClips{std::move(swimClip)};
    const AnimationSetHandle fishAnimations = Animations().create(fishSkeleton, fishClips);
    if (!fishAnimations.valid())
        return 1;

    std::mt19937 rng(1337);
    std::vector<FishPath> fishPaths;
    std::vector<GameObject*> fishObjects;
    std::vector<Animator*> fishAnimators;
    fishPaths.reserve(kFishCount);
    fishObjects.reserve(kFishCount);
    fishAnimators.reserve(kFishCount);
    for (u32 i = 0; i < kFishCount; ++i)
    {
        fishPaths.push_back(randomFishPath(rng));

        GameObject* fish = scene.createGameObject("Fish " + std::to_string(i + 1));
        fish->setScale(glm::vec3(kFishScale));
        fish->addComponent<MeshRenderer>(fishMesh);
        Animator* animator = fish->addComponent<Animator>();
        animator->bind(fishAnimations);
        animator->play("swim", PlayMode::Loop, 0.0f);
        animator->layer(0).setSpeed(2.0f);

        fishObjects.push_back(fish);
        fishAnimators.push_back(animator);
    }

    // ---- water plane: an ordinary scene object whose material carries
    // MaterialRefraction. That flag is the whole handshake: Renderer's own
    // reflection step reads the plane's height off this packet and mirrors
    // the scene through it, and the Water technique draws it - no separate
    // reflection target, camera or pass sequencing belongs here. ----
    const MeshHandle waterMesh = assets.createPlane(700.0f, 1300.0f, 10, 10, 4.0f);
    if (!waterMesh.valid())
    {
        Log::error("FresnelDemo: water plane failed to upload");
        return 1;
    }
    Material waterMaterial;
    waterMaterial.flags |= MaterialRefraction;
    // Alpha, so the surface can fade out where it meets the pool sides
    // instead of ending in a hard cut.
    waterMaterial.blend = BlendMode::Alpha;
    waterMaterial.textures[SlotAlbedo].texture =
        assets.loadTexture("waves2.png", ColorSpace::Linear);
    waterMaterial.params.baseColor = glm::vec4(0.30f, 0.52f, 0.55f, 1.0f);  // shallow
    waterMaterial.params.emissive = glm::vec4(0.02f, 0.12f, 0.16f, 1.0f);   // deep
    waterMaterial.params.surface = glm::vec4(140.0f, 1.2f, 120.0f, 0.0f);   // absorb, glint
    waterMaterial.params.custom0 = glm::vec4(0.10f, 0.90f, 4.0f, 0.06f);    // fresnel, noise
    waterMaterial.params.custom1 = glm::vec4(0.05f, 1.0f, 4.0f, 60.0f);     // time, shore
    waterMaterial.params.sequence = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);      // technique toggles
    waterMaterial.params.uvAnim = glm::vec4(0.0f);                          // shore fade off
    waterMaterial.paramsDirty = true;

    GameObject* waterObject = scene.createGameObject("Water");
    MeshRenderer* waterRenderer = waterObject->addComponent<MeshRenderer>(waterMesh);
    waterObject->setPosition(glm::vec3(0.0f, kWaterLevel, 0.0f));
    waterRenderer->setMaterialOverride(0, waterMaterial);
    Material& waterMaterialRef = *const_cast<Material*>(waterRenderer->materialOverrides());

    scene.update(0.0f);

    f32 fishAnimTime = 0.0f;
    f32 camSpeed = 280.0f;
    bool showWater = true;
    bool showReflectionDebug = true;
    bool showRefractionDebug = false;

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        controller->setMoveSpeed(camSpeed);
        waterObject->setVisible(showWater);

        // ---- fish: advance the shared swim clock and place each fish along
        // its own spline; face the way it just moved ----
        fishAnimTime += dt;
        while (fishAnimTime >= kFishPathLength)
            fishAnimTime -= kFishPathLength;
        for (u32 i = 0; i < kFishCount; ++i)
        {
            const f32 phase = fishAnimTime / kFishPathLength;
            const glm::vec3 lastPos = fishObjects[i]->position();
            const glm::vec3 newPos = pointOnPath(fishPaths[i], phase);
            fishObjects[i]->setPosition(newPos);
            const glm::vec3 delta = newPos - lastPos;
            if (glm::dot(delta, delta) > 1e-8f)
                fishObjects[i]->setRotation(
                    rotationBetween(glm::vec3(-1.0f, 0.0f, 0.0f), glm::normalize(delta)));
        }

        scene.update(dt);
        engine.render(scene);

        drawPanel(engine, showWater, camSpeed, waterMaterialRef, showReflectionDebug,
                  showRefractionDebug);

        engine.flip();
    }

    materials.release(waterMaterialRef);

    engine.shutdown();
    return 0;
}

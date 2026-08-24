#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "Lighting.h"
#include "MeshRenderer.h"
#include "PathAnimator.h"
#include "Scene.h"
#include "Shadows.h"

#include <imgui.h>

using namespace Radion;

namespace
{

constexpr f32 kWorldScale = 0.1f;
constexpr f32 kSceneRadius = 75.0f;

const glm::vec3 kMinFlareColor(0.2f, 0.1f, 0.0f);
const glm::vec3 kMaxFlareColor(0.5f, 0.3f, 0.1f);
constexpr f32 kMinFlareSize = 40.0f * kWorldScale;
constexpr f32 kMaxFlareSize = 80.0f * kWorldScale;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = 0.0f;
    material.paramsDirty = true;
    return material;
}

Color toDebugColor(const glm::vec3& c)
{
    const auto channel = [](f32 v)
    {
        return static_cast<u8>(glm::clamp(v, 0.0f, 1.0f) * 255.0f);
    };
    return Color(channel(c.r), channel(c.g), channel(c.b));
}

void drawLightGizmos(GameObject* sunObject, DirectionalLight* sun, GameObject* flareObject,
                     PointLight* flareLight)
{
    if (sun && sun->active())
        DebugDraw().directionalLightGizmo(sunObject->globalPosition(), sunObject->forward(),
                                          toDebugColor(sun->color()), 6.0f, 15.0f);
    if (flareLight && flareLight->active())
        DebugDraw().pointLightGizmo(flareObject->globalPosition(), flareLight->range(),
                                    toDebugColor(flareLight->color()));
}

void drawPanel(Engine& engine)
{
    CascadeShadowSettings* settings = engine.cascadeSettings();
    Lighting* lighting = engine.lighting();
    if (!settings || !lighting)
        return;

    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360, 600), ImGuiCond_FirstUseEver);
    ImGui::Begin("Shadows");

    ImGui::Text("%d fps", engine.getWindow().getFPS());
    ImGui::Separator();

    SkySettings& sky = engine.sky();
    if (ImGui::CollapsingHeader("Sol", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::SliderFloat("Azimute", &sky.sunAzimuth, 0.0f, 360.0f);
        ImGui::SliderFloat("Elevacao", &sky.sunElevation, 2.0f, 89.0f);
        ImGui::SliderFloat("Ambiente", &sky.ambientStrength, 0.0f, 2.0f);
        ImGui::ColorEdit3("Cor ambiente", &sky.ambient.x);
    }

    if (ImGui::CollapsingHeader("Cascatas", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int count = static_cast<int>(settings->count);
        if (ImGui::SliderInt("Numero", &count, 1, static_cast<int>(MaxShadowCascades)))
            settings->count = static_cast<u32>(count);

        int resIdx = (settings->resolution == 512)    ? 0
                     : (settings->resolution == 1024) ? 1
                     : (settings->resolution == 2048) ? 2
                                                      : 3;
        const char* resNames[] = {"512", "1024", "2048", "4096"};
        if (ImGui::Combo("Resolucao", &resIdx, resNames, 4))
        {
            static const u32 resVals[] = {512, 1024, 2048, 4096};
            settings->resolution = resVals[resIdx];
        }
        ImGui::SliderFloat("Lambda", &settings->lambda, 0.0f, 1.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mistura entre divisao uniforme (0) e logaritmica (1) das cascatas");
        ImGui::SliderFloat("Far das sombras", &settings->distance, 100.0f, 3000.0f);
        ImGui::SliderFloat("Extrude do near", &settings->casterExtrusion, 0.0f, 1500.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Empurra o plano near da camara de sombra para tras, para apanhar "
                              "caster fora do frustum");
        ImGui::Checkbox("Estabilizar", &settings->stabilize);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Encaixa cada cascata numa grelha em texel para reduzir cintilacao "
                              "ao mover a camara");
        ImGui::Checkbox("Blend entre cascatas", &settings->blend);

        ShadowAtlasSettings& atlas = lighting->atlasSettings();
        ImGui::SliderFloat("Prioridade volumetricas", &atlas.volumetricPriority, 1.0f, 16.0f);
        ImGui::SliderFloat("Prioridade point", &atlas.pointPriority, 1.0f, 8.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Uma point light precisa de seis faces de cubo, cada uma a\n"
                              "cobrir 90 graus com 'tile' texels - resolucao angular pior\n"
                              "que uma spot com o mesmo tile, por isso deforma primeiro.");
        {
            static const u32 vals[] = {256, 512, 1024, 2048};
            const char* nomes[] = {"256", "512", "1024", "2048"};
            int idx = 1;
            for (int k = 0; k < 4; ++k)
                if (vals[k] == atlas.maximumTileSize)
                    idx = k;
            if (ImGui::Combo("Tile maximo", &idx, nomes, 4))
                atlas.maximumTileSize = vals[idx];
            static const u32 mins[] = {32, 64, 128, 256};
            const char* mnomes[] = {"32", "64", "128", "256"};
            int mi = 1;
            for (int k = 0; k < 4; ++k)
                if (mins[k] == atlas.minimumTileSize)
                    mi = k;
            if (ImGui::Combo("Tile minimo", &mi, mnomes, 4))
                atlas.minimumTileSize = mins[mi];
            ImGui::Text("atlas: %u tiles, %u luz(es) sem tile", lighting->tilesUsed(),
                        lighting->lightsWithoutTile());
        }

        ImGui::Separator();
        ImGui::Text("sol: %s", engine.sunShadowStatus());
        if (const RenderListStats* shadowStats = engine.shadowListStats())
            ImGui::Text("ultima cascata: %u submetidos, %u pacotes, %u/%u cortados",
                        shadowStats->submitted, shadowStats->packets, shadowStats->culledMeshes,
                        shadowStats->culledSubmeshes);
        ImGui::TextDisabled("qualidade por cascata (texels por unidade):");
        for (u32 c = 0; c < settings->count; ++c)
        {
            const f32 ext = engine.cascadeHalfExtent(c) * 2.0f;
            const f32 tpu = (ext > 0.001f) ? static_cast<f32>(settings->resolution) / ext : 0.0f;
            const ImVec4 cor = (tpu > 4.0f)   ? ImVec4(0.5f, 0.9f, 0.5f, 1)
                               : (tpu > 1.5f) ? ImVec4(0.9f, 0.8f, 0.4f, 1)
                                              : ImVec4(0.9f, 0.45f, 0.35f, 1);
            ImGui::TextColored(cor, "  %u: cobre %6.1f un  ->  %5.1f tex/un", c,
                               static_cast<double>(ext), static_cast<double>(tpu));
        }
    }

    if (ImGui::CollapsingHeader("Amostragem / bias"))
    {
        static const char* qualityNames[] = {"Hard",        "Soft Very Low", "Soft Low",
                                             "Soft Medium", "Soft High",     "Soft Ultra"};
        int qualityIdx = static_cast<int>(glm::min(settings->quality, 5u));
        if (ImGui::Combo("Qualidade", &qualityIdx, qualityNames, 6))
            settings->quality = static_cast<u32>(qualityIdx);
        ImGui::SliderFloat("Tamanho do sol (graus)", &settings->angularDiameter, 0.0f, 5.0f,
                           "%.2f");
        ImGui::SliderFloat("Blur", &settings->blur, 0.0f, 4.0f);
        ImGui::SliderFloat("Bias", &settings->bias, 0.0f, 1.0f, "%.3f");
        ImGui::SliderFloat("Normal bias", &settings->normalBias, 0.0f, 8.0f);
        ImGui::SliderFloat("Pancake", &settings->pancakeSize, 0.0f, 100.0f);
        ImGui::SliderFloat("Fade start", &settings->fadeStart, 0.0f, 1.0f);
        ImGui::SliderFloat("Opacidade", &settings->opacity, 0.0f, 1.0f);
        ImGui::Checkbox("Front-face culling na shadow pass", &settings->cullFront);
    }

    if (ImGui::CollapsingHeader("Visualizacao"))
    {
        const char* modes[] = {"Normal",
                               "Indice de cascata",
                               "So o factor de sombra",
                               "Normais",
                               "Ambiente + sombra",
                               "Rugosidade",
                               "Albedo",
                               "AO",
                               "Reflexao"};
        int debugMode = static_cast<int>(lighting->debugMode);
        if (ImGui::Combo("Modo debug", &debugMode, modes, 9))
            lighting->debugMode = static_cast<LightingDebugMode>(debugMode);

        ImGui::Checkbox("Tiled light culling", &lighting->tiled);
        ImGui::SameLine();
        ImGui::Checkbox("Heatmap", &lighting->debugTiles);
        ImGui::Checkbox("Refinamento 2.5D", &lighting->use25D);

        ImGui::Checkbox("Mostrar cascatas (mapa)", &engine.debugShowShadowCascades);
        ImGui::Checkbox("Mostrar atlas de sombras", &engine.debugShowShadowAtlas);
    }

    ImGui::Text("draws/frame: %u", engine.getGPU().stats().drawCalls);

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Shadows";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(20.0f);
    controller->setLookButton(RIGHT);

    cameraObject->setPosition(glm::vec3(0.0f, 30.0f, 55.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 6.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
    scene.setActiveCamera(camera);

    engine.setSkyCubemap("skys/cloudy_noon");

    if (CascadeShadowSettings* shadowSettings = engine.cascadeSettings())
        *shadowSettings = CascadeShadowSettings::sizedForScene(kSceneRadius);

    const MeshHandle groundMesh = assets.createPlane(150.0f, 150.0f, 50, 50, 5.0f);
    if (!groundMesh.valid())
        return 1;

    MeshRenderer* groundRenderer =
        scene.createGameObject("Ground")->addComponent<MeshRenderer>(groundMesh);
    Material groundMaterial = makeLit(glm::vec3(1.0f), 0.85f);
    groundMaterial.flags &= ~MaterialCastShadow;
    groundMaterial.textures[SlotAlbedo].texture =
        assets.loadTexture("rockwall.tga", Material::colorSpaceFor(SlotAlbedo));
    groundMaterial.textures[SlotNormal].texture =
        assets.loadTexture("rockwall_NH.tga", Material::colorSpaceFor(SlotNormal));
    groundRenderer->setMaterialOverride(0, groundMaterial);

    const MeshHandle atheneMesh = assets.createMesh(MeshDesc::fromFile("athene.mesh"));
    if (atheneMesh.valid())
    {
        const Mesh* data = assets.getMesh(atheneMesh);
        GameObject* atheneObject = scene.createGameObject("Athene");
        atheneObject->addComponent<MeshRenderer>(atheneMesh);
        atheneObject->setScale(glm::vec3(kWorldScale));
        atheneObject->setPosition(glm::vec3(0.0f, -data->bounds.min.y * kWorldScale, 0.0f));
        atheneObject->yaw(90.0f);
    }
    else
    {
        Log::error("ShadowsDemo: could not load athene.mesh");
    }

    const MeshHandle columnMesh = assets.createMesh(MeshDesc::fromFile("column.mesh"));
    if (columnMesh.valid())
    {
        const Mesh* data = assets.getMesh(columnMesh);
        constexpr f32 kSpacing = 300.0f * kWorldScale;
        const f32 columnBaseY = -data->bounds.min.y * kWorldScale;
        for (int x = -2; x <= 2; ++x)
        {
            for (int z = -2; z <= 2; ++z)
            {
                if (x == 0 && z == 0)
                    continue;
                GameObject* columnObject =
                    scene.createGameObject("Column" + std::to_string(x) + "_" + std::to_string(z));
                columnObject->addComponent<MeshRenderer>(columnMesh);
                columnObject->setScale(glm::vec3(kWorldScale));
                columnObject->setPosition(glm::vec3(x * kSpacing, columnBaseY, z * kSpacing));
            }
        }
    }
    else
    {
        Log::error("ShadowsDemo: could not load column.mesh");
    }

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    PathTrack flareTrack;
    flareTrack.addKeyframe(0.0f, glm::vec3(300.0f, 750.0f, -700.0f) * kWorldScale);
    flareTrack.addKeyframe(2.0f, glm::vec3(150.0f, 800.0f, -250.0f) * kWorldScale);
    flareTrack.addKeyframe(4.0f, glm::vec3(-150.0f, 850.0f, -100.0f) * kWorldScale);
    flareTrack.addKeyframe(6.0f, glm::vec3(-400.0f, 700.0f, -200.0f) * kWorldScale);
    flareTrack.addKeyframe(8.0f, glm::vec3(-200.0f, 700.0f, -400.0f) * kWorldScale);
    flareTrack.addKeyframe(10.0f, glm::vec3(-100.0f, 850.0f, -200.0f) * kWorldScale);
    flareTrack.addKeyframe(12.0f, glm::vec3(-100.0f, 575.0f, 180.0f) * kWorldScale);
    flareTrack.addKeyframe(14.0f, glm::vec3(0.0f, 750.0f, 300.0f) * kWorldScale);
    flareTrack.addKeyframe(16.0f, glm::vec3(100.0f, 850.0f, 100.0f) * kWorldScale);
    flareTrack.addKeyframe(18.0f, glm::vec3(250.0f, 800.0f, 0.0f) * kWorldScale);
    flareTrack.addKeyframe(20.0f, glm::vec3(300.0f, 750.0f, -700.0f) * kWorldScale);

    GameObject* flareObject = scene.createGameObject("Flare");
    PointLight* flareLight = flareObject->addComponent<PointLight>();
    flareLight->setRange(kSceneRadius * 2.0f);
    flareLight->setCastShadows(false);

    PathAnimator* flarePath = flareObject->addComponent<PathAnimator>();
    flarePath->setTrack(&flareTrack);
    flarePath->play(true);

    MeshRenderer* flareRenderer =
        flareObject->addComponent<MeshRenderer>(assets.createSphere(kMaxFlareSize * 0.5f));
    Material flareMaterial;
    flareMaterial.flags |= MaterialLit;
    flareMaterial.params.baseColor = glm::vec4(0.02f, 0.02f, 0.02f, 1.0f);
    flareMaterial.paramsDirty = true;
    flareRenderer->setMaterialOverride(0, flareMaterial);
    Material& flareMaterialRef = *const_cast<Material*>(flareRenderer->materialOverrides());

    f32 flareTime = 0.0f;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        flareTime += deltaTime;
        const f32 intensity = 0.75f + std::sin(glm::two_pi<f32>() * 0.5f * flareTime);
        const glm::vec3 flareColor =
            kMinFlareColor + (kMaxFlareColor - kMinFlareColor) * intensity;
        flareLight->setColor(flareColor);
        flareObject->setScale(
            glm::vec3((kMinFlareSize + intensity * (kMaxFlareSize - kMinFlareSize)) /
                      kMaxFlareSize));
        flareMaterialRef.params.emissive = glm::vec4(flareColor, 4.0f);
        flareMaterialRef.paramsDirty = true;

        scene.update(deltaTime);

        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        drawLightGizmos(sunObject, sun, flareObject, flareLight);
        engine.render(scene);
        drawPanel(engine);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

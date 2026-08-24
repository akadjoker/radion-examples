#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "PathAnimator.h"
#include "Scene.h"
#include "Shadows.h"

#include <imgui.h>

using namespace Radion;

namespace
{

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
    const auto channel = [](f32 v) { return static_cast<u8>(glm::clamp(v, 0.0f, 1.0f) * 255.0f); };
    return Color(channel(c.r), channel(c.g), channel(c.b));
}

// Always on, not behind a checkbox: the sun's own gizmo shows where the
// cascades point their light from, and the flare's shows the range its
// shadow atlas tile actually has to cover - both change every frame the
// path/day cycle moves them, so a static screenshot never tells the whole
// story the way watching them does.
void drawLightGizmos(GameObject* sunObject, DirectionalLight* sun, GameObject* flareObject,
                     PointLight* flareLight)
{
    if (sun && sun->active())
        DebugDraw().directionalLightGizmo(sunObject->globalPosition(), sunObject->forward(),
                                          toDebugColor(sun->color()), 60.0f, 150.0f);
    if (flareLight && flareLight->active())
        DebugDraw().pointLightGizmo(flareObject->globalPosition(), flareLight->range(),
                                    toDebugColor(flareLight->color()));
}

void drawPanel(Engine& engine, glm::vec3& flareMinColor, glm::vec3& flareMaxColor, f32 flareRange,
               f32& bumpStrength, PathAnimator& flarePath)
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
            ImGui::SetTooltip("Empurra o plano near da camara de sombra para tras, para apanhar caster fora do frustum");
        ImGui::Checkbox("Estabilizar", &settings->stabilize);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Encaixa cada cascata numa grelha em texel para reduzir cintilacao ao mover a camara");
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
                        shadowStats->submitted, shadowStats->packets,
                        shadowStats->culledMeshes, shadowStats->culledSubmeshes);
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

    if (ImGui::CollapsingHeader("Farol (luz a oscilar)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::ColorEdit3("Cor minima", &flareMinColor.x);
        ImGui::ColorEdit3("Cor maxima", &flareMaxColor.x);
        ImGui::Text("Alcance: %.0f", static_cast<double>(flareRange));

        bool playing = flarePath.playing();
        if (ImGui::Checkbox("Trajeto ligado", &playing))
            playing ? flarePath.play(true) : flarePath.pause();
        f32 speed = flarePath.speed();
        if (ImGui::SliderFloat("Velocidade do trajeto", &speed, 0.0f, 4.0f))
            flarePath.setSpeed(speed);
        const PathTrack* track = flarePath.track();
        ImGui::Text("t = %.1f / %.1f", static_cast<double>(flarePath.time()),
                    static_cast<double>(track ? track->duration() : 0.0f));
    }

    if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::SliderFloat("Forca do bump", &bumpStrength, 0.0f, 3.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Escala o normal map (chao, estatua, colunas) - surface.w em\n"
                              "Material.h, uNormalStrength em lit.frag");
    }

    if (ImGui::CollapsingHeader("Visualizacao"))
    {
        const char* modes[] = {"Normal", "Indice de cascata", "So o factor de sombra", "Normais",
                               "Ambiente + sombra", "Rugosidade", "Albedo", "AO", "Reflexao"};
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
    controller->setMoveSpeed(200.0f);
    controller->setLookButton(RIGHT);
    // The reference's own scene is built at its asset's native scale -
    // columns 300 units apart on a 1500x1500 floor - not the tens-of-units
    // scale most of this engine's other demos use. The camera has to start
    // far enough back to see any of that, or the first frame is a column
    // filling the whole view from a foot away.
    cameraObject->setPosition(glm::vec3(0.0f, 250.0f, 900.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 80.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 1.0f, 4000.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.95f, 0.85f));
    sun->setCastShadows(true);

    // The reference sets ambient to pure black - everything not directly lit
    // goes dark, so the warm stone texture under the key light is the only
    // colour in the image. The engine's own default ambient is a blue sky
    // bounce (0.12, 0.16, 0.24) meant for a generic outdoor scene; left as
    // is, it tints every shadowed surface blue instead of dark, which is
    // exactly the "why is this blue and the reference brown" difference.
    engine.sky().ambient = glm::vec3(0.05f, 0.045f, 0.04f);
    engine.sky().ambientStrength = 0.6f;
    engine.sky().automaticSun = false;

    // The reference uses an actual skybox (a cloudy/stormy cubemap), not a
    // procedural gradient - there is no stormy set among this project's own
    // skies, so cloudy_noon is the closest match already on disk.
    engine.setSkyCubemap("skys/cloudy_noon");

    // The engine's own cascade defaults are tuned for the tens-of-units
    // scale most demos use; this scene's columns sit up to ~850 units from
    // the origin, so the shadow far plane has to reach that far or the grid
    // is unshadowed past the first ring.
    if (CascadeShadowSettings* shadowSettings = engine.cascadeSettings())
    {
        shadowSettings->distance = 2000.0f;
        shadowSettings->casterExtrusion = 800.0f;
        // The engine's receiver bias scales with the cascade depth range; at
        // this scene's scale (distance 2000) the default 0.1 becomes metres
        // of offset and eats every shadow. Scaled down to match.
        shadowSettings->bias = 0.01f;
    }

    // Floor: the same rock texture as the columns, not a flat grey - the
    // reference gives its plane and its columns the identical material
    // (BASIC_ROCKWALL_MATERIAL), and a plain colour here is what a flat,
    // untextured slab under a stack of properly-textured columns comes from.
    // 1500x1500, 50x50 segments, 5x5 UV tiles - the reference's own
    // createPlane() call, not a guessed tiling.
    const MeshHandle groundMesh = assets.createPlane(1500.0f, 1500.0f, 50, 50, 5.0f);
    if (!groundMesh.valid())
        return 1;



    MeshRenderer* groundRenderer =
        scene.createGameObject("Ground")->addComponent<MeshRenderer>(groundMesh);
    Material groundMaterial = makeLit(glm::vec3(1.0f), 0.85f);
    groundMaterial.textures[SlotAlbedo].texture =
        assets.loadTexture("rockwall.tga", Material::colorSpaceFor(SlotAlbedo));
    groundMaterial.textures[SlotNormal].texture =
        assets.loadTexture("rockwall_NH.tga", Material::colorSpaceFor(SlotNormal));
    groundRenderer->setMaterialOverride(0, groundMaterial);
    Material& groundMaterialRef = *const_cast<Material*>(groundRenderer->materialOverrides());

    // The statue. athene.material's one block matches the mesh's one
    // submesh positionally - MaterialManager::load() replaces meshData.
    // materials by file order, not by name.
    MeshHandle atheneMesh;
    MeshData atheneData;
    if (assets.importMesh("athene.mesh", atheneData))
    {
        MaterialManager::getSingleton().load("athene.material", atheneData.materials);
        assets.recalculateTangents(atheneData);
        assets.computeBounds(atheneData);
        assets.computeSubMeshBounds(atheneData);
        atheneMesh = assets.createMesh(atheneData);
        if (atheneMesh.valid())
        {
            GameObject* atheneObject = scene.createGameObject("Athene");
            atheneObject->addComponent<MeshRenderer>(atheneMesh);
            atheneObject->setPosition(glm::vec3(0.0f, -atheneData.bounds.min.y, 0.0f));
            atheneObject->yaw(90.0f);
        }
    }
    else
    {
        Log::error("ShadowsDemo: could not import athene.mesh");
    }

    // Columns: a 5x5 grid 300 units apart, the centre left empty for the
    // statue - matching the reference's own layout, not an arbitrary ring.
    MeshHandle columnMesh;
    MeshData columnData;
    if (assets.importMesh("column.mesh", columnData))
    {
        MaterialManager::getSingleton().load("column.material", columnData.materials);
        assets.recalculateTangents(columnData);
        assets.computeBounds(columnData);
        assets.computeSubMeshBounds(columnData);
        columnMesh = assets.createMesh(columnData);
        if (columnMesh.valid())
        {
            constexpr f32 kSpacing = 300.0f;
            const f32 columnBaseY = -columnData.bounds.min.y;
            for (int x = -2; x <= 2; ++x)
            {
                for (int z = -2; z <= 2; ++z)
                {
                    if (x == 0 && z == 0)
                        continue;
                    GameObject* columnObject = scene.createGameObject(
                        "Column" + std::to_string(x) + "_" + std::to_string(z));
                    columnObject->addComponent<MeshRenderer>(columnMesh);
                    columnObject->setPosition(
                        glm::vec3(x * kSpacing, columnBaseY, z * kSpacing));
                }
            }
        }
    }
    else
    {
        Log::error("ShadowsDemo: could not import column.mesh");
    }


    PathTrack flareTrack;
    flareTrack.addKeyframe(0.0f, {300.0f, 300.0f, -300.0f});
    flareTrack.addKeyframe(2.0f, {150.0f, 320.0f, -100.0f});
    flareTrack.addKeyframe(4.0f, {-150.0f, 340.0f, -40.0f});
    flareTrack.addKeyframe(6.0f, {-400.0f, 280.0f, -80.0f});
    flareTrack.addKeyframe(8.0f, {-200.0f, 280.0f, -160.0f});
    flareTrack.addKeyframe(10.0f, {-100.0f, 340.0f, -80.0f});
    flareTrack.addKeyframe(12.0f, {-100.0f, 230.0f, 70.0f});
    flareTrack.addKeyframe(14.0f, {0.0f, 300.0f, 120.0f});
    flareTrack.addKeyframe(16.0f, {100.0f, 340.0f, 40.0f});
    flareTrack.addKeyframe(18.0f, {250.0f, 320.0f, 0.0f});
    flareTrack.addKeyframe(20.0f, {300.0f, 300.0f, -300.0f});

    GameObject* flareObject = scene.createGameObject("Flare");
    PointLight* flareLight = flareObject->addComponent<PointLight>();
    flareLight->setRange(500.0f);
    flareLight->setCastShadows(false);
    flareObject->setPosition(glm::vec3(300.0f, 300.0f, -300.0f));

    PathAnimator* flarePath = flareObject->addComponent<PathAnimator>();
    flarePath->setTrack(&flareTrack);
    flarePath->play(true);

    const MeshHandle flareMesh = assets.createSphere(8.0f, 12, 16);
    MeshRenderer* flareRenderer = flareObject->addComponent<MeshRenderer>(flareMesh);
    Material flareMaterial;
    flareMaterial.flags |= MaterialLit;
    flareMaterial.params.baseColor = glm::vec4(0.02f, 0.02f, 0.02f, 1.0f);
    flareMaterial.params.emissive = glm::vec4(1.0f, 0.8f, 0.4f, 4.0f);
    flareMaterial.paramsDirty = true;
    flareRenderer->setMaterialOverride(0, flareMaterial);
    Material& flareMaterialRef = *const_cast<Material*>(flareRenderer->materialOverrides());

    glm::vec3 flareMinColor(0.4f, 0.1f, 0.0f);
    glm::vec3 flareMaxColor(1.0f, 0.9f, 0.5f);
    f32 flareTime = 0.0f;
    f32 bumpStrength = 1.0f;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
      //  sunObject->lookAt(-engine.sky().sunDirection);

        // surface.w is the normal map's strength (see uNormalStrength in
        // lit.frag) - one slider drives it on every normal-mapped material
        // in the scene, ground included.
        groundMaterialRef.params.surface.w = bumpStrength;
        groundMaterialRef.paramsDirty = true;
        if (Mesh* mesh = assets.getMesh(atheneMesh))
            for (Material& material : mesh->materials)
            {
                material.params.surface.w = bumpStrength;
                material.paramsDirty = true;
            }
        if (Mesh* mesh = assets.getMesh(columnMesh))
            for (Material& material : mesh->materials)
            {
                material.params.surface.w = bumpStrength;
                material.paramsDirty = true;
            }

        // Same wibble idea as the reference: a light that pulses between two
        // colours, its marker following along.
        flareTime += deltaTime;
        const f32 t = (std::sin(flareTime * 3.0f) + 1.0f) * 0.5f;
        const glm::vec3 flareColor = glm::mix(flareMinColor, flareMaxColor, t);
        flareLight->setColor(flareColor);
        flareLight->setIntensity(1.5f + t * 2.0f);
        flareMaterialRef.params.emissive = glm::vec4(flareColor, 3.0f + t * 4.0f);
        flareMaterialRef.paramsDirty = true;

        scene.update(deltaTime);
        drawLightGizmos(sunObject, sun, flareObject, flareLight);
        engine.render(scene);

        drawPanel(engine, flareMinColor, flareMaxColor, 500.0f, bumpStrength, *flarePath);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Landscape.h"
#include "Light.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

// No image anywhere: Perlin gives the rolling base, Voronoi cuts sharp-edged
// ridges into it, and the spiral in Landscape::update() keeps building new
// chunks forever as the camera moves - there is no "edge of the world" to
// reach, unlike landscape_procedural's sibling demo (Raid.png) which only
// covers one authored patch.
//
// The frequency/weight defaults below are the modifier struct's own
// (frequency 0.0008 = scale 1250, weight 0.5, Voronoi's shape/fade/falloff
// from wiTerrain.h) - nothing tuned here, since no reference demo configures
// these two together to copy from.
void buildModifiers(Landscape& landscape)
{
    Landscape::Modifier base;
    base.kind = Landscape::Modifier::Kind::Perlin;
    base.blend = Landscape::Modifier::Blend::Normal;
    landscape.modifiers.push_back(base);

    Landscape::Modifier ridges;
    ridges.kind = Landscape::Modifier::Kind::Voronoi;
    ridges.blend = Landscape::Modifier::Blend::Additive;
    ridges.weight = 0.35f;
    ridges.setScale(2500.0f);
    landscape.modifiers.push_back(ridges);
}

void drawLandscapePanel(Landscape& landscape)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 520), ImGuiCond_FirstUseEver);
    ImGui::Begin("Landscape");

    if (!ImGui::CollapsingHeader("Terreno (chunks)", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::End();
        return;
    }

    Material& material = landscape.material();
    bool active = landscape.active();
    bool shadows = (material.flags & MaterialCastShadow) != 0;
    if (ImGui::Checkbox("Activo##chunks", &active))
        landscape.setActive(active);
    ImGui::SameLine();
    if (ImGui::Checkbox("Sombras##chunks", &shadows))
        material.flags = shadows ? (material.flags | MaterialCastShadow)
                                 : (material.flags & ~MaterialCastShadow);

    ImGui::Separator();
    ImGui::Text("Chunks: %u totais, %u visiveis, %u com declive", landscape.chunkCount(),
                landscape.visibleChunkCount(), landscape.shadowChunkCount());
    ImGui::Text("Triangulos: %u", landscape.triangleCount());
    ImGui::Text("Geracao: %u chunks em %.2f ms (orcamento %.0f ms)", landscape.builtLastFrame(),
                static_cast<double>(landscape.lastBuildMilliseconds()),
                static_cast<double>(landscape.config.generationBudgetMs));
    if (landscape.pendingInvalidations() > 0)
        ImGui::Text("Fila de invalidacao: %u", landscape.pendingInvalidations());

    ImGui::Text("LODs em uso:");
    for (u32 lod = 0; lod < landscape.lodCount() && lod < 8; ++lod)
        if (landscape.lodHistogram(lod) > 0)
        {
            ImGui::SameLine();
            ImGui::Text("%u:%u", lod, landscape.lodHistogram(lod));
        }

    ImGui::Separator();
    Landscape::Config& config = landscape.config;
    ImGui::SliderInt("Distancia (aneis)", reinterpret_cast<int*>(&config.generationRadius), 1, 24);
    ImGui::SliderFloat("Orcamento (ms)", &config.generationBudgetMs, 1.0f, 16.0f, "%.0f");
    // Following the camera is what makes this "automatic": every frame the
    // spiral re-centres on wherever the camera is now and generates whatever
    // ring of chunks is missing, unbounded.
    ImGui::Checkbox("Seguir a camara", &config.centreToCamera);
    ImGui::SameLine();
    ImGui::Checkbox("Remover distantes", &config.removal);

    ImGui::Separator();
    bool invalidate = false;
    invalidate |= ImGui::SliderFloat("Nivel do fundo", &config.bottomLevel, -200.0f, 0.0f, "%.0f");
    invalidate |= ImGui::SliderFloat("Nivel do topo", &config.topLevel, 20.0f, 600.0f, "%.0f");
    invalidate |= ImGui::SliderFloat("Regiao 1 (declive)", &config.slopeThreshold, 0.0f, 2.0f, "%.2f");
    invalidate |=
        ImGui::SliderFloat("Regiao 2 (alt. baixa)", &config.lowAltitudeThreshold, 0.0f, 8.0f, "%.2f");
    invalidate |= ImGui::SliderFloat("Regiao 3 (alt. alta)", &config.highAltitudeThreshold, 0.0f,
                                     16.0f, "%.2f");

    for (usize i = 0; i < landscape.modifiers.size(); ++i)
    {
        Landscape::Modifier& modifier = landscape.modifiers[i];
        const char* name = modifier.kind == Landscape::Modifier::Kind::Perlin ? "Perlin"
                          : modifier.kind == Landscape::Modifier::Kind::Voronoi ? "Voronoi"
                                                                                : "Heightmap";
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("Modificador %d: %s", static_cast<int>(i), name);
        invalidate |= ImGui::Checkbox("Activo", &modifier.enabled);
        ImGui::SameLine();
        invalidate |= ImGui::SliderFloat("Peso", &modifier.weight, 0.0f, 1.0f, "%.2f");
        f32 scale = 1.0f / modifier.frequency;
        if (ImGui::SliderFloat("Escala", &scale, 20.0f, 5000.0f, "%.0f"))
        {
            modifier.setScale(scale);
            invalidate = true;
        }
        if (modifier.kind == Landscape::Modifier::Kind::Voronoi)
        {
            invalidate |= ImGui::SliderFloat("Forma", &modifier.shape, 0.1f, 2.0f, "%.2f");
            invalidate |= ImGui::SliderFloat("Fronteira", &modifier.fade, 0.5f, 6.0f, "%.2f");
        }
        ImGui::PopID();
    }
    if (invalidate)
        landscape.invalidateAll();

    if (ImGui::Button("Recomecar (nova seed)"))
    {
        config.seed = (config.seed * 1103515245u + 12345u) % 100000u;
        landscape.restart();
    }

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig engineConfig;
    engineConfig.title = "Radion Landscape - Procedural";
    if (!engine.initialize(engineConfig))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/textures");
    files.addSearchPath(assetDirectory + "/textures/landscape");
    files.addSearchPath(assetDirectory + "/shaders");

    Scene scene;

    GameObject* landscapeObject = scene.createGameObject("Landscape");
    Landscape* landscape = landscapeObject->addComponent<Landscape>();

    AssetManager& assets = Assets();
    SamplerDesc sampler;
    sampler.filter = Filter::Anisotropic;
    sampler.anisotropy = 16.0f;
    sampler.wrapU = Wrap::Repeat;
    sampler.wrapV = Wrap::Repeat;
    const SamplerHandle terrainSampler = assets.getSampler(sampler);

    // The four region weights LandscapeAlbedo() blends by (slope, altitude)
    // ride the same four texture slots an ordinary Lit material would use for
    // colour/normal/roughness/detail, at SlotAlbedo..SlotDetail - not four
    // fresh bindings of their own.
    const char* regionFiles[] = {"base.jpg", "slope.jpg", "low_altitude.jpg",
                                 "high_altitude.jpg"};
    const MaterialSlot regionSlots[] = {SlotAlbedo, SlotNormal, SlotSurface, SlotDetail};
    for (u32 i = 0; i < 4; ++i)
    {
        MaterialTexture& texture = landscape->material().textures[regionSlots[i]];
        texture.texture = assets.loadTexture(regionFiles[i], ColorSpace::sRGB, true);
        texture.sampler = terrainSampler;
    }
    // Repurposed as the region textures' tiling scale under
    // MaterialLandscape - see the comment on LandscapeAlbedo() in lit.frag.
    // 1/32: one texture repeat every 32 world units.
    landscape->material().params.surface.z = 1.0f / 32.0f;
    // No colour map in this demo - there is no authored image to drape, only
    // the procedural region blend.

    landscape->config.generationRadius = 10;
    landscape->config.seed = 3926;
    buildModifiers(*landscape);
    landscape->restart();

    // The sky owns the sun's direction; the light is re-pointed at it every
    // frame in the loop below. environmentForFrame() takes the shading
    // direction from this light whenever one exists, so pointing it once here
    // and never again freezes the sun: the Sky panel would move the sky and
    // nothing under it.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setIntensity(1.0f);
    sun->setCastShadows(true);

    // Same framing formula as the authored demo, from the generation radius
    // and chunk size rather than a guessed number - it still means something
    // once generationRadius changes at runtime.
    const f32 chunkSpan =
        static_cast<f32>(Landscape::ChunkWidth - 1) * landscape->config.chunkScale;
    const glm::vec3 sceneCenter(0.0f, landscape->config.topLevel * 0.25f, 0.0f);
    const f32 sceneRadius =
        chunkSpan * static_cast<f32>(landscape->config.generationRadius + 1);

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(180.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(sceneCenter +
                              glm::vec3(sceneRadius * 0.55f, sceneRadius * 0.08f, 0.0f));
    cameraObject->lookAt(sceneCenter);
    camera->setPerspective(65.0f, 16.0f / 9.0f, 1.0f, sceneRadius * 3.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // The sky owns the sun; the light follows it, so shading, the shadow
        // cascades and the sky's own disc can never point different ways.
        sunObject->lookAt(-engine.sky().sunDirection);

        scene.update(deltaTime);
        engine.render(scene);

        drawLandscapePanel(*landscape);

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

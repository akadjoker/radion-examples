 
#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "EngineSettings.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"

#include "Lighting.h"
#include "LensFlarePass.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "Scene.h"
#include "Shadows.h"
#include "VolumetricPass.h"

#include <imgui.h>
#include <glad/glad.h>

using namespace Radion;

namespace
{

void drawLightGizmo(GameObject* sunObject, DirectionalLight* sun, f32 sceneRadius)
{
    const auto toColor = [](const glm::vec3& c)
    {
        const auto channel = [](f32 v)
        { return static_cast<u8>(glm::clamp(v, 0.0f, 1.0f) * 255.0f); };
        return Color(channel(c.r), channel(c.g), channel(c.b));
    };

    if (sun && sun->active())
        DebugDraw().directionalLightGizmo(sunObject->globalPosition(), sunObject->forward(),
                                          toColor(sun->color()), sceneRadius * 0.02f,
                                          sceneRadius * 0.12f);
}

// Same panel as the Sponza and playground demos: one CSM tuning surface
// reused wherever cascade shadows need tuning, so a fix made while looking
// at one scene reads the same way in the others.
void drawCsmPanel(Engine& engine, const std::string& settingsFile, f32 sceneRadius,
                  bool& showLightGizmos, DirectionalLight* sun)
{
    CascadeShadowSettings* settings = engine.cascadeSettings();
    Lighting* lighting = engine.lighting();
    if (!settings || !lighting)
        return;

    ImGui::SetNextWindowPos(ImVec2(400, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340, 420), ImGuiCond_FirstUseEver);
    ImGui::Begin("CSM (sol)");

    ImGui::Text("%d fps  |  raio da cena ~ %.0f un.", engine.getWindow().getFPS(),
                static_cast<double>(sceneRadius));
    // The main Profiler panel's Submitted/Culled/Packets is always the
    // camera's own list - the shadow cascades build (and cull) a completely
    // separate one that never reaches that panel. This is that list's own
    // numbers instead, last cascade drawn this frame only (see
    // ShadowPass::lastCascadeStats()).
    if (const RenderListStats* shadowStats = engine.shadowListStats())
        ImGui::Text("cascata: submetidas %u, cortadas %u/%u, packets %u", shadowStats->submitted,
                    shadowStats->culledMeshes, shadowStats->culledSubmeshes, shadowStats->packets);
    ImGui::Separator();

    if (ImGui::CollapsingHeader("Cascatas", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (sun)
        {
            // ShadowPass::execute() looks for a directional RenderLight with
            // this flag set and returns immediately without it - no cascade
            // build, no depth draws, nothing. Sun keeps lighting the scene,
            // just without a shadow.
            bool shadowsActive = sun->castsShadows();
            if (ImGui::Checkbox("Activo (sombras do sol)", &shadowsActive))
                sun->setCastShadows(shadowsActive);
        }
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
        ImGui::SliderFloat("Lambda (log<->uniforme)", &settings->lambda, 0.0f, 1.0f);
        ImGui::SliderFloat("Far das sombras", &settings->distance, 20.0f, sceneRadius * 2.5f);
        ImGui::SliderFloat("Extrude do near", &settings->casterExtrusion, 0.0f, sceneRadius * 3.0f);
        ImGui::Checkbox("Estabilizar (esfera + snap a texel)", &settings->stabilize);
        ImGui::Checkbox("Blend entre cascatas", &settings->blend);
    }

    if (ImGui::CollapsingHeader("Sampling / bias", ImGuiTreeNodeFlags_DefaultOpen))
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

    if (ImGui::CollapsingHeader("Visualizacao", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Ver cascatas (canto inf. esquerdo)", &engine.debugShowShadowCascades);
        ImGui::Checkbox("Ver atlas (canto inf. direito)", &engine.debugShowShadowAtlas);
        ImGui::Checkbox("Gizmo do sol (G)", &showLightGizmos);
        ImGui::Checkbox("Tiled light culling", &lighting->tiled);
        ImGui::SameLine();
        ImGui::Checkbox("Heatmap", &lighting->debugTiles);
    }

    ImGui::Separator();
    if (ImGui::Button("Auto (raio da cena)"))
        *settings = CascadeShadowSettings::sizedForScene(sceneRadius);
    ImGui::SameLine();
    if (ImGui::Button("Guardar settings"))
        EngineSettings::save(engine, settingsFile);
    ImGui::SameLine();
    if (ImGui::Button("Repor"))
        EngineSettings::load(engine, settingsFile);
    ImGui::TextDisabled("%s", settingsFile.c_str());

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Bistro";
    if (!engine.initialize(config))
        return 1;


    Log::setMode(LogMode::Verbose);

    FileSystem& files = FileSystem::getSingleton();
 
    files.addSearchPath(RADION_ASSET_DIR);
    files.addSearchPath(RADION_ASSET_DIR "/shaders");
    files.addSearchPath(RADION_ASSET_DIR "/textures");
    files.addSearchPath(BISTRO_ASSET_DIR);
    files.addSearchPath(BISTRO_ASSET_DIR "/Textures");

    AssetManager& assets = Assets();

    MeshData bistroData;
    const char* meshFile = "extrior.rstm";
    const char* materialFile = "extrior.mat";
    if (!assets.importMesh(meshFile, bistroData))
    {
        Log::error("BistroDemo: could not load %s", meshFile);
        return 1;
    }

    // MaterialManager::load() replaces the material list POSITIONALLY, by the
    // order materials appear in the file - extrior.mat was exported from the
    // same exterior.fbx as extrior.rmesh in the same run, so the order
    // agrees.
    MaterialManager::getSingleton().load(materialFile, bistroData.materials);

    assets.computeBounds(bistroData);

    // The exporter fuses geometry by material, so a handful of submeshes each
    // span the whole exterior - splits each oversized one into spatially
    // local pieces over the same shared index buffer before the BVH ever
    // sees it. Computes submesh bounds itself at the end, so no separate
    // computeSubMeshBounds() call is needed here.
    assets.splitSubMeshes(bistroData);

    MeshHandle bistroMesh = assets.createMesh(bistroData);
    if (!bistroMesh.valid())
    {
        Log::error("BistroDemo: GPU upload failed for extrior.rmesh");
        return 1;
    }

    Scene scene;
    GameObject* bistroObject = scene.createGameObject("Bistro");
    bistroObject->addComponent<MeshRenderer>(bistroMesh);
    bistroObject->setStatic(true);
    scene.rebuildStaticIndex();
 

    const glm::vec3 sceneCenter = bistroData.bounds.center();
    const f32 sceneRadius = glm::max(bistroData.bounds.radius(), 1.0f);
    Log::info("BistroDemo: bounds min(%.1f,%.1f,%.1f) max(%.1f,%.1f,%.1f) center(%.1f,%.1f,%.1f) "
             "radius %.1f",
             static_cast<double>(bistroData.bounds.min.x),
             static_cast<double>(bistroData.bounds.min.y),
             static_cast<double>(bistroData.bounds.min.z),
             static_cast<double>(bistroData.bounds.max.x),
             static_cast<double>(bistroData.bounds.max.y),
             static_cast<double>(bistroData.bounds.max.z), static_cast<double>(sceneCenter.x),
             static_cast<double>(sceneCenter.y), static_cast<double>(sceneCenter.z),
             static_cast<double>(sceneRadius));

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(sceneRadius * 0.15f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(sceneCenter + glm::vec3(0.0f, sceneRadius * 0.25f, sceneRadius * 0.9f));
    cameraObject->lookAt(sceneCenter + glm::vec3(0.0f, sceneRadius * 0.1f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, sceneRadius * 8.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 45.0f;
    engine.sky().updateSun();

    sunObject->lookAt(-engine.sky().sunDirection);

    engine.postProcess().setEnabled(PostEffect::Bloom, true);
    if (LensFlarePass* flare = engine.lensFlare())
        flare->enabled = true;

    const std::string settingsFile = files.prefPath("Radion", "Bistro") + "bistro.settings.json";
    const std::string cameraFile = files.prefPath("Radion", "Bistro") + "bistro.camera.json";
    scene.loadCamera(cameraFile); // no-op (keeps the spawn point above) if there is none yet
    if (CascadeShadowSettings* settings = engine.cascadeSettings())
    {
        *settings = CascadeShadowSettings::sizedForScene(sceneRadius);
        // sizedForScene() caps distance at 2000 units - a fit for the
        // engine's other (much smaller) demos, but Bistro's own radius is
        // already past that cap, so every cascade would stop short of
        // ground the camera can actually see. Bistro is the one scene that
        // needs the cap lifted, not the shared helper.
        settings->distance = glm::clamp(sceneRadius * 1.2f, 40.0f, sceneRadius * 2.0f);
        settings->casterExtrusion = settings->distance * 1.5f;
    }
    EngineSettings::load(engine, settingsFile);

    bool showLightGizmos = false;
    bool showBvhBounds = false;
    u32 diagnosticFrame = 0;

    while (engine.update())
    {
        Platform::Window& window = engine.getWindow();
        scene.update(glm::min(window.getDeltaTime(), 0.1f));

        // The sun object only ever exists to carry a direction for the
        // renderer's shadow/lighting path - keeping it pointed at the sky's
        // own sun is what makes the shadows and the sky agree.
        sunObject->lookAt(-engine.sky().sunDirection);

        // Must run before engine.render() - DebugDraw's list is cleared at
        // the top of engine.update() and drawn inside render(); emitting
        // after render() misses this frame's pass silently.
        if (showBvhBounds)
            scene.staticIndex().debugDraw();

        engine.render(scene);
        if (++diagnosticFrame == 120)
        {
            std::vector<u8> pixels(170u * 170u * 4u);
            for (u32 cascade = 0; cascade < 4; ++cascade)
            {
                glReadPixels(8 + static_cast<GLint>(cascade) * 176,
                             static_cast<GLint>(window.getHeight()) - 178, 170, 170, GL_RGBA,
                             GL_UNSIGNED_BYTE, pixels.data());
                u8 minimum = 255;
                u8 maximum = 0;
                for (usize pixel = 0; pixel < pixels.size(); pixel += 4)
                {
                    minimum = glm::min(minimum, pixels[pixel]);
                    maximum = glm::max(maximum, pixels[pixel]);
                }
                Log::info("DIAG cascade %u screen range %u..%u", cascade,
                          static_cast<u32>(minimum), static_cast<u32>(maximum));
            }
            pixels.resize(1200u * 700u * 4u);
            glReadPixels(200, 150, 1200, 700, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            u8 minimum = 255;
            u8 maximum = 0;
            u64 total = 0;
            for (usize pixel = 0; pixel < pixels.size(); pixel += 4)
            {
                minimum = glm::min(minimum, pixels[pixel]);
                maximum = glm::max(maximum, pixels[pixel]);
                total += pixels[pixel];
            }
            Log::info("DIAG shadow factor range %u..%u avg %.1f", static_cast<u32>(minimum),
                      static_cast<u32>(maximum),
                      static_cast<double>(total) / static_cast<double>(1200u * 700u));
        }

        if (Input::isKeyPressed(KEY_G) && !ImGui::GetIO().WantCaptureKeyboard)
            showLightGizmos = !showLightGizmos;
        if (showLightGizmos)
            drawLightGizmo(sunObject, sun, sceneRadius);

        ImGui::Begin("Radion BistroDemo");
        ImGui::Text("%d FPS", window.getFPS());
        // Vsync is on by default (Window.cpp), which pins the frame to the
        // monitor's refresh - with it on, FPS says nothing about how much
        // work a change removed, because the frame simply waits.
        static bool vsync = true;
        if (ImGui::Checkbox("vsync", &vsync))
            window.setVSync(vsync);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Turn off before comparing FPS between settings - capped at the "
                              "refresh rate, FPS cannot show a saving.");

        // Where the frame actually goes. "Forward submit" is the per-packet
        // pipeline/params/texture binding cost - the thing a single-material
        // fast path would remove, as opposed to the shading itself.
        if (ImGui::CollapsingHeader("Profiler", ImGuiTreeNodeFlags_DefaultOpen))
            engine.drawProfilerContents();

        if (Lighting* lighting = engine.lighting())
        {
            static const char* shadingModes[] = {
                "Lit",            "Cascade index", "Shadow factor",      "Normals",
                "Ambient+shadow", "Roughness",     "Albedo",             "Ambient occlusion",
                "Env reflection", "Fast shaded"};
            int shadingMode = static_cast<int>(lighting->debugMode);
            if (shadingMode >= IM_ARRAYSIZE(shadingModes))
                shadingMode = 0;
            if (ImGui::Combo("Shading", &shadingMode, shadingModes, IM_ARRAYSIZE(shadingModes)))
                lighting->debugMode = static_cast<LightingDebugMode>(shadingMode);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Fast shaded returns before every texture fetch, shadow lookup "
                                  "and light loop - compare it against Lit in the Profiler above "
                                  "to see how much of the frame is shading and how much is "
                                  "submission.");
        }
        ImGui::Text("%zu submeshes, %zu materiais", bistroData.submeshes.size(),
                    bistroData.materials.size());
        ImGui::Text("entradas BVH: %zu", scene.staticIndex().entryCount());
        ImGui::Text("hits no frustum: %zu", scene.lastStaticHitCount());
        ImGui::Text("candidatos de oclusao testados: %zu", scene.lastOcclusionCandidateCount());
        ImGui::Text("raio da cena ~ %.0f un.", static_cast<double>(sceneRadius));

        if (ImGui::CollapsingHeader("Camara", ImGuiTreeNodeFlags_DefaultOpen))
        {
            // Fixed viewpoint to compare - the FPS panel above is only
            // meaningful frame-to-frame from the same spot.
            if (ImGui::Button("Guardar camara"))
                scene.saveCamera(cameraFile);
            ImGui::SameLine();
            if (ImGui::Button("Carregar camara"))
                scene.loadCamera(cameraFile);
        }

        if (ImGui::CollapsingHeader("SceneBVH", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const SceneBVH::Stats& bvhStats = scene.staticIndex().stats();
            ImGui::Text("%u submeshes estaticas, %u nos", bvhStats.entryCount, bvhStats.nodeCount);
            ImGui::Text("este frame: %u nos visitados, %u submeshes aceites", bvhStats.nodesVisited,
                        bvhStats.entriesAccepted);
            ImGui::Checkbox("Ver caixas do BVH", &showBvhBounds);

            // Same fixed viewpoint (see "Guardar camara" above), toggled here
            // instead of restarting the demo - the point is comparing FPS
            // with/without, not testing that a restart still builds it.
            bool staticCullingEnabled = scene.staticCullingEnabled();
            if (ImGui::Checkbox("BVH activo (desactivar = loop linear)", &staticCullingEnabled))
                scene.setStaticCullingEnabled(staticCullingEnabled);

            bool planar = engine.passEnabled(RenderPassPlanarReflections);
            if (ImGui::Checkbox("Reflexao planar (passe espelhado)", &planar))
                engine.setPassEnabled(RenderPassPlanarReflections, planar);
            ImGui::Text("passe de reflexao pedido por: %s",
                        engine.reflectionSource());
            ImGui::SetItemTooltip("O passe espelhado renderiza a cena inteira uma segunda vez. "
                                  "'none' e o que uma cena sem espelho, agua ou oceano devia "
                                  "mostrar - qualquer outra coisa aqui esta a pagar por um "
                                  "render completo.");

            bool occlusionEnabled = scene.occlusionQueryEnabled();
            if (ImGui::Checkbox("Oclusao (hardware query)", &occlusionEnabled))
                scene.setOcclusionQueryEnabled(occlusionEnabled);
            ImGui::SetItemTooltip("Le o resultado de um frame anterior antes de decidir saltar o "
                                  "Forward de uma entrada. Precisa do BVH activo. A leitura nao "
                                  "espera pelo GPU: o resultado vem de um buffer escrito ha "
                                  "alguns frames. O custo esta nos scopes GPU 'Occlusion draw' e "
                                  "'Occlusion resolve'; o ganho esta no scope 'Forward'.");

            int stagger = static_cast<int>(scene.occlusionStagger());
            if (ImGui::SliderInt("Queries por N frames", &stagger, 1, 8))
                scene.setOcclusionStagger(static_cast<u32>(stagger));
            ImGui::SetItemTooltip("1 mede tudo em todos os frames. Acima disso o custo das "
                                  "queries divide-se por N, mas o veredicto envelhece N frames "
                                  "e o pop-in ao mexer a camara aumenta.");
            ImGui::Text("queries %u | resultados %u | em voo %u",
                        scene.lastOcclusionQueryCount(), scene.lastOcclusionResultCount(),
                        scene.lastOcclusionPendingCount());
            ImGui::SetItemTooltip("'em voo' alto com 'queries' quase a zero significa que os "
                                  "resultados nao estao a ser consumidos e os veredictos estao "
                                  "congelados.");
        }

        if (ImGui::CollapsingHeader("Passes", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (LensFlarePass* flare = engine.lensFlare())
            {
                ImGui::Checkbox("Lens flare", &flare->enabled);
                ImGui::SameLine();
                ImGui::Checkbox("Oclusao (debug)", &flare->debugOcclusion);
            }
            if (VolumetricPass* volumetric = engine.volumetric())
            {
                ImGui::Checkbox("Volumetrico (god rays)", &volumetric->sunEnabled);
                // runSun() needs frame.directionalShadow to know what to
                // occlude along the ray - without cascades (or a shadowless
                // sun) it has nothing to raymarch against and silently
                // draws nothing at all. Not a bug, but a silent one without
                // this.
                if (volumetric->sunEnabled && sun && !sun->castsShadows())
                {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                       "(sem efeito - sombras do sol desligadas)");
                }
            }
            ImGui::Checkbox("Post-process", &engine.postProcess().enabled);
        }
        ImGui::End();

        drawCsmPanel(engine, settingsFile, sceneRadius, showLightGizmos, sun);

        engine.flip();
    }

    EngineSettings::save(engine, settingsFile);
    engine.shutdown();
    return 0;
}
